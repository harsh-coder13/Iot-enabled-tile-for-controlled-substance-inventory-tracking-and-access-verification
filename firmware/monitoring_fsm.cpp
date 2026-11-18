#include "monitoring_fsm.h"
#include <math.h>
#include <WiFi.h>
#include "config.h"
#include "ir_sensor.h"
#include "rfid_readers.h"
#include "weight_scale.h"
#include "environment_bmp180.h"
#include "camera_telegram.h"

// ---- Access Session ----
bool sessionActive               = false;
String sessionUser               = "";
String lastUserUid               = "";
unsigned long sessionStartMs     = 0;
int sessionRemoved               = 0;
uint16_t sessionBeamBreaks       = 0;
static unsigned long sessionBeamFromMs = 0;
static unsigned long lastUserScanMs    = 0;

// ---- Weight Drop Event ----
bool eventActive              = false;
static float eventBaselineG   = 0.0f;
static unsigned long eventStartMs = 0;
static EventCtx eventCtx      = {false, "", 0, false, false};
static Stability eventStab    = {0, 0, 0, false};

// ---- External Load (Hand Press / Foreign Object) ----
static bool extActive = false, extCandidate = false;
static unsigned long extSinceMs = 0, extClearSinceMs = 0;
static float extRefG = 0.0f;

// ---- Near-Zero / SKU Verification / Container Recovery ----
static bool nearZeroCandidate        = false;
static unsigned long nearZeroSinceMs = 0;
static float recBaselineG            = 0.0f;
static EventCtx recCtx               = {false, "", 0, false, false};
static unsigned long verifyStartMs   = 0;
static unsigned long recalcStartMs   = 0;
static unsigned long currentRecalcTargetMs = RECALC_FAST_STABLE_MS;
static Stability recalcStab          = {0, 0, 0, false};

static unsigned long lastSkuScanMs    = 0;
static unsigned long lastSkuWakeMs    = 0;
static unsigned long lastWrongSkuLogMs = 0;

void resetMonitoringFlags() {
  sessionActive     = false;
  sessionUser       = "";
  sessionRemoved    = 0;
  sessionBeamBreaks = 0;
  eventActive       = false;
  extActive         = false;
  extCandidate      = false;
  nearZeroCandidate = false;
  recCtx.skuPickup  = false;
}

long sessionRemainingMs(unsigned long now) {
  if (!sessionActive) return 0;
  long rem = (long)ACCESS_WINDOW_MS - (long)(now - sessionStartMs);
  return rem < 0 ? 0 : rem;
}

// ----------------------------------------------------------------------------
// Setup Stage 1: Wait for Valid SKU Container Tag
// ----------------------------------------------------------------------------
void tickWaitSku() {
  unsigned long now = millis();
  if (now - lastSkuScanMs < SKU_SCAN_INTERVAL_MS) return;
  lastSkuScanMs = now;

  String uid;
  bool ok = false;
  if (!scanSkuNew(uid, ok)) return;

  detectedSkuUid = uid;
  if (ok) {
    skuValid       = true;
    skuMessage     = "VALID SKU";
    expectedSkuUid = uid;
    tileState      = ST_WAIT_TARE;
    systemMessage  = "SKU verified. Tare the empty container.";
    addLog("SKU", "Valid SKU detected: " + uid);
    beep(1);
  } else {
    skuValid      = false;
    skuMessage    = "WRONG SKU";
    systemMessage = "Wrong SKU. Present the correct container.";
    addLog("SKU", "Wrong SKU presented: " + uid);
    beep(2);
  }
}

// ----------------------------------------------------------------------------
// Access Window Lifecycle & Zero-Weight Swap Detection
// ----------------------------------------------------------------------------
static void openSession(const String &uid) {
  sessionActive     = true;
  sessionUser       = uid;
  sessionStartMs    = millis();
  sessionBeamFromMs = sessionStartMs;
  sessionRemoved    = 0;
  sessionBeamBreaks = 0;
  systemMessage     = "USER VERIFIED - access window open.";
  addLog("ACCESS", "User verified: " + uid + " - access window " +
                   String(ACCESS_WINDOW_MS / 1000) + " s");
  beep(1);
}

static void closeSession(const char *reason, bool expired) {
  if (!sessionActive) return;
  sessionActive = false;

  if (expired) {
    // Hand broke IR beam inside session, yet net weight delta = 0 -> suspect item swap
    if (sessionRemoved == 0 && sessionBeamBreaks > 0) {
      lastEvent = "SUSPICIOUS ACCESS (POSSIBLE ITEM SWAP)";
      addLog("SUSPICIOUS",
             "Access session closed without withdrawal (IR breaks: " +
                 String(sessionBeamBreaks) + ") | user=" + sessionUser +
                 " | possible item swap | " + envSnapshot());

      bool irStillBroken;
      portENTER_CRITICAL(&irMux);
      irStillBroken = irBroken;
      portEXIT_CRITICAL(&irMux);
      if (irStillBroken) requestCameraCapture();

      queueTelegramAlert("SUSPICIOUS ACCESS (POSSIBLE ITEM SWAP)",
                         "User: " + sessionUser +
                         "\nIR Beam Breaks: " + String(sessionBeamBreaks) +
                         "\nWeight Change: 0 item(s)\nEnv: " + envSnapshot());
      beep(2);
    } else if (sessionRemoved == 0) {
      addLog("ACCESS", "Access session closed without withdrawal (IR breaks: 0) | user=" + sessionUser);
      lastEvent = "ACCESS WITHOUT WITHDRAWAL";
    } else {
      addLog("ACCESS", "Access session closed: " + String(sessionRemoved) + " item(s) withdrawn");
    }
    systemMessage = "Monitoring.";
  } else {
    addLog("ACCESS", String("Access session ended: ") + reason);
  }
}

static void tickSession(unsigned long now) {
  if (sessionActive && !eventActive && now - sessionStartMs >= ACCESS_WINDOW_MS) {
    closeSession("expired", true);
  }
  if (!sessionActive && !eventActive && now - lastUserScanMs >= USER_SCAN_INTERVAL_MS) {
    lastUserScanMs = now;
    String uid;
    bool ok = false;
    if (scanUserCard(uid, ok)) {
      lastUserUid = uid;
      if (ok) {
        openSession(uid);
      } else {
        systemMessage = "ACCESS DENIED";
        addLog("ANOMALY", "Unauthorized user RFID attempt: " + uid);
        requestCameraCapture();
        beep(2);
      }
    }
  }
}

// ----------------------------------------------------------------------------
// Weight Differential Events & Anomaly Classification
// ----------------------------------------------------------------------------
static void startWeightEvent() {
  eventActive             = true;
  eventBaselineG          = baselineG;
  eventStartMs            = millis();
  eventCtx.authorized     = sessionActive;
  eventCtx.uid            = sessionActive ? sessionUser : String("");
  eventCtx.beamFromMs     = sessionActive
                                ? sessionBeamFromMs
                                : (eventStartMs > BEAM_LOOKBACK_MS ? eventStartMs - BEAM_LOOKBACK_MS : 0);
  eventCtx.skuPickup      = false;
  eventCtx.photoRequested = true;

  stabReset(eventStab, weightG);
  requestCameraCapture();
  lastEvent = "WEIGHT DECREASE DETECTED";

  if (sessionActive) addLog("ACCESS", "Weight decrease detected during access window");
  else               addLog("ANOMALY", "Weight decrease detected WITHOUT authentication");
}

// Classifies settled weight delta against RFID auth, IR break confirmation, and unit plausibility
static void commitChange(float baselineBefore, float finalW, EventCtx &ctx) {
  float delta = baselineBefore - finalW;
  float ratio = fabs(delta) / unitG;
  if (ratio < REMOVAL_MIN_RATIO) {
    addLog("INFO", "No confirmed inventory change (delta " + fmt(delta, 1) + " g)");
    lastEvent = "NO CONFIRMED CHANGE";
    return;
  }

  int items = (int)lroundf(ratio);
  if (items < 1) items = 1;
  bool plausible = fabs(ratio - (float)items) <= PLAUSIBILITY_TOL;
  bool beamSeen  = (lastBeamBreakMs != 0) && (lastBeamBreakMs >= ctx.beamFromMs);

  if (!ctx.photoRequested) {
    requestCameraCapture();
    ctx.photoRequested = true;
  }

  const char *logType = "TRANSACTION";
  String kind;
  int beeps = 1;

  if (delta > 0) {
    bool exceedsStock = items > inventoryCount;
    inventoryCount = exceedsStock ? 0 : inventoryCount - items;
    if (ctx.authorized) sessionRemoved += items;
    bool overLimit = ctx.authorized && sessionRemoved > MAX_ITEMS_PER_SESSION;

    if (ctx.skuPickup)          { logType = "ANOMALY";     kind = "SKU PICKUP + REMOVAL";      beeps = 3; }
    else if (!ctx.authorized)   { logType = "ANOMALY";     kind = "UNAUTHORIZED WITHDRAWAL";   beeps = 3; }
    else if (!plausible)        { logType = "ANOMALY";     kind = "WEIGHT ANOMALY";            beeps = 3; }
    else if (overLimit)         { logType = "ANOMALY";     kind = "LIMIT EXCEEDED";            beeps = 3; }
    else if (!beamSeen)         { logType = "SUSPICIOUS";  kind = "SUSPICIOUS WITHDRAWAL (NO IR)"; beeps = 2; }
    else                        { logType = "TRANSACTION"; kind = "AUTHORIZED WITHDRAWAL";     beeps = 1; }

    if (exceedsStock) kind += " [exceeds recorded stock]";
  } else {
    inventoryCount += items;
    logType = "ANOMALY";
    kind    = "UNEXPECTED LOAD ADDED";
    beeps   = 3;
  }

  if (!plausible && delta > 0 && kind != "WEIGHT ANOMALY") {
    kind += " [non-unit weight]";
  }

  baselineG         = finalW;
  sessionBeamFromMs = millis();
  lastEvent         = kind;
  lastTransaction   = kind + ": " + String(items) + " item(s)";

  String summary = "User: " + (ctx.uid.length() ? ctx.uid : String("NONE (Unauthenticated)")) +
                   " | Qty: " + String(items) + " item(s) (" + fmt(fabs(delta), 1) + " g)" +
                   " | IR Beam: " + (beamSeen ? "BROKEN" : "CLEAR") +
                   " | Env: " + envSnapshot();

  addLog(logType,
         kind + " | user=" + (ctx.uid.length() ? ctx.uid : String("none")) +
         " | qty=" + String(items) + " | delta=" + fmt(fabs(delta), 1) +
         " g | IR=" + (beamSeen ? "YES" : "NO") +
         " | stock=" + String(inventoryCount) + " | " + envSnapshot());
  addLog("INFO", "Baseline now " + fmt(baselineG, 1) + " g, stock " + String(inventoryCount));

  if (ctx.skuPickup)               queueTelegramAlert("SKU PICKUP + ITEM REMOVAL", summary);
  else if (!ctx.authorized && delta > 0) queueTelegramAlert("UNAUTHORIZED WITHDRAWAL DETECTED", summary);

  beep((uint8_t)beeps);
}

static void finalizeWeightEvent() {
  commitChange(eventBaselineG, weightG, eventCtx);
  eventActive = false;
}

static void tickWeightEvent(unsigned long now) {
  if (!eventActive) {
    if (unitG > 0 && baselineG > 0 && weightG <= baselineG - REMOVAL_MIN_RATIO * unitG) {
      startWeightEvent();
    }
    return;
  }
  if (newWeightSample) stabUpdateOnSample(eventStab, weightG);

  if (stabFor(eventStab) >= STABLE_MS && eventStab.samples >= 6) {
    finalizeWeightEvent();
  } else if (now - eventStartMs >= EVENT_TIMEOUT_MS) {
    addLog("INFO", "Weight did not settle in time; using current reading");
    finalizeWeightEvent();
  }
}

static void tickExternalLoad(unsigned long now) {
  if (unitG <= 0 || baselineG <= 0 || eventActive) return;

  if (!extActive) {
    if (weightG >= baselineG + unitG * EXT_ENTER_RATIO) {
      if (!extCandidate) { extCandidate = true; extSinceMs = now; }
      if (now - extSinceMs >= EXT_CONFIRM_MS) {
        extActive       = true;
        extClearSinceMs = 0;
        extRefG         = baselineG;
        lastEvent       = "HAND / OBJECT ON TILE";
        addLog("ANOMALY", "Unexpected load on tile (+" + fmt(weightG - baselineG, 1) + " g). Inventory unchanged");
        requestCameraCapture();
        beep(2);
      }
    } else {
      extCandidate = false;
    }
    return;
  }

  if (fabs(weightG - extRefG) <= unitG * EXT_CLEAR_RATIO) {
    if (extClearSinceMs == 0) extClearSinceMs = now;
    if (now - extClearSinceMs >= EXT_CLEAR_MS) {
      extActive       = false;
      extCandidate    = false;
      extClearSinceMs = 0;
      lastEvent       = "HAND / OBJECT REMOVED";
      addLog("INFO", "Unexpected load removed. Weight back at baseline");
    }
  } else {
    extClearSinceMs = 0;
  }
}

// ----------------------------------------------------------------------------
// Near-Zero -> SKU Verify -> (Frozen) -> Recalc -> Empty / Monitoring
// ----------------------------------------------------------------------------
static void enterVerifySku() {
  if (eventActive) {
    recBaselineG = eventBaselineG;
    recCtx       = eventCtx;
  } else {
    recBaselineG            = baselineG;
    recCtx.authorized       = sessionActive;
    recCtx.uid              = sessionActive ? sessionUser : String("");
    recCtx.beamFromMs       = sessionActive ? sessionBeamFromMs : 0;
    recCtx.skuPickup        = false;
    recCtx.photoRequested   = false;
  }

  eventActive       = false;
  closeSession("near-zero SKU verification", false);
  nearZeroCandidate = false;
  tileState         = ST_VERIFY_SKU;
  verifyStartMs     = millis();
  lastSkuWakeMs     = 0;
  systemMessage     = "Weight near zero - verifying the container tag.";
  addLog("INFO", "Weight near zero. Verifying SKU. Pre-check baseline " +
                 fmt(recBaselineG, 1) + " g, stock " + String(inventoryCount));
}

static void freezeForMissingSku() {
  tileState        = ST_FROZEN;
  recCtx.skuPickup = true;
  lastEvent        = "TILE FROZEN - SKU MISSING";
  systemMessage    = "TILE FROZEN - return the container to resume.";
  addLog("ANOMALY", "SKU/container not detected. Tile frozen");
  requestCameraCapture();
  queueTelegramAlert("SKU PICKUP DETECTED (TILE FROZEN)",
                     "Container was lifted off the tile!\nLast User: " +
                     (recCtx.uid.length() ? recCtx.uid : String("NONE (Unauthenticated)")));
  beep(3);
}

static void startRecalc() {
  // Flush old 0 g MA-7 samples when returning an empty/lifted container so it won't falsely read 0
  if (recCtx.skuPickup) {
    flushWeightFilter();
    beep(1);
  }

  tileState          = ST_RECALC;
  recalcStartMs      = millis();
  recalcStab.valid   = false;
  recalcStab.samples = 0;
  currentRecalcTargetMs = recCtx.skuPickup ? RECALC_PICKUP_STABLE_MS : RECALC_FAST_STABLE_MS;

  lastEvent     = "RECALCULATING WEIGHT";
  systemMessage = "Container detected - settling weight (" + String(currentRecalcTargetMs / 1000) + " s).";
  addLog("INFO", "Expected SKU identified. Settling weight for " + String(currentRecalcTargetMs / 1000) + " s");
}

static void enterTileEmpty() {
  tileState      = ST_EMPTY;
  inventoryCount = 0;
  baselineG      = weightG;
  lastEvent      = "TILE EMPTY";
  systemMessage  = "TILE EMPTY - restock required.";
  addLog("INFO", "Tile empty with container present. Restock required");
  queueTelegramAlert("TILE EMPTY - RESTOCK REQUIRED",
                     "All stock has been depleted while the container is present on the tile. Please restock.");
  beep(2);
}

static void finalizeRecovery() {
  float nz     = nearZeroThresholdG();
  float finalW = (weightG <= nz) ? 0.0f : weightG;
  commitChange(recBaselineG, finalW, recCtx);
  recCtx.skuPickup = false;

  if (inventoryCount == 0 && weightG <= nz) {
    enterTileEmpty();
    return;
  }
  nearZeroCandidate = false;
  tileState         = ST_MONITORING;
  systemMessage     = "Monitoring resumed.";
  addLog("INFO", "Recovery complete. Monitoring resumed, stock " + String(inventoryCount));
}

void tickVerifyOrFrozen(unsigned long now) {
  if (now - lastSkuWakeMs >= SKU_WAKE_INTERVAL_MS) {
    lastSkuWakeMs = now;
    String uid;
    bool ok = false;
    if (scanSkuWake(uid, ok)) {
      if (ok && uid == expectedSkuUid) {
        startRecalc();
        return;
      }
      if (now - lastWrongSkuLogMs >= 3000) {
        lastWrongSkuLogMs = now;
        addLog("ANOMALY", "Wrong/unexpected SKU while verifying: " + uid);
        requestCameraCapture();
      }
    }
  }
  if (tileState == ST_VERIFY_SKU && now - verifyStartMs >= SKU_VERIFY_TIMEOUT_MS) {
    freezeForMissingSku();
  }
}

void tickRecalc(unsigned long now) {
  if (newWeightSample && maCount == MA_SIZE) {
    stabUpdateOnSample(recalcStab, weightG);
  }
  int requiredSamples = recCtx.skuPickup ? MIN_RECALC_SAMPLES : 8;
  if (recalcStab.valid && stabFor(recalcStab) >= currentRecalcTargetMs &&
      recalcStab.samples >= requiredSamples) {
    finalizeRecovery();
    return;
  }
  if (now - recalcStartMs >= RECALC_TIMEOUT_MS) {
    tileState = ST_FROZEN;
    addLog("ANOMALY", "Weight did not stabilise after container return");
  }
}

// ----------------------------------------------------------------------------
// Active Monitoring & System Health Loops
// ----------------------------------------------------------------------------
void startMonitoring() {
  baselineG      = initialWeightG;
  inventoryCount = initialCount;
  resetMonitoringFlags();
  resetLimitMonitor(tempMon);
  resetLimitMonitor(pressMon);
  readEnvironment();
  lastLoggedTemp  = envTemp;
  lastLoggedPress = envPress;
  lastBeamBreakMs = 0;

  portENTER_CRITICAL(&irMux);
  irBrokenPending = false;
  irClearPending  = false;
  portEXIT_CRITICAL(&irMux);

  lastEvent       = "MONITORING STARTED";
  lastTransaction = "NO TRANSACTION YET";
  tileState       = ST_MONITORING;
  systemMessage   = "Monitoring active. Tap a user card to open an access window.";
  addLog("INFO", "Monitoring started. Baseline " + fmt(baselineG, 1) + " g, stock " +
                 String(inventoryCount) + ", unit " + fmt(unitG, 1) + " g. " + envSnapshot());

  if (!bmpAvailable) addLog("ANOMALY", "BMP180 not detected - environment is not monitored");
  beep(3);
}

void tickMonitoring(unsigned long now) {
  float nz = nearZeroThresholdG();
  if (weightG <= nz) {
    if (!nearZeroCandidate) { nearZeroCandidate = true; nearZeroSinceMs = now; }
    if (now - nearZeroSinceMs >= NEAR_ZERO_CONFIRM_MS) enterVerifySku();
    return;
  }
  nearZeroCandidate = false;
  tickExternalLoad(now);
  tickSession(now);
  tickWeightEvent(now);
}

void tickHealth() {
  if (!inMonitoringFamily()) return;
  if (!hx711Ok && !hxFaultLogged) {
    hxFaultLogged = true;
    addLog("ANOMALY", "Scale (HX711) not responding - weight monitoring is blind");
    beep(3);
  } else if (hx711Ok && hxFaultLogged) {
    hxFaultLogged = false;
    addLog("INFO", "Scale (HX711) responding again");
  }
}

void tickWiFi() {
  static unsigned long lastTry = 0;
  if (WiFi.status() == WL_CONNECTED || millis() - lastTry < 15000) return;
  lastTry = millis();
  WiFi.reconnect();
}
