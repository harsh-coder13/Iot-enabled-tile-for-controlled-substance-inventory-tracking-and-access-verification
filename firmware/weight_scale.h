#pragma once
#include <Arduino.h>
#include <HX711.h>
#include "state.h"

// ============================================================================
// HX711 Load Cell — MA-7 Filtering, Stability Band & Setup Capture Jobs
// ============================================================================

extern HX711 scale;
extern float maBuf[MA_SIZE];
extern int maIdx, maCount;
extern float weightG;
extern bool newWeightSample;
extern bool hx711Ok;
extern bool hxFaultLogged;
extern Stability uiStab;

void initScale();
void updateWeight();
void rebaseFilter(float delta);
void flushWeightFilter();

void stabReset(Stability &s, float v);
void stabUpdateOnSample(Stability &s, float v);
unsigned long stabFor(const Stability &s);

void startJob(CaptureJob j);
void tickJob();
