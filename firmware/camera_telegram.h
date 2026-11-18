#pragma once
#include <Arduino.h>
#include "state.h"

// ============================================================================
// Core 0 Background Alerts — ESP32-CAM Discovery/Trigger & Telegram Bot Queue
// ============================================================================

extern String cameraIP;
extern bool cameraOnline;
extern unsigned long lastCamSeenMs;
extern volatile CameraState cameraState;
extern volatile bool cameraTaskRunning;
extern uint32_t photoCount;

extern uint32_t tgSentCount;
extern String tgStatusText;

void forcePublicDNS();

// ESP32-CAM control
void requestCameraCapture();
void tickCamera();
String cameraStatusText();

// Non-blocking Telegram queue (Core 0 task)
void startTelegramWorker();
void queueTelegramAlert(const String &title, const String &details);
void tickTelegram();
