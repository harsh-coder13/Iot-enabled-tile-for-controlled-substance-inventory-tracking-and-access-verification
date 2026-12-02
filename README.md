# IoT-Enabled Tile for Controlled Substance Inventory Tracking and Access Verification

A cyber-physical smart storage platform designed to enforce real-time chain-of-custody accountability for scheduled drugs, narcotics, and high-value medical inventory. The system combines multi-point strain-gauge weight sensing, dual-factor RFID authentication, infrared break-beam detection, environmental telemetry, and automated camera capture with a Node.js/SQLite audit gateway, live web dashboard, Telegram alerting, and Isolation Forest behavioral anomaly detection.

---

## Problem Statement

Hospitals, pharmacies, and clinical storage units must maintain strict regulatory accountability over controlled substances. Conventional workflows rely heavily on manual logbooks, shift-end physical counts, or static barcode scans. These methods suffer from three critical vulnerabilities:

1. **Delayed Discrepancy Detection:** Unaccounted stock removal is often discovered hours or days later during manual audits.
2. **Incomplete Chain of Custody:** Standard locks and logs fail to link *who* accessed a shelf with *which* specific container was moved and *how much* mass was removed.
3. **Lack of Behavioral Auditing:** Subtle diversion patterns—such as off-hour micro-withdrawals or unusually prolonged shelf access—go undetected until inventory thresholds fail.

The **Smart Tile** replaces passive shelving with an active sensor-fusion surface that continuously weighs stored containers, authenticates both staff and stock via dual 13.56 MHz RFID readers, captures visual evidence on every access event, and flags anomalous activity in real time.

---

## Key Features

- **Multi-Point Load-Cell Weight Sensing:** Four 5 kg strain-gauge load cells paired with an HX711 24-bit ADC compute total shelf mass and automatically derive discrete unit counts from calibrated per-item weights.
- **Dual-Factor RFID Access Control:** Uses two MFRC522 readers to verify both the **authorized staff ID badge** and the **tagged controlled-substance container** before permitting stock removal.
- **Physical Tamper & Break-Beam Detection:** An IR break-beam perimeter triggers an immediate audible buzzer alarm and high-priority alert if a hand or object enters the storage zone without an active authenticated session.
- **Automated Visual Audit Trail:** An ESP32-CAM module captures timestamped snapshots during access sessions and unauthorized tamper events for verifiable visual records.
- **Storage Environmental Monitoring:** A BMP180 I2C sensor continuously logs ambient temperature and barometric pressure to ensure medication storage compliance.
- **Real-Time Web Dashboard & Telegram Alerts:** A Node.js REST gateway backed by SQLite (WAL mode) streams live telemetry, stock levels, and access logs to a browser dashboard while pushing instant alerts via the Telegram Bot API.
- **On-Demand ML Risk Scoring:** A Python `scikit-learn` **Isolation Forest** pipeline evaluates historical access sessions (withdrawal hour, access frequency, mass delta, and session duration) to assign behavioral risk scores.

---

## System Architecture

```text
+-------------------------------------------------------------------+
|                     SMART TILE HARDWARE EDGE                      |
|                                                                   |
|  [4x 5kg Load Cells + HX711]   [Dual MFRC522 RFID (Staff/Item)]   |
|  [IR Break-Beam Sensor]        [BMP180 Temp/Pressure (I2C)]       |
|  [Active Buzzer Alarm]         [ESP32-CAM Visual Capture]         |
|                                |                                  |
|               ESP32 Dual-Core FreeRTOS Firmware (FSM)             |
+--------------------------------+----------------------------------+
                                 | HTTP / REST (JSON + Image Upload)
                                 v
+-------------------------------------------------------------------+
|                   NODE.JS GATEWAY & STORAGE LAYER                 |
|                                                                   |
|   server.js (REST API & Session Manager)  <--->  SQLite 3 (WAL)   |
+--------+-----------------------+-----------------------+----------+
         |                       |                       |
         v                       v                       v
+-----------------+   +--------------------+   +--------------------+
|  Web Dashboard  |   |  Telegram Bot API  |   |  ML Anomaly Engine |
|  (HTML/CSS/JS)  |   |  (Instant Alerts)  |   | (Isolation Forest) |
+-----------------+   +--------------------+   +--------------------+
```

---

## Hardware Components

| Component | Interface / Protocol | Role in System |
| :--- | :--- | :--- |
| **ESP32 Dev Module** | Wi-Fi, SPI, I2C, GPIO | Main dual-core controller running the sensor-fusion Finite State Machine |
| **ESP32-CAM (OV2640)** | Wi-Fi / UART Trigger | Captures visual evidence snapshots during access and tamper events |
| **4x Load Cells (5 kg) + HX711** | 2-Wire Serial (DOUT/SCK) | Measures total container weight and computes discrete item quantity |
| **2x MFRC522 RFID Readers** | SPI (13.56 MHz) | Reader 1 authenticates staff ID cards; Reader 2 identifies tagged containers |
| **IR Break-Beam Sensor** | Digital GPIO Interrupt | Detects physical entry into the tile zone to catch unauthenticated access |
| **BMP180 Sensor** | I2C (`0x77`) | Tracks storage ambient temperature (°C) and barometric pressure (hPa) |
| **Active Piezo Buzzer** | Digital GPIO (PWM) | Sounds immediate local alarm on unauthorized break-beam or weight drop |
| **Custom 2-Layer PCB** | Split Analog/Digital Power | Isolates digital/RF switching noise from precision load-cell excitation |

---

## Technology Stack

- **Embedded Firmware:** C++, Arduino Framework, FreeRTOS (Dual-Core Task Scheduling)
- **Backend & Database:** Node.js, SQLite 3 (Write-Ahead Logging mode), RESTful JSON API
- **Frontend Dashboard:** HTML5, CSS3, Vanilla JavaScript
- **Machine Learning:** Python 3, `scikit-learn` (Isolation Forest), `pandas`, `joblib`
- **Alerting & Hardware Design:** Telegram Bot HTTPS API, KiCad (2-Layer PCB)

---

## Repository Structure

```text
├── src/
│   ├── firmware/               # ESP32 FreeRTOS sensor-fusion FSM, RFID, HX711 & camera modules
│   ├── index.html              # Live web dashboard UI
│   ├── styles.css
│   └── app.js
│   ├── ml/                     # Isolation Forest training, risk scoring & model evaluation scripts
│   ├── server.js               # Node.js HTTP/REST gateway, session logic & Telegram dispatcher
│   ├── db.js                   # SQLite schema initialization and WAL-mode query helpers
│   └── package.json            # Node.js dependencies
├── data/                       # Sample inventory and access-log datasets for ML evaluation
├── docs/                       # System architecture and technical documentation
├── photos/                     # Hardware prototype assembly and bench-testing photographs
├── report-ppt/                 # Stage-I project report and presentation slides
└── README.md
```

---

## Getting Started

### Prerequisites

- **Hardware / Firmware:** Arduino IDE (v2.x) with `ESP32` board support package, `HX711`, `MFRC522`, and `Adafruit BMP085/BMP180` libraries
- **Backend Server:** Node.js v18+ and npm
- **ML Pipeline:** Python 3.10+ with `pip`

### 1. Configure and Flash ESP32 Firmware

1. Open `src/firmware/firmware.ino` in Arduino IDE.
2. Open `src/firmware/config.h` and configure your local network and server endpoint:
   ```cpp
   #define WIFI_SSID     "YOUR_WIFI_SSID"
   #define WIFI_PASSWORD "YOUR_WIFI_PASSWORD"
   #define SERVER_URL    "http://<YOUR_PC_LOCAL_IP>:3000"
   ```
3. Select **ESP32 Dev Module** (and **AI Thinker ESP32-CAM** for the standalone camera sketch), compile, and upload.

### 2. Start the Node.js Gateway and Web Dashboard

```bash
cd src
npm install
node server.js
```

Open `http://localhost:3000` in your browser to view live load-cell weight, calculated item count, active RFID session status, environmental readings, and audit history.

### 3. Run Behavioral Anomaly Detection (On-Demand ML)

Install the required Python packages:

```bash
pip install scikit-learn pandas joblib
```

Trigger anomaly scoring directly from the **ML Model** tab on the web dashboard, or run the script manually against the SQLite database:

```bash
python src/ml/detect_anomalies.py
```

---

## Operational Workflow

1. **Idle Monitoring:** The tile continuously polls load-cell mass, environmental telemetry, and the IR break-beam perimeter. Any weight drop or beam interruption without an active session immediately triggers the buzzer, camera capture, and a Telegram tamper alert.
2. **Staff Authentication:** A staff member taps their authorized RFID badge on Reader 1 to open a timed access session.
3. **Controlled Removal / Restock:** The staff member removes or places a tagged medication container (verified via Reader 2). Once the load cells stabilize, the firmware transmits the weight delta and updated item count to `server.js`.
4. **Audit & Risk Scoring:** The backend commits the transaction to SQLite, links the captured ESP32-CAM frame, and updates behavioral risk scores via the Isolation Forest model.

---

## Team & Academic Details

- **Institution:** Department of Computer Engineering, Sanjivani College of Engineering, Kopargaon, Maharashtra
- **Academic Year:** 2026–27
- **Project Guide:** Prof. Priyanka Balasaheb Dhanwate

| Team Member | PRN |
| :--- | :--- |
| **Mundhe Aditya Vijay** | `UCS23M1088` |
| **Laghave Harsh Sandesh** | `UCS23M1078` |
| **Zalte Harshwardhan Anil** | `UCS23M1137` |
| **Muntode Simran Ravi** | `UCS23F1089` |
