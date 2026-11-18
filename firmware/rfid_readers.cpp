#include "rfid_readers.h"
#include "config.h"

MFRC522 skuRFID(SKU_SS_PIN, SKU_RST_PIN);
MFRC522 userRFID(USER_SS_PIN, USER_RST_PIN);
RFIDFieldMode activeRFIDField = RFID_FIELD_UNKNOWN;

void idleReaders() {
  digitalWrite(SKU_SS_PIN, HIGH);
  digitalWrite(USER_SS_PIN, HIGH);
}

void initRfidReaders() {
  pinMode(SKU_SS_PIN, OUTPUT);
  pinMode(USER_SS_PIN, OUTPUT);
  idleReaders();

  SPI.begin();
  skuRFID.PCD_Init(); // Initialise each reader once
  delay(50);
  skuRFID.PCD_AntennaOff();
  userRFID.PCD_Init();
  delay(50);
  userRFID.PCD_AntennaOff();
  idleReaders();

  Serial.print("[RFID] SKU firmware 0x");
  Serial.println(skuRFID.PCD_ReadRegister(MFRC522::VersionReg), 16);
  Serial.print("[RFID] USER firmware 0x");
  Serial.println(userRFID.PCD_ReadRegister(MFRC522::VersionReg), 16);
  setRFIDFieldMode(RFID_FIELD_OFF);
}

// Ensures only one 13.56 MHz RF antenna is energized at a time (prevents crosstalk
// and cuts RF power completely during ST_RECALC so HX711 settles without EMI noise)
void setRFIDFieldMode(RFIDFieldMode requestedMode) {
  if (requestedMode == activeRFIDField) {
    idleReaders();
    return;
  }
  idleReaders();

  if (activeRFIDField == RFID_FIELD_UNKNOWN) {
    skuRFID.PCD_AntennaOff();
    userRFID.PCD_AntennaOff();
  } else if (activeRFIDField == RFID_FIELD_SKU) {
    skuRFID.PCD_AntennaOff();
  } else if (activeRFIDField == RFID_FIELD_USER) {
    userRFID.PCD_AntennaOff();
  }

  if (requestedMode == RFID_FIELD_SKU)       skuRFID.PCD_AntennaOn();
  else if (requestedMode == RFID_FIELD_USER) userRFID.PCD_AntennaOn();

  activeRFIDField = requestedMode;
  idleReaders();

  const char *modeName = (requestedMode == RFID_FIELD_SKU) ? "SKU"
                        : (requestedMode == RFID_FIELD_USER ? "USER" : "OFF");
  Serial.printf("[RFID] Active RF field: %s\n", modeName);
}

void syncRFIDFieldMode() {
  switch (tileState) {
    case ST_WAIT_SKU:
    case ST_VERIFY_SKU:
    case ST_FROZEN:
      setRFIDFieldMode(RFID_FIELD_SKU);
      break;
    case ST_MONITORING:
      setRFIDFieldMode(RFID_FIELD_USER);
      break;
    default:
      setRFIDFieldMode(RFID_FIELD_OFF);
      break;
  }
}

String formatUid(const MFRC522::Uid &uid) {
  String s;
  char buf[4];
  for (byte i = 0; i < uid.size; i++) {
    snprintf(buf, sizeof(buf), "%02X", uid.uidByte[i]);
    if (i > 0) s += " ";
    s += buf;
  }
  return s;
}

bool uidMatchesTable(const MFRC522::Uid &uid, const byte table[][4], int rows) {
  if (uid.size != 4) return false;
  for (int i = 0; i < rows; i++) {
    bool match = true;
    for (int j = 0; j < 4; j++) {
      if (uid.uidByte[j] != table[i][j]) { match = false; break; }
    }
    if (match) return true;
  }
  return false;
}

bool scanSkuNew(String &uidOut, bool &authorizedOut) {
  setRFIDFieldMode(RFID_FIELD_SKU);
  idleReaders();
  bool got = false;
  if (skuRFID.PICC_IsNewCardPresent() && skuRFID.PICC_ReadCardSerial()) {
    uidOut = formatUid(skuRFID.uid);
    authorizedOut = uidMatchesTable(skuRFID.uid, AUTH_SKUS, NUM_AUTH_SKUS);
    skuRFID.PICC_HaltA();
    skuRFID.PCD_StopCrypto1();
    got = true;
  }
  idleReaders();
  return got;
}

// Wakes previously halted stationary container tags using WakeupA + quick RF pulse fallback
bool scanSkuWake(String &uidOut, bool &authorizedOut) {
  setRFIDFieldMode(RFID_FIELD_SKU);
  idleReaders();

  bool selected = false;
  byte atqa[2];
  byte atqaSize = sizeof(atqa);
  MFRC522::StatusCode st = skuRFID.PICC_WakeupA(atqa, &atqaSize);
  if (st == MFRC522::STATUS_OK || st == MFRC522::STATUS_COLLISION) {
    selected = skuRFID.PICC_ReadCardSerial();
  }

  if (!selected) {
    skuRFID.PCD_AntennaOff();
    delay(4); // brief reset pulse so main loop remains non-blocking
    skuRFID.PCD_AntennaOn();
    if (skuRFID.PICC_IsNewCardPresent()) {
      selected = skuRFID.PICC_ReadCardSerial();
    }
  }

  bool got = false;
  if (selected) {
    uidOut = formatUid(skuRFID.uid);
    authorizedOut = uidMatchesTable(skuRFID.uid, AUTH_SKUS, NUM_AUTH_SKUS);
    skuRFID.PICC_HaltA();
    skuRFID.PCD_StopCrypto1();
    got = true;
  }

  idleReaders();
  return got;
}

bool scanUserCard(String &uidOut, bool &authorizedOut) {
  setRFIDFieldMode(RFID_FIELD_USER);
  idleReaders();
  bool got = false;
  if (userRFID.PICC_IsNewCardPresent() && userRFID.PICC_ReadCardSerial()) {
    uidOut = formatUid(userRFID.uid);
    authorizedOut = uidMatchesTable(userRFID.uid, AUTH_USERS, NUM_AUTH_USERS);
    userRFID.PICC_HaltA();
    userRFID.PCD_StopCrypto1();
    got = true;
  }
  idleReaders();
  return got;
}
