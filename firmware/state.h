#pragma once
#include <Arduino.h>
#include <WebServer.h>
#include <time.h>
#include "config.h"

// ============================================================================
// Core State Types, Ring Log, Telemetry Globals & Buzzer Feedback
// ============================================================================

enum TileState {
  ST_WAIT_SKU,       // 0: Setup — waiting for valid SKU container tag
  ST_WAIT_TARE,      // 1: Setup — tare empty container
  ST_WAIT_UNIT,      // 2: Setup — capture single-unit weight
  ST_WAIT_INVENTORY, // 3: Setup — capture initial stock count
  ST_READY,          // 4: Setup complete — awaiting /api/start
  ST_MONITORING,     // 5: Active inventory & security monitoring
  ST_VERIFY_SKU,     // 6: Weight near zero — verifying container SKU tag
  ST_FROZEN,         // 7: Container lifted/missing — tile frozen
  ST_RECALC,         // 8: Container returned — settling weight
  ST_EMPTY           // 9: Stock exhausted — awaiting /api/restock
};

enum CaptureJob    { JOB_NONE, JOB_TARE, JOB_UNIT, JOB_INVENTORY };
enum CameraState   { CAM_IDLE, CAM_REQUESTED, CAM_CAPTURED, CAM_UNAVAILABLE };
enum TgResult      { TG_RES_NONE, TG_RES_OK, TG_RES_FAIL };
enum RFIDFieldMode { RFID_FIELD_UNKNOWN, RFID_FIELD_OFF, RFID_FIELD_SKU, RFID_FIELD_USER };

struct Stability {
  float anchor;
  unsigned long since;
  int samples;
  bool valid;
};

struct EventCtx {
  bool authorized;
  String uid;
  unsigned long beamFromMs;
  bool skuPickup;
  bool photoRequested;
};

struct LimitMonitor {
  bool enabled;
  float minV;
  float maxV;
  bool alertActive;
  bool candidate;
  unsigned long candidateSince;
  bool recoveryCandidate;
  unsigned long recoverySince;
};

struct LogEntry {
  unsigned long ms;
  time_t epoch;
  char type[12];
  char msg[170];
};

// ---- Shared WebServer (defined in state.cpp) ----
extern WebServer server;

// ---- System FSM & Logs ----
extern volatile TileState tileState;
extern String systemMessage;
extern String lastEvent;
extern String lastTransaction;

constexpr int MAX_LOGS = 60;
extern LogEntry logs[MAX_LOGS];
extern int logHead;
extern int logCount;

// ---- SKU State ----
extern bool skuValid;
extern String skuMessage;
extern String detectedSkuUid;
extern String expectedSkuUid;

// ---- Inventory Baseline ----
extern bool tared;
extern float zeroNoiseG;
extern bool unitSet;
extern float unitG;
extern bool inventorySet;
extern float initialWeightG;
extern int initialCount;
extern float baselineG;
extern int inventoryCount;

// ---- Setup Job State ----
extern CaptureJob job;
extern unsigned long jobStartMs;
extern float jobSum, jobMin, jobMax;
extern int jobN;

// ---- Utilities & State Helpers ----
String fmt(float v, int d);
String jsonEscape(const String &in);
bool timeIsValid();

void addLog(const char *type, const String &msg);
String logStamp(const LogEntry &e);
void logCtrl(const char *what);

bool inSetupStates();
bool inMonitoringFamily();
float nearZeroThresholdG();
const char *stateName(TileState s);
void resetSetupValues(const char *why);

// ---- Non-blocking Buzzer Pattern Queue ----
void beep(uint8_t times);
void tickBuzzer();
