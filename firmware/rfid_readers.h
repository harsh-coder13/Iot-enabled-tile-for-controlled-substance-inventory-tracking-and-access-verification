#pragma once
#include <Arduino.h>
#include <MFRC522.h>
#include <SPI.h>
#include "state.h"

// ============================================================================
// Dual MFRC522 RFID Subsystem — Exclusive RF Field Switching (SKU & User)
// ============================================================================

extern MFRC522 skuRFID;
extern MFRC522 userRFID;
extern RFIDFieldMode activeRFIDField;

void initRfidReaders();
void idleReaders();
void setRFIDFieldMode(RFIDFieldMode requestedMode);
void syncRFIDFieldMode();

String formatUid(const MFRC522::Uid &uid);
bool uidMatchesTable(const MFRC522::Uid &uid, const byte table[][4], int rows);

bool scanSkuNew(String &uidOut, bool &authorizedOut);
bool scanSkuWake(String &uidOut, bool &authorizedOut);
bool scanUserCard(String &uidOut, bool &authorizedOut);
