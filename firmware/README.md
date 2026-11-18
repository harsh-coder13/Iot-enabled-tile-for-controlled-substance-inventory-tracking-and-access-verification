# Smart Tile — Modular ESP32 Firmware (`firmware/`)

This folder breaks down the original monolithic firmware ([V1.cpp](../V1.cpp)) into clean, single-purpose C++ modules and **removes the legacy embedded HTML/CSS dashboard** (`PAGE_HTML`), turning the ESP32 into a pure headless sensor + REST API controller for the full-stack Node.js web dashboard.

> Opens directly as an Arduino sketch via [`firmware.ino`](firmware.ino).

---

## Quick Presentation Navigation ("If Teacher Asks About...")

| Topic / Feature | Open File | Key Functions to Point At |
|---|---|---|
| **IR Break-Beam & Loitering Logic** | [`ir_sensor.cpp`](ir_sensor.cpp) | `onBeamChange()` (ISR), `processIr()` (session hand break + first-break swap photo vs `IDLE IR LOITERING DETECTED`) |
| **Dual RFID Interference Prevention** | [`rfid_readers.cpp`](rfid_readers.cpp) | `setRFIDFieldMode()` (one RF coil ON at a time; both OFF in `ST_RECALC`), `scanSkuWake()`, `scanUserCard()` |
| **HX711 Weight Smoothing & Calibration** | [`weight_scale.cpp`](weight_scale.cpp) | `updateWeight()` (7-sample moving average), `stabUpdateOnSample()` (stability band), `finishJob()` (Tare / Unit / Inventory) |
| **Transaction Classification & Item Swaps** | [`monitoring_fsm.cpp`](monitoring_fsm.cpp) | `closeSession()` (`POSSIBLE ITEM SWAP`), `commitChange()` (`UNAUTHORIZED WITHDRAWAL`, `NO IR`, `LIMIT EXCEEDED`, `WEIGHT ANOMALY`) |
| **Container Lift Freeze & Zero-Freeze Recovery** | [`monitoring_fsm.cpp`](monitoring_fsm.cpp) | `enterVerifySku()`, `freezeForMissingSku()`, `startRecalc()` (flushes stale 0 g MA buffer), `finalizeRecovery()` |
| **BMP180 Temp/Pressure Alerts** | [`environment_bmp180.cpp`](environment_bmp180.cpp) | `updateLimit()` (3 s alert confirmation & 3 s recovery hysteresis) |
| **ESP32-CAM & Telegram (Non-Blocking Core 0)** | [`camera_telegram.cpp`](camera_telegram.cpp) | `requestCameraCapture()`, `cameraCaptureTask()`, `telegramWorkerTask()` (pauses TLS during `ST_VERIFY_SKU` / `ST_RECALC`) |
| **Headless JSON REST API** | [`api_server.cpp`](api_server.cpp) | `buildStatusJson()`, `buildLogsJson()`, `setupApiRoutes()` (`/api/status`, `/api/logs`, `/api/tare`, `/api/camera/register`) |
| **Pins, Thresholds & Authorized UIDs** | [`config.h`](config.h) / [`config.cpp`](config.cpp) | Locked GPIO pinout, `REMOVAL_MIN_RATIO`, `NEAR_ZERO_RATIO`, `AUTH_SKUS`, `AUTH_USERS` |
| **States, Ring Log & Buzzer** | [`state.h`](state.h) / [`state.cpp`](state.cpp) | `enum TileState`, `addLog()`, `tickBuzzer()` |
| **Boot & Main Loop Orchestration** | [`firmware.ino`](firmware.ino) | `setup()` hardware bring-up, non-blocking `loop()` scheduler |
