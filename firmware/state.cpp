#include "state.h"
#include "weight_scale.h"
#include "monitoring_fsm.h"
#include "environment_bmp180.h"

WebServer server(80);

volatile TileState tileState = ST_WAIT_SKU;
String systemMessage         = "System starting";
String lastEvent             = "NONE";
String lastTransaction       = "NO TRANSACTION YET";

LogEntry logs[MAX_LOGS];
int logHead  = 0;
int logCount = 0;

bool skuValid         = false;
String skuMessage     = "WAITING FOR SKU";
String detectedSkuUid = "";
String expectedSkuUid = "";

bool tared           = false;
float zeroNoiseG     = 0.0f;
bool unitSet         = false;
float unitG          = 0.0f;
bool inventorySet    = false;
float initialWeightG = 0.0f;
int initialCount     = 0;
float baselineG      = 0.0f;
int inventoryCount   = 0;

CaptureJob job           = JOB_NONE;
unsigned long jobStartMs = 0;
float jobSum = 0, jobMin = 0, jobMax = 0;
int jobN = 0;

// ---- Non-blocking Buzzer Queue ----
static uint8_t beepQueue[4] = {0, 0, 0, 0};
static uint8_t beepQHead = 0, beepQCount = 0, beepRemaining = 0;
static bool buzzerOn = false;
static unsigned long buzzerChangedAt = 0;

String fmt(float v, int d) { return String(v, d); }

String jsonEscape(const String &in) {
  String out;
  out.reserve(in.length() + 12);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in.charAt(i);
    if (c == '"' || c == '\\') {
      out += '\\';
      out += c;
    } else if (c == '\n') {
      out += "\\n";
    } else if (c == '\r') {
      // skip CR
    } else if ((unsigned char)c < 0x20) {
      out += ' ';
    } else {
      out += c;
    }
  }
  return out;
}

bool timeIsValid() { return time(nullptr) > 1700000000; }

// Circular 60-entry event ring buffer polled by Express backend via GET /api/logs
void addLog(const char *type, const String &msg) {
  LogEntry &e = logs[logHead];
  e.ms = millis();
  e.epoch = timeIsValid() ? time(nullptr) : 0;
  strncpy(e.type, type, sizeof(e.type) - 1);
  e.type[sizeof(e.type) - 1] = '\0';
  String m = msg;
  m.replace("\n", " ");
  strncpy(e.msg, m.c_str(), sizeof(e.msg) - 1);
  e.msg[sizeof(e.msg) - 1] = '\0';
  logHead = (logHead + 1) % MAX_LOGS;
  if (logCount < MAX_LOGS) logCount++;
  Serial.printf("[%s] %s\n", type, m.c_str());
}

String logStamp(const LogEntry &e) {
  char buf[16];
  if (e.epoch > 0) {
    struct tm t;
    time_t ep = e.epoch;
    localtime_r(&ep, &t);
    strftime(buf, sizeof(buf), "%H:%M:%S", &t);
  } else {
    unsigned long sec = e.ms / 1000;
    snprintf(buf, sizeof(buf), "+%02lu:%02lu", (sec / 60) % 100, sec % 60);
  }
  return String(buf);
}

void logCtrl(const char *what) {
  addLog("CTRL", String(what) + " requested from " + server.client().remoteIP().toString());
}

bool inSetupStates()      { return tileState >= ST_WAIT_TARE && tileState <= ST_READY; }
bool inMonitoringFamily() { return tileState >= ST_MONITORING; }

float nearZeroThresholdG() {
  float t = unitG * NEAR_ZERO_RATIO;
  return t < NEAR_ZERO_MIN_G ? NEAR_ZERO_MIN_G : t;
}

const char *stateName(TileState s) {
  switch (s) {
    case ST_WAIT_SKU:       return "WAITING FOR SKU";
    case ST_WAIT_TARE:      return "WAITING FOR TARE";
    case ST_WAIT_UNIT:      return "WAITING FOR UNIT WEIGHT";
    case ST_WAIT_INVENTORY: return "WAITING FOR INVENTORY";
    case ST_READY:          return "READY TO MONITOR";
    case ST_MONITORING:     return "MONITORING";
    case ST_VERIFY_SKU:     return "VERIFYING SKU";
    case ST_FROZEN:         return "TILE FROZEN";
    case ST_RECALC:         return "RECALCULATING";
    case ST_EMPTY:          return "TILE EMPTY";
  }
  return "UNKNOWN";
}

void resetSetupValues(const char *why) {
  job = JOB_NONE;
  skuValid = false;
  skuMessage = "WAITING FOR SKU";
  detectedSkuUid = "";
  expectedSkuUid = "";
  tared = false;
  zeroNoiseG = 0;
  unitSet = false;
  unitG = 0;
  inventorySet = false;
  initialWeightG = 0;
  initialCount = 0;
  baselineG = 0;
  inventoryCount = 0;
  resetMonitoringFlags();
  envSettingsSet = false;
  tempMon.enabled = false;
  pressMon.enabled = false;
  resetLimitMonitor(tempMon);
  resetLimitMonitor(pressMon);
  lastEvent = "NONE";
  lastTransaction = "NO TRANSACTION YET";
  tileState = ST_WAIT_SKU;
  systemMessage = "Waiting for a valid SKU.";
  addLog("INFO", String("Setup reset (") + why + ")");
}

void beep(uint8_t times) {
  if (times == 0 || beepQCount >= 4) return;
  beepQueue[(beepQHead + beepQCount) % 4] = times;
  beepQCount++;
}

void tickBuzzer() {
  unsigned long now = millis();
  if (buzzerOn) {
    if (now - buzzerChangedAt >= BEEP_ON_MS) {
      digitalWrite(BUZZER_PIN, LOW);
      buzzerOn = false;
      buzzerChangedAt = now;
    }
    return;
  }
  if (beepRemaining > 0) {
    if (now - buzzerChangedAt >= BEEP_OFF_MS) {
      digitalWrite(BUZZER_PIN, HIGH);
      buzzerOn = true;
      buzzerChangedAt = now;
      beepRemaining--;
    }
    return;
  }
  if (beepQCount > 0 && now - buzzerChangedAt >= PATTERN_GAP_MS) {
    beepRemaining = beepQueue[beepQHead];
    beepQHead = (beepQHead + 1) % 4;
    beepQCount--;
    digitalWrite(BUZZER_PIN, HIGH);
    buzzerOn = true;
    buzzerChangedAt = now;
    beepRemaining--;
  }
}
