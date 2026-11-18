/*
  Smart Tile — Modular Headless ESP32 Firmware
  ----------------------------------------------------------------------------
  Clean modular split of V1.cpp (legacy embedded HTML/CSS dashboard removed,
  since the full-stack Node.js + Express + SQLite dashboard hosts the UI).

  Module Map:
    config.h / config.cpp            -> Pinout, credentials, thresholds, UID tables
    state.h / state.cpp              -> TileState enum, ring log buffer, buzzer
    ir_sensor.h / ir_sensor.cpp      -> IR break-beam ISR & idle loitering logic
    rfid_readers.h / .cpp            -> Dual MFRC522 exclusive RF field switching
    weight_scale.h / .cpp            -> HX711 MA-7 filter, stability & calibration jobs
    environment_bmp180.h / .cpp      -> BMP180 temp/pressure limits & hysteresis
    camera_telegram.h / .cpp         -> Core 0 ESP32-CAM & non-blocking Telegram tasks
    monitoring_fsm.h / .cpp          -> Access sessions, withdrawals, swaps & freeze FSM
    api_server.h / api_server.cpp    -> Headless JSON HTTP API (no embedded HTML/CSS)
*/

#include <ESPmDNS.h>
#include <WiFi.h>
#include <time.h>

#include "config.h"
#include "state.h"
#include "ir_sensor.h"
#include "rfid_readers.h"
#include "weight_scale.h"
#include "environment_bmp180.h"
#include "camera_telegram.h"
#include "monitoring_fsm.h"
#include "api_server.h"

void setup() {
  Serial.begin(115200);
  delay(500);
  Serial.println("\n=== SMART TILE - MODULAR HEADLESS FIRMWARE ===");

  pinMode(BUZZER_PIN, OUTPUT);
  digitalWrite(BUZZER_PIN, LOW);

  initIrSensor();
  initRfidReaders();
  initScale();
  initEnvironment();

  Serial.printf("[WIFI] Connecting to %s\n", WIFI_SSID);
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.setAutoReconnect(true);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);

  unsigned long t0 = millis();
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < 20000) {
    delay(400);
    Serial.print(".");
  }
  Serial.println();

  if (WiFi.status() == WL_CONNECTED) {
    forcePublicDNS();
    Serial.print("[WIFI] Connected. ESP32 API IP: http://");
    Serial.println(WiFi.localIP());
    if (MDNS.begin("smarttile")) {
      MDNS.addService("http", "tcp", 80);
      Serial.println("[mDNS] Registered at http://smarttile.local");
    }
  } else {
    Serial.println("[WIFI] Offline — tile logic active; API available once Wi-Fi connects.");
  }

  configTime(GMT_OFFSET_SEC, 0, "pool.ntp.org", "time.google.com");

  startTelegramWorker();
  setupApiRoutes();

  addLog("INFO", "System booted. Waiting for SKU.");
  systemMessage = "Waiting for a valid SKU.";
  beep(1);
}

void loop() {
  server.handleClient();
  tickBuzzer();
  updateWeight();
  processIr();
  tickCamera();
  tickTelegram();
  tickEnvironment();
  tickJob();
  tickHealth();
  tickWiFi();

  unsigned long now = millis();
  syncRFIDFieldMode();

  switch (tileState) {
    case ST_WAIT_SKU:   tickWaitSku();             break;
    case ST_MONITORING: tickMonitoring(now);       break;
    case ST_VERIFY_SKU:
    case ST_FROZEN:     tickVerifyOrFrozen(now);   break;
    case ST_RECALC:     tickRecalc(now);           break;
    default: break;
  }
}
