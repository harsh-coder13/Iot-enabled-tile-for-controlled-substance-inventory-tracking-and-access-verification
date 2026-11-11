// ============================================================
// Smart Tile — SQLite Database (better-sqlite3, WAL mode)
// ============================================================
const Database = require('better-sqlite3');
const path = require('path');

const DB_PATH = path.join(__dirname, 'smart_tile.db');
const db = new Database(DB_PATH);

// WAL + 5s busy timeout let Node write telemetry/events while Python ML reads concurrently
db.pragma('journal_mode = WAL');
db.pragma('synchronous = NORMAL');
db.pragma('busy_timeout = 5000');

// ── Schema ───────────────────────────────────────────────
db.exec(`
  -- Periodic 60s sensor heartbeats (weight, stock, ambient temp/pressure)
  CREATE TABLE IF NOT EXISTS telemetry (
    id            INTEGER PRIMARY KEY AUTOINCREMENT,
    timestamp     TEXT    NOT NULL,
    tile_state    TEXT    NOT NULL,
    weight_g      REAL    NOT NULL,
    stock_count   INTEGER NOT NULL,
    temp_c        REAL    NOT NULL,
    pressure_hpa  REAL    NOT NULL
  );

  CREATE INDEX IF NOT EXISTS idx_tel_ts ON telemetry (timestamp);

  -- Security incidents, authorized withdrawals, restocks, and camera proof paths
  CREATE TABLE IF NOT EXISTS events (
    event_id      INTEGER PRIMARY KEY AUTOINCREMENT,
    timestamp     TEXT    NOT NULL,
    tag           TEXT    NOT NULL,
    event_kind    TEXT    NOT NULL,
    user_uid      TEXT,
    ir_broken     INTEGER NOT NULL DEFAULT 0,
    qty_changed   INTEGER NOT NULL DEFAULT 0,
    stock_after   INTEGER NOT NULL DEFAULT 0,
    temp_c        REAL    NOT NULL DEFAULT 0,
    photo_proof   TEXT
  );

  CREATE INDEX IF NOT EXISTS idx_evt_ts  ON events (timestamp);
  CREATE INDEX IF NOT EXISTS idx_evt_tag ON events (tag);
`);

module.exports = db;
