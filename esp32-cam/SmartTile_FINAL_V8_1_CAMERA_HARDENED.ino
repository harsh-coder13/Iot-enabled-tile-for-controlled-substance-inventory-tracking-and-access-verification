#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <SPI.h>
#include <Wire.h>
#include <Adafruit_BMP085.h>
#include <MFRC522.h>
#include "HX711.h"
#include "driver/gpio.h"

// SMART TILE V8.1 - CAMERA EVIDENCE + BMP180 ENVIRONMENT MONITORING ADD-ON

// ============================================================
// WIFI
// ============================================================

const char* WIFI_SSID     = "Aditya's Galaxy F23 5G";
const char* WIFI_PASSWORD = "12345678";

// ============================================================
// ESP32-CAM EVIDENCE MODULE
// ============================================================

const char* CAMERA_IP = "192.168.197.38";
const unsigned long CAMERA_CONNECT_TIMEOUT = 1000;
const unsigned long CAMERA_REQUEST_TIMEOUT = 2000;

// Prevent repeated captures from the same sustained/rapid anomaly.
const unsigned long CAMERA_TRIGGER_COOLDOWN = 3000;
unsigned long lastCameraRequestTime = 0;

enum CameraState {
  CAMERA_IDLE,
  CAMERA_REQUESTED,
  CAMERA_CAPTURED,
  CAMERA_UNAVAILABLE
};

volatile CameraState cameraState = CAMERA_IDLE;
volatile bool cameraTaskRunning = false;
TaskHandle_t cameraTaskHandle = nullptr;

String getCameraStateText() {
  switch (cameraState) {
    case CAMERA_REQUESTED: return "CAPTURE REQUESTED";
    case CAMERA_CAPTURED: return "IMAGE CAPTURED";
    case CAMERA_UNAVAILABLE: return "CAMERA NOT AVAILABLE";
    default: return "CAMERA READY";
  }
}

String getCameraLatestURL() {
  return String("http://") + CAMERA_IP + "/latest";
}

void cameraCaptureTask(void* parameter) {
  HTTPClient http;
  String url = String("http://") + CAMERA_IP + "/capture-trigger";
  bool success = false;

  if (http.begin(url)) {
    http.setConnectTimeout(CAMERA_CONNECT_TIMEOUT);
    http.setTimeout(CAMERA_REQUEST_TIMEOUT);
    int httpCode = http.GET();

    if (httpCode == 200) {
      String response = http.getString();
      response.trim();
      if (response == "IMAGE CAPTURED") success = true;
    }

    http.end();
  }

  cameraState = success ? CAMERA_CAPTURED : CAMERA_UNAVAILABLE;
  cameraTaskRunning = false;
  cameraTaskHandle = nullptr;
  vTaskDelete(nullptr);
}

void requestCameraCapture() {

  if (cameraTaskRunning) {
    return;
  }

  if (
    lastCameraRequestTime != 0 &&
    millis() - lastCameraRequestTime < CAMERA_TRIGGER_COOLDOWN
  ) {

    Serial.println("[CAMERA] Capture suppressed by cooldown.");
    return;
  }

  lastCameraRequestTime = millis();

  cameraState = CAMERA_REQUESTED;
  cameraTaskRunning = true;

  BaseType_t result = xTaskCreatePinnedToCore(
    cameraCaptureTask,
    "CameraCapture",
    8192,
    nullptr,
    1,
    &cameraTaskHandle,
    0
  );

  if (result != pdPASS) {

    cameraTaskRunning = false;
    cameraTaskHandle = nullptr;
    cameraState = CAMERA_UNAVAILABLE;

    Serial.println("[CAMERA] Failed to start capture task.");
  }
}

// ============================================================
// LOCKED HARDWARE PINS
// ============================================================

// HX711
const int LOADCELL_DOUT_PIN = 32;
const int LOADCELL_SCK_PIN  = 33;

// SKU RFID
#define SKU_SS_PIN  14
#define SKU_RST_PIN 27

// USER RFID
#define USER_SS_PIN 5
#define USER_RST_PIN 25

// IR
const int BEAM_PIN = 4;

// Buzzer
const int BUZZER_PIN = 26;

// Original signal-sharpening input
const int SIGNAL_PIN = 19;

// ============================================================
// BMP180 ENVIRONMENT MONITORING
// ============================================================

const int BMP180_SDA_PIN = 21;
const int BMP180_SCL_PIN = 22;

Adafruit_BMP085 bmp180;
bool bmp180Available = false;

float environmentTemperature = 0.0;
float environmentPressure = 0.0;
unsigned long lastEnvironmentRead = 0;
const unsigned long ENVIRONMENT_READ_INTERVAL = 1000;

// A meaningful change is logged instead of every sensor sample.
const float TEMPERATURE_LOG_CHANGE = 1.0;   // deg C
const float PRESSURE_LOG_CHANGE = 5.0;      // hPa

// Limit violations are debounced before becoming anomalies.
const unsigned long ENVIRONMENT_ALERT_CONFIRM_TIME = 3000;
const unsigned long ENVIRONMENT_RECOVERY_CONFIRM_TIME = 3000;

// Configured from the Tile Initialization page.
bool environmentSettingsSet = false;
bool temperatureMonitoringEnabled = false;
bool pressureMonitoringEnabled = false;

float minimumTemperature = 0.0;
float maximumTemperature = 0.0;
float minimumPressure = 0.0;
float maximumPressure = 0.0;

bool temperatureAlertActive = false;
bool pressureAlertActive = false;

bool temperatureAlertCandidate = false;
bool temperatureRecoveryCandidate = false;
bool pressureAlertCandidate = false;
bool pressureRecoveryCandidate = false;

unsigned long temperatureAlertCandidateSince = 0;
unsigned long temperatureRecoveryCandidateSince = 0;
unsigned long pressureAlertCandidateSince = 0;
unsigned long pressureRecoveryCandidateSince = 0;

float lastLoggedTemperature = 0.0;
float lastLoggedPressure = 0.0;
bool environmentLogBaselineSet = false;

// ============================================================
// BMP180 ENVIRONMENT HELPERS
// ============================================================

String getEnvironmentSnapshot() {

  if (!bmp180Available) {
    return "BMP180=UNAVAILABLE";
  }

  return
    "Temp=" + String(environmentTemperature, 1) +
    " C, Pressure=" + String(environmentPressure, 1) +
    " hPa";
}

String getEnvironmentStatusText() {

  if (!bmp180Available) {
    return "BMP180 UNAVAILABLE";
  }

  if (temperatureAlertActive && pressureAlertActive) {
    return "TEMP + PRESSURE ANOMALY";
  }

  if (temperatureAlertActive) {
    return environmentTemperature < minimumTemperature
      ? "TEMPERATURE LOW"
      : "TEMPERATURE HIGH";
  }

  if (pressureAlertActive) {
    return environmentPressure < minimumPressure
      ? "PRESSURE LOW"
      : "PRESSURE HIGH";
  }

  return "ENVIRONMENT NORMAL";
}

void resetEnvironmentMonitoringState() {

  temperatureAlertActive = false;
  pressureAlertActive = false;

  temperatureAlertCandidate = false;
  temperatureRecoveryCandidate = false;
  pressureAlertCandidate = false;
  pressureRecoveryCandidate = false;

  temperatureAlertCandidateSince = 0;
  temperatureRecoveryCandidateSince = 0;
  pressureAlertCandidateSince = 0;
  pressureRecoveryCandidateSince = 0;

  environmentLogBaselineSet = false;
  lastLoggedTemperature = 0.0;
  lastLoggedPressure = 0.0;
}

void readBMP180Now() {

  if (!bmp180Available) {
    return;
  }

  environmentTemperature = bmp180.readTemperature();
  environmentPressure = bmp180.readPressure() / 100.0; // Pa -> hPa
  lastEnvironmentRead = millis();
}

void updateEnvironmentSensor() {

  if (!bmp180Available) {
    return;
  }

  if (millis() - lastEnvironmentRead >= ENVIRONMENT_READ_INTERVAL) {
    readBMP180Now();
  }
}

void initializeEnvironmentLogBaseline() {

  if (!bmp180Available) {
    environmentLogBaselineSet = false;
    return;
  }

  readBMP180Now();

  lastLoggedTemperature = environmentTemperature;
  lastLoggedPressure = environmentPressure;
  environmentLogBaselineSet = true;
}

void processEnvironmentMonitoring() {

  if (!bmp180Available || !environmentSettingsSet) {
    return;
  }

  // ----------------------------------------------------------
  // Meaningful change logging
  // ----------------------------------------------------------

  if (!environmentLogBaselineSet) {
    initializeEnvironmentLogBaseline();
  }
  else {

    if (fabs(environmentTemperature - lastLoggedTemperature) >= TEMPERATURE_LOG_CHANGE) {

      addMonitoringLog(
        "ENV",
        "Temperature changed from " +
        String(lastLoggedTemperature, 1) +
        " C to " +
        String(environmentTemperature, 1) +
        " C. " + getEnvironmentSnapshot()
      );

      lastLoggedTemperature = environmentTemperature;
    }

    if (fabs(environmentPressure - lastLoggedPressure) >= PRESSURE_LOG_CHANGE) {

      addMonitoringLog(
        "ENV",
        "Pressure changed from " +
        String(lastLoggedPressure, 1) +
        " hPa to " +
        String(environmentPressure, 1) +
        " hPa. " + getEnvironmentSnapshot()
      );

      lastLoggedPressure = environmentPressure;
    }
  }

  // ----------------------------------------------------------
  // Temperature limit
  // ----------------------------------------------------------

  if (temperatureMonitoringEnabled) {

    bool outside =
      environmentTemperature < minimumTemperature ||
      environmentTemperature > maximumTemperature;

    if (!temperatureAlertActive) {

      temperatureRecoveryCandidate = false;
      temperatureRecoveryCandidateSince = 0;

      if (outside) {

        if (!temperatureAlertCandidate) {
          temperatureAlertCandidate = true;
          temperatureAlertCandidateSince = millis();
        }

        if (millis() - temperatureAlertCandidateSince >= ENVIRONMENT_ALERT_CONFIRM_TIME) {

          temperatureAlertActive = true;
          temperatureAlertCandidate = false;
          temperatureAlertCandidateSince = 0;

          String direction =
            environmentTemperature < minimumTemperature ? "LOW" : "HIGH";

          addMonitoringLog(
            "ANOMALY",
            "TEMPERATURE " + direction +
            ". Current=" + String(environmentTemperature, 1) +
            " C; allowed=" + String(minimumTemperature, 1) +
            " to " + String(maximumTemperature, 1) +
            " C. " + getEnvironmentSnapshot()
          );
        }
      }
      else {
        temperatureAlertCandidate = false;
        temperatureAlertCandidateSince = 0;
      }
    }
    else {

      if (!outside) {

        if (!temperatureRecoveryCandidate) {
          temperatureRecoveryCandidate = true;
          temperatureRecoveryCandidateSince = millis();
        }

        if (millis() - temperatureRecoveryCandidateSince >= ENVIRONMENT_RECOVERY_CONFIRM_TIME) {

          temperatureAlertActive = false;
          temperatureRecoveryCandidate = false;
          temperatureRecoveryCandidateSince = 0;

          addMonitoringLog(
            "ENV",
            "TEMPERATURE RECOVERED. Current=" +
            String(environmentTemperature, 1) +
            " C; allowed=" + String(minimumTemperature, 1) +
            " to " + String(maximumTemperature, 1) +
            " C. " + getEnvironmentSnapshot()
          );
        }
      }
      else {
        temperatureRecoveryCandidate = false;
        temperatureRecoveryCandidateSince = 0;
      }
    }
  }
  else {
    temperatureAlertActive = false;
    temperatureAlertCandidate = false;
    temperatureRecoveryCandidate = false;
    temperatureAlertCandidateSince = 0;
    temperatureRecoveryCandidateSince = 0;
  }

  // ----------------------------------------------------------
  // Pressure limit
  // ----------------------------------------------------------

  if (pressureMonitoringEnabled) {

    bool outside =
      environmentPressure < minimumPressure ||
      environmentPressure > maximumPressure;

    if (!pressureAlertActive) {

      pressureRecoveryCandidate = false;
      pressureRecoveryCandidateSince = 0;

      if (outside) {

        if (!pressureAlertCandidate) {
          pressureAlertCandidate = true;
          pressureAlertCandidateSince = millis();
        }

        if (millis() - pressureAlertCandidateSince >= ENVIRONMENT_ALERT_CONFIRM_TIME) {

          pressureAlertActive = true;
          pressureAlertCandidate = false;
          pressureAlertCandidateSince = 0;

          String direction =
            environmentPressure < minimumPressure ? "LOW" : "HIGH";

          addMonitoringLog(
            "ANOMALY",
            "PRESSURE " + direction +
            ". Current=" + String(environmentPressure, 1) +
            " hPa; allowed=" + String(minimumPressure, 1) +
            " to " + String(maximumPressure, 1) +
            " hPa. " + getEnvironmentSnapshot()
          );
        }
      }
      else {
        pressureAlertCandidate = false;
        pressureAlertCandidateSince = 0;
      }
    }
    else {

      if (!outside) {

        if (!pressureRecoveryCandidate) {
          pressureRecoveryCandidate = true;
          pressureRecoveryCandidateSince = millis();
        }

        if (millis() - pressureRecoveryCandidateSince >= ENVIRONMENT_RECOVERY_CONFIRM_TIME) {

          pressureAlertActive = false;
          pressureRecoveryCandidate = false;
          pressureRecoveryCandidateSince = 0;

          addMonitoringLog(
            "ENV",
            "PRESSURE RECOVERED. Current=" +
            String(environmentPressure, 1) +
            " hPa; allowed=" + String(minimumPressure, 1) +
            " to " + String(maximumPressure, 1) +
            " hPa. " + getEnvironmentSnapshot()
          );
        }
      }
      else {
        pressureRecoveryCandidate = false;
        pressureRecoveryCandidateSince = 0;
      }
    }
  }
  else {
    pressureAlertActive = false;
    pressureAlertCandidate = false;
    pressureRecoveryCandidate = false;
    pressureAlertCandidateSince = 0;
    pressureRecoveryCandidateSince = 0;
  }
}

// ============================================================
// IR BEAM OBSERVATION
// ============================================================

// With INPUT_PULLUP, the IR receiver is treated as LOW when the
// beam is broken. Change this to HIGH only if your sensor behaves
// in the opposite way.
const int IR_BEAM_BROKEN_LEVEL = LOW;

// These variables are deliberately separate from the inventory
// decision logic. IR only reports physical interaction.
volatile bool irBeamBroken = false;
volatile bool irBrokenEdgePending = false;
volatile bool irClearEdgePending = false;

// ============================================================
// RFID OBJECTS
// ============================================================

MFRC522 skuRFID(SKU_SS_PIN, SKU_RST_PIN);
MFRC522 userRFID(USER_SS_PIN, USER_RST_PIN);

// ============================================================
// HX711
// ============================================================

HX711 scale;

const float CALIBRATION_FACTOR = -209700.0;

// ============================================================
// AUTHORIZED SKU DATABASE
// ============================================================

byte AUTH_SKUS[2][4] = {
  {0x53, 0xA7, 0x06, 0x2F},
  {0x83, 0x06, 0x3D, 0x1C}
};

// ============================================================
// AUTHORIZED USER DATABASE
// ============================================================

byte AUTH_USERS[3][4] = {
  {0x13, 0x6B, 0x9B, 0xFA},
  {0x13, 0x35, 0x63, 0xFA},
  {0x94, 0x65, 0x92, 0x49}
};

// ============================================================
// MA-7 FILTER
// ============================================================

const int FILTER_SIZE = 7;

float weightBuffer[FILTER_SIZE] = {0};

int filterIndex = 0;
int filterCount = 0;

float filteredWeight = 0.0;

// ============================================================
// UNIT WEIGHT
// ============================================================

float unitWeight = 0.0;

bool unitWeightSet = false;

const unsigned long UNIT_WEIGHT_CAPTURE_TIME = 2500;

const float MIN_SAMPLE_WEIGHT = 0.005;

// ============================================================
// INITIAL INVENTORY
// ============================================================

float initialInventoryWeight = 0.0;

int initialInventoryCount = 0;

bool inventorySet = false;

const unsigned long INVENTORY_CAPTURE_TIME = 2500;

// ============================================================
// MONITORING
// ============================================================

float monitoringBaselineWeight = 0.0;

int currentInventoryCount = 0;

unsigned long monitoringStartTime = 0;

// ============================================================
// USER RFID / MONITORING EVENT STATE
// ============================================================

const unsigned long USER_ACCESS_WINDOW = 10000;

// A decrease >= 50% of one learned item is treated as a
// possible item-removal event. Smaller changes are ignored.
const float MIN_REMOVAL_RATIO = 0.50;

// The filtered weight must stop changing materially before the
// new inventory state is committed.
const float WEIGHT_STABILITY_BAND = 0.005; // 5 g
const unsigned long WEIGHT_STABLE_TIME = 1200;
const unsigned long WEIGHT_EVENT_TIMEOUT = 10000;

bool userAuthenticated = false;

String lastUserUID = "";

String userAccessMessage =
  "WAITING FOR USER RFID";

unsigned long userAccessStart = 0;

bool weightEventActive = false;

float eventBaselineWeight = 0.0;

float eventMinimumWeight = 0.0;

float eventLastWeight = 0.0;

unsigned long weightEventStart = 0;

unsigned long weightStableSince = 0;

float lastMeasuredDelta = 0.0;

int lastQuantityChange = 0;

String lastMonitoringEvent =
  "MONITORING STARTED";

String lastTransactionMessage =
  "NO TRANSACTION YET";

// ============================================================
// UNEXPECTED LOAD / HAND-ON-TILE DETECTION
// ============================================================

// An increase above the confirmed inventory baseline is treated
// as an unexpected external load, not as inventory addition.
const float EXTERNAL_LOAD_ENTER_RATIO = 0.25;
const float EXTERNAL_LOAD_CLEAR_RATIO = 0.10;
const unsigned long EXTERNAL_LOAD_CONFIRM_TIME = 1200;
const unsigned long EXTERNAL_LOAD_CLEAR_STABLE_TIME = 1200;

bool externalLoadCandidate = false;
unsigned long externalLoadCandidateSince = 0;

bool externalLoadActive = false;
unsigned long externalLoadClearSince = 0;
float externalLoadReferenceWeight = 0.0;

// ============================================================
// NEAR-ZERO / SKU PICKUP RECOVERY
// ============================================================

// Near-zero is relative to the learned item weight.
// For the current ~53 g item this is about 10.6 g.
const float NEAR_ZERO_RATIO = 0.20;
const unsigned long NEAR_ZERO_CONFIRM_TIME = 2000;
const unsigned long SKU_VERIFY_TIMEOUT = 5000;
const unsigned long SKU_RECALC_STABLE_TIME = 3000;

bool nearZeroCandidate = false;
unsigned long nearZeroSince = 0;

float recoveryBaselineWeight = 0.0;
int recoveryBaselineInventory = 0;
bool recoveryAuthorized = false;
String recoveryUserUID = "";
bool skuPickupDetected = false;

unsigned long skuVerifyStart = 0;
unsigned long recalcStableSince = 0;
float recalcLastWeight = 0.0;

String expectedSKUUID = "";

// ============================================================
// TILE STATE
// ============================================================

enum TileState {

  WAITING_FOR_SKU,

  SKU_ACCEPTED,

  UNIT_WEIGHT_SET,

  INVENTORY_SET,

  MONITORING,

  VERIFYING_SKU,

  TILE_FROZEN,

  RECALCULATING,

  TILE_EMPTY
};

TileState tileState = WAITING_FOR_SKU;

// ============================================================
// STATUS VARIABLES
// ============================================================

bool validSKUDetected = false;

bool tileHasBeenTared = false;

String detectedSKU = "";

String lastSKUMessage = "WAITING FOR SKU";

bool unitWeightCapturing = false;

bool inventoryCapturing = false;

unsigned long lastWeightUpdate = 0;

// ============================================================
// WEB SERVER
// ============================================================

WebServer server(80);

// ============================================================
// MONITORING LOG BUFFER
// ============================================================

struct MonitoringLog {
  unsigned long timestamp;
  char type[16];
  char message[120];
};

const int MAX_MONITORING_LOGS = 40;

MonitoringLog monitoringLogs[MAX_MONITORING_LOGS];

int monitoringLogWriteIndex = 0;

int monitoringLogCount = 0;

void clearMonitoringLogs() {

  monitoringLogWriteIndex = 0;

  monitoringLogCount = 0;

  for (
    int i = 0;
    i < MAX_MONITORING_LOGS;
    i++
  ) {

    monitoringLogs[i].timestamp = 0;

    monitoringLogs[i].type[0] = '\0';

    monitoringLogs[i].message[0] = '\0';
  }
}

void addMonitoringLog(
  const char* type,
  const String &message
) {

  MonitoringLog &entry =
    monitoringLogs[
      monitoringLogWriteIndex
    ];

  entry.timestamp =
    millis();

  strncpy(
    entry.type,
    type,
    sizeof(entry.type) - 1
  );

  entry.type[
    sizeof(entry.type) - 1
  ] = '\0';

  String safeMessage =
    message;

  safeMessage.replace(
    "\n",
    " "
  );

  if (
    safeMessage.length() >=
    sizeof(entry.message)
  ) {

    safeMessage =
      safeMessage.substring(
        0,
        sizeof(entry.message) - 1
      );
  }

  strncpy(
    entry.message,
    safeMessage.c_str(),
    sizeof(entry.message) - 1
  );

  entry.message[
    sizeof(entry.message) - 1
  ] = '\0';

  monitoringLogWriteIndex++;

  if (
    monitoringLogWriteIndex >=
    MAX_MONITORING_LOGS
  ) {

    monitoringLogWriteIndex = 0;
  }

  if (
    monitoringLogCount <
    MAX_MONITORING_LOGS
  ) {

    monitoringLogCount++;
  }

  Serial.print("[");
  Serial.print(type);
  Serial.print("] ");
  Serial.println(safeMessage);
}

// ============================================================
// PROCESS IR BEAM EVENTS
// ============================================================

String getIRBeamState() {

  bool broken;

  noInterrupts();

  broken = irBeamBroken;

  interrupts();

  return broken ? "BROKEN" : "CLEAR";
}

void processIRBeamEvents() {

  bool brokenEvent = false;
  bool clearEvent = false;

  noInterrupts();

  brokenEvent = irBrokenEdgePending;
  clearEvent = irClearEdgePending;

  irBrokenEdgePending = false;
  irClearEdgePending = false;

  interrupts();

  bool logAllowed =
    tileState == MONITORING ||
    tileState == VERIFYING_SKU ||
    tileState == TILE_FROZEN ||
    tileState == RECALCULATING ||
    tileState == TILE_EMPTY;

  if (!logAllowed) {
    return;
  }

  // One log for the transition. No repeated logging occurs while
  // the beam remains in the same state.
  if (brokenEvent) {

    addMonitoringLog(
      "IR",
      "IR BEAM BROKEN"
    );

    Serial.println(
      "[IR] BEAM BROKEN"
    );
  }

  if (clearEvent) {

    addMonitoringLog(
      "IR",
      "IR BEAM CLEAR"
    );

    Serial.println(
      "[IR] BEAM CLEAR"
    );
  }
}

String logTime(
  unsigned long timestamp
) {

  unsigned long totalSeconds =
    timestamp / 1000;

  unsigned long minutes =
    totalSeconds / 60;

  unsigned long seconds =
    totalSeconds % 60;

  char buffer[16];

  snprintf(
    buffer,
    sizeof(buffer),
    "%02lu:%02lu",
    minutes,
    seconds
  );

  return String(buffer);
}

// ============================================================
// BUZZER
// ============================================================

void beep(int times) {

  for (int i = 0; i < times; i++) {

    digitalWrite(BUZZER_PIN, HIGH);

    delay(120);

    digitalWrite(BUZZER_PIN, LOW);

    delay(100);
  }
}

// ============================================================
// IR BEAM INTERRUPT
// ============================================================

void IRAM_ATTR handleBeamChangeISR() {

  bool broken =
    gpio_get_level((gpio_num_t)BEAM_PIN) ==
    IR_BEAM_BROKEN_LEVEL;

  irBeamBroken = broken;

  if (broken) {

    // Latch a short beam-break event even if the main loop is
    // temporarily busy or the beam clears before the next loop.
    irBrokenEdgePending = true;
  }

  else {

    irClearEdgePending = true;
  }
}

// ============================================================
// RFID CS CONTROL
// ============================================================

// Only SKU reader active
void selectSKUReader() {

  digitalWrite(USER_SS_PIN, HIGH);

  digitalWrite(SKU_SS_PIN, LOW);
}

// Only USER reader active
void selectUserReader() {

  digitalWrite(SKU_SS_PIN, HIGH);

  digitalWrite(USER_SS_PIN, LOW);
}

// Both readers inactive
void deselectAllReaders() {

  digitalWrite(SKU_SS_PIN, HIGH);

  digitalWrite(USER_SS_PIN, HIGH);
}

// ============================================================
// CHECK AUTHORIZED SKU
// ============================================================

bool isAuthorizedSKU(MFRC522 &reader) {

  if (reader.uid.size != 4) {

    return false;
  }

  for (int i = 0; i < 2; i++) {

    bool match = true;

    for (int j = 0; j < 4; j++) {

      if (reader.uid.uidByte[j] != AUTH_SKUS[i][j]) {

        match = false;

        break;
      }
    }

    if (match) {

      return true;
    }
  }

  return false;
}

// ============================================================
// FORMAT UID
// ============================================================

String formatUID(MFRC522 &reader) {

  String uid = "";

  for (byte i = 0; i < reader.uid.size; i++) {

    if (reader.uid.uidByte[i] < 0x10) {

      uid += "0";
    }

    uid += String(
      reader.uid.uidByte[i],
      HEX
    );

    if (i < reader.uid.size - 1) {

      uid += " ";
    }
  }

  uid.toUpperCase();

  return uid;
}

// ============================================================
// CHECK AUTHORIZED USER
// ============================================================

bool isAuthorizedUser(
  MFRC522 &reader
) {

  if (
    reader.uid.size != 4
  ) {

    return false;
  }

  for (
    int i = 0;
    i < 3;
    i++
  ) {

    bool match = true;

    for (
      int j = 0;
      j < 4;
      j++
    ) {

      if (
        reader.uid.uidByte[j] !=
        AUTH_USERS[i][j]
      ) {

        match = false;

        break;
      }
    }

    if (match) {

      return true;
    }
  }

  return false;
}

// ============================================================
// SCAN USER RFID
// ============================================================

bool scanUser() {

  // The SKU reader stays OFF while monitoring.
  // Only USER reader is selected.
  selectUserReader();

  if (
    userRFID.PICC_IsNewCardPresent() &&
    userRFID.PICC_ReadCardSerial()
  ) {

    String uid =
      formatUID(userRFID);

    lastUserUID =
      uid;

    Serial.println();

    Serial.println(
      "========================================"
    );

    Serial.print(
      "[USER RFID] DETECTED: "
    );

    Serial.println(uid);

    bool authorized =
      isAuthorizedUser(
        userRFID
      );

    userRFID.PICC_HaltA();

    userRFID.PCD_StopCrypto1();

    deselectAllReaders();

    if (authorized) {

      userAuthenticated =
        true;

      userAccessStart =
        millis();

      userAccessMessage =
        "AUTHORIZED USER";

      lastMonitoringEvent =
        "USER RFID AUTHENTICATED";

      addMonitoringLog(
        "ACCESS",
        "User RFID authenticated: " +
        uid
      );

      Serial.println(
        "[USER RFID] AUTHORIZED"
      );

      beep(1);

      Serial.println(
        "========================================"
      );

      return true;
    }

    userAuthenticated =
      false;

    userAccessMessage =
      "ACCESS DENIED";

    lastMonitoringEvent =
      "UNAUTHORIZED RFID ATTEMPT";

    addMonitoringLog(
      "ANOMALY",
      "Unauthorized User RFID attempt: " +
      uid
    );

    Serial.println(
      "[USER RFID] ACCESS DENIED"
    );

    beep(2);

    Serial.println(
      "========================================"
    );

    return true;
  }

  // Keep the USER reader active for the next scan.
  selectUserReader();

  return false;
}

// ============================================================
// SCAN SKU
// ============================================================

bool scanSKU() {

  // Only SKU reader is active
  selectSKUReader();

  bool detected = false;

  if (skuRFID.PICC_IsNewCardPresent()) {

    if (skuRFID.PICC_ReadCardSerial()) {

      detected = true;

      String uid = formatUID(skuRFID);

      detectedSKU = uid;

      Serial.println();

      Serial.println(
        "========================================"
      );

      Serial.print("[SKU] DETECTED: ");

      Serial.println(uid);

      // ------------------------------------------------------
      // VALID SKU
      // ------------------------------------------------------

      if (isAuthorizedSKU(skuRFID)) {

        Serial.println("[SKU] VALID SKU");

        validSKUDetected = true;

        lastSKUMessage = "VALID SKU";
      }

      // ------------------------------------------------------
      // WRONG SKU
      // ------------------------------------------------------

      else {

        Serial.println("[SKU] WRONG SKU");

        validSKUDetected = false;

        lastSKUMessage = "WRONG SKU";
      }

      Serial.println(
        "========================================"
      );

      skuRFID.PICC_HaltA();

      skuRFID.PCD_StopCrypto1();
    }
  }

  // Both readers inactive after scan
  deselectAllReaders();

  return detected;
}

// ============================================================
// UPDATE MA-7 FILTER
// ============================================================

void updateWeight() {

  if (!scale.is_ready()) {

    return;
  }

  float rawWeight = scale.get_units(1);

  weightBuffer[filterIndex] = rawWeight;

  filterIndex++;

  if (filterIndex >= FILTER_SIZE) {

    filterIndex = 0;
  }

  if (filterCount < FILTER_SIZE) {

    filterCount++;
  }

  float total = 0.0;

  for (int i = 0; i < filterCount; i++) {

    total += weightBuffer[i];
  }

  filteredWeight =
      total / filterCount;
}

// ============================================================
// RESET WEIGHT FILTER
// ============================================================

void resetWeightFilter() {

  for (int i = 0; i < FILTER_SIZE; i++) {

    weightBuffer[i] = 0.0;
  }

  filterIndex = 0;

  filterCount = 0;

  filteredWeight = 0.0;
}

// ============================================================
// TARE
// ============================================================

void performTare() {

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println("[TARE] Taring tile...");

  Serial.println(
    "========================================"
  );

  // RFID inactive during tare
  deselectAllReaders();

  scale.tare(20);

  resetWeightFilter();

  tileHasBeenTared = true;

  // ----------------------------------------------------------
  // A new tare invalidates the inventory baseline.
  // Unit weight remains valid.
  // ----------------------------------------------------------

  inventorySet = false;

  initialInventoryWeight = 0.0;

  initialInventoryCount = 0;

  currentInventoryCount = 0;

  monitoringBaselineWeight = 0.0;

  if (unitWeightSet) {

    tileState = UNIT_WEIGHT_SET;
  }

  Serial.println("[TARE] COMPLETE");

  beep(2);
}

// ============================================================
// CAPTURE UNIT WEIGHT
// ============================================================

bool captureUnitWeight() {

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println(
    "[UNIT WEIGHT] STARTING CAPTURE"
  );

  Serial.println(
    "========================================"
  );

  unitWeightCapturing = true;

  // RFID inactive
  deselectAllReaders();

  unsigned long startTime = millis();

  float totalWeight = 0.0;

  int sampleCount = 0;

  while (
    millis() - startTime <
    UNIT_WEIGHT_CAPTURE_TIME
  ) {

    if (scale.is_ready()) {

      float reading =
          scale.get_units(2);

      totalWeight += reading;

      sampleCount++;

      Serial.print(
        "[UNIT WEIGHT] Reading: "
      );

      Serial.print(
        reading,
        4
      );

      Serial.println(" kg");
    }

    delay(100);
  }

  unitWeightCapturing = false;

  if (sampleCount == 0) {

    Serial.println(
      "[UNIT WEIGHT] ERROR: No scale readings."
    );

    return false;
  }

  float averageWeight =
      totalWeight / sampleCount;

  Serial.print(
    "[UNIT WEIGHT] Average: "
  );

  Serial.print(
    averageWeight,
    4
  );

  Serial.println(" kg");

  // Reject empty reading
  if (averageWeight < MIN_SAMPLE_WEIGHT) {

    Serial.println(
      "[UNIT WEIGHT] ERROR: No valid sample detected."
    );

    return false;
  }

  unitWeight = averageWeight;

  unitWeightSet = true;

  // Inventory must be captured again
  inventorySet = false;

  initialInventoryWeight = 0.0;

  initialInventoryCount = 0;

  tileState = UNIT_WEIGHT_SET;

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println(
    "[SUCCESS] UNIT WEIGHT SET"
  );

  Serial.print(
    "[UNIT WEIGHT] "
  );

  Serial.print(
    unitWeight,
    4
  );

  Serial.println(" kg");

  Serial.println(
    "========================================"
  );

  beep(2);

  return true;
}

// ============================================================
// CAPTURE INITIAL INVENTORY
// ============================================================

bool captureInitialInventory() {

  if (!unitWeightSet) {

    Serial.println(
      "[INVENTORY] ERROR: Unit weight not set."
    );

    return false;
  }

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println(
    "[INVENTORY] STARTING CAPTURE"
  );

  Serial.println(
    "========================================"
  );

  inventoryCapturing = true;

  // RFID inactive
  deselectAllReaders();

  unsigned long startTime = millis();

  float totalWeight = 0.0;

  int sampleCount = 0;

  while (
    millis() - startTime <
    INVENTORY_CAPTURE_TIME
  ) {

    if (scale.is_ready()) {

      float reading =
          scale.get_units(2);

      totalWeight += reading;

      sampleCount++;

      Serial.print(
        "[INVENTORY] Reading: "
      );

      Serial.print(
        reading,
        4
      );

      Serial.println(" kg");
    }

    delay(100);
  }

  inventoryCapturing = false;

  if (sampleCount == 0) {

    Serial.println(
      "[INVENTORY] ERROR: No scale readings."
    );

    return false;
  }

  float averageWeight =
      totalWeight / sampleCount;

  int calculatedCount =
      round(
        averageWeight /
        unitWeight
      );

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println(
    "[INVENTORY] CAPTURE COMPLETE"
  );

  Serial.print(
    "[INVENTORY] Weight: "
  );

  Serial.print(
    averageWeight,
    4
  );

  Serial.println(" kg");

  Serial.print(
    "[INVENTORY] Count: "
  );

  Serial.println(
    calculatedCount
  );

  Serial.println(
    "========================================"
  );

  // Store baseline
  initialInventoryWeight =
      averageWeight;

  initialInventoryCount =
      calculatedCount;

  currentInventoryCount =
      calculatedCount;

  inventorySet = true;

  tileState = INVENTORY_SET;

  beep(3);

  return true;
}

// ============================================================
// START MONITORING
// ============================================================

void startMonitoring() {

  if (!inventorySet) {

    Serial.println(
      "[MONITORING] ERROR: Inventory not set."
    );

    return;
  }

  // ----------------------------------------------------------
  // Establish monitoring baseline
  // ----------------------------------------------------------

  monitoringBaselineWeight =
      initialInventoryWeight;

  currentInventoryCount =
      initialInventoryCount;

  monitoringStartTime =
      millis();

  userAuthenticated =
      false;

  lastUserUID =
      "";

  userAccessMessage =
      "WAITING FOR USER RFID";

  userAccessStart =
      0;

  weightEventActive =
      false;

  eventBaselineWeight =
      0.0;

  eventMinimumWeight =
      0.0;

  eventLastWeight =
      0.0;

  weightEventStart =
      0;

  weightStableSince =
      0;

  lastMeasuredDelta =
      0.0;

  lastQuantityChange =
      0;

  lastMonitoringEvent =
      "MONITORING STARTED";

  lastTransactionMessage =
      "NO TRANSACTION YET";

  resetEnvironmentMonitoringState();
  readBMP180Now();

  externalLoadCandidate = false;
  externalLoadCandidateSince = 0;
  externalLoadActive = false;
  externalLoadClearSince = 0;
  externalLoadReferenceWeight = monitoringBaselineWeight;

  nearZeroCandidate = false;
  nearZeroSince = 0;
  recoveryBaselineWeight = monitoringBaselineWeight;
  recoveryBaselineInventory = currentInventoryCount;
  recoveryAuthorized = false;
  recoveryUserUID = "";
  skuPickupDetected = false;
  skuVerifyStart = 0;
  recalcStableSince = 0;
  recalcLastWeight = filteredWeight;

  // Start a fresh IR log window while preserving the physical
  // state of the sensor. The interrupt remains active.
  noInterrupts();
  irBrokenEdgePending = false;
  irClearEdgePending = false;
  interrupts();

  clearMonitoringLogs();

  if (!cameraTaskRunning) {
    cameraState = CAMERA_IDLE;
    lastCameraRequestTime = 0;
  }

  tileState =
      MONITORING;

  // IMPORTANT:
  // SKU reader OFF.
  // USER reader ON.
  selectUserReader();

  addMonitoringLog(
    "INFO",
    "Monitoring started. SKU RFID OFF, User RFID ON."
  );

  addMonitoringLog(
    "INFO",
    "Baseline = " +
    String(
      monitoringBaselineWeight,
      4
    ) +
    " kg; inventory = " +
    String(
      currentInventoryCount
    ) +
    " item(s)."
  );

  addMonitoringLog(
    "IR",
    "IR BEAM INITIAL STATE: " +
    getIRBeamState()
  );

  if (bmp180Available) {

    addMonitoringLog(
      "ENV",
      "Environment at monitoring start: " +
      getEnvironmentSnapshot()
    );

    initializeEnvironmentLogBaseline();
  }
  else {

    addMonitoringLog(
      "ANOMALY",
      "BMP180 unavailable. Environmental snapshot is unavailable."
    );
  }

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println(
    "       MONITORING STARTED"
  );

  Serial.println(
    "========================================"
  );

  Serial.println(
    "[RFID] SKU READER OFF"
  );

  Serial.println(
    "[RFID] USER READER ON"
  );

  Serial.print(
    "[MONITORING] Baseline weight: "
  );

  Serial.print(
    monitoringBaselineWeight,
    4
  );

  Serial.println(" kg");

  Serial.print(
    "[MONITORING] Initial inventory: "
  );

  Serial.println(
    currentInventoryCount
  );

  Serial.println(
    "========================================"
  );

  beep(3);
}

// ============================================================
// PROCESS UNEXPECTED LOAD / HAND ON TILE
// ============================================================

void processUnexpectedLoad() {

  if (
    unitWeight <= 0.0 ||
    monitoringBaselineWeight <= 0.0 ||
    tileState != MONITORING
  ) {

    return;
  }

  float enterThreshold =
    monitoringBaselineWeight +
    (unitWeight * EXTERNAL_LOAD_ENTER_RATIO);

  // ----------------------------------------------------------
  // Detect a sustained increase above the confirmed baseline.
  // ----------------------------------------------------------

  if (!externalLoadActive) {

    if (filteredWeight >= enterThreshold) {

      if (!externalLoadCandidate) {

        externalLoadCandidate = true;
        externalLoadCandidateSince = millis();
      }

      if (
        millis() - externalLoadCandidateSince >=
        EXTERNAL_LOAD_CONFIRM_TIME
      ) {

        externalLoadActive = true;
        externalLoadClearSince = 0;
        externalLoadReferenceWeight =
          monitoringBaselineWeight;

        lastMonitoringEvent =
          "HAND / OBJECT ON TILE";

        lastTransactionMessage =
          "UNEXPECTED LOAD - INVENTORY UNCHANGED";

        addMonitoringLog(
          "ANOMALY",
          "Unexpected external load detected above baseline. "
          "Inventory unchanged. Baseline=" +
          String(
            externalLoadReferenceWeight,
            4
          ) +
          " kg, current=" +
          String(
            filteredWeight,
            4
          ) +
          " kg."
        );

        Serial.println();
        Serial.println("========================================");
        Serial.println("[ANOMALY] HAND / OBJECT ON TILE");
        Serial.println("[ANOMALY] INVENTORY UNCHANGED");
        Serial.println("========================================");

        requestCameraCapture();

        beep(2);
      }
    }
    else {

      externalLoadCandidate = false;
      externalLoadCandidateSince = 0;
    }

    return;
  }

  // ----------------------------------------------------------
  // Keep the anomaly active while the external load remains.
  // It clears only after the weight returns to the baseline
  // band and remains there for the confirmation period.
  // ----------------------------------------------------------

  if (
    fabs(filteredWeight - externalLoadReferenceWeight) <=
    (unitWeight * EXTERNAL_LOAD_CLEAR_RATIO)
  ) {

    if (externalLoadClearSince == 0) {

      externalLoadClearSince = millis();
    }

    if (
      millis() - externalLoadClearSince >=
      EXTERNAL_LOAD_CLEAR_STABLE_TIME
    ) {

      externalLoadActive = false;
      externalLoadCandidate = false;
      externalLoadCandidateSince = 0;
      externalLoadClearSince = 0;

      lastMonitoringEvent =
        "HAND / OBJECT REMOVED";

      lastTransactionMessage =
        "NO INVENTORY CHANGE";

      addMonitoringLog(
        "ANOMALY",
        "Unexpected external load removed. Weight returned to the baseline band. "
        "Inventory unchanged. Current=" +
        String(
          filteredWeight,
          4
        ) +
        " kg."
      );

      Serial.println();
      Serial.println("========================================");
      Serial.println("[INFO] HAND / OBJECT REMOVED");
      Serial.println("[INFO] INVENTORY UNCHANGED");
      Serial.println("========================================");
    }
  }
  else {

    externalLoadClearSince = 0;
  }
}

// ============================================================
// ENTER NEAR-ZERO VERIFICATION
// ============================================================

void enterNearZeroVerification() {

  recoveryBaselineWeight =
    weightEventActive
      ? eventBaselineWeight
      : monitoringBaselineWeight;

  recoveryBaselineInventory =
    currentInventoryCount;

  recoveryAuthorized =
    userAuthenticated;

  recoveryUserUID =
    lastUserUID;

  skuPickupDetected = false;

  // Pause the normal weight event. The net item change will be
  // evaluated only after SKU verification and stable return weight.
  weightEventActive = false;
  weightStableSince = 0;
  eventBaselineWeight = 0.0;
  eventMinimumWeight = 0.0;
  eventLastWeight = 0.0;
  weightEventStart = 0;

  // User RFID is disabled during SKU verification.
  userAuthenticated = false;
  userAccessStart = 0;
  userAccessMessage = "SKU VERIFICATION ACTIVE";

  tileState = VERIFYING_SKU;
  skuVerifyStart = millis();

  lastMonitoringEvent =
    "VERIFYING SKU";

  addMonitoringLog(
    "INFO",
    "Weight reached near-zero. Verifying SKU/container. "
    "Pre-verification baseline=" +
    String(recoveryBaselineWeight, 4) +
    " kg; inventory=" +
    String(recoveryBaselineInventory) +
    "."
  );

  selectSKUReader();

  Serial.println();
  Serial.println("========================================");
  Serial.println("[SYSTEM] NEAR-ZERO DETECTED");
  Serial.println("[SYSTEM] VERIFYING SKU...");
  Serial.println("========================================");
}

// ============================================================
// START WEIGHT RECALCULATION AFTER SKU RETURN
// ============================================================

void startRecalculation() {

  tileState = RECALCULATING;

  deselectAllReaders();

  recalcStableSince = millis();
  recalcLastWeight = filteredWeight;

  lastMonitoringEvent =
    "RECALCULATING WEIGHT";

  userAccessMessage =
    "RECALCULATING WEIGHT";

  addMonitoringLog(
    "INFO",
    "Expected SKU identified. Recalculating stable weight for 3 seconds."
  );

  Serial.println();
  Serial.println("========================================");
  Serial.println("[SYSTEM] SKU IDENTIFIED");
  Serial.println("[SYSTEM] RECALCULATING WEIGHT...");
  Serial.println("========================================");
}

// ============================================================
// ENTER TILE EMPTY STATE
// ============================================================

void enterTileEmpty() {

  currentInventoryCount = 0;
  monitoringBaselineWeight = filteredWeight;

  userAuthenticated = false;
  userAccessStart = 0;
  userAccessMessage = "TILE EMPTY";

  tileState = TILE_EMPTY;

  deselectAllReaders();

  lastMonitoringEvent =
    "TILE EMPTY";

  lastTransactionMessage =
    "RESTOCK REQUIRED";

  addMonitoringLog(
    "INFO",
    "Expected SKU is present and stable empty/base weight confirmed. Tile empty."
  );

  Serial.println();
  Serial.println("========================================");
  Serial.println("[SYSTEM] TILE EMPTY");
  Serial.println("[SYSTEM] RESTOCK REQUIRED");
  Serial.println("========================================");

  beep(2);
}

// ============================================================
// FREEZE AFTER MISSING SKU
// ============================================================

void freezeForMissingSKU() {

  tileState = TILE_FROZEN;

  userAuthenticated = false;
  userAccessStart = 0;
  userAccessMessage = "TILE FROZEN - SKU PICKUP DETECTED";

  lastMonitoringEvent =
    "TILE FROZEN - SKU MISSING";

  lastTransactionMessage =
    "WAITING FOR SKU RETURN";

  skuPickupDetected = true;

  addMonitoringLog(
    "ANOMALY",
    "SKU pickup anomaly: expected SKU not detected. Tile frozen; continuing SKU RFID scan for return."
  );

  // Camera evidence: physical SKU pickup / missing-container anomaly.
  requestCameraCapture();

  Serial.println();
  Serial.println("========================================");
  Serial.println("[ANOMALY] SKU PICKUP DETECTED");
  Serial.println("[SYSTEM] TILE FROZEN");
  Serial.println("[SYSTEM] WAITING FOR SKU RETURN...");
  Serial.println("========================================");

  selectSKUReader();

  beep(3);
}

// ============================================================
// CHECK WEIGHT-TO-ITEM COUNT
// ============================================================

int wholeItemChange(float absoluteDelta) {

  if (
    unitWeight <= 0.0 ||
    absoluteDelta < unitWeight * MIN_REMOVAL_RATIO
  ) {
    return 0;
  }

  int items =
    round(absoluteDelta / unitWeight);

  if (items < 1) {
    return 0;
  }

  return items;
}

// ============================================================
// FINALIZE NEAR-ZERO / SKU RETURN EVENT
// ============================================================

void finalizeRecoveryEvent() {

  readBMP180Now();

  float finalWeight = filteredWeight;

  float delta =
    finalWeight -
    recoveryBaselineWeight;

  lastMeasuredDelta = fabs(delta);

  int changedItems =
    wholeItemChange(fabs(delta));

  int oldInventory =
    recoveryBaselineInventory;

  // ----------------------------------------------------------
  // NET REMOVAL
  // ----------------------------------------------------------

  if (
    delta < 0.0 &&
    changedItems > 0
  ) {

    int removedItems = changedItems;

    if (removedItems > oldInventory) {

      currentInventoryCount = 0;

      addMonitoringLog(
        "ANOMALY",
        "Measured removal exceeds recorded inventory. Inventory clamped to 0."
      );
    }

    else {

      currentInventoryCount =
        oldInventory - removedItems;
    }

    lastQuantityChange = removedItems;

    if (skuPickupDetected) {

      lastTransactionMessage =
        "UNAUTHORIZED REMOVAL: " +
        String(removedItems) +
        " ITEM(S)";

      lastMonitoringEvent =
        "SKU PICKUP + UNAUTHORIZED REMOVAL";

      addMonitoringLog(
        "ANOMALY",
        "SKU pickup anomaly followed by unauthorized removal of " +
        String(removedItems) +
        " item(s). Delta=" +
        String(fabs(delta), 4) +
        " kg, IR=" +
        getIRBeamState() +
        "."
      );

      requestCameraCapture();
    }

    else if (recoveryAuthorized) {

      lastTransactionMessage =
        "AUTHORIZED WITHDRAWAL: " +
        String(removedItems) +
        " ITEM(S)";

      lastMonitoringEvent =
        "AUTHORIZED WITHDRAWAL";

      addMonitoringLog(
        "TRANSACTION",
        "Authorized withdrawal after SKU verification. User=" +
        recoveryUserUID +
        ", quantity=" +
        String(removedItems) +
        ", delta=" +
        String(fabs(delta), 4) +
        " kg, IR=" +
        getIRBeamState() +
        "."
      );
    }

    else {

      lastTransactionMessage =
        "UNAUTHORIZED WITHDRAWAL: " +
        String(removedItems) +
        " ITEM(S)";

      lastMonitoringEvent =
        "UNAUTHORIZED WITHDRAWAL";

      addMonitoringLog(
        "ANOMALY",
        "Item removal without User RFID authentication after SKU verification. Quantity=" +
        String(removedItems) +
        ", delta=" +
        String(fabs(delta), 4) +
        " kg, IR=" +
        getIRBeamState() +
        "."
      );
    }
  }

  // ----------------------------------------------------------
  // NET ADDITION
  // ----------------------------------------------------------

  else if (
    delta > 0.0 &&
    changedItems > 0
  ) {

    int addedItems = changedItems;

    currentInventoryCount =
      oldInventory + addedItems;

    lastQuantityChange = addedItems;

    lastTransactionMessage =
      "UNEXPECTED LOAD ADDED: " +
      String(addedItems) +
      " ITEM(S)";

    lastMonitoringEvent =
      "ANOMALY - LOAD ADDED";

    requestCameraCapture();

    addMonitoringLog(
      "ANOMALY",
      "Unexpected load added after SKU verification. Estimated quantity=" +
      String(addedItems) +
      ", delta=" +
      String(delta, 4) +
      " kg, IR=" +
      getIRBeamState() +
      ". Inventory updated to " +
      String(currentInventoryCount) +
      "."
    );
  }

  // ----------------------------------------------------------
  // NO MATERIAL CHANGE
  // ----------------------------------------------------------

  else {

    currentInventoryCount = oldInventory;
    lastQuantityChange = 0;

    lastTransactionMessage =
      "SKU RETURNED - NO INVENTORY CHANGE";

    lastMonitoringEvent =
      skuPickupDetected
        ? "SKU PICKUP - NO INVENTORY CHANGE"
        : "NO INVENTORY CHANGE";

    if (skuPickupDetected) {

      addMonitoringLog(
        "ANOMALY",
        "SKU pickup anomaly recorded. Returned stable weight matches pre-pickup baseline; no inventory change."
      );
    }

    else {

      addMonitoringLog(
        "INFO",
        "SKU verified and stable weight returned with no inventory change."
      );
    }
  }

  // Add the environmental snapshot to committed recovery transactions.
  if (lastQuantityChange != 0) {

    addMonitoringLog(
      "TRANSACTION",
      "Transaction environment: " +
      getEnvironmentSnapshot()
    );

    lastTransactionMessage +=
      " | " + getEnvironmentSnapshot();

    Serial.print("[TRANSACTION] ");
    Serial.println(getEnvironmentSnapshot());
  }

  monitoringBaselineWeight = finalWeight;

  userAuthenticated = false;
  userAccessStart = 0;
  userAccessMessage = "WAITING FOR USER RFID";

  weightEventActive = false;
  weightStableSince = 0;
  eventBaselineWeight = 0.0;
  eventMinimumWeight = 0.0;
  eventLastWeight = 0.0;
  weightEventStart = 0;

  // If inventory has reached zero and the SKU is physically present,
  // this is a genuine empty tile and must wait for RESTOCK.
  float nearZeroThreshold =
    unitWeight * NEAR_ZERO_RATIO;

  if (
    currentInventoryCount == 0 &&
    finalWeight <= nearZeroThreshold
  ) {

    enterTileEmpty();
    return;
  }

  // Otherwise return to normal monitoring.
  skuPickupDetected = false;
  recoveryAuthorized = false;
  recoveryUserUID = "";
  nearZeroCandidate = false;
  nearZeroSince = 0;

  tileState = MONITORING;
  selectUserReader();

  addMonitoringLog(
    "INFO",
    "Recovery complete. Monitoring resumed. Baseline=" +
    String(monitoringBaselineWeight, 4) +
    " kg; inventory=" +
    String(currentInventoryCount) +
    "."
  );

  beep(1);
}

// ============================================================
// PROCESS SKU VERIFICATION
// ============================================================

void processSKUVerification() {

  if (scanSKU()) {

    if (
      validSKUDetected &&
      detectedSKU == expectedSKUUID
    ) {

      addMonitoringLog(
        "INFO",
        "Expected SKU detected during verification."
      );

      startRecalculation();
      return;
    }

    addMonitoringLog(
      "ANOMALY",
      "Unexpected/wrong SKU detected during verification: " +
      detectedSKU
    );

    requestCameraCapture();
  }

  if (
    millis() - skuVerifyStart >= SKU_VERIFY_TIMEOUT
  ) {

    freezeForMissingSKU();
  }
}

// ============================================================
// PROCESS FROZEN SKU RETURN
// ============================================================

void processFrozenSKU() {

  if (scanSKU()) {

    if (
      validSKUDetected &&
      detectedSKU == expectedSKUUID
    ) {

      addMonitoringLog(
        "ANOMALY",
        "Expected SKU returned after pickup. Starting weight recalculation."
      );

      startRecalculation();
    }

    else {

      addMonitoringLog(
        "ANOMALY",
        "Wrong SKU presented while tile is frozen: " +
        detectedSKU
      );

      requestCameraCapture();
    }
  }
}

// ============================================================
// PROCESS WEIGHT RECALCULATION
// ============================================================

void processRecalculation() {

  if (
    fabs(
      filteredWeight -
      recalcLastWeight
    ) > WEIGHT_STABILITY_BAND
  ) {

    recalcStableSince = millis();
  }

  recalcLastWeight = filteredWeight;

  if (
    millis() - recalcStableSince >=
    SKU_RECALC_STABLE_TIME
  ) {

    addMonitoringLog(
      "INFO",
      "Returned weight stable. Finalizing SKU recovery event."
    );

    finalizeRecoveryEvent();
  }
}

// ============================================================
// FINALIZE WEIGHT EVENT
// ============================================================

void finalizeWeightEvent() {

  readBMP180Now();

  float finalWeight =
    filteredWeight;

  float weightDelta =
    eventBaselineWeight -
    finalWeight;

  lastMeasuredDelta =
    weightDelta;

  int removedItems =
    0;

  if (
    unitWeight > 0.0 &&
    weightDelta > 0.0
  ) {

    removedItems =
      round(
        weightDelta /
        unitWeight
      );
  }

  // Ignore a change smaller than half of one item.
  if (
    weightDelta <=
      unitWeight * MIN_REMOVAL_RATIO ||
    removedItems <= 0
  ) {

    addMonitoringLog(
      "INFO",
      "No confirmed item removal. Delta = " +
      String(
        weightDelta,
        4
      ) +
      " kg."
    );

    lastMonitoringEvent =
      "NO CONFIRMED ITEM REMOVAL";

    weightEventActive =
      false;

    weightStableSince =
      0;

    return;
  }

  lastQuantityChange =
    removedItems;

  bool authorized =
    userAuthenticated;

  int oldInventory =
    currentInventoryCount;

  // The physical weight is authoritative for the actual
  // stock change. Never allow the software count below zero.
  if (
    removedItems >
    currentInventoryCount
  ) {

    currentInventoryCount =
      0;

    addMonitoringLog(
      "ANOMALY",
      "Measured removal (" +
      String(
        removedItems
      ) +
      ") exceeds recorded inventory (" +
      String(
        oldInventory
      ) +
      "). Inventory clamped to 0."
    );
  }

  else {

    currentInventoryCount -=
      removedItems;
  }

  if (authorized) {

    lastTransactionMessage =
      "AUTHORIZED WITHDRAWAL: " +
      String(
        removedItems
      ) +
      " ITEM(S)";

    lastMonitoringEvent =
      "AUTHORIZED WITHDRAWAL";

    addMonitoringLog(
      "TRANSACTION",
      "Authorized withdrawal. User=" +
      lastUserUID +
      ", quantity=" +
      String(
        removedItems
      ) +
      ", delta=" +
      String(
        weightDelta,
        4
      ) +
      " kg, IR=" +
      getIRBeamState() +
      "."
    );

    Serial.println(
      "[TRANSACTION] AUTHORIZED WITHDRAWAL"
    );
  }

  else {

    lastTransactionMessage =
      "UNAUTHORIZED WITHDRAWAL: " +
      String(
        removedItems
      ) +
      " ITEM(S)";

    lastMonitoringEvent =
      "ANOMALY - WITHDRAWAL WITHOUT RFID";

    addMonitoringLog(
      "ANOMALY",
      "Item removal WITHOUT User RFID authentication. "
      "Quantity=" +
      String(
        removedItems
      ) +
      ", delta=" +
      String(
        weightDelta,
        4
      ) +
      " kg, IR=" +
      getIRBeamState() +
      "."
    );

    Serial.println(
      "[ANOMALY] ITEM REMOVAL WITHOUT RFID AUTHENTICATION"
    );

    requestCameraCapture();
  }

  // Add the environmental snapshot to every committed transaction.
  if (lastQuantityChange != 0) {

    String transactionEnvironment =
      "Transaction environment: " +
      getEnvironmentSnapshot();

    addMonitoringLog(
      "TRANSACTION",
      transactionEnvironment
    );

    lastTransactionMessage +=
      " | " + getEnvironmentSnapshot();

    Serial.print("[TRANSACTION] ");
    Serial.println(getEnvironmentSnapshot());
  }

  // Only after a confirmed event do we move the baseline.
  monitoringBaselineWeight =
    finalWeight;

  addMonitoringLog(
    "INFO",
    "Inventory updated to " +
    String(
      currentInventoryCount
    ) +
    " item(s). New baseline=" +
    String(
      monitoringBaselineWeight,
      4
    ) +
    " kg."
  );

  userAuthenticated =
    false;

  userAccessStart =
    0;

  userAccessMessage =
    "WAITING FOR USER RFID";

  weightEventActive =
    false;

  weightStableSince =
    0;

  eventBaselineWeight =
    0.0;

  eventMinimumWeight =
    0.0;

  eventLastWeight =
    0.0;

  weightEventStart =
    0;

  selectUserReader();

  beep(
    authorized
      ? 1
      : 3
  );
}

// ============================================================
// MONITORING LOGIC
// ============================================================

void processMonitoring() {

  // ----------------------------------------------------------
  // NEAR-ZERO DETECTION
  // ----------------------------------------------------------
  // While the weight remains near-zero, pause normal event
  // finalization. This prevents a full SKU pickup from being
  // misclassified as an ordinary multi-item withdrawal.

  float nearZeroThreshold =
    unitWeight * NEAR_ZERO_RATIO;

  if (
    unitWeight > 0.0 &&
    filteredWeight <= nearZeroThreshold
  ) {

    if (!nearZeroCandidate) {

      nearZeroCandidate = true;
      nearZeroSince = millis();
    }

    if (
      millis() - nearZeroSince >=
      NEAR_ZERO_CONFIRM_TIME
    ) {

      enterNearZeroVerification();
    }

    return;
  }

  nearZeroCandidate = false;
  nearZeroSince = 0;

  // ----------------------------------------------------------
  // UNEXPECTED LOAD / HAND ON TILE
  // ----------------------------------------------------------

  // Observation-only: never changes inventory or replaces the
  // existing withdrawal / SKU recovery decisions.
  processUnexpectedLoad();

  // ----------------------------------------------------------
  // USER RFID
  // ----------------------------------------------------------

  if (
    !weightEventActive &&
    !userAuthenticated
  ) {

    scanUser();
  }

  // ----------------------------------------------------------
  // USER ACCESS TIMEOUT
  // ----------------------------------------------------------

  if (
    userAuthenticated &&
    !weightEventActive &&
    millis() -
      userAccessStart >=
      USER_ACCESS_WINDOW
  ) {

    userAuthenticated =
      false;

    userAccessMessage =
      "ACCESS WINDOW EXPIRED";

    lastMonitoringEvent =
      "USER ACCESS EXPIRED";

    addMonitoringLog(
      "ACCESS",
      "Authenticated user window expired "
      "without a confirmed withdrawal."
    );
  }

  // ----------------------------------------------------------
  // Detect a meaningful decrease from the confirmed baseline.
  // This check is ALWAYS active, even without RFID.
  // ----------------------------------------------------------

  float minimumDrop =
    unitWeight *
    MIN_REMOVAL_RATIO;

  if (
    !weightEventActive &&
    unitWeight > 0.0 &&
    monitoringBaselineWeight > 0.0 &&
    filteredWeight <=
      monitoringBaselineWeight -
      minimumDrop
  ) {

    weightEventActive =
      true;

    eventBaselineWeight =
      monitoringBaselineWeight;

    eventMinimumWeight =
      filteredWeight;

    eventLastWeight =
      filteredWeight;

    weightEventStart =
      millis();

    weightStableSince =
      millis();

    lastMonitoringEvent =
      "WEIGHT DECREASE DETECTED";

    if (userAuthenticated) {

      addMonitoringLog(
        "ACCESS",
        "Weight decrease detected after "
        "User RFID authentication."
      );
    }

    else {

      addMonitoringLog(
        "ANOMALY",
        "Weight decrease detected WITHOUT "
        "User RFID authentication."
      );
    }

    Serial.println();

    Serial.println(
      "========================================"
    );

    Serial.println(
      "[WEIGHT EVENT] DECREASE DETECTED"
    );

    Serial.print(
      "[WEIGHT EVENT] Baseline: "
    );

    Serial.print(
      eventBaselineWeight,
      4
    );

    Serial.println(
      " kg"
    );

    Serial.print(
      "[WEIGHT EVENT] Current: "
    );

    Serial.print(
      filteredWeight,
      4
    );

    Serial.println(
      " kg"
    );

    Serial.println(
      "========================================"
    );
  }

  // ----------------------------------------------------------
  // Wait for the new weight to settle, then commit.
  // ----------------------------------------------------------

  if (
    weightEventActive
  ) {

    if (
      filteredWeight <
      eventMinimumWeight
    ) {

      eventMinimumWeight =
        filteredWeight;

      weightStableSince =
        millis();
    }

    if (
      fabs(
        filteredWeight -
        eventLastWeight
      ) >
      WEIGHT_STABILITY_BAND
    ) {

      weightStableSince =
        millis();
    }

    else if (
      weightStableSince == 0
    ) {

      weightStableSince =
        millis();
    }

    eventLastWeight =
      filteredWeight;

    // Prevent a failed event from remaining active forever.
    if (
      millis() -
      weightEventStart >=
      WEIGHT_EVENT_TIMEOUT
    ) {

      addMonitoringLog(
        "ANOMALY",
        "Weight event timeout. "
        "Evaluating current filtered weight."
      );

      finalizeWeightEvent();

      return;
    }

    if (
      millis() -
      weightStableSince >=
      WEIGHT_STABLE_TIME
    ) {

      addMonitoringLog(
        "INFO",
        "Weight stabilized. Finalizing event."
      );

      finalizeWeightEvent();
    }
  }
}

// ============================================================
// INITIALIZATION PAGE
// ============================================================

const char MAIN_PAGE[] PROGMEM = R"rawliteral(

<!DOCTYPE html>

<html>

<head>

<meta name="viewport"
      content="width=device-width, initial-scale=1">

<title>Smart Tile - Initialization</title>

<style>

body {
  font-family: Arial, sans-serif;
  background: #f2f2f2;
  margin: 0;
  padding: 20px;
}

.container {
  max-width: 600px;
  margin: auto;
  background: white;
  padding: 25px;
  border-radius: 12px;
  box-shadow: 0 2px 10px rgba(0,0,0,0.1);
}

h1 {
  margin-top: 0;
}

.status {
  padding: 15px;
  border-radius: 8px;
  margin: 15px 0;
  background: #eeeeee;
}

.value {
  font-size: 28px;
  font-weight: bold;
}

button {
  width: 100%;
  padding: 15px;
  margin-top: 12px;
  font-size: 18px;
  border: none;
  border-radius: 8px;
  cursor: pointer;
}

#tareButton {
  background: #222;
  color: white;
}

#unitButton {
  background: #444;
  color: white;
}

#inventoryButton {
  background: #555;
  color: white;
}

#monitorButton {
  background: #111;
  color: white;
}

#environmentButton {
  background: #333;
  color: white;
}

.env-input {
  width: 100%;
  box-sizing: border-box;
  padding: 10px;
  margin-top: 6px;
  font-size: 16px;
}

.env-row {
  display: grid;
  grid-template-columns: 1fr 1fr;
  gap: 10px;
  margin-top: 10px;
}

.env-enable {
  margin-top: 10px;
}

button:disabled {
  background: #aaa;
  cursor: not-allowed;
}

.small {
  color: #666;
  font-size: 14px;
}

</style>

</head>

<body>

<div class="container">

<h1>Smart Tile</h1>

<h2>Tile Initialization</h2>

<div class="status">

<div class="small">
SYSTEM STATUS
</div>

<div id="status"
     class="value">

Connecting...

</div>

</div>

<div class="status">

<div class="small">
SKU STATUS
</div>

<div id="skuStatus"
     class="value">

Waiting...

</div>

</div>

<div class="status">

<div class="small">
DETECTED SKU
</div>

<div id="skuValue">

--

</div>

</div>

<div class="status">

<div class="small">
CURRENT WEIGHT
</div>

<div id="weight"
     class="value">

0.000 kg

</div>

</div>

<div class="status">

<div class="small">
UNIT WEIGHT
</div>

<div id="unitWeight"
     class="value">

Not Set

</div>

</div>

<div class="status">

<div class="small">
INITIAL INVENTORY
</div>

<div id="inventory"
     class="value">

Not Set

</div>

</div>

<div class="status">

<div class="small">
ENVIRONMENT LIMITS
</div>

<label class="env-enable">
<input type="checkbox" id="tempEnabled" onchange="toggleEnvironmentInputs()">
Monitor Temperature
</label>

<div class="env-row">
  <div>
    <div class="small">Minimum °C</div>
    <input class="env-input" id="minTemp" type="number" step="0.1" disabled>
  </div>
  <div>
    <div class="small">Maximum °C</div>
    <input class="env-input" id="maxTemp" type="number" step="0.1" disabled>
  </div>
</div>

<label class="env-enable">
<input type="checkbox" id="pressureEnabled" onchange="toggleEnvironmentInputs()">
Monitor Pressure
</label>

<div class="env-row">
  <div>
    <div class="small">Minimum hPa</div>
    <input class="env-input" id="minPressure" type="number" step="0.1" disabled>
  </div>
  <div>
    <div class="small">Maximum hPa</div>
    <input class="env-input" id="maxPressure" type="number" step="0.1" disabled>
  </div>
</div>

<div id="environmentSensorStatus" class="small" style="margin-top:10px;">
BMP180: checking...
</div>

<button id="environmentButton"
        onclick="saveEnvironmentSettings()"
        disabled>

SAVE ENVIRONMENT LIMITS

</button>

</div>

<button id="tareButton"
        onclick="performTare()">

TARE TILE

</button>

<button id="unitButton"
        onclick="setUnitWeight()"
        disabled>

SET UNIT WEIGHT

</button>

<button id="inventoryButton"
        onclick="setInitialInventory()"
        disabled>

SET INITIAL INVENTORY

</button>

<button id="monitorButton"
        onclick="startMonitoring()"
        disabled>

START MONITORING

</button>

<div class="small">

For unit weight, place one sample item.
For initial inventory, place all current stock.
Enable only the environmental limits that matter for this SKU.
Leave both checks OFF when environmental limits are not required.

</div>

</div>

<script>

let environmentEditing = false;

function updateStatus() {

  fetch('/status')

    .then(response => response.json())

    .then(data => {

      document.getElementById("status").innerText =
        data.status;

      document.getElementById("skuStatus").innerText =
        data.skuStatus;

      document.getElementById("skuValue").innerText =
        data.sku;

      document.getElementById("weight").innerText =
        data.weight.toFixed(3) + " kg";


      // UNIT WEIGHT

      if (data.unitWeightSet) {

        document.getElementById("unitWeight").innerText =
          data.unitWeight.toFixed(4) + " kg";

      }

      else {

        document.getElementById("unitWeight").innerText =
          "Not Set";
      }


      // INVENTORY

      if (data.inventorySet) {

        document.getElementById("inventory").innerText =
          data.inventoryCount + " items";

      }

      else {

        document.getElementById("inventory").innerText =
          "Not Set";
      }


      // BUTTONS

      document.getElementById("unitButton").disabled =
        !data.canSetUnitWeight;

      document.getElementById("inventoryButton").disabled =
        !data.canSetInventory;

      document.getElementById("monitorButton").disabled =
        !data.canStartMonitoring;

      document.getElementById("environmentButton").disabled =
        !data.canSaveEnvironment;

      document.getElementById("environmentSensorStatus").innerText =
        data.bmp180Available
          ? "BMP180: CONNECTED | " + data.temperature.toFixed(1) + " °C | " + data.pressure.toFixed(1) + " hPa"
          : "BMP180: NOT DETECTED";

      if (data.environmentSettingsSet && !environmentEditing) {

        document.getElementById("tempEnabled").checked =
          data.temperatureMonitoringEnabled;

        document.getElementById("pressureEnabled").checked =
          data.pressureMonitoringEnabled;

        document.getElementById("minTemp").value =
          data.minimumTemperature;

        document.getElementById("maxTemp").value =
          data.maximumTemperature;

        document.getElementById("minPressure").value =
          data.minimumPressure;

        document.getElementById("maxPressure").value =
          data.maximumPressure;
      }

      toggleEnvironmentInputs();

    })

    .catch(error => {

      document.getElementById("status").innerText =
        "ESP32 CONNECTION LOST";

    });
}


// ==========================================================
// TARE
// ==========================================================

function performTare() {

  fetch('/tare')

    .then(response => response.text())

    .then(data => {

      console.log(data);

      updateStatus();

    })

    .catch(error => {

      console.log(error);

    });
}


// ==========================================================
// UNIT WEIGHT
// ==========================================================

function setUnitWeight() {

  const button =
    document.getElementById("unitButton");

  button.disabled = true;

  button.innerText =
    "CAPTURING...";

  fetch('/set-unit-weight')

    .then(response => response.text())

    .then(data => {

      console.log(data);

      updateStatus();

      setTimeout(() => {

        button.innerText =
          "SET UNIT WEIGHT";

      }, 500);

    })

    .catch(error => {

      console.log(error);

      button.disabled = false;

      button.innerText =
        "SET UNIT WEIGHT";

    });
}


// ==========================================================
// INITIAL INVENTORY
// ==========================================================

function setInitialInventory() {

  const button =
    document.getElementById("inventoryButton");

  button.disabled = true;

  button.innerText =
    "CAPTURING...";

  fetch('/set-inventory')

    .then(response => response.text())

    .then(data => {

      console.log(data);

      updateStatus();

      setTimeout(() => {

        button.innerText =
          "SET INITIAL INVENTORY";

      }, 500);

    })

    .catch(error => {

      console.log(error);

      button.disabled = false;

      button.innerText =
        "SET INITIAL INVENTORY";

    });
}


// ==========================================================
// ENVIRONMENT SETTINGS
// ==========================================================

function toggleEnvironmentInputs() {

  environmentEditing = true;

  const tempEnabled =
    document.getElementById("tempEnabled").checked;

  const pressureEnabled =
    document.getElementById("pressureEnabled").checked;

  document.getElementById("minTemp").disabled = !tempEnabled;
  document.getElementById("maxTemp").disabled = !tempEnabled;
  document.getElementById("minPressure").disabled = !pressureEnabled;
  document.getElementById("maxPressure").disabled = !pressureEnabled;
}

function saveEnvironmentSettings() {

  const tempEnabled =
    document.getElementById("tempEnabled").checked;

  const pressureEnabled =
    document.getElementById("pressureEnabled").checked;

  if (tempEnabled) {

    const minTemp = parseFloat(document.getElementById("minTemp").value);
    const maxTemp = parseFloat(document.getElementById("maxTemp").value);

    if (Number.isNaN(minTemp) || Number.isNaN(maxTemp) || minTemp >= maxTemp) {
      alert("Enter valid minimum and maximum temperature values.");
      return;
    }
  }

  if (pressureEnabled) {

    const minPressure = parseFloat(document.getElementById("minPressure").value);
    const maxPressure = parseFloat(document.getElementById("maxPressure").value);

    if (Number.isNaN(minPressure) || Number.isNaN(maxPressure) || minPressure >= maxPressure) {
      alert("Enter valid minimum and maximum pressure values.");
      return;
    }
  }

  const params = new URLSearchParams();

  params.append("tempEnabled", tempEnabled ? "1" : "0");
  params.append("pressureEnabled", pressureEnabled ? "1" : "0");

  if (tempEnabled) {
    params.append("minTemp", document.getElementById("minTemp").value);
    params.append("maxTemp", document.getElementById("maxTemp").value);
  }

  if (pressureEnabled) {
    params.append("minPressure", document.getElementById("minPressure").value);
    params.append("maxPressure", document.getElementById("maxPressure").value);
  }

  const button = document.getElementById("environmentButton");
  button.disabled = true;
  button.innerText = "SAVING...";

  fetch("/set-environment?" + params.toString())
    .then(response => response.text())
    .then(data => {
      console.log(data);
      environmentEditing = false;
      updateStatus();
      setTimeout(() => {
        button.innerText = "SAVE ENVIRONMENT LIMITS";
      }, 500);
    })
    .catch(error => {
      console.log(error);
      button.disabled = false;
      button.innerText = "SAVE ENVIRONMENT LIMITS";
    });
}

// ==========================================================
// START MONITORING
// ==========================================================

function startMonitoring() {

  const button =
    document.getElementById("monitorButton");

  button.disabled = true;

  button.innerText =
    "STARTING...";

  // Open the second window immediately so browser popup blocking
  // does not prevent the monitoring page from opening.
  const monitoringWindow =
    window.open(
      "about:blank",
      "_blank"
    );

  fetch('/start-monitoring')

    .then(response => {

      if (!response.ok) {

        throw new Error(
          "Unable to start monitoring"
        );
      }

      return response.text();

    })

    .then(data => {

      console.log(data);

      if (monitoringWindow) {

        monitoringWindow.location =
          "/monitoring";

      }

      else {

        // Browser fallback if the new window was blocked.
        window.location.href =
          "/monitoring";
      }

    })

    .catch(error => {

      console.log(error);

      if (monitoringWindow) {
        monitoringWindow.close();
      }

      button.disabled = false;

      button.innerText =
        "START MONITORING";

    });
}


// ==========================================================
// AUTO REFRESH
// ==========================================================

setInterval(
  updateStatus,
  500
);

updateStatus();

</script>

</body>

</html>

)rawliteral";

// ============================================================
// MONITORING PAGE
// ============================================================

const char MONITORING_PAGE[] PROGMEM = R"rawliteral(

<!DOCTYPE html>

<html>

<head>

<meta name="viewport"
      content="width=device-width, initial-scale=1">

<title>Smart Tile - Monitoring</title>

<style>

body {
  font-family: Arial, sans-serif;
  background: #f2f2f2;
  margin: 0;
  padding: 20px;
}

.container {
  max-width: 650px;
  margin: auto;
  background: white;
  padding: 25px;
  border-radius: 12px;
  box-shadow: 0 2px 10px rgba(0,0,0,0.1);
}

h1 {
  margin-top: 0;
}

.status {
  padding: 15px;
  border-radius: 8px;
  margin: 15px 0;
  background: #eeeeee;
}

.value {
  font-size: 28px;
  font-weight: bold;
}

.small {
  color: #666;
  font-size: 14px;
}

.monitoring {
  font-weight: bold;
}

</style>

</head>

<body>

<div class="container">

<h1>Smart Tile</h1>

<h2>Monitoring</h2>

<div class="status">

<div class="small">
SYSTEM STATUS
</div>

<div id="status"
     class="value monitoring">

MONITORING

</div>

</div>

<div class="status">

<div class="small">
SKU
</div>

<div id="sku"
     class="value">

--

</div>

</div>

<div class="status">

<div class="small">
CURRENT WEIGHT
</div>

<div id="weight"
     class="value">

0.000 kg

</div>

</div>

<div class="status">

<div class="small">
UNIT WEIGHT
</div>

<div id="unitWeight"
     class="value">

0.000 kg

</div>

</div>

<div class="status">

<div class="small">
CURRENT INVENTORY
</div>

<div id="inventory"
     class="value">

0 ITEMS

</div>

</div>

<div class="status">

<div class="small">
INITIAL INVENTORY
</div>

<div id="initialInventory">

0 ITEMS

</div>

</div>

<div class="status">

<div class="small">
MONITORING BASELINE
</div>

<div id="baseline">

0.000 kg

</div>

</div>

<div class="status">

<div class="small">
USER RFID
</div>

<div id="userStatus"
     class="value">

WAITING FOR USER RFID

</div>

<div id="userUID"
     class="small">

--

</div>

</div>

<div class="status">

<div class="small">
IR BEAM
</div>

<div id="irStatus"
     class="value">

CLEAR

</div>

<div class="small">
Observation only - does not control inventory.
</div>

</div>

<div class="status">

<div class="small">
EXTERNAL LOAD
</div>

<div id="externalLoadStatus"
     class="value">

NORMAL

</div>

<div class="small">
Unexpected hand/object load. Inventory is not changed.
</div>

</div>

<div class="status">

<div class="small">
TEMPERATURE
</div>

<div id="temperature" class="value">-- °C</div>

</div>

<div class="status">

<div class="small">
PRESSURE
</div>

<div id="pressure" class="value">-- hPa</div>

</div>

<div class="status">

<div class="small">
ENVIRONMENT STATUS
</div>

<div id="environmentStatus" class="value">ENVIRONMENT NORMAL</div>

</div>

<div class="status">

<div class="small">
CAMERA EVIDENCE
</div>

<div id="cameraStatus" class="value">
CAMERA READY
</div>

<img id="cameraImage" src="" alt="No camera evidence yet" style="display:none; max-width:100%; height:auto; border-radius:8px; margin-top:10px;">

<button onclick="testCamera()" style="width:100%; padding:12px; margin-top:10px; font-size:16px; border:none; border-radius:8px; cursor:pointer; background:#111; color:white;">
TEST CAMERA
</button>

<div class="small" style="margin-top:8px;">
Camera captures are temporary and are used for physical/security anomaly evidence.
</div>

</div>

<div class="status">

<div class="small">
LAST EVENT
</div>

<div id="lastEvent"
     class="value">

MONITORING STARTED

</div>

<div id="lastTransaction"
     class="small">

NO TRANSACTION YET

</div>

</div>

<div class="status">

<div class="small">
LOGS
</div>

<div id="logs"
     class="small"
     style="text-align:left; max-height:260px; overflow-y:auto;">

NO LOGS YET

</div>

</div>

<button id="restockButton"
        onclick="restockTile()"
        style="display:none; width:100%; padding:15px; margin-top:12px; font-size:18px; border:none; border-radius:8px; cursor:pointer; background:#111; color:white;">

RESTOCK TILE

</button>

<div class="small">

Monitoring phase active.

</div>

</div>

<script>

function updateMonitoring() {

  fetch('/monitoring-status')

    .then(response => response.json())

    .then(data => {

      document.getElementById("status").innerText =
        data.status;

      document.getElementById("sku").innerText =
        data.sku;

      document.getElementById("weight").innerText =
        data.weight.toFixed(3) + " kg";

      document.getElementById("unitWeight").innerText =
        data.unitWeight.toFixed(4) + " kg";

      document.getElementById("inventory").innerText =
        data.currentInventory + " ITEMS";

      document.getElementById("initialInventory").innerText =
        data.initialInventory + " ITEMS";

      document.getElementById("baseline").innerText =
        data.baselineWeight.toFixed(4) + " kg";

      document.getElementById("userStatus").innerText =
        data.userMessage;

      document.getElementById("userUID").innerText =
        data.userUID || "--";

      document.getElementById("irStatus").innerText =
        data.irBeamBroken ? "BROKEN" : "CLEAR";

      document.getElementById("externalLoadStatus").innerText =
        data.externalLoadActive ? "HAND / OBJECT ON TILE" : "NORMAL";

      document.getElementById("temperature").innerText =
        data.bmp180Available
          ? data.temperature.toFixed(1) + " °C"
          : "UNAVAILABLE";

      document.getElementById("pressure").innerText =
        data.bmp180Available
          ? data.pressure.toFixed(1) + " hPa"
          : "UNAVAILABLE";

      document.getElementById("environmentStatus").innerText =
        data.environmentStatus;

      document.getElementById("lastEvent").innerText =
        data.lastEvent;

      document.getElementById("lastTransaction").innerText =
        data.lastTransaction;

      document.getElementById("cameraStatus").innerText =
        data.cameraState || "CAMERA READY";

      const cameraImage =
        document.getElementById("cameraImage");

      if (
        data.cameraState === "IMAGE CAPTURED" &&
        data.cameraLatestURL
      ) {

        cameraImage.src =
          data.cameraLatestURL + "?t=" + Date.now();

        cameraImage.style.display = "block";
      }
      else {

        cameraImage.style.display = "none";
        cameraImage.src = "";
      }

      const restockButton =
        document.getElementById("restockButton");

      restockButton.style.display =
        data.restockAvailable ? "block" : "none";

    })

    .catch(error => {

      document.getElementById("status").innerText =
        "ESP32 CONNECTION LOST";

    });
}

function testCamera() {

  const status = document.getElementById("cameraStatus");
  status.innerText = "CAPTURE REQUESTED";

  const cameraImage =
    document.getElementById("cameraImage");

  cameraImage.style.display = "none";
  cameraImage.src = "";

  fetch("/camera-test")
    .then(response => {
      if (!response.ok) throw new Error("Camera request failed");
      return response.text();
    })
    .then(result => {
      status.innerText = result;
    })
    .catch(error => {
      status.innerText = "CAMERA REQUEST FAILED";
    });
}

function restockTile() {

  const button =
    document.getElementById("restockButton");

  button.disabled = true;
  button.innerText = "REINITIALIZING...";

  fetch('/restock')

    .then(response => {

      if (!response.ok) {
        throw new Error("RESTOCK FAILED");
      }

      return response.text();

    })

    .then(data => {

      console.log(data);
      window.location.href = "/";

    })

    .catch(error => {

      console.log(error);
      button.disabled = false;
      button.innerText = "RESTOCK TILE";

    });
}

function updateLogs() {

  fetch('/monitoring-logs')

    .then(response => response.json())

    .then(data => {

      let html = "";

      if (
        data.length === 0
      ) {

        html =
          "NO LOGS YET";
      }

      else {

        for (
          let i = data.length - 1;
          i >= 0;
          i--
        ) {

          html +=
            "<div style='padding:7px 0; border-bottom:1px solid #ddd;'>" +
            "<b>" +
            data[i].time +
            " [" +
            data[i].type +
            "]</b><br>" +
            data[i].message +
            "</div>";
        }
      }

      document.getElementById("logs").innerHTML =
        html;
    })

    .catch(error => {

      document.getElementById("logs").innerText =
        "LOG CONNECTION FAILED";

    });
}

setInterval(
  updateMonitoring,
  500
);

setInterval(
  updateLogs,
  700
);

updateMonitoring();
updateLogs();

</script>

</body>

</html>

)rawliteral";

// ============================================================
// INITIALIZATION PAGE HANDLER
// ============================================================

void handleRoot() {

  server.send(
    200,
    "text/html",
    MAIN_PAGE
  );
}

// ============================================================
// MONITORING PAGE HANDLER
// ============================================================

void handleMonitoringPage() {

  bool monitoringPageAllowed =
    tileState == MONITORING ||
    tileState == VERIFYING_SKU ||
    tileState == TILE_FROZEN ||
    tileState == RECALCULATING ||
    tileState == TILE_EMPTY;

  if (!monitoringPageAllowed) {

    server.send(
      403,
      "text/plain",
      "Monitoring has not been started."
    );

    return;
  }

  server.send(
    200,
    "text/html",
    MONITORING_PAGE
  );
}

// ============================================================
// STATUS API
// ============================================================

void handleStatus() {

  String statusText;

  if (unitWeightCapturing) {

    statusText =
      "CAPTURING UNIT WEIGHT";
  }

  else if (inventoryCapturing) {

    statusText =
      "CAPTURING INITIAL INVENTORY";
  }

  else if (tileState == WAITING_FOR_SKU) {

    statusText =
      "WAITING FOR SKU";
  }

  else if (tileState == SKU_ACCEPTED) {

    if (tileHasBeenTared) {

      statusText =
        "SKU ACCEPTED - READY FOR SAMPLE";
    }

    else {

      statusText =
        "SKU ACCEPTED - TARE REQUIRED";
    }
  }

  else if (tileState == UNIT_WEIGHT_SET) {

    statusText =
      "READY FOR INITIAL INVENTORY";
  }

  else if (tileState == INVENTORY_SET) {

    statusText =
      "INITIAL INVENTORY SET";
  }

  else {

    statusText =
      "MONITORING";
  }

  // ----------------------------------------------------------
  // BUTTON CONDITIONS
  // ----------------------------------------------------------

  bool canSetUnitWeight =
      validSKUDetected &&
      tileHasBeenTared &&
      !unitWeightCapturing &&
      !inventoryCapturing;

  bool canSetInventory =
      unitWeightSet &&
      tileHasBeenTared &&
      !unitWeightCapturing &&
      !inventoryCapturing;

  bool canSaveEnvironment =
      validSKUDetected &&
      tileHasBeenTared &&
      !unitWeightCapturing &&
      !inventoryCapturing;

  bool canStartMonitoring =
      inventorySet &&
      environmentSettingsSet &&
      !unitWeightCapturing &&
      !inventoryCapturing;

  // ----------------------------------------------------------
  // JSON
  // ----------------------------------------------------------

  String json = "{";

  json += "\"status\":\"";
  json += statusText;
  json += "\",";

  json += "\"skuStatus\":\"";
  json += lastSKUMessage;
  json += "\",";

  json += "\"sku\":\"";
  json += detectedSKU;
  json += "\",";

  json += "\"weight\":";
  json += String(
    filteredWeight,
    3
  );

  json += ",";

  json += "\"unitWeight\":";
  json += String(
    unitWeight,
    4
  );

  json += ",";

  json += "\"unitWeightSet\":";
  json += unitWeightSet
      ? "true"
      : "false";

  json += ",";

  json += "\"inventorySet\":";
  json += inventorySet
      ? "true"
      : "false";

  json += ",";

  json += "\"inventoryCount\":";
  json += String(
    initialInventoryCount
  );

  json += ",";

  json += "\"canSetUnitWeight\":";
  json += canSetUnitWeight
      ? "true"
      : "false";

  json += ",";

  json += "\"canSetInventory\":";
  json += canSetInventory
      ? "true"
      : "false";

  json += ",";

  json += "\"canSaveEnvironment\":";
  json += canSaveEnvironment
      ? "true"
      : "false";

  json += ",";

  json += "\"environmentSettingsSet\":";
  json += environmentSettingsSet
      ? "true"
      : "false";

  json += ",";

  json += "\"temperatureMonitoringEnabled\":";
  json += temperatureMonitoringEnabled
      ? "true"
      : "false";

  json += ",";

  json += "\"pressureMonitoringEnabled\":";
  json += pressureMonitoringEnabled
      ? "true"
      : "false";

  json += ",";

  json += "\"minimumTemperature\":";
  json += String(minimumTemperature, 1);

  json += ",";

  json += "\"maximumTemperature\":";
  json += String(maximumTemperature, 1);

  json += ",";

  json += "\"minimumPressure\":";
  json += String(minimumPressure, 1);

  json += ",";

  json += "\"maximumPressure\":";
  json += String(maximumPressure, 1);

  json += ",";

  json += "\"temperature\":";
  json += String(environmentTemperature, 1);

  json += ",";

  json += "\"pressure\":";
  json += String(environmentPressure, 1);

  json += ",";

  json += "\"bmp180Available\":";
  json += bmp180Available
      ? "true"
      : "false";

  json += ",";

  json += "\"canStartMonitoring\":";
  json += canStartMonitoring
      ? "true"
      : "false";

  json += "}";

  server.send(
    200,
    "application/json",
    json
  );
}

// ============================================================
// MONITORING STATUS API
// ============================================================

void handleMonitoringStatus() {

  bool monitoringPageAllowed =
    tileState == MONITORING ||
    tileState == VERIFYING_SKU ||
    tileState == TILE_FROZEN ||
    tileState == RECALCULATING ||
    tileState == TILE_EMPTY;

  if (!monitoringPageAllowed) {

    server.send(
      403,
      "application/json",
      "{\"error\":\"Monitoring not active\"}"
    );

    return;
  }

  String statusText = "MONITORING";

  if (tileState == VERIFYING_SKU) {
    statusText = "VERIFYING SKU - PLEASE WAIT";
  }
  else if (tileState == TILE_FROZEN) {
    statusText = "TILE FROZEN - SKU PICKUP DETECTED";
  }
  else if (tileState == RECALCULATING) {
    statusText = "RECALCULATING WEIGHT - PLEASE WAIT";
  }
  else if (tileState == TILE_EMPTY) {
    statusText = "TILE EMPTY - RESTOCK REQUIRED";
  }

  String json = "{";

  json += "\"status\":\"";
  json += statusText;
  json += "\",";

  json += "\"sku\":\"";
  json += detectedSKU;
  json += "\",";

  json += "\"weight\":";
  json += String(
    filteredWeight,
    3
  );

  json += ",";

  json += "\"unitWeight\":";
  json += String(
    unitWeight,
    4
  );

  json += ",";

  json += "\"currentInventory\":";
  json += String(
    currentInventoryCount
  );

  json += ",";

  json += "\"initialInventory\":";
  json += String(
    initialInventoryCount
  );

  json += ",";

  json += "\"baselineWeight\":";
  json += String(
    monitoringBaselineWeight,
    4
  );

  json += ",";

  json += "\"userAuthenticated\":";
  json += userAuthenticated
      ? "true"
      : "false";

  json += ",";

  json += "\"userUID\":\"";
  json += lastUserUID;
  json += "\",";

  json += "\"userMessage\":\"";
  json += userAccessMessage;
  json += "\",";

  bool irBrokenNow;

  noInterrupts();
  irBrokenNow = irBeamBroken;
  interrupts();

  json += "\"irBeamBroken\":";
  json += irBrokenNow
      ? "true"
      : "false";

  json += ",";

  json += "\"externalLoadActive\":";
  json += externalLoadActive
      ? "true"
      : "false";

  json += ",";

  json += "\"temperature\":";
  json += String(environmentTemperature, 1);

  json += ",";

  json += "\"pressure\":";
  json += String(environmentPressure, 1);

  json += ",";

  json += "\"bmp180Available\":";
  json += bmp180Available
      ? "true"
      : "false";

  json += ",";

  json += "\"environmentStatus\":\"";
  json += getEnvironmentStatusText();
  json += "\",";

  json += "\"temperatureAlertActive\":";
  json += temperatureAlertActive
      ? "true"
      : "false";

  json += ",";

  json += "\"pressureAlertActive\":";
  json += pressureAlertActive
      ? "true"
      : "false";

  json += ",";

  json += "\"lastEvent\":\"";
  json += lastMonitoringEvent;
  json += "\",";

  json += "\"lastTransaction\":\"";
  json += lastTransactionMessage;
  json += "\",";

  json += "\"cameraState\":\"";
  json += getCameraStateText();
  json += "\",";

  json += "\"cameraLatestURL\":\"";
  json += getCameraLatestURL();
  json += "\",";

  json += "\"cameraBusy\":";
  json += cameraTaskRunning ? "true" : "false";
  json += ",";

  json += "\"restockAvailable\":";
  json += tileState == TILE_EMPTY
      ? "true"
      : "false";

  json += "}";

  server.send(
    200,
    "application/json",
    json
  );
}

// ============================================================
// CAMERA TEST / MANUAL CAPTURE ENDPOINT
// ============================================================

void handleCameraTest() {
  requestCameraCapture();
  server.send(200, "text/plain", "CAMERA CAPTURE REQUESTED");
}

// ============================================================
// MONITORING LOGS API
// ============================================================

void handleMonitoringLogs() {

  bool monitoringPageAllowed =
    tileState == MONITORING ||
    tileState == VERIFYING_SKU ||
    tileState == TILE_FROZEN ||
    tileState == RECALCULATING ||
    tileState == TILE_EMPTY;

  if (!monitoringPageAllowed) {

    server.send(
      403,
      "application/json",
      "[]"
    );

    return;
  }

  String json =
    "[";

  int startIndex =
    monitoringLogCount <
      MAX_MONITORING_LOGS
      ? 0
      : monitoringLogWriteIndex;

  for (
    int i = 0;
    i < monitoringLogCount;
    i++
  ) {

    int index =
      (
        startIndex +
        i
      ) %
      MAX_MONITORING_LOGS;

    if (i > 0) {

      json +=
        ",";
    }

    json +=
      "{\"time\":\"";

    json +=
      logTime(
        monitoringLogs[index]
          .timestamp
      );

    json +=
      "\",\"type\":\"";

    json +=
      monitoringLogs[index]
        .type;

    json +=
      "\",\"message\":\"";

    json +=
      monitoringLogs[index]
        .message;

    json +=
      "\"}";
  }

  json +=
    "]";

  server.send(
    200,
    "application/json",
    json
  );
}

// ============================================================
// RESTOCK ENDPOINT
// ============================================================

void handleRestock() {

  if (tileState != TILE_EMPTY) {

    server.send(
      400,
      "text/plain",
      "Tile is not in EMPTY state."
    );

    return;
  }

  // Logical reinitialization only.
  // Hardware/RFID objects are NOT reinitialized here.
  deselectAllReaders();

  validSKUDetected = false;
  tileHasBeenTared = false;
  unitWeightSet = false;
  inventorySet = false;

  detectedSKU = "";
  expectedSKUUID = "";
  lastSKUMessage = "WAITING FOR SKU";

  unitWeight = 0.0;
  initialInventoryWeight = 0.0;
  initialInventoryCount = 0;
  currentInventoryCount = 0;
  monitoringBaselineWeight = 0.0;
  monitoringStartTime = 0;

  userAuthenticated = false;
  lastUserUID = "";
  userAccessMessage = "WAITING FOR USER RFID";
  userAccessStart = 0;

  weightEventActive = false;
  eventBaselineWeight = 0.0;
  eventMinimumWeight = 0.0;
  eventLastWeight = 0.0;
  weightEventStart = 0;
  weightStableSince = 0;

  externalLoadCandidate = false;
  externalLoadCandidateSince = 0;
  externalLoadActive = false;
  externalLoadClearSince = 0;
  externalLoadReferenceWeight = 0.0;

  nearZeroCandidate = false;
  nearZeroSince = 0;
  recoveryBaselineWeight = 0.0;
  recoveryBaselineInventory = 0;
  recoveryAuthorized = false;
  recoveryUserUID = "";
  skuPickupDetected = false;
  skuVerifyStart = 0;
  recalcStableSince = 0;
  recalcLastWeight = 0.0;

  noInterrupts();
  irBrokenEdgePending = false;
  irClearEdgePending = false;
  interrupts();

  lastMeasuredDelta = 0.0;
  lastQuantityChange = 0;

  environmentSettingsSet = false;
  temperatureMonitoringEnabled = false;
  pressureMonitoringEnabled = false;
  minimumTemperature = 0.0;
  maximumTemperature = 0.0;
  minimumPressure = 0.0;
  maximumPressure = 0.0;
  resetEnvironmentMonitoringState();

  lastMonitoringEvent = "TILE REINITIALIZED";
  lastTransactionMessage = "NO TRANSACTION YET";

  if (!cameraTaskRunning) {
    cameraState = CAMERA_IDLE;
    lastCameraRequestTime = 0;
  }

  resetWeightFilter();
  clearMonitoringLogs();

  tileState = WAITING_FOR_SKU;
  selectSKUReader();

  Serial.println();
  Serial.println("========================================");
  Serial.println("[SYSTEM] TILE REINITIALIZED");
  Serial.println("[SYSTEM] WAITING FOR VALID SKU");
  Serial.println("========================================");

  server.send(
    200,
    "text/plain",
    "TILE REINITIALIZED"
  );
}

// ============================================================
// TARE ENDPOINT
// ============================================================

void handleTare() {

  // TARE ALWAYS AVAILABLE

  performTare();

  server.send(
    200,
    "text/plain",
    "TARE COMPLETE"
  );
}

// ============================================================
// UNIT WEIGHT ENDPOINT
// ============================================================

void handleSetUnitWeight() {

  if (!validSKUDetected) {

    server.send(
      400,
      "text/plain",
      "Valid SKU required."
    );

    return;
  }

  if (!tileHasBeenTared) {

    server.send(
      400,
      "text/plain",
      "Tare the tile first."
    );

    return;
  }

  if (
    unitWeightCapturing ||
    inventoryCapturing
  ) {

    server.send(
      400,
      "text/plain",
      "Another capture is running."
    );

    return;
  }

  bool success =
      captureUnitWeight();

  if (success) {

    server.send(
      200,
      "text/plain",
      "UNIT WEIGHT SET"
    );
  }

  else {

    server.send(
      400,
      "text/plain",
      "UNIT WEIGHT CAPTURE FAILED"
    );
  }
}

// ============================================================
// INITIAL INVENTORY ENDPOINT
// ============================================================

void handleSetInventory() {

  if (!unitWeightSet) {

    server.send(
      400,
      "text/plain",
      "Unit weight must be set first."
    );

    return;
  }

  if (!tileHasBeenTared) {

    server.send(
      400,
      "text/plain",
      "Tile must be tared first."
    );

    return;
  }

  if (
    unitWeightCapturing ||
    inventoryCapturing
  ) {

    server.send(
      400,
      "text/plain",
      "Another capture is running."
    );

    return;
  }

  bool success =
      captureInitialInventory();

  if (success) {

    server.send(
      200,
      "text/plain",
      "INITIAL INVENTORY SET"
    );
  }

  else {

    server.send(
      400,
      "text/plain",
      "INITIAL INVENTORY CAPTURE FAILED"
    );
  }
}

// ============================================================
// ENVIRONMENT SETTINGS ENDPOINT
// ============================================================

void handleSetEnvironment() {

  if (!validSKUDetected) {
    server.send(400, "text/plain", "Valid SKU required.");
    return;
  }

  if (!tileHasBeenTared) {
    server.send(400, "text/plain", "Tare the tile first.");
    return;
  }

  bool tempEnabled =
    server.hasArg("tempEnabled") &&
    server.arg("tempEnabled") == "1";

  bool pressureEnabled =
    server.hasArg("pressureEnabled") &&
    server.arg("pressureEnabled") == "1";

  if (tempEnabled &&
      (!server.hasArg("minTemp") ||
       !server.hasArg("maxTemp") ||
       server.arg("minTemp").length() == 0 ||
       server.arg("maxTemp").length() == 0)) {

    server.send(
      400,
      "text/plain",
      "Temperature limits are required when temperature monitoring is enabled."
    );
    return;
  }

  if (pressureEnabled &&
      (!server.hasArg("minPressure") ||
       !server.hasArg("maxPressure") ||
       server.arg("minPressure").length() == 0 ||
       server.arg("maxPressure").length() == 0)) {

    server.send(
      400,
      "text/plain",
      "Pressure limits are required when pressure monitoring is enabled."
    );
    return;
  }

  float newMinTemperature =
    tempEnabled ? server.arg("minTemp").toFloat() : 0.0;

  float newMaxTemperature =
    tempEnabled ? server.arg("maxTemp").toFloat() : 0.0;

  float newMinPressure =
    pressureEnabled ? server.arg("minPressure").toFloat() : 0.0;

  float newMaxPressure =
    pressureEnabled ? server.arg("maxPressure").toFloat() : 0.0;

  if (tempEnabled && newMinTemperature >= newMaxTemperature) {
    server.send(
      400,
      "text/plain",
      "Minimum temperature must be lower than maximum temperature."
    );
    return;
  }

  if (pressureEnabled && newMinPressure >= newMaxPressure) {
    server.send(
      400,
      "text/plain",
      "Minimum pressure must be lower than maximum pressure."
    );
    return;
  }

  temperatureMonitoringEnabled = tempEnabled;
  pressureMonitoringEnabled = pressureEnabled;
  minimumTemperature = newMinTemperature;
  maximumTemperature = newMaxTemperature;
  minimumPressure = newMinPressure;
  maximumPressure = newMaxPressure;
  environmentSettingsSet = true;

  resetEnvironmentMonitoringState();
  readBMP180Now();

  addMonitoringLog(
    "INFO",
    "Environment settings saved. " +
    getEnvironmentSnapshot()
  );

  Serial.println("[ENVIRONMENT] SETTINGS SAVED");

  server.send(
    200,
    "text/plain",
    "ENVIRONMENT SETTINGS SAVED"
  );
}

// ============================================================
// START MONITORING ENDPOINT
// ============================================================

void handleStartMonitoring() {

  if (!inventorySet) {

    server.send(
      400,
      "text/plain",
      "Initial inventory must be set first."
    );

    return;
  }

  if (!environmentSettingsSet) {

    server.send(
      400,
      "text/plain",
      "Save environment settings first."
    );

    return;
  }

  startMonitoring();

  server.send(
    200,
    "text/plain",
    "MONITORING STARTED"
  );
}

// ============================================================
// WIFI
// ============================================================

void connectWiFi() {

  WiFi.mode(WIFI_STA);

  Serial.println();

  Serial.print(
    "[WIFI] Connecting to: "
  );

  Serial.println(
    WIFI_SSID
  );

  WiFi.begin(
    WIFI_SSID,
    WIFI_PASSWORD
  );

  unsigned long startTime =
      millis();

  while (
    WiFi.status() != WL_CONNECTED &&
    millis() - startTime < 20000
  ) {

    delay(500);

    Serial.print(".");
  }

  Serial.println();

  if (
    WiFi.status() ==
    WL_CONNECTED
  ) {

    Serial.println(
      "[WIFI] CONNECTED"
    );

    Serial.print(
      "[WIFI] ESP32 IP: "
    );

    Serial.println(
      WiFi.localIP()
    );
  }

  else {

    Serial.println(
      "[WIFI] CONNECTION FAILED"
    );
  }
}

// ============================================================
// SETUP
// ============================================================

void setup() {

  Serial.begin(115200);

  delay(1000);

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println(
    "       SMART TILE INITIALIZATION"
  );

  Serial.println(
    "========================================"
  );

  // ----------------------------------------------------------
  // OUTPUTS
  // ----------------------------------------------------------

  pinMode(
    BUZZER_PIN,
    OUTPUT
  );

  digitalWrite(
    BUZZER_PIN,
    LOW
  );

  pinMode(
    BEAM_PIN,
    INPUT_PULLUP
  );

  pinMode(
    SIGNAL_PIN,
    INPUT_PULLUP
  );

  // ----------------------------------------------------------
  // IR BEAM INTERRUPT
  // ----------------------------------------------------------

  irBeamBroken =
    digitalRead(BEAM_PIN) ==
    IR_BEAM_BROKEN_LEVEL;

  attachInterrupt(
    digitalPinToInterrupt(BEAM_PIN),
    handleBeamChangeISR,
    CHANGE
  );

  Serial.print("[IR] Initial state: ");
  Serial.println(
    irBeamBroken ?
      "BROKEN" :
      "CLEAR"
  );

  // ----------------------------------------------------------
  // RFID CS PINS
  // ----------------------------------------------------------

  pinMode(
    SKU_SS_PIN,
    OUTPUT
  );

  pinMode(
    USER_SS_PIN,
    OUTPUT
  );

  // Both readers inactive
  digitalWrite(
    SKU_SS_PIN,
    HIGH
  );

  digitalWrite(
    USER_SS_PIN,
    HIGH
  );

  // ----------------------------------------------------------
  // SPI
  // ----------------------------------------------------------

  SPI.begin();

  // ----------------------------------------------------------
  // INITIALIZE BOTH RFID READERS ONCE
  // ----------------------------------------------------------

  Serial.println(
    "[RFID] Initializing SKU reader..."
  );

  skuRFID.PCD_Init();

  delay(50);

  Serial.println(
    "[RFID] Initializing USER reader..."
  );

  userRFID.PCD_Init();

  delay(50);

  // Both inactive
  deselectAllReaders();

  // ----------------------------------------------------------
  // RFID DIAGNOSTICS
  // ----------------------------------------------------------

  Serial.print(
    "[RFID] SKU firmware: 0x"
  );

  Serial.println(
    skuRFID.PCD_ReadRegister(
      MFRC522::VersionReg
    ),
    HEX
  );

  Serial.print(
    "[RFID] USER firmware: 0x"
  );

  Serial.println(
    userRFID.PCD_ReadRegister(
      MFRC522::VersionReg
    ),
    HEX
  );

  // ----------------------------------------------------------
  // HX711
  // ----------------------------------------------------------

  Serial.println(
    "[HX711] Initializing..."
  );

  scale.begin(
    LOADCELL_DOUT_PIN,
    LOADCELL_SCK_PIN
  );

  scale.set_scale(
    CALIBRATION_FACTOR
  );

  // ----------------------------------------------------------
  // BMP180
  // ----------------------------------------------------------

  Serial.println(
    "[BMP180] Initializing..."
  );

  Wire.begin(
    BMP180_SDA_PIN,
    BMP180_SCL_PIN
  );

  bmp180Available = bmp180.begin();

  if (bmp180Available) {

    readBMP180Now();

    Serial.println("[BMP180] CONNECTED");

    Serial.print("[BMP180] Temperature: ");
    Serial.print(environmentTemperature, 1);
    Serial.println(" C");

    Serial.print("[BMP180] Pressure: ");
    Serial.print(environmentPressure, 1);
    Serial.println(" hPa");
  }
  else {
    Serial.println("[BMP180] NOT DETECTED");
  }

  // ----------------------------------------------------------
  // WIFI
  // ----------------------------------------------------------

  connectWiFi();

  Serial.print("[CAMERA] Configured IP: ");
  Serial.println(CAMERA_IP);

  // ----------------------------------------------------------
  // WEB SERVER
  // ----------------------------------------------------------

  server.on(
    "/",
    handleRoot
  );

  server.on(
    "/status",
    handleStatus
  );

  server.on(
    "/tare",
    handleTare
  );

  server.on(
    "/set-unit-weight",
    handleSetUnitWeight
  );

  server.on(
    "/set-inventory",
    handleSetInventory
  );

  server.on(
    "/set-environment",
    handleSetEnvironment
  );

  server.on(
    "/start-monitoring",
    handleStartMonitoring
  );

  server.on(
    "/monitoring",
    handleMonitoringPage
  );

  server.on(
    "/monitoring-status",
    handleMonitoringStatus
  );

  server.on(
    "/monitoring-logs",
    handleMonitoringLogs
  );

  server.on(
    "/camera-test",
    handleCameraTest
  );

  server.on(
    "/restock",
    handleRestock
  );

  server.begin();

  Serial.println(
    "[WEB] Server started"
  );

  // ----------------------------------------------------------
  // START TILE INITIALIZATION
  // ----------------------------------------------------------

  Serial.println();

  Serial.println(
    "========================================"
  );

  Serial.println(
    "WAITING FOR VALID SKU"
  );

  Serial.println(
    "========================================"
  );

  // SKU reader only
  selectSKUReader();
}

// ============================================================
// LOOP
// ============================================================

void loop() {

  // ----------------------------------------------------------
  // WEB SERVER
  // ----------------------------------------------------------

  server.handleClient();

  // IR is interrupt-driven so short beam breaks are latched even
  // if the main loop is briefly busy. This only records/logs IR;
  // it never changes inventory decisions.
  processIRBeamEvents();

  // ----------------------------------------------------------
  // UPDATE WEIGHT
  // ----------------------------------------------------------

  if (
    !unitWeightCapturing &&
    !inventoryCapturing &&
    millis() - lastWeightUpdate >= 100
  ) {

    updateWeight();

    lastWeightUpdate =
        millis();
  }

  // ----------------------------------------------------------
  // BMP180 environment sampling
  // ----------------------------------------------------------

  updateEnvironmentSensor();

  // ==========================================================
  // WAITING FOR SKU
  // ==========================================================

  if (
    tileState ==
    WAITING_FOR_SKU
  ) {

    bool cardDetected =
        scanSKU();

    if (cardDetected) {

      // ------------------------------------------------------
      // VALID SKU
      // ------------------------------------------------------

      if (validSKUDetected) {

        expectedSKUUID =
            detectedSKU;

        tileState =
            SKU_ACCEPTED;

        deselectAllReaders();

        Serial.println();

        Serial.println(
          "========================================"
        );

        Serial.println(
          "SKU ACCEPTED"
        );

        Serial.print(
          "SKU: "
        );

        Serial.println(
          detectedSKU
        );

        Serial.println(
          "TARE AVAILABLE"
        );

        Serial.println(
          "========================================"
        );

        beep(1);
      }

      // ------------------------------------------------------
      // WRONG SKU
      // ------------------------------------------------------

      else {

        Serial.println(
          "[SYSTEM] Still waiting for a valid SKU."
        );
      }
    }
  }

  // ==========================================================
  // SKU ACCEPTED
  // ==========================================================

  else if (
    tileState ==
    SKU_ACCEPTED
  ) {

    // Both readers inactive
    deselectAllReaders();
  }

  // ==========================================================
  // UNIT WEIGHT SET
  // ==========================================================

  else if (
    tileState ==
    UNIT_WEIGHT_SET
  ) {

    deselectAllReaders();
  }

  // ==========================================================
  // INVENTORY SET
  // ==========================================================

  else if (
    tileState ==
    INVENTORY_SET
  ) {

    deselectAllReaders();
  }

  // ==========================================================
  // MONITORING
  // ==========================================================

  else if (
    tileState ==
    MONITORING
  ) {

    processEnvironmentMonitoring();
    processMonitoring();
  }

  // ==========================================================
  // SKU VERIFICATION
  // ==========================================================

  else if (
    tileState ==
    VERIFYING_SKU
  ) {

    processSKUVerification();
  }

  // ==========================================================
  // TILE FROZEN - WAIT FOR SKU RETURN
  // ==========================================================

  else if (
    tileState ==
    TILE_FROZEN
  ) {

    processFrozenSKU();
  }

  // ==========================================================
  // RECALCULATING RETURNED WEIGHT
  // ==========================================================

  else if (
    tileState ==
    RECALCULATING
  ) {

    processRecalculation();
  }

  // ==========================================================
  // TILE EMPTY
  // ==========================================================

  else if (
    tileState ==
    TILE_EMPTY
  ) {

    // Everything is frozen until RESTOCK TILE is pressed.
    deselectAllReaders();
  }
}
