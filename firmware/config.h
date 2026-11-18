#pragma once
#include <Arduino.h>

// ============================================================================
// Smart Tile Firmware Configuration — Pins, Credentials & Detection Tunables
// ============================================================================

// ---- Wi-Fi & NTP ----
extern const char *WIFI_SSID;
extern const char *WIFI_PASSWORD;
extern const long GMT_OFFSET_SEC;

// ---- Telegram Bot Credentials ----
extern String botToken;
extern String chatID;

// ---- Locked Hardware Pinout ----
constexpr int LOADCELL_DOUT_PIN = 32;
constexpr int LOADCELL_SCK_PIN  = 33;
constexpr int SKU_SS_PIN        = 14;
constexpr int SKU_RST_PIN       = 27;
constexpr int USER_SS_PIN       = 5;
constexpr int USER_RST_PIN      = 25;
constexpr int BEAM_PIN          = 4;
constexpr int BUZZER_PIN        = 13;
constexpr int BMP_SDA_PIN       = 21;
constexpr int BMP_SCL_PIN       = 22;

constexpr int IR_BROKEN_LEVEL     = LOW;        // Active-LOW break-beam output when interrupted
constexpr float CALIBRATION_FACTOR = -209700.0f; // HX711 calibration factor (output in kg)

// ---- Weight Filtering & Setup Calibration ----
constexpr int MA_SIZE                     = 7;      // 7-sample moving average buffer
constexpr unsigned long CAPTURE_WINDOW_MS = 2500;   // Averaging window for tare/unit/inventory
constexpr int MIN_CAPTURE_SAMPLES         = 10;
constexpr float MAX_CAPTURE_RANGE_G       = 8.0f;   // Rejects unstable capture spreads > 8 g
constexpr float MIN_UNIT_G                = 25.0f;  // Lightest supported single item
constexpr float PLAUSIBILITY_TOL          = 0.25f;  // Max fractional error from integer unit count
constexpr unsigned long HX711_TIMEOUT_MS  = 1500;   // Fault threshold when scale stops sampling

// ---- Withdrawal & Settlement ----
constexpr float REMOVAL_MIN_RATIO         = 0.50f;  // Weight drop >= 50% of 1 unit starts event
constexpr float STABLE_BAND_G             = 5.0f;
constexpr unsigned long STABLE_MS         = 1200;
constexpr unsigned long EVENT_TIMEOUT_MS  = 10000;

// ---- Unexpected Load (Hand Press / Object Placed) ----
constexpr float EXT_ENTER_RATIO           = 0.25f;
constexpr float EXT_CLEAR_RATIO           = 0.10f;
constexpr unsigned long EXT_CONFIRM_MS    = 1200;
constexpr unsigned long EXT_CLEAR_MS      = 1200;

// ---- Near-Zero Detection, Container Freeze & Recovery ----
constexpr float NEAR_ZERO_RATIO             = 0.30f; // 30% of unit weight...
constexpr float NEAR_ZERO_MIN_G             = 15.0f; // ...clamped at >= 15 g for creep margin
constexpr unsigned long NEAR_ZERO_CONFIRM_MS = 2000;
constexpr unsigned long SKU_VERIFY_TIMEOUT_MS = 5000;
constexpr unsigned long RECALC_FAST_STABLE_MS = 3000;
constexpr unsigned long RECALC_PICKUP_STABLE_MS = 8000;
constexpr unsigned long RECALC_TIMEOUT_MS   = 35000;
constexpr int MIN_RECALC_SAMPLES            = 15;

// ---- Access Window & Sensor Polling Intervals ----
constexpr unsigned long ACCESS_WINDOW_MS        = 10000; // 10 s authorized withdrawal window
constexpr int MAX_ITEMS_PER_SESSION             = 2;
constexpr unsigned long BEAM_LOOKBACK_MS        = 3000;  // Look back 3 s for IR break before drop
constexpr unsigned long USER_SCAN_INTERVAL_MS   = 80;
constexpr unsigned long SKU_SCAN_INTERVAL_MS    = 100;
constexpr unsigned long SKU_WAKE_INTERVAL_MS    = 150;
constexpr unsigned long IDLE_IR_LOG_INTERVAL_MS = 10000; // Debounce idle IR loitering alerts

// ---- Environment Monitoring (BMP180) ----
constexpr unsigned long ENV_READ_INTERVAL_MS     = 1000;
constexpr unsigned long ENV_ALERT_CONFIRM_MS     = 3000;
constexpr unsigned long ENV_RECOVERY_CONFIRM_MS  = 3000;
constexpr float TEMP_LOG_CHANGE_C                = 1.0f;
constexpr float PRESS_LOG_CHANGE_HPA             = 5.0f;

// ---- ESP32-CAM Timeouts ----
constexpr int CAMERA_CONNECT_TIMEOUT_MS       = 1000;
constexpr int CAMERA_REQUEST_TIMEOUT_MS       = 2000;
constexpr unsigned long CAM_HEARTBEAT_TIMEOUT_MS = 15000;

// ---- Buzzer Timing ----
constexpr unsigned long BEEP_ON_MS     = 120;
constexpr unsigned long BEEP_OFF_MS    = 100;
constexpr unsigned long PATTERN_GAP_MS = 350;

// ---- Authorized RFID UID Whitelists ----
constexpr int NUM_AUTH_SKUS  = 2;
constexpr int NUM_AUTH_USERS = 3;
extern const byte AUTH_SKUS[NUM_AUTH_SKUS][4];
extern const byte AUTH_USERS[NUM_AUTH_USERS][4];
