#include "environment_bmp180.h"
#include <math.h>
#include "config.h"
#include "camera_telegram.h"

Adafruit_BMP085 bmp180;

bool bmpAvailable   = false;
float envTemp       = 0.0f;
float envPress      = 0.0f;
bool envSettingsSet = false;

LimitMonitor tempMon  = {false, 0, 0, false, false, 0, false, 0};
LimitMonitor pressMon = {false, 0, 0, false, false, 0, false, 0};

float lastLoggedTemp  = 0.0f;
float lastLoggedPress = 0.0f;
static unsigned long lastEnvReadMs = 0;

void initEnvironment() {
  pinMode(BMP_SDA_PIN, INPUT_PULLUP);
  pinMode(BMP_SCL_PIN, INPUT_PULLUP);
  delay(10);

  if (digitalRead(BMP_SDA_PIN) == HIGH && digitalRead(BMP_SCL_PIN) == HIGH) {
    Wire.begin(BMP_SDA_PIN, BMP_SCL_PIN);
    Wire.setTimeOut(50);
    bmpAvailable = bmp180.begin(BMP085_STANDARD);
    if (bmpAvailable) readEnvironment();
  } else {
    bmpAvailable = false;
    Serial.println("[BMP180] I2C lines stuck LOW - skipping BMP180");
  }
  Serial.println(bmpAvailable ? "[BMP180] connected" : "[BMP180] NOT DETECTED");
}

void readEnvironment() {
  if (!bmpAvailable) return;
  envTemp  = bmp180.readTemperature();
  envPress = bmp180.readPressure() / 100.0f;
  lastEnvReadMs = millis();
}

String envSnapshot() {
  if (!bmpAvailable) return "ENV n/a";
  return "T=" + fmt(envTemp, 1) + "C P=" + fmt(envPress, 0) + "hPa";
}

void resetLimitMonitor(LimitMonitor &m) {
  m.alertActive       = false;
  m.candidate         = false;
  m.candidateSince    = 0;
  m.recoveryCandidate = false;
  m.recoverySince     = 0;
}

static void updateLimit(LimitMonitor &m, float value, const char *label, const char *unit) {
  if (!m.enabled) return;
  unsigned long now = millis();
  bool outside = (value < m.minV) || (value > m.maxV);

  if (!m.alertActive) {
    if (outside) {
      if (!m.candidate) { m.candidate = true; m.candidateSince = now; }
      if (now - m.candidateSince >= ENV_ALERT_CONFIRM_MS) {
        m.alertActive       = true;
        m.candidate         = false;
        m.recoveryCandidate = false;
        String detail = String(label) + ": " + fmt(value, 1) + " " + unit +
                        " (Allowed: " + fmt(m.minV, 1) + " to " + fmt(m.maxV, 1) + " " + unit + ")";
        addLog("ANOMALY", String(label) + " out of range: " + fmt(value, 1) + " " + unit +
                              " (limit " + fmt(m.minV, 1) + " to " + fmt(m.maxV, 1) + ")");
        queueTelegramAlert("ENVIRONMENT THRESHOLD BREACH", detail);
        beep(3);
      }
    } else {
      m.candidate = false;
    }
  } else {
    if (!outside) {
      if (!m.recoveryCandidate) { m.recoveryCandidate = true; m.recoverySince = now; }
      if (now - m.recoverySince >= ENV_RECOVERY_CONFIRM_MS) {
        m.alertActive       = false;
        m.recoveryCandidate = false;
        addLog("INFO", String(label) + " back within limits: " + fmt(value, 1) + " " + unit);
      }
    } else {
      m.recoveryCandidate = false;
    }
  }
}

void tickEnvironment() {
  if (!bmpAvailable || millis() - lastEnvReadMs < ENV_READ_INTERVAL_MS) return;
  readEnvironment();
  if (!inMonitoringFamily() || !envSettingsSet) return;

  if (fabs(envTemp - lastLoggedTemp) >= TEMP_LOG_CHANGE_C) {
    addLog("ENV", "Temperature " + fmt(lastLoggedTemp, 1) + " -> " + fmt(envTemp, 1) + " C");
    lastLoggedTemp = envTemp;
  }
  if (fabs(envPress - lastLoggedPress) >= PRESS_LOG_CHANGE_HPA) {
    addLog("ENV", "Pressure " + fmt(lastLoggedPress, 0) + " -> " + fmt(envPress, 0) + " hPa");
    lastLoggedPress = envPress;
  }

  updateLimit(tempMon,  envTemp,  "Temperature", "C");
  updateLimit(pressMon, envPress, "Pressure",    "hPa");
}
