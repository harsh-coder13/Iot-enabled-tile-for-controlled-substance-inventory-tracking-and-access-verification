#pragma once
#include <Arduino.h>
#include "state.h"

// ============================================================================
// Inventory & Security State Machine — Sessions, Transactions, Swaps & Freeze
// ============================================================================

extern bool sessionActive;
extern String sessionUser;
extern String lastUserUid;
extern unsigned long sessionStartMs;
extern int sessionRemoved;
extern uint16_t sessionBeamBreaks;
extern bool eventActive;

void resetMonitoringFlags();
long sessionRemainingMs(unsigned long now);

void startMonitoring();
void tickWaitSku();
void tickMonitoring(unsigned long now);
void tickVerifyOrFrozen(unsigned long now);
void tickRecalc(unsigned long now);
void tickHealth();
void tickWiFi();
