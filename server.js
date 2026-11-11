// ============================================================
// Smart Tile — Express Backend + ESP32 Poller + Dynamic CAM
// ============================================================
require('dotenv').config();

const express  = require('express');
const cors     = require('cors');
const path     = require('path');
const fs       = require('fs');
const axios    = require('axios');
const { execFile } = require('child_process');
const db       = require('./db');

const app  = express();
const PORT = parseInt(process.env.PORT, 10) || 5000;
let ESP    = (process.env.ESP32_URL || 'http://192.168.43.100').replace(/\/+$/, '');

// ── Ensure uploads directory exists on fresh setup ───────
const UPLOADS = path.join(__dirname, 'uploads');
if (!fs.existsSync(UPLOADS)) fs.mkdirSync(UPLOADS, { recursive: true });

// Recover newest saved photo on startup so UI isn't blank after restart
function findLatestUploadedPhoto() {
  try {
    const files = fs.readdirSync(UPLOADS)
      .filter(f => /\.(jpe?g|png)$/i.test(f))
      .map(f => ({ name: f, mtime: fs.statSync(path.join(UPLOADS, f)).mtimeMs }))
      .sort((a, b) => b.mtime - a.mtime);
    return files.length ? `/images/${files[0].name}` : '';
  } catch {
    return '';
  }
}

function normalizeCameraHost(raw) {
  return String(raw || '').trim().replace(/^https?:\/\//i, '').replace(/\/+$/, '');
}

function saveEnvSetting(key, value) {
  const envPath = path.join(__dirname, '.env');
  try {
    let content = fs.existsSync(envPath) ? fs.readFileSync(envPath, 'utf8') : '';
    const line = `${key}=${value}`;
    const regex = new RegExp(`^${key}=.*$`, 'm');
    if (regex.test(content)) {
      content = content.replace(regex, line);
    } else {
      content = content.replace(/\s*$/, '\n') + line + '\n';
    }
    fs.writeFileSync(envPath, content, 'utf8');
  } catch (e) {
    console.error('[ENV] Failed to save setting:', e.message);
  }
}

// ── Middleware ────────────────────────────────────────────
app.use(cors());
app.use(express.json());
app.use(express.urlencoded({ extended: true }));
app.use('/images', express.static(UPLOADS));
app.use(express.static(path.join(__dirname, 'public')));

// ═════════════════════════════════════════════════════════
// LIVE STATE (In-memory cache updated by the 1s ESP32 poller)
// Decouples frequent 2s dashboard /api/live reads from SQLite disk I/O
// ═════════════════════════════════════════════════════════
let live = {
  connected: false,
  state: 'OFFLINE',
  weight: 0,
  inventory: 0,
  temp: 0,
  pressure: 0,
  ir: 'CLEAR',
  rfidMode: 'OFF',
  cameraOnline: false,
  cameraIp: '',
  photoCount: 0,
  lastEvent: { name: 'NONE', timestamp: new Date().toISOString() },
  latestPhotoUrl: findLatestUploadedPhoto(),
  updatedAt: new Date().toISOString(),
  hardware: {
    espUrl: ESP,
    rawState: 'OFFLINE',
    stateCode: -1,
    setup: true,
    busy: false,
    message: 'Waiting for ESP32 connection...',
    stable: false,
    hx711Ok: false,
    bmpOk: false,
    skuValid: false,
    skuMessage: 'WAITING FOR SKU',
    skuUid: '',
    tared: false,
    zeroNoise: 0,
    unitSet: false,
    unit: 0,
    inventorySet: false,
    initialCount: 0,
    baseline: 0,
    envSet: false,
    tempEnabled: true,
    tempMin: 15,
    tempMax: 40,
    pressEnabled: false,
    pressMin: 980,
    pressMax: 1050,
    tempAlert: false,
    pressAlert: false,
    sessionActive: false,
    sessionUser: '',
    lastUser: '',
    sessionRemaining: 0,
    sessionRemoved: 0,
    sessionLimit: 2,
    sessionBeams: 0,
    lastTransaction: 'NO TRANSACTION YET',
    cameraIp: '',
    cameraEspOnline: false,
    cameraDirectOk: false,
    cameraStatus: 'NOT Linked',
    cameraText: 'WAITING FOR ESP32-CAM AUTO-LINK...',
    cameraLastSeen: null,
    photoCount: 0,
    tgStatus: 'READY',
    wifiIp: '',
    wifiRssi: 0,
    canTare: false,
    canUnit: false,
    canInventory: false,
    canEnv: false,
    canStart: false,
    canReset: false,
    canRestock: false
  }
};

// ═════════════════════════════════════════════════════════
// ESP32 POLLER — 1-second cycle, non-blocking
// ═════════════════════════════════════════════════════════
let lastPhotoCount = -1;     // track photoCount for new-photo detection
let directPhotoSeq = 0;      // counter for server-triggered fallback captures
let logsSeeded = false;      // skip historical logs already present on startup
let seenLogKeys = new Set(); // dedup log entries
let lastTelemetryAt = 0;     // timestamp of last 60-second telemetry insert
let lastCamProbeAt = 0;      // direct camera HTTP probe throttle
let lastCamAlertAt = 0;      // debounce noisy ESP32 heartbeat flap alerts
let isPolling = false;       // prevent overlapping poll cycles
let cameraDirectOk = false;
let cameraLastSeen = null;
let lastEspUptime = -1;      // detect ESP32 reboots so uptime log stamps don't collide
let pendingRestock = false;  // tracks Restock -> Start Monitoring completion for ITEM_RESTOCK events

// Map raw ESP32 firmware log entries → standardized { tag, kind } for DB & UI filtering
function classifyLog(type, msg) {
  const upper = (type || '').toUpperCase();
  const m = (msg || '').toUpperCase();

  // Finalized weight transactions emitted by firmware commitChange()
  if (upper === 'TRANSACTION') {
    if (m.includes('UNAUTHORIZED WITHDRAWAL'))  return { tag: 'ANOMALY',      kind: 'UNAUTHORIZED_WITHDRAWAL' };
    if (m.includes('AUTHORIZED WITHDRAWAL'))    return { tag: 'AUTHORIZED',   kind: 'AUTHORIZED_WITHDRAWAL' };
    if (m.includes('SKU PICKUP'))               return { tag: 'ANOMALY',      kind: 'SKU_PICKUP_REMOVAL' };
    if (m.includes('WEIGHT ANOMALY'))           return { tag: 'ANOMALY',      kind: 'WEIGHT_ANOMALY' };
    if (m.includes('LIMIT EXCEEDED'))           return { tag: 'ANOMALY',      kind: 'LIMIT_EXCEEDED' };
    if (m.includes('UNEXPECTED LOAD'))          return { tag: 'ANOMALY',      kind: 'UNEXPECTED_LOAD_ADDED' };
    if (m.includes('SUSPICIOUS'))               return { tag: 'SUSPICIOUS',   kind: 'NO_IR_WITHDRAWAL' };
    return { tag: 'AUTHORIZED', kind: 'AUTHORIZED_WITHDRAWAL' };
  }

  // Security breaches, load tampering, and hardware faults
  if (upper === 'ANOMALY') {
    if (m.includes('UNAUTHORIZED USER RFID') || m.includes('UNAUTHORIZED RFID'))
                                                return { tag: 'ANOMALY',      kind: 'UNAUTHORIZED_RFID' };
    if (m.includes('UNEXPECTED LOAD ON TILE'))  return { tag: 'ANOMALY',      kind: 'HAND_PRESS_DETECTED' };
    if (m.includes('UNEXPECTED LOAD'))          return { tag: 'ANOMALY',      kind: 'UNEXPECTED_LOAD_ADDED' };
    if (m.includes('SKU PICKUP'))               return { tag: 'ANOMALY',      kind: 'SKU_PICKUP_REMOVAL' };
    if (m.includes('UNAUTHORIZED WITHDRAWAL'))  return { tag: 'ANOMALY',      kind: 'UNAUTHORIZED_WITHDRAWAL' };
    if (m.includes('LIMIT EXCEEDED'))           return { tag: 'ANOMALY',      kind: 'LIMIT_EXCEEDED' };
    if (m.includes('WEIGHT ANOMALY'))           return { tag: 'ANOMALY',      kind: 'WEIGHT_ANOMALY' };
    if (m.includes('SKU/CONTAINER NOT') || (m.includes('WRONG') && m.includes('SKU')))
                                                return { tag: 'ANOMALY',      kind: 'SKU_MISSING_FROZEN' };
    if (m.includes('OUT OF RANGE') || m.includes('ENVIRONMENT') || m.includes('THRESHOLD'))
                                                return { tag: 'SENSOR_ALERT', kind: 'ENV_LIMIT_BREACH' };
    if (m.includes('WEIGHT DECREASE DETECTED WITHOUT'))
                                                return null; // preliminary notice; commitChange() logs final event
    if (m.includes('HX711') || m.includes('SCALE'))
                                                return { tag: 'SENSOR_ALERT', kind: 'SENSOR_ALERT_SCALE' };
    if (m.includes('BMP180'))                   return { tag: 'SENSOR_ALERT', kind: 'SENSOR_ALERT_BMP180' };
    if (m.includes('CAM') || m.includes('CAMERA') || m.includes('ESP32-CAM'))
                                                return { tag: 'SENSOR_ALERT', kind: 'SENSOR_ALERT_CAMERA' };
    if (m.includes('TELEGRAM'))                 return { tag: 'SENSOR_ALERT', kind: 'SENSOR_ALERT_TELEGRAM' };
    return { tag: 'ANOMALY', kind: 'ANOMALY_DETECTED' };
  }

  // Behavioral anomalies (loitering or zero-weight item swaps)
  if (upper === 'SUSPICIOUS') {
    if (m.includes('OUTSIDE') || m.includes('LOITERING'))
                                                return { tag: 'SUSPICIOUS',   kind: 'IDLE_IR_TRIGGER' };
    if (m.includes('POSSIBLE ITEM SWAP') || m.includes('ITEM SWAP'))
                                                return { tag: 'SUSPICIOUS',   kind: 'POSSIBLE_ITEM_SWAP' };
    if (m.includes('NO IR'))                    return { tag: 'SUSPICIOUS',   kind: 'NO_IR_WITHDRAWAL' };
    return { tag: 'SUSPICIOUS', kind: 'SUSPICIOUS_REMOVAL' };
  }

  if (upper === 'IR') {
    if (m.includes('OUTSIDE') || m.includes('LOITERING'))
                                                return { tag: 'SUSPICIOUS',   kind: 'IDLE_IR_TRIGGER' };
    return null;
  }

  if (upper === 'ACCESS') {
    if (m.includes('DENIED') || m.includes('UNAUTHORIZED'))
                                                return { tag: 'ANOMALY',      kind: 'UNAUTHORIZED_RFID' };
    return null;
  }

  if (upper === 'INFO') {
    if (m.includes('TILE EMPTY'))               return { tag: 'SENSOR_ALERT', kind: 'TILE_EMPTY' };
    if (m.includes('SETUP RESET (RESTOCK)'))    return { tag: 'INTERNAL',     kind: 'RESTOCK_ARMED' };
    if (m.includes('SETUP RESET'))              return { tag: 'INTERNAL',     kind: 'RESTOCK_CLEARED' };
    if (m.includes('MONITORING STARTED'))       return { tag: 'INTERNAL',     kind: 'MONITORING_STARTED' };
    return null;
  }

  return null; // ignore routine diagnostics (CTRL, ENV, CAM, SKU)
}

// Parse user UID from log message (supports space-separated RFID UIDs like "13 6B 9B FA")
function extractUid(msg) {
  const m1 = msg.match(/user=([^|]+)/i);
  if (m1) {
    const val = m1[1].trim();
    if (val && val.toLowerCase() !== 'none') return val;
  }
  const m2 = msg.match(/User:\s*([^|\n]+)/i);
  if (m2) {
    const val = m2[1].trim();
    if (val && !val.toLowerCase().startsWith('none')) return val;
  }
  const m3 = msg.match(/RFID attempt:\s*(.+)$/i);
  if (m3) {
    const val = m3[1].trim();
    if (val) return val;
  }
  return null;
}

// Parse qty from log message  qty=N
function extractQty(msg) {
  const m = msg.match(/qty=(\d+)/i);
  return m ? parseInt(m[1], 10) : 0;
}

// Parse IR from log message  IR=YES/NO
function extractIr(msg) {
  const m = msg.match(/IR=(YES|NO)/i);
  return m ? (m[1].toUpperCase() === 'YES' ? 1 : 0) : 0;
}

// Build a stable dedup key from a log entry
function logKey(entry) {
  return `${entry.t}|${entry.type}|${entry.msg}`;
}

// ── Prepared statements ──────────────────────────────────
const insertEvent = db.prepare(`
  INSERT INTO events (timestamp, tag, event_kind, user_uid, ir_broken, qty_changed, stock_after, temp_c, photo_proof)
  VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
`);

// Backfills photo proof onto up to 3 recent unlinked alerts within a 15s capture window
const attachPhotoToRecentEvents = db.prepare(`
  UPDATE events
  SET photo_proof = ?
  WHERE event_id IN (
    SELECT event_id FROM events
    WHERE tag IN ('ANOMALY', 'SUSPICIOUS')
      AND photo_proof IS NULL
      AND timestamp >= ?
    ORDER BY event_id DESC
    LIMIT 3
  )
`);

// Direct photo binding by event_id (used after delayed capture finishes)
const updateEventPhoto = db.prepare(`
  UPDATE events
  SET photo_proof = ?
  WHERE event_id = ?
`);

const insertTelemetry = db.prepare(`
  INSERT INTO telemetry (timestamp, tile_state, weight_g, stock_count, temp_c, pressure_hpa)
  VALUES (?, ?, ?, ?, ?, ?)
`);

// Direct probe of dynamically auto-linked ESP32-CAM (200 = has image, 404 = alive but no image yet)
async function probeCameraDirect(cameraIp) {
  if (!cameraIp) {
    cameraDirectOk = false;
    return { reachable: false, hasImage: false };
  }
  try {
    const res = await axios.get(`http://${cameraIp}/latest`, {
      timeout: 1800,
      responseType: 'arraybuffer',
      validateStatus: (st) => st === 200 || st === 404
    });
    cameraDirectOk = true;
    cameraLastSeen = new Date().toISOString();
    if (res.status === 200 && res.data && res.data.byteLength > 100 && !live.latestPhotoUrl) {
      const ts = Date.now();
      const filename = `EVT_SYNC_${ts}.jpg`;
      fs.writeFileSync(path.join(UPLOADS, filename), Buffer.from(res.data));
      live.latestPhotoUrl = `/images/${filename}`;
      console.log(`[CAM] Synced existing latest image: ${filename}`);
    }
    return { reachable: true, hasImage: res.status === 200 };
  } catch {
    cameraDirectOk = false;
    return { reachable: false, hasImage: false };
  }
}

// Trigger capture directly on dynamically discovered ESP32-CAM + download /latest
async function triggerDirectCameraCapture(cameraIp, backfillEvents = true) {
  if (!cameraIp) return { ok: false, message: 'ESP32-CAM has not auto-linked with ESP32 yet' };
  try {
    const trig = await axios.get(`http://${cameraIp}/capture-trigger`, { timeout: 5000 });
    const bodyText = String(trig.data || '').trim();
    if (!bodyText.includes('IMAGE CAPTURED')) {
      return { ok: false, message: `Unexpected camera response: ${bodyText}` };
    }
    cameraDirectOk = true;
    cameraLastSeen = new Date().toISOString();
    directPhotoSeq++;
    const label = `DIRECT_${directPhotoSeq}`;
    const url = await downloadPhoto(cameraIp, label, backfillEvents);
    if (!url) return { ok: false, message: 'Camera triggered, but downloading /latest failed' };
    return { ok: true, url, message: `Photo captured from ${cameraIp}!` };
  } catch (err) {
    cameraDirectOk = false;
    return { ok: false, message: `Camera unreachable at ${cameraIp}: ${err.message}` };
  }
}

function computeCameraState(espOnline, camIp) {
  if (!camIp) return 'UNLINKED';
  if (espOnline) return 'ONLINE';
  if (cameraDirectOk) return 'DIRECT_ONLY';
  return 'OFFLINE';
}

// ── Poll ESP32 ───────────────────────────────────────────
async function pollESP32() {
  if (isPolling) return;
  isPolling = true;
  try {
    // 1. Fetch /api/status and validate it is a genuine Smart Tile JSON payload
    const statusRes = await axios.get(`${ESP}/api/status`, { timeout: 2000 });
    const s = statusRes.data;
    if (!s || typeof s !== 'object' || s.ok !== true || !('state' in s)) {
      throw new Error('Invalid /api/status payload');
    }

    const espUptime = parseInt(s.uptime, 10);
    if (!Number.isNaN(espUptime) && lastEspUptime > 0 && espUptime < lastEspUptime) {
      // ESP32 rebooted -> clear seenLogKeys so restarted +MM:SS log stamps don't collide
      seenLogKeys.clear();
      pendingRestock = false;
    }
    if (!Number.isNaN(espUptime)) lastEspUptime = espUptime;

    const stateMap = {
      'MONITORING': 'MONITORING',
      'TILE FROZEN': 'TILE FROZEN',
      'TILE EMPTY': 'TILE EMPTY',
      'VERIFYING SKU': 'SETUP',
      'RECALCULATING': 'MONITORING',
      'WAITING FOR SKU': 'SETUP',
      'WAITING FOR TARE': 'SETUP',
      'WAITING FOR UNIT WEIGHT': 'SETUP',
      'WAITING FOR INVENTORY': 'SETUP',
      'READY TO MONITOR': 'SETUP'
    };

    // Camera IP is strictly dynamic — always read live from ESP32 auto-registration
    const dynamicCamIp = normalizeCameraHost(s.cameraIp || '');
    if (dynamicCamIp !== live.cameraIp) {
      lastCamProbeAt = 0; // IP changed or just auto-linked -> probe immediately
      cameraDirectOk = false;
    }

    const espCamOnline = !!s.cameraOnline;
    if (espCamOnline && dynamicCamIp) {
      cameraLastSeen = new Date().toISOString();
    }

    const nowMs = Date.now();
    if (dynamicCamIp && (nowMs - lastCamProbeAt >= 6000 || lastCamProbeAt === 0)) {
      lastCamProbeAt = nowMs;
      await probeCameraDirect(dynamicCamIp);
    }

    const camStatus = computeCameraState(espCamOnline, dynamicCamIp);

    live.connected    = true;
    live.state        = stateMap[s.state] || s.state || 'OFFLINE';
    live.weight       = parseFloat(s.weight) || 0;
    live.inventory    = parseInt(s.inventory, 10) || 0;
    live.temp         = parseFloat(s.temp) || 0;
    live.pressure     = parseFloat(s.pressure) || 0;
    live.ir           = s.ir || 'CLEAR';
    live.cameraIp     = dynamicCamIp;
    live.cameraOnline = espCamOnline || cameraDirectOk;
    live.photoCount   = Math.max(parseInt(s.photoCount, 10) || 0, directPhotoSeq);
    live.updatedAt    = new Date().toISOString();

    const rm = (s.rfidMode || 'OFF').toUpperCase();
    if (rm.includes('USER'))      live.rfidMode = 'USER';
    else if (rm.includes('SKU'))  live.rfidMode = 'SKU';
    else                          live.rfidMode = 'OFF';

    const pressMin = parseFloat(s.pressMin);
    const pressMax = parseFloat(s.pressMax);

    live.hardware = {
      espUrl: ESP,
      rawState: s.state || 'OFFLINE',
      stateCode: s.stateCode ?? -1,
      setup: !!s.setup,
      busy: !!s.busy,
      message: s.message || '',
      stable: !!s.stable,
      hx711Ok: !!s.hx711Ok,
      bmpOk: !!s.bmpOk,
      skuValid: !!s.skuValid,
      skuMessage: s.skuMessage || '',
      skuUid: s.skuUid || '',
      tared: !!s.tared,
      zeroNoise: parseFloat(s.zeroNoise) || 0,
      unitSet: !!s.unitSet,
      unit: parseFloat(s.unit) || 0,
      inventorySet: !!s.inventorySet,
      initialCount: parseInt(s.initialCount, 10) || 0,
      baseline: parseFloat(s.baseline) || 0,
      envSet: !!s.envSet,
      tempEnabled: !!s.tempEnabled,
      tempMin: parseFloat(s.tempMin) || 15,
      tempMax: parseFloat(s.tempMax) || 40,
      pressEnabled: !!s.pressEnabled,
      pressMin: (pressMin > 0 && pressMax > pressMin) ? pressMin : 980,
      pressMax: (pressMin > 0 && pressMax > pressMin) ? pressMax : 1050,
      tempAlert: !!s.tempAlert,
      pressAlert: !!s.pressAlert,
      sessionActive: !!s.sessionActive,
      sessionUser: s.sessionUser || '',
      lastUser: s.lastUser || '',
      sessionRemaining: parseFloat(s.sessionRemaining) || 0,
      sessionRemoved: parseInt(s.sessionRemoved, 10) || 0,
      sessionLimit: parseInt(s.sessionLimit, 10) || 2,
      sessionBeams: parseInt(s.sessionBeams, 10) || 0,
      lastTransaction: s.lastTransaction || 'NO TRANSACTION YET',
      cameraIp: dynamicCamIp,
      cameraEspOnline: espCamOnline,
      cameraDirectOk,
      cameraStatus: camStatus,
      cameraText: s.cameraText || (dynamicCamIp ? `CAMERA ${camStatus} (${dynamicCamIp})` : 'WAITING FOR ESP32-CAM AUTO-LINK...'),
      cameraLastSeen,
      photoCount: live.photoCount,
      tgStatus: s.tgStatus || 'READY',
      wifiIp: s.wifiIp || '',
      wifiRssi: parseInt(s.wifiRssi, 10) || 0,
      canTare: !!s.canTare,
      canUnit: !!s.canUnit,
      canInventory: !!s.canInventory,
      canEnv: !!s.canEnv,
      canStart: !!s.canStart,
      canReset: !!s.canReset,
      canRestock: !!s.canRestock
    };

    const evtName = s.lastEvent || 'NONE';
    if (evtName !== live.lastEvent.name) {
      live.lastEvent = {
        name: evtName,
        timestamp: new Date().toISOString()
      };
    }

    // 2. Photo download whenever ESP32 photoCount increases
    const espPhotoCount = parseInt(s.photoCount, 10) || 0;
    let freshPhotoUrl = null;
    if (lastPhotoCount === -1) {
      lastPhotoCount = espPhotoCount;
      if (espPhotoCount > 0 && dynamicCamIp) {
        await downloadPhoto(dynamicCamIp, espPhotoCount, false);
      }
    } else if (espPhotoCount < lastPhotoCount) {
      lastPhotoCount = espPhotoCount;
    } else if (espPhotoCount > lastPhotoCount && dynamicCamIp) {
      lastPhotoCount = espPhotoCount;
      freshPhotoUrl = await downloadPhoto(dynamicCamIp, espPhotoCount, true);
    }

    // 3. Fetch /api/logs and ingest new events
    try {
      const logsRes = await axios.get(`${ESP}/api/logs`, { timeout: 2000 });
      const logs = logsRes.data;
      if (Array.isArray(logs)) {
        // Seed ring buffer on first poll so server restarts don't duplicate historical ESP32 logs
        if (!logsSeeded) {
          for (const entry of logs) {
            seenLogKeys.add(logKey(entry));
          }
          logsSeeded = true;
        } else {
          let fallbackCaptureNeeded = false;

          for (let i = logs.length - 1; i >= 0; i--) {
            const entry = logs[i];
            const key = logKey(entry);
            if (seenLogKeys.has(key)) continue;
            seenLogKeys.add(key);

            const cls = classifyLog(entry.type, entry.msg);
            if (!cls) continue;

            // Track Restock -> Monitoring transition so restocks record as real ITEM_RESTOCK events
            if (cls.tag === 'INTERNAL') {
              if (cls.kind === 'RESTOCK_ARMED')   { pendingRestock = true;  continue; }
              if (cls.kind === 'RESTOCK_CLEARED') { pendingRestock = false; continue; }
              if (cls.kind === 'MONITORING_STARTED') {
                if (!pendingRestock) continue;
                pendingRestock = false;
                const sm = entry.msg.match(/stock\s+(\d+)/i);
                const restockQty = sm ? parseInt(sm[1], 10) : live.inventory;
                const ts = new Date().toISOString();
                try {
                  insertEvent.run(ts, 'AUTHORIZED', 'ITEM_RESTOCK', live.hardware.skuUid || null, 0, restockQty, restockQty, live.temp, null);
                  live.lastEvent = { name: 'ITEM_RESTOCK', timestamp: ts };
                } catch (e) {
                  console.error('[DB] Restock event insert error:', e.message);
                }
              }
              continue;
            }

            if (cls.kind === 'SENSOR_ALERT_CAMERA') {
              if (entry.msg.toUpperCase().includes('UNREACHABLE DURING EVIDENCE CAPTURE')) {
                fallbackCaptureNeeded = true;
              }
              if (nowMs - lastCamAlertAt < 120000 || cameraDirectOk) {
                continue;
              }
              lastCamAlertAt = nowMs;
            }

            // Idle IR breaches happen outside any RFID session (no user), and both IR/swap carry 0 net unit delta
            let uid = extractUid(entry.msg);
            if (cls.kind === 'IDLE_IR_TRIGGER') {
              uid = null;
            }
            const qty = extractQty(entry.msg);
            const ir  = (cls.kind === 'IDLE_IR_TRIGGER' || cls.kind === 'POSSIBLE_ITEM_SWAP') ? 1 : extractIr(entry.msg);

            let photo = null;
            if ((cls.tag === 'ANOMALY' || cls.tag === 'SUSPICIOUS') && freshPhotoUrl) {
              photo = freshPhotoUrl;
            }

            let stockAfter = live.inventory;
            const sm = entry.msg.match(/stock=(\d+)/i);
            if (sm) stockAfter = parseInt(sm[1], 10);

            let qtyChanged = (cls.kind === 'IDLE_IR_TRIGGER' || cls.kind === 'POSSIBLE_ITEM_SWAP') ? 0 : qty;
            if (
              cls.kind.includes('WITHDRAWAL') ||
              cls.kind.includes('REMOVAL') ||
              cls.kind.includes('PICKUP') ||
              cls.kind === 'WEIGHT_ANOMALY' ||
              cls.kind === 'LIMIT_EXCEEDED'
            ) {
              qtyChanged = -Math.abs(qty);
            }

            const ts = new Date().toISOString();
            try {
              const info = insertEvent.run(ts, cls.tag, cls.kind, uid, ir, qtyChanged, stockAfter, live.temp, photo);
              live.lastEvent = {
                name: s.lastEvent || cls.kind,
                timestamp: ts
              };

              // Firmware fires ESP32-CAM asynchronously; fetch the fresh frame after ~1.8s
              if (cls.kind === 'IDLE_IR_TRIGGER' || cls.kind === 'POSSIBLE_ITEM_SWAP') {
                const targetCamIp = dynamicCamIp || live.cameraIp;
                if (targetCamIp) {
                  scheduleEventPhotoDownload(info.lastInsertRowid, targetCamIp, 1800);
                }
              }
            } catch (e) {
              console.error('[DB] Event insert error:', e.message);
            }
          }

          if (fallbackCaptureNeeded && dynamicCamIp && !freshPhotoUrl) {
            await triggerDirectCameraCapture(dynamicCamIp, true);
          }
        }
      }
    } catch {
      // Logs endpoint failed — not critical
    }

    // 4. Telemetry insertion on first connected poll and every 60 seconds while connected
    if (lastTelemetryAt === 0 || nowMs - lastTelemetryAt >= 60000) {
      lastTelemetryAt = nowMs;
      try {
        insertTelemetry.run(
          new Date(nowMs).toISOString(),
          live.state,
          live.weight,
          live.inventory,
          live.temp,
          live.pressure
        );
      } catch (e) {
        console.error('[DB] Telemetry insert error:', e.message);
      }
    }

  } catch {
    // ESP32 unreachable — clear stale dynamic camera IP until ESP32 reconnects
    live.connected = false;
    live.state = 'OFFLINE';
    live.cameraIp = '';
    live.cameraOnline = false;
    cameraDirectOk = false;

    live.hardware.rawState = 'OFFLINE';
    live.hardware.message = `ESP32 unreachable at ${ESP}`;
    live.hardware.cameraIp = '';
    live.hardware.cameraEspOnline = false;
    live.hardware.cameraDirectOk = false;
    live.hardware.cameraStatus = 'UNLINKED';
    live.hardware.cameraText = 'ESP32 offline — waiting for dynamic camera link';
    live.hardware.canTare = false;
    live.hardware.canUnit = false;
    live.hardware.canInventory = false;
    live.hardware.canEnv = false;
    live.hardware.canStart = false;
    live.hardware.canReset = false;
    live.hardware.canRestock = false;
  } finally {
    isPolling = false;
  }
}

// Shared JPEG fetcher for ESP32-CAM /latest; updates live preview & direct status
async function saveLatestCameraFrame(cameraIp, fileLabel) {
  const res = await axios.get(`http://${cameraIp}/latest`, { timeout: 5000, responseType: 'arraybuffer' });
  if (res.status !== 200 || !res.data || res.data.byteLength <= 100) return null;

  const ts = Date.now();
  const filename = `EVT_${fileLabel}_${ts}.jpg`;
  fs.writeFileSync(path.join(UPLOADS, filename), Buffer.from(res.data));

  const publicUrl = `/images/${filename}`;
  live.latestPhotoUrl = publicUrl;
  cameraDirectOk = true;
  cameraLastSeen = new Date().toISOString();
  return { publicUrl, filename, ts };
}

// Delayed non-blocking photo grab: ESP32-CAM needs ~1.5s to snap & flush JPEG to /latest
function scheduleEventPhotoDownload(eventId, cameraIp, delayMs = 1800) {
  if (!cameraIp) return;
  setTimeout(async () => {
    try {
      const saved = await saveLatestCameraFrame(cameraIp, eventId);
      if (saved) {
        updateEventPhoto.run(saved.publicUrl, eventId);
        console.log(`[CAM] Attached delayed photo proof to event #${eventId}: ${saved.filename}`);
      }
    } catch (err) {
      console.warn(`[CAM] Delayed photo fetch for event #${eventId} failed: ${err.message}`);
    }
  }, delayMs);
}

// ── Download photo from ESP32-CAM ────────────────────────
async function downloadPhoto(cameraIp, photoCount, backfillEvents = true) {
  try {
    const saved = await saveLatestCameraFrame(cameraIp, photoCount);
    if (!saved) return null;
    console.log(`[CAM] Saved photo: ${saved.filename}`);

    if (backfillEvents) {
      const windowStart = new Date(saved.ts - 15000).toISOString();
      attachPhotoToRecentEvents.run(saved.publicUrl, windowStart);
    }
    return saved.publicUrl;
  } catch (err) {
    console.error('[CAM] Photo download failed:', err.message);
    return null;
  }
}

// ── Start poller: 1 second interval ─────────────────────
setInterval(pollESP32, 1000);
pollESP32();

setInterval(() => {
  if (seenLogKeys.size > 500) {
    const arr = [...seenLogKeys];
    seenLogKeys = new Set(arr.slice(arr.length - 200));
  }
}, 60000);

// ═════════════════════════════════════════════════════════
// REST API
// ═════════════════════════════════════════════════════════

// ── GET /api/live ────────────────────────────────────────
app.get('/api/live', (req, res) => {
  res.json({
    connected:      live.connected,
    state:          live.state,
    weight:         live.weight,
    inventory:      live.inventory,
    temp:           live.temp,
    pressure:       live.pressure,
    ir:             live.ir,
    rfidMode:       live.rfidMode,
    cameraOnline:   live.cameraOnline,
    lastEvent:      live.lastEvent,
    latestPhotoUrl: live.latestPhotoUrl,
    updatedAt:      live.updatedAt,
    hardware:       live.hardware
  });
});

// ── GET /api/events ──────────────────────────────────────
app.get('/api/events', (req, res) => {
  const tag   = (req.query.tag || 'ALL').toUpperCase();
  const limit = Math.min(parseInt(req.query.limit, 10) || 100, 500);

  let sql = 'SELECT * FROM events';
  const params = [];

  if (tag !== 'ALL') {
    sql += ' WHERE tag = ?';
    params.push(tag);
  }

  sql += ' ORDER BY timestamp DESC, event_id DESC LIMIT ?';
  params.push(limit);

  try {
    const rows = db.prepare(sql).all(...params);
    res.json(rows);
  } catch (e) {
    res.status(500).json({ error: e.message });
  }
});

function getSinceIso(period) {
  const days = { day: 1, week: 7, month: 30 }[(period || 'day').toLowerCase()] || 1;
  return new Date(Date.now() - days * 86400000).toISOString();
}

// ── GET /api/telemetry ───────────────────────────────────
app.get('/api/telemetry', (req, res) => {
  const since = getSinceIso(req.query.range);

  try {
    const rows = db.prepare(`
      SELECT * FROM telemetry
      WHERE timestamp >= ?
      ORDER BY timestamp ASC
    `).all(since);
    res.json(rows);
  } catch (e) {
    res.status(500).json({ error: e.message });
  }
});

// ── GET /api/reports ─────────────────────────────────────
app.get('/api/reports', (req, res) => {
  const since = getSinceIso(req.query.period);

  try {
    // Prefer MONITORING-phase rows so initial zeroed SETUP state doesn't skew opening/closing stock
    const firstMon = db.prepare(`
      SELECT stock_count FROM telemetry
      WHERE timestamp >= ? AND tile_state != 'SETUP'
      ORDER BY timestamp ASC LIMIT 1
    `).get(since);
    const firstAny = db.prepare(`
      SELECT stock_count FROM telemetry
      WHERE timestamp >= ?
      ORDER BY timestamp ASC LIMIT 1
    `).get(since);
    const first = firstMon || firstAny;

    const lastMon = db.prepare(`
      SELECT stock_count FROM telemetry
      WHERE timestamp >= ? AND tile_state != 'SETUP'
      ORDER BY timestamp DESC LIMIT 1
    `).get(since);
    const lastAny = db.prepare(`
      SELECT stock_count FROM telemetry
      WHERE timestamp >= ?
      ORDER BY timestamp DESC LIMIT 1
    `).get(since);
    const last = lastMon || lastAny;

    const authRow = db.prepare(`
      SELECT COALESCE(SUM(ABS(qty_changed)), 0) AS total
      FROM events WHERE timestamp >= ? AND tag = 'AUTHORIZED' AND qty_changed < 0
    `).get(since);

    const shrinkRow = db.prepare(`
      SELECT COALESCE(SUM(ABS(qty_changed)), 0) AS total
      FROM events WHERE timestamp >= ? AND tag IN ('ANOMALY', 'SUSPICIOUS') AND qty_changed < 0
    `).get(since);

    const anomalyRow = db.prepare(`
      SELECT COUNT(*) AS total FROM events WHERE timestamp >= ? AND tag IN ('ANOMALY', 'SUSPICIOUS')
    `).get(since);

    const tempRow = db.prepare(`
      SELECT MIN(temp_c) AS minTemp, MAX(temp_c) AS maxTemp
      FROM telemetry WHERE timestamp >= ?
    `).get(since);

    res.json({
      openingStock:   first ? first.stock_count : 0,
      closingStock:   last  ? last.stock_count  : 0,
      authorizedQty:  authRow.total,
      shrinkageQty:   shrinkRow.total,
      totalAnomalies: anomalyRow.total,
      minTemp:        tempRow ? tempRow.minTemp : null,
      maxTemp:        tempRow ? tempRow.maxTemp : null
    });
  } catch (e) {
    res.status(500).json({ error: e.message });
  }
});

function toLocalDateStr(ts) {
  const d = ts instanceof Date ? ts : new Date(ts);
  if (Number.isNaN(d.getTime())) return '';
  return `${d.getFullYear()}-${String(d.getMonth() + 1).padStart(2, '0')}-${String(d.getDate()).padStart(2, '0')}`;
}

// ── GET /api/reports/daily ───────────────────────────────
app.get('/api/reports/daily', (req, res) => {
  const todayStr = toLocalDateStr(new Date());
  const dateStr = (req.query.date || todayStr).slice(0, 10);

  // Query +/- 1 day in SQLite, then filter by local date so both UTC (...Z) hardware timestamps and local ISO timestamps match
  const baseDate = new Date(`${dateStr}T12:00:00`);
  const prevStr = toLocalDateStr(new Date(baseDate.getTime() - 86400000));
  const nextStr = toLocalDateStr(new Date(baseDate.getTime() + 86400000));

  try {
    const candidates = db.prepare(`
      SELECT * FROM events
      WHERE timestamp >= ? AND timestamp <= ?
      ORDER BY timestamp ASC, event_id ASC
    `).all(`${prevStr}T00:00:00`, `${nextStr}T23:59:59.999Z`);

    const events = candidates.filter(e => toLocalDateStr(e.timestamp) === dateStr);

    // Events store discrete unit deltas; multiply by calibrated unit weight (50g nominal fallback if offline)
    const unitG = live.hardware?.unit || 50.0;

    let unitsRemoved = 0;
    let restockCount = 0;
    let restockUnits = 0;
    let authorizedCount = 0;
    let unauthorizedCount = 0;
    let suspiciousCount = 0;
    let anomalyCount = 0;
    let sensorAlertCount = 0;

    for (const e of events) {
      const q = e.qty_changed || 0;
      const tag = (e.tag || '').toUpperCase();
      const kind = (e.event_kind || '').toUpperCase();

      if (q < 0) {
        unitsRemoved += Math.abs(q);
      } else if (q > 0 || kind.includes('RESTOCK')) {
        restockCount++;
        restockUnits += q;
      }

      if (tag === 'AUTHORIZED') authorizedCount++;
      if (tag === 'SUSPICIOUS') suspiciousCount++;
      if (tag === 'ANOMALY') anomalyCount++;
      if (tag === 'SENSOR_ALERT') sensorAlertCount++;

      if (
        kind.includes('UNAUTHORIZED') ||
        kind === 'SKU_PICKUP_REMOVAL' ||
        kind === 'LIMIT_EXCEEDED' ||
        kind === 'NO_IR_WITHDRAWAL' ||
        (tag === 'ANOMALY' && q < 0)
      ) {
        unauthorizedCount++;
      }
    }

    const weightRemovedG = parseFloat((unitsRemoved * unitG).toFixed(1));
    const restockWeightG = parseFloat((restockUnits * unitG).toFixed(1));

    res.json({
      date: dateStr,
      totalTransactions: events.length,
      unitsRemoved,
      weightRemovedG,
      restockCount,
      restockUnits,
      restockWeightG,
      authorizedCount,
      unauthorizedCount,
      suspiciousCount,
      anomalyCount,
      sensorAlertCount,
      totalAlerts: suspiciousCount + anomalyCount + sensorAlertCount,
      events
    });
  } catch (e) {
    res.status(500).json({ error: e.message });
  }
});

// ── POST /api/control/target ─────────────────────────────
app.post('/api/control/target', (req, res) => {
  let url = (req.body?.url || req.query?.url || '').trim().replace(/\/+$/, '');
  if (!url) {
    return res.status(400).json({ ok: false, message: 'Provide a valid ESP32 URL or IP (e.g. http://192.168.43.100)' });
  }
  if (!/^https?:\/\//i.test(url)) url = `http://${url}`;

  ESP = url;
  live.hardware.espUrl = ESP;
  live.cameraIp = '';
  live.hardware.cameraIp = '';
  lastPhotoCount = -1;
  lastCamProbeAt = 0;
  cameraDirectOk = false;
  logsSeeded = false;
  lastEspUptime = -1;
  pendingRestock = false;
  seenLogKeys.clear();
  saveEnvSetting('ESP32_URL', ESP);
  pollESP32();

  res.json({ ok: true, message: `ESP32 target updated to ${ESP}`, espUrl: ESP });
});

// ── POST /api/control/camera-test (ESP32 + Dynamic Direct Fallback) ──
app.post('/api/control/camera-test', async (req, res) => {
  const dynamicCamIp = live.cameraIp;
  const beforeUrl = live.latestPhotoUrl;
  let espCountBefore = Math.max(0, lastPhotoCount);

  if (!live.connected) {
    return res.status(502).json({
      ok: false,
      message: 'Main ESP32 is offline — cannot auto-discover camera IP yet.'
    });
  }

  // 1. Trigger via main ESP32 first
  try {
    const stBefore = await axios.get(`${ESP}/api/status`, { timeout: 1500 });
    espCountBefore = parseInt(stBefore.data?.photoCount, 10) || 0;
  } catch { /* ignore */ }

  try {
    await axios.post(`${ESP}/api/camera/test`, null, { timeout: 3000 });
    for (let attempt = 0; attempt < 7; attempt++) {
      await new Promise(r => setTimeout(r, 320));
      try {
        const stAfter = await axios.get(`${ESP}/api/status`, { timeout: 1500 });
        const cntAfter = parseInt(stAfter.data?.photoCount, 10) || 0;
        const camIpAfter = normalizeCameraHost(stAfter.data?.cameraIp || dynamicCamIp);
        if (cntAfter > espCountBefore && camIpAfter) {
          lastPhotoCount = cntAfter;
          const savedUrl = await downloadPhoto(camIpAfter, cntAfter, false);
          if (savedUrl) {
            return res.json({ ok: true, url: savedUrl, message: `Camera photo #${cntAfter} captured (${camIpAfter})!` });
          }
        }
      } catch { /* keep polling briefly */ }
    }
  } catch {
    // ESP32 timed out or reported camera offline — fall through to dynamic direct capture
  }

  // 2. Fallback: capture directly from the auto-discovered dynamic camera IP
  const camHost = live.cameraIp || dynamicCamIp;
  if (camHost) {
    const direct = await triggerDirectCameraCapture(camHost, false);
    if (direct.ok) {
      live.cameraOnline = true;
      live.hardware.cameraDirectOk = true;
      live.hardware.cameraStatus = computeCameraState(live.hardware.cameraEspOnline, camHost);
      return res.json(direct);
    }
    return res.status(502).json({ ok: false, message: direct.message });
  }

  if (live.latestPhotoUrl && live.latestPhotoUrl !== beforeUrl) {
    return res.json({ ok: true, url: live.latestPhotoUrl, message: 'Camera photo captured!' });
  }
  return res.status(502).json({
    ok: false,
    message: 'ESP32-CAM has not auto-linked yet. Power on camera and wait ~5 seconds.'
  });
});

// ── POST /api/control/environment ────────────────────────
app.post('/api/control/environment', async (req, res) => {
  const { minTemp, maxTemp, minPress, maxPress, tempEnabled, pressureEnabled } = req.query;
  try {
    const tEn = tempEnabled !== undefined ? tempEnabled : '1';
    const pEn = pressureEnabled !== undefined ? pressureEnabled : '1';
    const params = new URLSearchParams({
      tempEnabled:     tEn,
      minTemp:         (minTemp  !== undefined && minTemp  !== '') ? minTemp  : '15',
      maxTemp:         (maxTemp  !== undefined && maxTemp  !== '') ? maxTemp  : '40',
      pressureEnabled: pEn,
      minPressure:     (minPress !== undefined && minPress !== '') ? minPress : '980',
      maxPressure:     (maxPress !== undefined && maxPress !== '') ? maxPress : '1050'
    });
    const r = await axios.post(`${ESP}/api/environment?${params}`, null, { timeout: 3000 });
    res.json({ ok: true, message: r.data?.msg || 'Environment limits saved' });
  } catch (err) {
    const status = err.response?.status || 502;
    const msg = err.response?.data?.msg || err.message;
    res.status(status).json({ ok: false, message: `ESP32 error: ${msg}` });
  }
});

// ── POST /api/control/:action ────────────────────────────
const ACTION_MAP = {
  'tare':          '/api/tare',
  'unit':          '/api/unit',
  'inventory':     '/api/inventory',
  'start':         '/api/start',
  'restock':       '/api/restock',
  'reset':         '/api/reset',
  'telegram-test': '/api/telegram/test'
};

app.post('/api/control/:action', async (req, res) => {
  const action  = req.params.action;
  const espPath = ACTION_MAP[action];

  if (!espPath) {
    return res.status(400).json({ ok: false, message: `Unknown action: ${action}` });
  }

  try {
    const r = await axios.post(`${ESP}${espPath}`, null, { timeout: 5000 });
    const body = r.data || {};
    res.json({ ok: body.ok !== false, message: body.msg || `${action} executed` });
  } catch (err) {
    const status = err.response?.status || 502;
    const msg = err.response?.data?.msg || err.message;
    res.status(status).json({ ok: false, message: `${action}: ${msg}` });
  }
});

// ── POST /api/ml/run ─────────────────────────────────────
app.post('/api/ml/run', (req, res) => {
  const scriptPath = path.join(__dirname, 'ml', 'detect_anomalies.py');

  if (!fs.existsSync(scriptPath)) {
    return res.json({
      total: 0,
      outliers: 0,
      highScore: '—',
      results: [],
      message: 'ML script not found. Create ml/detect_anomalies.py to enable Isolation Forest.'
    });
  }

  const pythonBin = process.env.PYTHON_BIN || 'python';
  execFile(
    pythonBin,
    [scriptPath],
    {
      timeout: 30000,
      cwd: __dirname,
      env: { ...process.env, PYTHONIOENCODING: 'utf-8' }
    },
    (err, stdout, stderr) => {
      if (err) {
        console.error('[ML] Script error:', stderr || err.message);
        return res.status(500).json({ error: stderr || err.message });
      }
      try {
        const result = JSON.parse(stdout);
        res.json(result);
      } catch {
        res.status(500).json({ error: 'Failed to parse ML script output' });
      }
    }
  );
});

// Return JSON 404 for unknown /api routes; serve SPA for client routes
app.use('/api', (req, res) => {
  res.status(404).json({ ok: false, error: 'API endpoint not found' });
});

// ── Fallback: SPA ────────────────────────────────────────
app.get('*', (req, res) => {
  res.sendFile(path.join(__dirname, 'public', 'index.html'));
});

// ═════════════════════════════════════════════════════════
// START & GRACEFUL SHUTDOWN
// ═════════════════════════════════════════════════════════
const server = app.listen(PORT, () => {
  console.log(`\n  ◈ Smart Tile server running at http://localhost:${PORT}\n`);
  console.log(`    ESP32 target: ${ESP}`);
  console.log(`    Camera mode:  strictly dynamic (auto-linked via ESP32)`);
  console.log(`    Database:     ${path.join(__dirname, 'smart_tile.db')}`);
  console.log(`    Uploads:      ${UPLOADS}\n`);
});

function shutdown() {
  server.close(() => {
    try { db.close(); } catch { /* ignore */ }
    process.exit(0);
  });
}
process.on('SIGINT', shutdown);
process.on('SIGTERM', shutdown);
