#include "weight_scale.h"
#include <math.h>
#include "config.h"

HX711 scale;

float maBuf[MA_SIZE];
int maIdx   = 0;
int maCount = 0;

static float zeroOffsetG         = 0.0f;
static bool zeroSet              = false;
static unsigned long lastSampleMs = 0;

float weightG        = 0.0f;
bool newWeightSample = false;
bool hx711Ok         = false;
bool hxFaultLogged   = false;
Stability uiStab     = {0, 0, 0, false};

void initScale() {
  scale.begin(LOADCELL_DOUT_PIN, LOADCELL_SCK_PIN);
  scale.set_scale(CALIBRATION_FACTOR);
}

void stabReset(Stability &s, float v) {
  s.anchor  = v;
  s.since   = millis();
  s.samples = 0;
  s.valid   = true;
}

void stabUpdateOnSample(Stability &s, float v) {
  if (!s.valid) {
    stabReset(s, v);
    s.samples = 1;
    return;
  }
  if (fabs(v - s.anchor) > STABLE_BAND_G) {
    s.anchor  = v;
    s.since   = millis();
    s.samples = 1;
  } else {
    s.samples++;
  }
}

unsigned long stabFor(const Stability &s) {
  return s.valid ? (millis() - s.since) : 0;
}

// Non-blocking sample poll: feeds 7-point moving average and checks HX711 health
void updateWeight() {
  newWeightSample = false;
  unsigned long now = millis();

  if (scale.is_ready()) {
    float g = scale.get_units(1) * 1000.0f; // kg -> g
    if (!zeroSet) {
      zeroOffsetG = g;
      zeroSet = true;
    }
    maBuf[maIdx] = g - zeroOffsetG;
    maIdx = (maIdx + 1) % MA_SIZE;
    if (maCount < MA_SIZE) maCount++;

    float sum = 0;
    for (int i = 0; i < maCount; i++) sum += maBuf[i];
    weightG = sum / maCount;

    lastSampleMs    = now;
    newWeightSample = true;
    hx711Ok         = true;
    stabUpdateOnSample(uiStab, weightG);

    if (job != JOB_NONE && maCount == MA_SIZE) {
      jobSum += weightG;
      jobN++;
      if (weightG < jobMin) jobMin = weightG;
      if (weightG > jobMax) jobMax = weightG;
    }
  } else if (now - lastSampleMs > HX711_TIMEOUT_MS) {
    hx711Ok = false;
  }
}

void rebaseFilter(float delta) {
  for (int i = 0; i < MA_SIZE; i++) maBuf[i] -= delta;
  weightG     -= delta;
  zeroOffsetG += delta;
  stabReset(uiStab, weightG);
}

// Discard stale 0 g history when container is placed back on the tile
void flushWeightFilter() {
  maIdx   = 0;
  maCount = 0;
}

void startJob(CaptureJob j) {
  job        = j;
  jobStartMs = millis();
  jobSum     = 0;
  jobN       = 0;
  jobMin     = 1e9f;
  jobMax     = -1e9f;
}

static void jobFail(const String &why) {
  systemMessage = why;
  addLog("INFO", "Capture rejected: " + why);
  beep(3);
}

static void finishJob(CaptureJob j) {
  if (jobN < MIN_CAPTURE_SAMPLES) {
    jobFail("No stable scale readings. Check the HX711 wiring.");
    return;
  }
  float mean  = jobSum / jobN;
  float range = jobMax - jobMin;
  if (range > MAX_CAPTURE_RANGE_G) {
    jobFail("Weight not stable (spread " + fmt(range, 1) +
            " g). Keep hands and fan airflow off the tile and retry.");
    return;
  }

  if (j == JOB_TARE) {
    rebaseFilter(mean);
    zeroNoiseG     = range;
    tared          = true;
    inventorySet   = false;
    initialWeightG = 0;
    initialCount   = 0;
    inventoryCount = 0;
    baselineG      = 0;
    tileState      = unitSet ? ST_WAIT_INVENTORY : ST_WAIT_UNIT;
    systemMessage  = unitSet ? "Tare complete. Capture the initial inventory."
                             : "Tare complete. Place ONE item and learn the unit weight.";
    addLog("INFO", "Tare complete. Zero noise " + fmt(range, 1) + " g spread");
    beep(2);
  } else if (j == JOB_UNIT) {
    if (mean < MIN_UNIT_G) {
      jobFail("Unit weight too small (" + fmt(mean, 1) + " g, minimum " +
              fmt(MIN_UNIT_G, 0) + " g). Place ONE item on the tile.");
      return;
    }
    unitG          = mean;
    unitSet        = true;
    inventorySet   = false;
    initialWeightG = 0;
    initialCount   = 0;
    tileState      = ST_WAIT_INVENTORY;
    systemMessage  = "Unit weight captured. Load the full stock and capture inventory.";
    addLog("INFO", "Unit weight captured: " + fmt(unitG, 1) + " g");
    beep(2);
  } else if (j == JOB_INVENTORY) {
    float items = mean / unitG;
    int count   = (int)lroundf(items);
    if (count < 1 || mean < REMOVAL_MIN_RATIO * unitG) {
      jobFail("No stock detected on the tile (" + fmt(mean, 1) + " g).");
      return;
    }
    if (fabs(items - (float)count) > PLAUSIBILITY_TOL) {
      jobFail("Weight " + fmt(mean, 1) + " g is not a whole number of items (" +
              fmt(items, 2) + " x unit). Check the load.");
      return;
    }
    initialWeightG = mean;
    initialCount   = count;
    inventoryCount = count;
    inventorySet   = true;
    tileState      = ST_READY;
    systemMessage  = "Inventory captured. Save environment settings, then start monitoring.";
    addLog("INFO", "Initial inventory captured: " + String(count) + " item(s), " + fmt(mean, 1) + " g");
    beep(3);
  }
}

void tickJob() {
  if (job == JOB_NONE) return;
  if (millis() - jobStartMs < CAPTURE_WINDOW_MS) return;
  CaptureJob finished = job;
  job = JOB_NONE;
  finishJob(finished);
}
