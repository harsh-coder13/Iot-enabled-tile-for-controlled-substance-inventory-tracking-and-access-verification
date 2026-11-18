#pragma once
#include <Arduino.h>
#include "driver/gpio.h"

// ============================================================================
// IR Break-Beam Sensor — Interrupt Capture, Session Tracking & Idle Loitering
// ============================================================================

extern volatile bool irBroken;
extern volatile bool irBrokenPending;
extern volatile bool irClearPending;
extern portMUX_TYPE irMux;
extern unsigned long lastBeamBreakMs;
extern unsigned long lastIdleIrLogMs;
extern uint32_t irBreaksTotal;

void initIrSensor();
void IRAM_ATTR onBeamChange();
void processIr();
