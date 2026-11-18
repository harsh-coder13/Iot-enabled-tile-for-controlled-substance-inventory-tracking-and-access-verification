#pragma once
#include <Arduino.h>
#include <Adafruit_BMP085.h>
#include <Wire.h>
#include "state.h"

// ============================================================================
// BMP180 Environment Sensor — Temperature, Pressure & Threshold Monitoring
// ============================================================================

extern Adafruit_BMP085 bmp180;
extern bool bmpAvailable;
extern float envTemp, envPress;
extern bool envSettingsSet;
extern LimitMonitor tempMon, pressMon;
extern float lastLoggedTemp, lastLoggedPress;

void initEnvironment();
void readEnvironment();
String envSnapshot();
void resetLimitMonitor(LimitMonitor &m);
void tickEnvironment();
