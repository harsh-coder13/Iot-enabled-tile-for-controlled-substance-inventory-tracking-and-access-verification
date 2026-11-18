#include "api_server.h"
#include <WiFi.h>
#include "config.h"
#include "state.h"
#include "ir_sensor.h"
#include "rfid_readers.h"
#include "weight_scale.h"
#include "environment_bmp180.h"
#include "camera_telegram.h"
#include "monitoring_fsm.h"

static void jStr(String &s, const char *k, const String &v) {
  s += ",\""; s += k; s += "\":\""; s += jsonEscape(v); s += "\"";
}
static void jNum(String &s, const char *k, const String &v) {
  s += ",\""; s += k; s += "\":"; s += v;
}
static void jBool(String &s, const char *k, bool b) {
  s += ",\""; s += k; s += "\":"; s += (b ? "true" : "false");
}

static void sendResult(bool ok, int code, const String &msg) {
  String s = String("{\"ok\":") + (ok ? "true" : "false") + ",\"msg\":\"" + jsonEscape(msg) + "\"}";
  server.sendHeader("Cache-Control", "no-store");
  server.send(code, "application/json", s);
}

static String buildStatusJson() {
  unsigned long now = millis();
  bool setup = (tileState <= ST_READY);

  const char *rfidMode = "OFF";
  if (activeRFIDField == RFID_FIELD_SKU) {
    rfidMode = (tileState == ST_VERIFY_SKU || tileState == ST_FROZEN) ? "SKU VERIFY" : "SKU";
  } else if (activeRFIDField == RFID_FIELD_USER) {
    rfidMode = (tileState == ST_MONITORING && (sessionActive || eventActive))
                   ? "USER FIELD (POLL PAUSED)" : "USER";
  } else if (tileState == ST_RECALC) {
    rfidMode = "OFF (WEIGHT SETTLING)";
  }

  bool irNow;
  portENTER_CRITICAL(&irMux);
  irNow = irBroken;
  portEXIT_CRITICAL(&irMux);
  bool idle = (job == JOB_NONE);

  String s;
  s.reserve(2000);
  s += "{\"ok\":true";
  jStr(s, "state", stateName(tileState));
  jNum(s, "stateCode", String((int)tileState));
  jBool(s, "setup", setup);
  jStr(s, "message", systemMessage);
  jBool(s, "busy", !idle);
  jNum(s, "uptime", String(now / 1000));

  jBool(s, "wifiOk", WiFi.status() == WL_CONNECTED);
  jStr(s, "wifiIp", WiFi.localIP().toString());
  jNum(s, "wifiRssi", String(WiFi.RSSI()));
  jBool(s, "hx711Ok", hx711Ok);
  jNum(s, "weight", fmt(weightG, 1));
  jBool(s, "stable", stabFor(uiStab) >= 1000);
  jStr(s, "rfidMode", rfidMode);
  jStr(s, "ir", irNow ? "BROKEN" : "CLEAR");

  jBool(s, "skuValid", skuValid);
  jStr(s, "skuMessage", skuMessage);
  jStr(s, "skuUid", detectedSkuUid);
  jBool(s, "tared", tared);
  jNum(s, "zeroNoise", fmt(zeroNoiseG, 1));
  jBool(s, "unitSet", unitSet);
  jNum(s, "unit", fmt(unitG, 1));
  jBool(s, "inventorySet", inventorySet);
  jNum(s, "initialCount", String(initialCount));
  jNum(s, "inventory", String(inventoryCount));
  jNum(s, "baseline", fmt(baselineG, 1));

  jBool(s, "bmpOk", bmpAvailable);
  jNum(s, "temp", fmt(envTemp, 1));
  jNum(s, "pressure", fmt(envPress, 1));
  jBool(s, "envSet", envSettingsSet);
  jBool(s, "tempEnabled", tempMon.enabled);
  jNum(s, "tempMin", fmt(tempMon.minV, 1));
  jNum(s, "tempMax", fmt(tempMon.maxV, 1));
  jBool(s, "pressEnabled", pressMon.enabled);
  jNum(s, "pressMin", fmt(pressMon.minV, 1));
  jNum(s, "pressMax", fmt(pressMon.maxV, 1));
  jBool(s, "tempAlert", tempMon.alertActive);
  jBool(s, "pressAlert", pressMon.alertActive);

  jBool(s, "sessionActive", sessionActive);
  jStr(s, "sessionUser", sessionUser);
  jStr(s, "lastUser", lastUserUid);
  jNum(s, "sessionRemaining", fmt(sessionRemainingMs(now) / 1000.0f, 1));
  jNum(s, "sessionRemoved", String(sessionRemoved));
  jNum(s, "sessionLimit", String(MAX_ITEMS_PER_SESSION));
  jNum(s, "sessionBeams", String(sessionBeamBreaks));
  jStr(s, "lastEvent", lastEvent);
  jStr(s, "lastTransaction", lastTransaction);

  jBool(s, "cameraOnline", cameraOnline);
  jStr(s, "cameraText", cameraStatusText());
  jStr(s, "cameraIp", cameraIP);
  jNum(s, "photoCount", String(photoCount));
  jStr(s, "tgStatus", tgStatusText);

  // Capability flags control button enable/disable states on the Node.js dashboard
  jBool(s, "canTare",      inSetupStates() && idle);
  jBool(s, "canUnit",      idle && tared && (tileState == ST_WAIT_UNIT || tileState == ST_WAIT_INVENTORY || tileState == ST_READY));
  jBool(s, "canInventory", idle && unitSet && (tileState == ST_WAIT_INVENTORY || tileState == ST_READY));
  jBool(s, "canEnv",       inSetupStates());
  jBool(s, "canStart",     idle && tileState == ST_READY && envSettingsSet);
  jBool(s, "canReset",     idle && tileState <= ST_READY);
  jBool(s, "canRestock",   tileState == ST_EMPTY);
  s += "}";
  return s;
}

static String buildLogsJson() {
  String s;
  s.reserve(4000);
  s += "[";
  int shown = logCount < 40 ? logCount : 40;
  for (int i = 0; i < shown; i++) {
    int idx = (logHead - 1 - i + MAX_LOGS * 2) % MAX_LOGS;
    if (i > 0) s += ",";
    s += "{\"t\":\"" + logStamp(logs[idx]) +
         "\",\"type\":\"" + jsonEscape(String(logs[idx].type)) +
         "\",\"msg\":\""  + jsonEscape(String(logs[idx].msg))  + "\"}";
  }
  s += "]";
  return s;
}

// Headless root info (HTML/CSS dashboard moved to external Node.js full-stack web app)
static void handleRoot() {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json",
              "{\"ok\":true,\"service\":\"Smart Tile ESP32 Headless API\","
              "\"statusEndpoint\":\"/api/status\",\"logsEndpoint\":\"/api/logs\"}");
}

static void handleStatus() {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", buildStatusJson());
}

static void handleLogs() {
  server.sendHeader("Cache-Control", "no-store");
  server.send(200, "application/json", buildLogsJson());
}

static void handleCameraRegister() {
  String ip = server.client().remoteIP().toString();
  if (server.hasArg("ip") && server.arg("ip").length() >= 7) {
    ip = server.arg("ip");
  }
  bool wasOffline = !cameraOnline;
  bool ipChanged  = (cameraIP != ip);
  cameraIP        = ip;
  cameraOnline    = true;
  lastCamSeenMs   = millis();

  if (wasOffline || ipChanged) {
    addLog("CAM", "ESP32-CAM auto-linked and online at " + cameraIP);
  }
  server.send(200, "text/plain", "REGISTERED_OK");
}

static void handleTare() {
  logCtrl("TARE");
  if (!inSetupStates()) { sendResult(false, 409, "Tare is only allowed during setup."); return; }
  if (job != JOB_NONE)  { sendResult(false, 409, "Another capture is running."); return; }
  startJob(JOB_TARE);
  systemMessage = "Taring - keep the tile still...";
  sendResult(true, 200, "Tare started");
}

static void handleUnit() {
  logCtrl("UNIT WEIGHT");
  if (!tared || !(tileState == ST_WAIT_UNIT || tileState == ST_WAIT_INVENTORY || tileState == ST_READY)) {
    sendResult(false, 409, "Tare the tile first.");
    return;
  }
  if (job != JOB_NONE) { sendResult(false, 409, "Another capture is running."); return; }
  startJob(JOB_UNIT);
  systemMessage = "Capturing unit weight - keep ONE item still...";
  sendResult(true, 200, "Unit weight capture started");
}

static void handleInventory() {
  logCtrl("INVENTORY");
  if (!unitSet || !(tileState == ST_WAIT_INVENTORY || tileState == ST_READY)) {
    sendResult(false, 409, "Learn the unit weight first.");
    return;
  }
  if (job != JOB_NONE) { sendResult(false, 409, "Another capture is running."); return; }
  startJob(JOB_INVENTORY);
  systemMessage = "Capturing inventory - keep the stock still...";
  sendResult(true, 200, "Inventory capture started");
}

static void handleEnvironment() {
  logCtrl("ENVIRONMENT SETTINGS");
  if (!inSetupStates()) {
    sendResult(false, 409, "Environment settings are only allowed during setup.");
    return;
  }
  bool tEn = server.hasArg("tempEnabled") && server.arg("tempEnabled") == "1";
  bool pEn = server.hasArg("pressureEnabled") && server.arg("pressureEnabled") == "1";
  if ((tEn || pEn) && !bmpAvailable) {
    sendResult(false, 400, "BMP180 not detected. Disable environment monitoring or check the wiring.");
    return;
  }

  float tMin = server.arg("minTemp").toFloat(),     tMax = server.arg("maxTemp").toFloat();
  float pMin = server.arg("minPressure").toFloat(), pMax = server.arg("maxPressure").toFloat();

  if (tEn && (!server.arg("minTemp").length() || !server.arg("maxTemp").length() || tMin >= tMax)) {
    sendResult(false, 400, "Temperature: enter limits with minimum below maximum.");
    return;
  }
  if (pEn && (!server.arg("minPressure").length() || !server.arg("maxPressure").length() || pMin >= pMax)) {
    sendResult(false, 400, "Pressure: enter limits with minimum below maximum.");
    return;
  }

  tempMon.enabled  = tEn; tempMon.minV  = tEn ? tMin : 0; tempMon.maxV  = tEn ? tMax : 0;
  pressMon.enabled = pEn; pressMon.minV = pEn ? pMin : 0; pressMon.maxV = pEn ? pMax : 0;
  resetLimitMonitor(tempMon);
  resetLimitMonitor(pressMon);
  envSettingsSet = true;
  readEnvironment();
  addLog("INFO", "Environment settings saved. " + envSnapshot());
  sendResult(true, 200, "Environment settings saved");
}

static void handleStart() {
  logCtrl("START MONITORING");
  if (tileState != ST_READY || job != JOB_NONE) { sendResult(false, 409, "Setup is not complete."); return; }
  if (!envSettingsSet)                          { sendResult(false, 409, "Save the environment settings first."); return; }
  startMonitoring();
  sendResult(true, 200, "Monitoring started");
}

static void handleReset() {
  logCtrl("RESET SETUP");
  if (tileState > ST_READY) { sendResult(false, 409, "Reset is only allowed during setup."); return; }
  if (job != JOB_NONE)      { sendResult(false, 409, "A capture is running."); return; }
  resetSetupValues("user request");
  sendResult(true, 200, "Setup reset");
}

static void handleRestock() {
  logCtrl("RESTOCK");
  if (tileState != ST_EMPTY) { sendResult(false, 409, "Tile is not in the empty state."); return; }
  resetSetupValues("restock");
  sendResult(true, 200, "Tile re-initialised. Present the SKU.");
}

static void handleCameraTest() {
  logCtrl("CAMERA TEST");
  if (!cameraOnline && cameraIP.length() == 0) {
    sendResult(false, 400, "ESP32-CAM not linked yet. Power on the camera and wait ~5 seconds.");
    return;
  }
  requestCameraCapture();
  sendResult(true, 200, "Test capture requested");
}

static void handleTelegramTest() {
  logCtrl("TELEGRAM TEST");
  tgStatusText = "SENDING...";
  queueTelegramAlert("TEST NOTIFICATION",
                     "Telegram alert integration is active and connected! " + envSnapshot());
  sendResult(true, 200, "Telegram test alert queued");
}

void setupApiRoutes() {
  server.on("/",                     HTTP_GET,  handleRoot);
  server.on("/api/status",           HTTP_GET,  handleStatus);
  server.on("/api/logs",             HTTP_GET,  handleLogs);
  server.on("/api/tare",             HTTP_POST, handleTare);
  server.on("/api/unit",             HTTP_POST, handleUnit);
  server.on("/api/inventory",        HTTP_POST, handleInventory);
  server.on("/api/environment",      HTTP_POST, handleEnvironment);
  server.on("/api/start",            HTTP_POST, handleStart);
  server.on("/api/reset",            HTTP_POST, handleReset);
  server.on("/api/restock",          HTTP_POST, handleRestock);
  server.on("/api/camera/register",  HTTP_POST, handleCameraRegister);
  server.on("/api/camera/register",  HTTP_GET,  handleCameraRegister);
  server.on("/api/camera/test",      HTTP_POST, handleCameraTest);
  server.on("/api/telegram/test",    HTTP_POST, handleTelegramTest);
  server.begin();
}
