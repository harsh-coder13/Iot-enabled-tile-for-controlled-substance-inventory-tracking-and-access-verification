#include "ir_sensor.h"
#include "config.h"
#include "state.h"
#include "monitoring_fsm.h"
#include "camera_telegram.h"
#include "environment_bmp180.h"

volatile bool irBroken        = false;
volatile bool irBrokenPending = false;
volatile bool irClearPending  = false;
portMUX_TYPE irMux            = portMUX_INITIALIZER_UNLOCKED;

unsigned long lastBeamBreakMs = 0;
unsigned long lastIdleIrLogMs = 0;
uint32_t irBreaksTotal        = 0;

void initIrSensor() {
  pinMode(BEAM_PIN, INPUT_PULLUP);
  portENTER_CRITICAL(&irMux);
  irBroken = (digitalRead(BEAM_PIN) == IR_BROKEN_LEVEL);
  portEXIT_CRITICAL(&irMux);
  attachInterrupt(digitalPinToInterrupt(BEAM_PIN), onBeamChange, CHANGE);
}

// Fast ISR: records edge state transitions for deferred handling in loop()
void IRAM_ATTR onBeamChange() {
  bool broken = (gpio_get_level((gpio_num_t)BEAM_PIN) == IR_BROKEN_LEVEL);
  portENTER_CRITICAL_ISR(&irMux);
  irBroken = broken;
  if (broken) irBrokenPending = true;
  else        irClearPending = true;
  portEXIT_CRITICAL_ISR(&irMux);
}

// Discriminates authorized reach-in events vs unauthenticated loitering
void processIr() {
  bool b, c;
  portENTER_CRITICAL(&irMux);
  b = irBrokenPending;
  c = irClearPending;
  irBrokenPending = false;
  irClearPending  = false;
  portEXIT_CRITICAL(&irMux);

  if (!b && !c) return;

  unsigned long now = millis();
  bool relevant = sessionActive || eventActive ||
                  (tileState >= ST_VERIFY_SKU && tileState <= ST_RECALC);

  if (b) {
    lastBeamBreakMs = now;
    irBreaksTotal++;

    if (sessionActive) {
      sessionBeamBreaks++;
      // Snap proof on first hand reach-in to catch equal-weight dummy swaps
      if (sessionBeamBreaks == 1) requestCameraCapture();
    }

    if (relevant) {
      addLog("IR", "Beam broken");
    } else if (tileState == ST_MONITORING &&
               now - lastIdleIrLogMs >= IDLE_IR_LOG_INTERVAL_MS) {
      // Outside any session: raise idle IR loitering alert + photo + Telegram
      lastEvent = "IDLE IR LOITERING DETECTED";
      addLog("SUSPICIOUS", "Beam broken outside an access session");
      requestCameraCapture();
      queueTelegramAlert("UNAUTHORIZED LOITERING (IR BEAM)",
                         "IR beam broken with no active user session!\nEnv: " + envSnapshot());
      beep(2);
      lastIdleIrLogMs = now;
    }
  }

  if (c && relevant) {
    addLog("IR", "Beam clear");
  }
}
