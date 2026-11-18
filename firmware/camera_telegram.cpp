#include "camera_telegram.h"
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>
#include "lwip/dns.h"
#include "config.h"
#include "weight_scale.h"

String cameraIP                 = "";
bool cameraOnline               = false;
unsigned long lastCamSeenMs     = 0;
volatile CameraState cameraState = CAM_IDLE;
volatile bool cameraTaskRunning  = false;
uint32_t photoCount             = 0;

uint32_t tgSentCount = 0;
String tgStatusText  = "READY";

static WiFiClientSecure tgSecureClient;

static constexpr int TG_QUEUE_SIZE = 8;
static char tgQueue[TG_QUEUE_SIZE][320];
static volatile int tgHead  = 0;
static volatile int tgTail  = 0;
static volatile int tgCount = 0;
static portMUX_TYPE tgMux   = portMUX_INITIALIZER_UNLOCKED;

static volatile TgResult lastTgResult  = TG_RES_NONE;
static volatile int lastTgHttpCode     = 0;
static char lastTgErrDetail[80]        = "";

void forcePublicDNS() {
  ip_addr_t dns1, dns2;
  IP4_ADDR(&dns1.u_addr.ip4, 8, 8, 8, 8);
  dns1.type = IPADDR_TYPE_V4;
  IP4_ADDR(&dns2.u_addr.ip4, 1, 1, 1, 1);
  dns2.type = IPADDR_TYPE_V4;
  dns_setserver(0, &dns1);
  dns_setserver(1, &dns2);
}

// ----------------------------------------------------------------------------
// ESP32-CAM Core 0 HTTP Capture
// ----------------------------------------------------------------------------
static void cameraCaptureTask(void *param) {
  char *url = (char *)param;
  bool success = false;
  HTTPClient http;
  if (http.begin(String(url))) {
    http.setConnectTimeout(CAMERA_CONNECT_TIMEOUT_MS);
    http.setTimeout(CAMERA_REQUEST_TIMEOUT_MS);
    int code = http.GET();
    if (code == 200) {
      String resp = http.getString();
      resp.trim();
      success = (resp == "IMAGE CAPTURED");
    }
    http.end();
  }
  free(url);
  cameraState       = success ? CAM_CAPTURED : CAM_UNAVAILABLE;
  cameraTaskRunning = false;
  vTaskDelete(nullptr);
}

void requestCameraCapture() {
  if (cameraIP.length() == 0) {
    cameraState = CAM_UNAVAILABLE;
    addLog("CAM", "Evidence capture skipped - ESP32-CAM not linked yet");
    return;
  }
  if (cameraTaskRunning) return;

  String url = "http://" + cameraIP + "/capture-trigger";
  char *copy = strdup(url.c_str());
  if (!copy) return;

  cameraTaskRunning = true;
  cameraState       = CAM_REQUESTED;
  BaseType_t r = xTaskCreatePinnedToCore(cameraCaptureTask, "CamCapture", 8192,
                                         copy, 1, nullptr, 0);
  if (r != pdPASS) {
    free(copy);
    cameraTaskRunning = false;
    cameraState       = CAM_UNAVAILABLE;
  }
}

void tickCamera() {
  unsigned long now = millis();
  static CameraState lastSeen = CAM_IDLE;
  CameraState cur = cameraState;

  if (cur != lastSeen) {
    if (cur == CAM_CAPTURED) {
      cameraOnline  = true;
      lastCamSeenMs = now;
      photoCount++;
      addLog("CAM", "Evidence image captured (#" + String(photoCount) + ")");
    } else if (cur == CAM_UNAVAILABLE && cameraIP.length() > 0) {
      cameraOnline = false;
      addLog("ANOMALY", "ESP32-CAM unreachable during evidence capture (" + cameraIP + ")");
    }
    lastSeen = cur;
  }

  if (cameraOnline && (now - lastCamSeenMs >= CAM_HEARTBEAT_TIMEOUT_MS)) {
    cameraOnline = false;
    addLog("ANOMALY", "ESP32-CAM disconnected (heartbeat timeout from " + cameraIP + ")");
  }
}

String cameraStatusText() {
  if (cameraState == CAM_REQUESTED) return "CAPTURING EVIDENCE...";
  if (cameraOnline)                 return "CAMERA ONLINE (" + cameraIP + ")";
  if (cameraIP.length() > 0)        return "CAMERA OFFLINE (last: " + cameraIP + ") - waiting for camera...";
  return "WAITING FOR ESP32-CAM AUTO-LINK...";
}

// ----------------------------------------------------------------------------
// Non-Blocking Telegram Alert Worker (Core 0)
// ----------------------------------------------------------------------------
void queueTelegramAlert(const String &title, const String &details) {
  String fullMsg = "[SMART TILE ALERT]\nEvent: " + title + "\n" + details +
                   "\nSKU: " + (expectedSkuUid.length() ? expectedSkuUid : String("N/A")) +
                   "\nStock: " + String(inventoryCount) + " item(s) (" + fmt(weightG, 1) + " g)";

  portENTER_CRITICAL(&tgMux);
  if (tgCount < TG_QUEUE_SIZE) {
    strncpy(tgQueue[tgTail], fullMsg.c_str(), sizeof(tgQueue[0]) - 1);
    tgQueue[tgTail][sizeof(tgQueue[0]) - 1] = '\0';
    tgTail = (tgTail + 1) % TG_QUEUE_SIZE;
    tgCount++;
  }
  portEXIT_CRITICAL(&tgMux);
}

static bool sendTelegramOnce(const String &messageText, int &codeOut, String &errOut) {
  if (WiFi.status() != WL_CONNECTED) {
    codeOut = -10; errOut = "WiFi disconnected";
    return false;
  }

  forcePublicDNS();

  IPAddress tgIp;
  if (!WiFi.hostByName("api.telegram.org", tgIp)) {
    codeOut = -11; errOut = "DNS lookup failed";
    return false;
  }

  tgSecureClient.stop();
  tgSecureClient.setInsecure();
  tgSecureClient.setTimeout(8);

  HTTPClient https;
  String url     = "https://api.telegram.org/bot" + botToken + "/sendMessage";
  String payload = "{\"chat_id\":\"" + chatID + "\",\"text\":\"" + jsonEscape(messageText) + "\"}";

  if (!https.begin(tgSecureClient, url)) {
    codeOut = -12; errOut = "HTTPS begin failed";
    return false;
  }

  https.setConnectTimeout(6000);
  https.setTimeout(8000);
  https.addHeader("Content-Type", "application/json");

  int code = https.POST(payload);
  codeOut  = code;

  if (code == 200) {
    https.end();
    tgSecureClient.stop();
    errOut = "OK";
    return true;
  }

  if (code < 0) {
    errOut = https.errorToString(code);
  } else {
    String resp = https.getString();
    resp.replace("\n", " ");
    errOut = "HTTP " + String(code) + ": " + resp.substring(0, 45);
  }
  https.end();
  tgSecureClient.stop();
  return false;
}

static void telegramWorkerTask(void *param) {
  char msgBuf[320];
  for (;;) {
    // Pause heavy TLS handshakes during SKU verification / weight settling / camera capture
    // so lwIP and HX711 sampling never stall on Core 1
    TileState st = tileState;
    if (st == ST_VERIFY_SKU || st == ST_RECALC || cameraTaskRunning) {
      vTaskDelay(pdMS_TO_TICKS(250));
      continue;
    }

    bool hasMsg = false;
    portENTER_CRITICAL(&tgMux);
    if (tgCount > 0) {
      strncpy(msgBuf, tgQueue[tgHead], sizeof(msgBuf));
      msgBuf[sizeof(msgBuf) - 1] = '\0';
      tgHead = (tgHead + 1) % TG_QUEUE_SIZE;
      tgCount--;
      hasMsg = true;
    }
    portEXIT_CRITICAL(&tgMux);

    if (hasMsg) {
      int code = 0;
      String err = "";
      bool ok = sendTelegramOnce(String(msgBuf), code, err);

      portENTER_CRITICAL(&tgMux);
      lastTgHttpCode = code;
      strncpy(lastTgErrDetail, err.c_str(), sizeof(lastTgErrDetail) - 1);
      lastTgErrDetail[sizeof(lastTgErrDetail) - 1] = '\0';
      lastTgResult = ok ? TG_RES_OK : TG_RES_FAIL;
      portEXIT_CRITICAL(&tgMux);
    }
    vTaskDelay(pdMS_TO_TICKS(250));
  }
}

void startTelegramWorker() {
  xTaskCreatePinnedToCore(telegramWorkerTask, "TgWorker", 16384, nullptr, 1, nullptr, 0);
}

void tickTelegram() {
  TgResult res;
  char detail[80];

  portENTER_CRITICAL(&tgMux);
  res = lastTgResult;
  lastTgResult = TG_RES_NONE;
  strncpy(detail, lastTgErrDetail, sizeof(detail));
  detail[sizeof(detail) - 1] = '\0';
  portEXIT_CRITICAL(&tgMux);

  if (res == TG_RES_NONE) return;

  if (res == TG_RES_OK) {
    tgSentCount++;
    tgStatusText = "SENT (#" + String(tgSentCount) + ")";
    addLog("INFO", "Telegram alert delivered (#" + String(tgSentCount) + ")");
  } else {
    tgStatusText = "FAILED (" + String(detail) + ")";
    addLog("ANOMALY", "Telegram send failed: " + String(detail));
  }
}
