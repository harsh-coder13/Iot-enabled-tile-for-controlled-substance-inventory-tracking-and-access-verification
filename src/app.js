/* ============================================================
   Smart Tile — Frontend Application (Vanilla JS + Chart.js)
   ============================================================ */

// ─── Helpers ───────────────────────────────────────────────
const $ = (sel) => document.querySelector(sel);
const $$ = (sel) => document.querySelectorAll(sel);
const fmt = (v) => (v === null || v === undefined || v === '') ? '—' : v;
const fmtBool = (v) => (v === null || v === undefined || v === '') ? '—' : (v == 1 ? 'YES' : (v == 0 ? 'NO' : v));
const fmtTime = (ts) => {
  if (!ts) return '—';
  const d = new Date(ts);
  return d.toLocaleString('en-IN', { day:'2-digit', month:'short', hour:'2-digit', minute:'2-digit', second:'2-digit', hour12: false });
};

let isDemo = false;

// ─── Demo / Sample Data ───────────────────────────────────
function demoLive() {
  return {
    connected: true, state: 'MONITORING', weight: 450.2, inventory: 9,
    temp: 28.4, pressure: 1012.5, ir: 'CLEAR', rfidMode: 'USER',
    cameraOnline: true,
    lastEvent: { name: 'AUTHORIZED_WITHDRAWAL', timestamp: new Date().toISOString() },
    latestPhotoUrl: '', updatedAt: new Date().toISOString()
  };
}

function demoEvents() {
  const kinds = ['AUTHORIZED_WITHDRAWAL','ANOMALY_DETECTED','ITEM_RESTOCK','SENSOR_ALERT_TEMP','SUSPICIOUS_REMOVAL'];
  const tags  = ['AUTHORIZED','ANOMALY','AUTHORIZED','SENSOR_ALERT','SUSPICIOUS'];
  const uids  = ['A3F2C1','B7D4E9','A3F2C1', null, null];
  const base = Date.now();
  return Array.from({length:12}, (_,i) => ({
    event_id: i+1, timestamp: new Date(base - i*600000).toISOString(),
    tag: tags[i % tags.length], event_kind: kinds[i % kinds.length],
    user_uid: uids[i % uids.length], ir_broken: i%3===0 ? 1 : 0,
    qty_changed: -(Math.floor(Math.random()*3)+1),
    stock_after: 10 - i, temp_c: 27 + Math.random()*4,
    photo_proof: i % 4 === 0 ? `/images/EVT_${i+1}.jpg` : null
  }));
}

function demoTelemetry(range) {
  const pts = range === 'month' ? 30 : range === 'week' ? 7 : 24;
  const base = Date.now();
  const step = range === 'month' ? 86400000 : range === 'week' ? 86400000 : 3600000;
  return Array.from({length: pts}, (_,i) => ({
    id: i+1,
    timestamp: new Date(base - (pts - 1 - i) * step).toISOString(),
    tile_state: 'MONITORING',
    weight_g: 400 + Math.random()*100,
    stock_count: Math.max(1, 10 - Math.floor(i * 10 / pts) + Math.floor(Math.random()*2)),
    temp_c: 25 + Math.random()*8,
    pressure_hpa: 1008 + Math.random()*10
  }));
}

function demoReports() {
  return {
    openingStock: 15, closingStock: 9, authorizedQty: 4,
    shrinkageQty: 2, totalAnomalies: 3, minTemp: 24.1, maxTemp: 33.7
  };
}

function demoML() {
  const reasons = ['OFF_HOURS_ACCESS','RAPID_REPEAT_BURST','IR_BYPASS_PATTERN','WEIGHT_ANOMALY','UNUSUAL_FREQUENCY'];
  const risks   = ['HIGH','MEDIUM','LOW','HIGH','MEDIUM'];
  return {
    total: 12, outliers: 5, highScore: 0.94,
    results: Array.from({length:5}, (_,i) => ({
      event_id: i+1, timestamp: new Date(Date.now() - i*900000).toISOString(),
      user_uid: i%2===0 ? 'A3F2C1' : null,
      event_kind: 'ANOMALY_DETECTED', score: (0.94 - i*0.12).toFixed(2),
      risk: risks[i], reason: reasons[i]
    }))
  };
}

// ─── API Fetcher with Demo Fallback ───────────────────────
async function api(url, opts = {}) {
  try {
    const res = await fetch(url, opts);
    if (!res.ok) throw new Error(res.statusText);
    setDemoMode(false);
    return await res.json();
  } catch {
    setDemoMode(true);
    return null;
  }
}

function setDemoMode(demo) {
  if (isDemo === demo) return;
  isDemo = demo;
  $('#demoBadge').classList.toggle('hidden', !demo);
}

// ─── Tab Navigation ───────────────────────────────────────
$$('.nav-item').forEach(item => {
  item.addEventListener('click', () => {
    $$('.nav-item').forEach(n => n.classList.remove('active'));
    item.classList.add('active');
    $$('.tab-panel').forEach(p => p.classList.remove('active'));
    $(`#tab-${item.dataset.tab}`).classList.add('active');
    // Load data for tab
    const tab = item.dataset.tab;
    if (tab === 'alerts') loadEvents();
    if (tab === 'analytics') loadAnalytics();
    if (tab === 'daily-report') loadDailyReport();
  });
});

// ─── Live Clock ───────────────────────────────────────────
function tickClock() {
  const now = new Date();
  $('#liveClock').textContent = now.toLocaleTimeString('en-IN', { hour12: false });
}
setInterval(tickClock, 1000);
tickClock();

// ─── State Badge Helper ──────────────────────────────────
function stateBadge(state) {
  const s = (state || 'OFFLINE').toUpperCase().replace(/\s+/g, '_');
  const cls = {
    MONITORING:'state-monitoring', TILE_FROZEN:'state-frozen',
    TILE_EMPTY:'state-empty', SETUP:'state-setup', OFFLINE:'state-offline'
  };
  const label = s.replace(/_/g, ' ');
  return `<span class="state-badge ${cls[s]||'state-offline'}">${label}</span>`;
}

// ─── Tag & Photo Helpers ─────────────────────────────────
function tagBadge(tag) {
  const t = (tag || 'INFO').toUpperCase();
  return `<span class="tag-badge tag-${t}">${t}</span>`;
}

function renderPhotoCell(e) {
  if (!e.photo_proof) return '—';
  return `<img src="${e.photo_proof}" class="photo-thumb"
    data-evtid="${e.event_id}" data-src="${e.photo_proof}"
    onerror="this.outerHTML='<span class=\\'photo-link\\' data-evtid=\\'${e.event_id}\\' data-src=\\'${e.photo_proof}\\'> 🖼 View</span>'" />`;
}

// ═══════════════════════════════════════════════════════════
// 1. DASHBOARD — Live Polling
// ═══════════════════════════════════════════════════════════
let dashTrendChart = null;
let dashEnvChart   = null;
let envFormSynced = false;
let espUrlSynced = false;
let prevHwBusy = false;
let prevHwMessage = '';

// Poll /api/live every 2s to refresh sensor pills, KPIs, camera preview, and setup state
async function pollLive() {
  let data = await api('/api/live');
  if (!data) data = demoLive();

  const hw = data.hardware || null;

  // ESP32 pill
  const pill = $('#espStatus');
  const online = !!data.connected;
  pill.classList.toggle('online', online);
  pill.classList.toggle('offline', !online);
  $('#espLabel').textContent = online ? 'ONLINE' : 'OFFLINE';

  // KPIs (#kpiAnomalies is updated directly by loadRecentEvents to avoid 2s flicker)
  $('#kpiQuantity').textContent  = data.inventory != null ? `${data.inventory} units` : '— units';
  $('#kpiTileState').innerHTML   = stateBadge(data.state);

  if (data.lastEvent) {
    const name = data.lastEvent.name || data.lastEvent.event_kind || '—';
    const ts = fmtTime(data.lastEvent.timestamp);
    $('#kpiLastActivity').textContent = `${name} · ${ts}`;
  }

  // Unambiguous Camera Status
  const camIp = hw?.cameraIp || '';
  const camStatus = hw?.cameraStatus || (data.cameraOnline ? 'ONLINE' : 'OFFLINE');
  let camPillText = `📷 Camera: ${data.cameraOnline ? 'ONLINE' : 'OFFLINE'}`;
  let camBadgeText = 'OFFLINE';
  let camBadgeCls = 'cam-offline';

  if (camStatus === 'ONLINE') {
    camPillText = camIp ? `📷 Camera: ONLINE (${camIp})` : '📷 Camera: ONLINE';
    camBadgeText = `ONLINE${hw?.photoCount ? ' · ' + hw.photoCount + ' photo(s)' : ''}`;
    camBadgeCls = 'cam-online';
  } else if (camStatus === 'DIRECT_ONLY') {
    camPillText = `📷 Camera: DIRECT LINK (${camIp})`;
    camBadgeText = `DIRECT LINK (${camIp})`;
    camBadgeCls = 'cam-direct';
  } else if (camIp) {
    camPillText = `📷 Camera: OFFLINE (${camIp})`;
    camBadgeText = `OFFLINE (${camIp})`;
  } else {
    camPillText = '📷 Camera: NOT LINKED';
    camBadgeText = 'NOT LINKED';
  }

  // Sensor pills
  $('#pillTemp').textContent     = `🌡️ Temp: ${data.temp != null ? data.temp.toFixed(1)+'°C' : '—°C'}`;
  $('#pillPressure').textContent = `🔵 Pressure: ${data.pressure != null ? data.pressure.toFixed(1)+' hPa' : '— hPa'}`;
  $('#pillIR').textContent       = `🔴 IR Beam: ${data.ir || '—'}`;
  $('#pillRFID').textContent     = `🏷️ Active RFID: ${data.rfidMode || '—'}`;
  $('#pillCamera').textContent   = camPillText;

  // Camera preview & badge
  const camBadgeEl = $('#camCardBadge');
  camBadgeEl.textContent = camBadgeText;
  camBadgeEl.className = `cam-badge ${camBadgeCls}`;

  const photoEl = $('#latestPhoto');
  const emptyEl = $('#cameraEmpty');
  if (data.latestPhotoUrl) {
    if (photoEl.getAttribute('src') !== data.latestPhotoUrl) {
      photoEl.src = data.latestPhotoUrl;
    }
    photoEl.style.display = 'block';
    emptyEl.style.display = 'none';
    $('#cameraTs').textContent = `${camIp ? camIp + ' · ' : ''}${data.updatedAt ? fmtTime(data.updatedAt) : ''}`;
  } else {
    photoEl.setAttribute('src', '');
    photoEl.style.display = 'none';
    emptyEl.style.display = 'block';
    emptyEl.innerHTML = camIp
      ? `Camera linked at <strong>${camIp}</strong> (${camStatus}).<br />Click <strong>Capture Test Photo</strong> to take a snapshot.`
      : `Waiting for ESP32-CAM auto-link.<br />Power on ESP32-CAM or link its IP in <strong>Settings</strong>.`;
    $('#cameraTs').textContent = data.updatedAt ? fmtTime(data.updatedAt) : '—';
  }

  // Hardware diagnostic banner & Settings live sync
  syncHardwareUI(data);
}

// Click Dashboard preview image to view full-size in lightbox
$('#latestPhoto').addEventListener('click', () => {
  const src = $('#latestPhoto').getAttribute('src');
  if (!src) return;
  openLightbox(src, { event_id: 'LIVE', event_kind: 'LATEST_CAMERA_CAPTURE', tag: 'CAM', timestamp: new Date().toISOString() });
});

// Syncs ESP32 calibration step pills, capability button locks, and Settings diagnostics
function syncHardwareUI(data) {
  const hw = data.hardware || null;
  const banner = $('#hwBanner');

  if (!espUrlSynced && hw?.espUrl) {
    $('#espUrlInput').value = hw.espUrl;
    espUrlSynced = true;
  }

  if (!hw || !data.connected) {
    $('#hwMessage').textContent = isDemo
      ? 'Previewing demo data — start Express server and connect ESP32 for live hardware telemetry.'
      : `Waiting for ESP32 at ${hw?.espUrl || '192.168.43.100'}...`;
    $('#hwSessionInfo').textContent = '';
    banner.classList.remove('active-session', 'alert-state');

    $('#hwRawState').textContent  = isDemo ? 'DEMO' : 'OFFLINE';
    $('#hwSetupMsg').textContent  = $('#hwMessage').textContent;
    $('#hwCamStatus').textContent = hw?.cameraIp ? `${hw.cameraStatus} (${hw.cameraIp})` : 'NOT LINKED';
    $('#envLiveReading').textContent = 'Live: — °C · — hPa';

    $$('.btn-control').forEach(btn => {
      btn.disabled = false;
      btn.classList.remove('btn-ready');
    });
    prevHwBusy = false;
    return;
  }

  // Detect async capture-job completion on ESP32 (2.5s tare / unit / inventory)
  if (prevHwBusy && !hw.busy && hw.message && hw.message !== prevHwMessage) {
    if (hw.message.toLowerCase().includes('rejected')) {
      toast(hw.message, 'error');
    } else {
      toast(hw.message, 'success');
    }
  }
  prevHwBusy = !!hw.busy;
  prevHwMessage = hw.message || '';

  // Dashboard banner
  $('#hwMessage').textContent = hw.message || hw.rawState;
  if (hw.sessionActive) {
    $('#hwSessionInfo').textContent = `Access Open: ${hw.sessionUser} (${hw.sessionRemaining.toFixed(1)}s · ${hw.sessionRemoved}/${hw.sessionLimit} taken)`;
    banner.classList.add('active-session');
    banner.classList.remove('alert-state');
  } else if (data.state === 'TILE FROZEN' || data.state === 'TILE EMPTY' || hw.tempAlert || hw.pressAlert) {
    $('#hwSessionInfo').textContent = hw.lastTransaction || '';
    banner.classList.add('alert-state');
    banner.classList.remove('active-session');
  } else {
    $('#hwSessionInfo').textContent = hw.unitSet ? `Unit: ${hw.unit.toFixed(1)} g · SKU: ${hw.skuUid || '—'}` : '';
    banner.classList.remove('active-session', 'alert-state');
  }

  // Settings hardware details
  $('#hwRawState').textContent   = hw.rawState;
  $('#hwSetupMsg').textContent   = hw.message || 'Connected';
  $('#hwSkuUid').textContent     = hw.skuUid || (hw.skuValid ? 'VALID' : 'WAITING');
  $('#hwZeroNoise').textContent  = hw.tared ? `${hw.zeroNoise.toFixed(1)} g` : 'Not tared';
  $('#hwUnitWeight').textContent = hw.unitSet ? `${hw.unit.toFixed(1)} g` : 'Not set';
  $('#hwInitStock').textContent  = hw.inventorySet ? `${hw.initialCount} units` : 'Not set';
  $('#hwScaleOk').textContent    = hw.hx711Ok ? (hw.stable ? 'OK (Stable)' : 'OK (Settling)') : 'NOT RESPONDING';
  $('#hwBmpOk').textContent      = hw.bmpOk ? 'OK' : 'NOT DETECTED';
  $('#hwCamStatus').textContent  = hw.cameraIp
    ? `${hw.cameraStatus} (${hw.cameraIp} · ${hw.photoCount} photo${hw.photoCount === 1 ? '' : 's'})`
    : 'NOT LINKED';
  $('#hwTgStatus').textContent   = hw.tgStatus || 'READY';
  $('#envLiveReading').textContent = hw.bmpOk
    ? `Live: ${data.temp.toFixed(1)} °C · ${data.pressure.toFixed(1)} hPa`
    : 'BMP180 Not Detected';
  $('#settingsLiveWeight').textContent = data.weight != null ? `${parseFloat(data.weight).toFixed(1)} g` : '— g';

  // Step pills
  const stepDone = {
    sku:   hw.skuValid,
    tare:  hw.tared,
    unit:  hw.unitSet,
    inv:   hw.inventorySet,
    env:   hw.envSet,
    start: !hw.setup
  };
  let foundCurrent = false;
  $$('#setupSteps .step-pill').forEach(p => {
    const key = p.dataset.step;
    p.classList.remove('done', 'current');
    if (stepDone[key]) {
      p.classList.add('done');
    } else if (!foundCurrent) {
      p.classList.add('current');
      foundCurrent = true;
    }
  });

  // Sync setup action buttons with ESP32 capability flags
  const flagMap = {
    'tare':      hw.canTare,
    'unit':      hw.canUnit,
    'inventory': hw.canInventory,
    'start':     hw.canStart,
    'restock':   hw.canRestock,
    'reset':     hw.canReset
  };
  $$('.btn-control').forEach(btn => {
    const act = btn.dataset.action;
    if (act in flagMap) {
      btn.disabled = !flagMap[act] || hw.busy;
      const highlight = (act === 'restock' && hw.canRestock) || (!!flagMap[act] && hw.setup && act !== 'reset');
      btn.classList.toggle('btn-ready', highlight);
    } else {
      btn.disabled = false;
    }
  });

  // Auto-sync environment form once from ESP32 if saved or BMP180 missing
  if (!envFormSynced) {
    if (hw.envSet) {
      $('#envTempEn').checked  = hw.tempEnabled;
      $('#envPressEn').checked = hw.pressEnabled;
      $('#envMinTemp').value   = hw.tempMin;
      $('#envMaxTemp').value   = hw.tempMax;
      if (hw.pressMin > 0 && hw.pressMax > hw.pressMin) {
        $('#envMinPress').value = hw.pressMin;
        $('#envMaxPress').value = hw.pressMax;
      }
      envFormSynced = true;
    } else if (!hw.bmpOk) {
      $('#envTempEn').checked  = false;
      $('#envPressEn').checked = false;
      envFormSynced = true;
    }
  }
}

// Fetches recent events for the Dashboard table and updates #kpiAnomalies
async function loadRecentEvents() {
  let data = await api('/api/events');
  if (!data) data = demoEvents();

  // Update Total Anomalies KPI
  const anomalyCount = data.filter(e => e.tag === 'ANOMALY' || e.tag === 'SUSPICIOUS').length;
  $('#kpiAnomalies').textContent = anomalyCount;

  const tbody = $('#recentTable tbody');
  tbody.innerHTML = data.slice(0, 5).map(e => `
    <tr>
      <td>${fmtTime(e.timestamp)}</td>
      <td>${tagBadge(e.tag)}</td>
      <td>${fmt(e.event_kind)}</td>
      <td>${fmt(e.user_uid)}</td>
      <td>${fmt(e.qty_changed)}</td>
      <td>${fmt(e.stock_after)}</td>
    </tr>`).join('');
}

// Single /api/telemetry?range=day request feeds both Dashboard charts
async function loadDashTrend() {
  let data = await api('/api/telemetry?range=day');
  if (!data) data = demoTelemetry('day');

  const labels = data.map(d => {
    const dt = new Date(d.timestamp);
    return dt.toLocaleTimeString('en-IN', { hour:'2-digit', minute:'2-digit', hour12:false });
  });

  if (dashTrendChart) dashTrendChart.destroy();
  dashTrendChart = buildStockBarChart($('#dashTrendChart'), labels, data.map(d => d.stock_count));

  if (dashEnvChart) dashEnvChart.destroy();
  dashEnvChart = buildEnvLineChart($('#dashEnvChart'), labels, data.map(d => d.temp_c), data.map(d => d.pressure_hpa), 2);
}

function buildStockBarChart(canvas, labels, stocks) {
  return new Chart(canvas, {
    type: 'bar',
    data: {
      labels,
      datasets: [{
        label: 'Stock Count', data: stocks,
        backgroundColor: 'rgba(124,92,252,.55)',
        borderColor: '#7c5cfc', borderWidth: 1,
        borderRadius: 4
      }]
    },
    options: {
      responsive: true, maintainAspectRatio: false,
      plugins: { legend: { labels: { color: '#8a99b4', font: { size: 11 } } } },
      scales: {
        x: { ticks: { color: '#5a6a85', font: { size: 10 } }, grid: { color: 'rgba(30,45,71,.4)' } },
        y: {
          beginAtZero: true,
          ticks: { color: '#8a99b4', stepSize: 1 },
          grid: { color: 'rgba(30,45,71,.4)' },
          title: { display: true, text: 'Stock Count', color: '#8a99b4' }
        }
      }
    }
  });
}

function buildEnvLineChart(canvas, labels, temps, pressures, pointRadius = 2) {
  return new Chart(canvas, {
    type: 'line',
    data: {
      labels,
      datasets: [
        {
          label: 'Temperature (°C)', data: temps, yAxisID: 'y',
          borderColor: '#f0b232', backgroundColor: 'rgba(240,178,50,.1)',
          tension: .35, fill: true, pointRadius
        },
        {
          label: 'Pressure (hPa)', data: pressures, yAxisID: 'y1',
          borderColor: '#3b82f6', backgroundColor: 'rgba(59,130,246,.06)',
          tension: .35, fill: true, pointRadius
        }
      ]
    },
    options: chartOpts('Temperature (°C)', 'Pressure (hPa)')
  });
}

// Shared Chart.js dual Y-axis options for Temperature (°C) & Pressure (hPa)
function chartOpts(yLabel, y1Label) {
  return {
    responsive: true, maintainAspectRatio: false,
    interaction: { mode:'index', intersect: false },
    plugins: {
      legend: { labels: { color: '#8a99b4', font: { size: 11 } } }
    },
    scales: {
      x: { ticks: { color: '#5a6a85', font: { size: 10 } }, grid: { color: 'rgba(30,45,71,.4)' } },
      y:  { position:'left',  title: { display:true, text: yLabel, color:'#8a99b4' }, ticks: { color:'#8a99b4' }, grid: { color:'rgba(30,45,71,.4)' } },
      y1: { position:'right', title: { display:true, text: y1Label, color:'#8a99b4' }, ticks: { color:'#8a99b4' }, grid: { drawOnChartArea: false } }
    }
  };
}

// Initial dashboard load & non-overlapping polling loops
let livePollBusy = false;
pollLive();
loadRecentEvents();
loadDashTrend();
setInterval(async () => {
  if (livePollBusy) return;
  livePollBusy = true;
  try {
    await Promise.all([
      pollLive(),
      loadRecentEvents(),
      $('#tab-alerts').classList.contains('active') ? loadEvents() : Promise.resolve()
    ]);
  } finally {
    livePollBusy = false;
  }
}, 2000);
setInterval(() => {
  if ($('#tab-dashboard').classList.contains('active')) loadDashTrend();
  if ($('#tab-daily-report').classList.contains('active') && $('#dailyReportDate').value === getTodayIsoDate()) {
    loadDailyReport();
  }
}, 15000);

// Camera test button
$('#btnCaptureTest').addEventListener('click', async () => {
  const btn = $('#btnCaptureTest');
  btn.classList.add('loading');
  try {
    const res = await fetch('/api/control/camera-test', { method: 'POST' });
    const body = await res.json().catch(() => ({}));
    if (!res.ok || body.ok === false) throw new Error(body.message || res.statusText);
    toast(body.message || 'Camera photo captured!', 'success');
    await pollLive();
  } catch (err) {
    toast(isDemo ? 'Camera test sent (demo)' : err.message, isDemo ? 'info' : 'error');
  } finally {
    btn.classList.remove('loading');
  }
});

// ═══════════════════════════════════════════════════════════
// 2. ALERTS — Events & Evidence Gallery
// ═══════════════════════════════════════════════════════════
let allEvents = [];
let activeFilter = 'ALL';

async function loadEvents() {
  let data = await api('/api/events');
  if (!data) data = demoEvents();
  allEvents = data;
  renderEvents();
}

// Store events for lightbox lookup
window._eventCache = {};

function renderEvents() {
  const filtered = activeFilter === 'ALL'
    ? allEvents
    : allEvents.filter(e => (e.tag || '').toUpperCase() === activeFilter);

  const tbody = $('#alertsTable tbody');
  tbody.innerHTML = filtered.map(e => {
    window._eventCache[e.event_id] = e;
    return `<tr>
      <td>${fmtTime(e.timestamp)}</td>
      <td>${tagBadge(e.tag)}</td>
      <td>${fmt(e.event_kind)}</td>
      <td>${fmt(e.user_uid)}</td>
      <td>${fmtBool(e.ir_broken)}</td>
      <td>${fmt(e.qty_changed)}</td>
      <td>${fmt(e.stock_after)}</td>
      <td>${e.temp_c != null ? parseFloat(e.temp_c).toFixed(1) : '—'}</td>
      <td>${renderPhotoCell(e)}</td>
    </tr>`;
  }).join('');
}

// Delegate click on photo thumbs/links in alerts table
$('#alertsTable').addEventListener('click', (e) => {
  const el = e.target.closest('[data-evtid]');
  if (!el) return;
  const evtId = el.dataset.evtid;
  const src = el.dataset.src;
  openLightbox(src, window._eventCache[evtId] || {});
});

// Filter pills
$('#alertFilters').addEventListener('click', (e) => {
  const pill = e.target.closest('.filter-pill');
  if (!pill) return;
  $$('#alertFilters .filter-pill').forEach(p => p.classList.remove('active'));
  pill.classList.add('active');
  activeFilter = pill.dataset.filter;
  renderEvents();
});

// On-Demand Continuous Monitoring (Telemetry) Table
let telemetryLogVisible = false;

async function loadTelemetryLog() {
  const range = $('#telemetryLogRange').value || 'day';
  let data = await api(`/api/telemetry?range=${range}`);
  if (!data) data = demoTelemetry(range);

  const rows = [...data].reverse(); // newest first for inspection
  const tbody = $('#telemetryLogTable tbody');
  tbody.innerHTML = rows.length
    ? rows.map(r => `
      <tr>
        <td>${r.id}</td>
        <td>${fmtTime(r.timestamp)}</td>
        <td>${stateBadge(r.tile_state)}</td>
        <td>${r.weight_g != null ? parseFloat(r.weight_g).toFixed(1) : '—'}</td>
        <td>${fmt(r.stock_count)}</td>
        <td>${r.temp_c != null ? parseFloat(r.temp_c).toFixed(1) : '—'}</td>
        <td>${r.pressure_hpa != null ? parseFloat(r.pressure_hpa).toFixed(1) : '—'}</td>
      </tr>`).join('')
    : `<tr><td colspan="7" style="text-align:center;">No telemetry rows recorded in this range yet.</td></tr>`;
}

$('#btnToggleTelemetry').addEventListener('click', async () => {
  telemetryLogVisible = !telemetryLogVisible;
  const wrap = $('#telemetryLogWrap');
  const btn = $('#btnToggleTelemetry');
  const refreshBtn = $('#btnRefreshTelemetry');
  const rangeSel = $('#telemetryLogRange');

  if (telemetryLogVisible) {
    wrap.classList.remove('hidden');
    refreshBtn.classList.remove('hidden');
    rangeSel.classList.remove('hidden');
    btn.textContent = 'Hide';
    btn.classList.remove('btn-accent');
    btn.classList.add('btn-outline');
    await loadTelemetryLog();
  } else {
    wrap.classList.add('hidden');
    refreshBtn.classList.add('hidden');
    rangeSel.classList.add('hidden');
    btn.textContent = 'Show';
    btn.classList.remove('btn-outline');
    btn.classList.add('btn-accent');
    $('#telemetryLogTable tbody').innerHTML = '';
  }
});

$('#btnRefreshTelemetry').addEventListener('click', async () => {
  if (!telemetryLogVisible) return;
  const btn = $('#btnRefreshTelemetry');
  btn.classList.add('loading');
  await loadTelemetryLog();
  btn.classList.remove('loading');
});

$('#telemetryLogRange').addEventListener('change', () => {
  if (telemetryLogVisible) loadTelemetryLog();
});

// ═══════════════════════════════════════════════════════════
// 3. ANALYTICS — Telemetry & Reports
// ═══════════════════════════════════════════════════════════
let analyticsStockChart = null;
let analyticsTempChart  = null;
let currentPeriod = 'day';

async function loadAnalytics() {
  await Promise.all([loadReport(), loadAnalyticsCharts()]);
}

async function loadReport() {
  let data = await api(`/api/reports?period=${currentPeriod}`);
  if (!data) data = demoReports();
  $('#rptOpen').textContent      = fmt(data.openingStock);
  $('#rptAuth').textContent      = fmt(data.authorizedQty);
  $('#rptShrink').textContent    = fmt(data.shrinkageQty);
  $('#rptClose').textContent     = fmt(data.closingStock);
  $('#rptAnomalies').textContent = fmt(data.totalAnomalies);
  $('#rptTempRange').textContent = (data.minTemp != null && data.maxTemp != null)
    ? `${data.minTemp.toFixed(1)} / ${data.maxTemp.toFixed(1)} °C` : '—';
}

async function loadAnalyticsCharts() {
  let data = await api(`/api/telemetry?range=${currentPeriod}`);
  if (!data) data = demoTelemetry(currentPeriod);

  const labels = data.map(d => {
    const dt = new Date(d.timestamp);
    return currentPeriod === 'day'
      ? dt.toLocaleTimeString('en-IN', { hour:'2-digit', minute:'2-digit', hour12:false })
      : dt.toLocaleDateString('en-IN', { day:'2-digit', month:'short' });
  });

  if (analyticsStockChart) analyticsStockChart.destroy();
  analyticsStockChart = buildStockBarChart($('#analyticsStockChart'), labels, data.map(d => d.stock_count));

  if (analyticsTempChart) analyticsTempChart.destroy();
  analyticsTempChart = buildEnvLineChart($('#analyticsTempChart'), labels, data.map(d => d.temp_c), data.map(d => d.pressure_hpa), 3);
}

// Period selector
$('#periodSelector').addEventListener('click', (e) => {
  const btn = e.target.closest('.btn');
  if (!btn) return;
  $$('#periodSelector .btn').forEach(b => b.classList.remove('active'));
  btn.classList.add('active');
  currentPeriod = btn.dataset.period;
  loadAnalytics();
});

// Export CSV
$('#btnExportCSV').addEventListener('click', async () => {
  let data = await api(`/api/telemetry?range=${currentPeriod}`);
  if (!data) data = demoTelemetry(currentPeriod);
  const headers = ['timestamp','tile_state','weight_g','stock_count','temp_c','pressure_hpa'];
  const csv = [headers.join(','), ...data.map(r => headers.map(h => r[h] ?? '').join(','))].join('\n');
  const blob = new Blob([csv], { type: 'text/csv' });
  const a = document.createElement('a');
  a.href = URL.createObjectURL(blob);
  a.download = `smart_tile_telemetry_${currentPeriod}.csv`;
  a.click();
  URL.revokeObjectURL(a.href);
  toast('CSV exported!', 'success');
});

// Print Report
$('#btnPrintReport').addEventListener('click', () => {
  window.print();
  toast('Print dialog opened', 'info');
});

// ═══════════════════════════════════════════════════════════
// 4. DAILY REPORT — Strictly Live Backend (No Dummy Fallback)
// ═══════════════════════════════════════════════════════════
function getTodayIsoDate() {
  const now = new Date();
  return `${now.getFullYear()}-${String(now.getMonth() + 1).padStart(2, '0')}-${String(now.getDate()).padStart(2, '0')}`;
}

async function loadDailyReport(targetDate) {
  const todayStr = getTodayIsoDate();
  const dateStr = targetDate || $('#dailyReportDate').value || todayStr;
  $('#dailyReportDate').value = dateStr;

  $('#dailyReportHeadingDate').textContent = dateStr === todayStr ? `Today (${dateStr})` : dateStr;

  // Deliberately avoids demo data: defaults to empty/zero audit state if backend is unreachable
  let data = await api(`/api/reports/daily?date=${dateStr}`);
  if (!data) {
    data = {
      date: dateStr,
      totalTransactions: 0,
      unitsRemoved: 0,
      weightRemovedG: 0,
      restockCount: 0,
      restockUnits: 0,
      authorizedCount: 0,
      unauthorizedCount: 0,
      suspiciousCount: 0,
      anomalyCount: 0,
      totalAlerts: 0,
      events: []
    };
  }

  // Update 6 summary KPI cards
  $('#dailyWeightTaken').textContent = data.unitsRemoved > 0
    ? `${data.weightRemovedG} g (${data.unitsRemoved} unit${data.unitsRemoved === 1 ? '' : 's'})`
    : '0 g';

  $('#dailyRestock').textContent = data.restockCount > 0
    ? `${data.restockCount} time(s) (+${data.restockUnits} units)`
    : 'None';

  $('#dailyTotalTrans').textContent    = data.totalTransactions;
  $('#dailyAuthorized').textContent    = data.authorizedCount;
  $('#dailyUnauthorized').textContent  = data.unauthorizedCount;
  $('#dailyAlerts').textContent        = data.totalAlerts;
  $('#dailyReportEventCount').textContent = `${data.events.length} event${data.events.length === 1 ? '' : 's'}`;

  // Populate events table
  const tbody = $('#dailyReportTable tbody');
  const rows = data.events || [];
  tbody.innerHTML = rows.length
    ? rows.map(e => {
        window._eventCache[e.event_id] = e;
        return `<tr>
          <td>${fmtTime(e.timestamp)}</td>
          <td>${tagBadge(e.tag)}</td>
          <td>${fmt(e.event_kind)}</td>
          <td>${fmt(e.user_uid)}</td>
          <td>${fmtBool(e.ir_broken)}</td>
          <td>${fmt(e.qty_changed)}</td>
          <td>${fmt(e.stock_after)}</td>
          <td>${e.temp_c != null ? parseFloat(e.temp_c).toFixed(1) : '—'}</td>
          <td>${renderPhotoCell(e)}</td>
        </tr>`;
      }).join('')
    : `<tr><td colspan="9" style="text-align:center; padding:20px; color:var(--text-muted);">No events recorded on ${dateStr}.</td></tr>`;
}

// Delegate photo click inside daily report table
$('#dailyReportTable').addEventListener('click', (e) => {
  const el = e.target.closest('[data-evtid]');
  if (!el) return;
  const evtId = el.dataset.evtid;
  const src = el.dataset.src;
  openLightbox(src, window._eventCache[evtId] || { event_id: evtId });
});

$('#dailyReportDate').addEventListener('change', (e) => {
  loadDailyReport(e.target.value);
});

$('#btnPrintDailyReport').addEventListener('click', () => {
  window.print();
  toast('Print dialog opened for Daily Report', 'info');
});

// ═══════════════════════════════════════════════════════════
// 4. SETTINGS — Control Actions & Environment
// ═══════════════════════════════════════════════════════════
$$('.btn-control').forEach(btn => {
  btn.addEventListener('click', async () => {
    const action = btn.dataset.action;
    if (action === 'reset' && !confirm('Reset all tile calibration values (SKU, tare, unit weight, stock)?')) {
      return;
    }
    btn.classList.add('loading');
    try {
      const res = await fetch(`/api/control/${action}`, { method: 'POST' });
      const body = await res.json().catch(() => ({}));
      if (!res.ok || body.ok === false) throw new Error(body.message || res.statusText);
      if (action === 'reset' || action === 'restock') envFormSynced = false;
      toast(body.message || `${action} executed!`, 'success');
      setTimeout(pollLive, 350);
    } catch (err) {
      toast(isDemo ? `${action}: Sent (demo mode)` : err.message, isDemo ? 'info' : 'error');
    } finally {
      btn.classList.remove('loading');
    }
  });
});

// ESP32 Target IP Form
$('#espTargetForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  const url = $('#espUrlInput').value.trim();
  if (!url) return;
  try {
    const res = await fetch('/api/control/target', {
      method: 'POST',
      headers: { 'Content-Type': 'application/json' },
      body: JSON.stringify({ url })
    });
    const body = await res.json().catch(() => ({}));
    if (!res.ok || body.ok === false) throw new Error(body.message || res.statusText);
    envFormSynced = false;
    toast(body.message || 'ESP32 target updated', 'success');
    pollLive();
  } catch (err) {
    toast(isDemo ? 'Target saved (demo mode)' : err.message, isDemo ? 'info' : 'error');
  }
});

// Environment Limits Form
$('#envForm').addEventListener('submit', async (e) => {
  e.preventDefault();
  const params = new URLSearchParams({
    tempEnabled:     $('#envTempEn').checked ? '1' : '0',
    minTemp:         $('#envMinTemp').value,
    maxTemp:         $('#envMaxTemp').value,
    pressureEnabled: $('#envPressEn').checked ? '1' : '0',
    minPress:        $('#envMinPress').value,
    maxPress:        $('#envMaxPress').value,
  });
  try {
    const res = await fetch(`/api/control/environment?${params}`, { method: 'POST' });
    const body = await res.json().catch(() => ({}));
    if (!res.ok || body.ok === false) throw new Error(body.message || res.statusText);
    toast(body.message || 'Environment limits saved!', 'success');
    pollLive();
  } catch (err) {
    toast(isDemo ? 'Save failed: Demo mode — no backend' : err.message, isDemo ? 'info' : 'error');
  }
});

// ═══════════════════════════════════════════════════════════
// 5. ML INSIGHTS — Isolation Forest
// ═══════════════════════════════════════════════════════════
$('#btnRunML').addEventListener('click', async () => {
  const btn = $('#btnRunML');
  btn.classList.add('loading');

  let data;
  try {
    const res = await fetch('/api/ml/run', { method: 'POST' });
    const payload = await res.json().catch(() => ({}));
    if (!res.ok) {
      btn.classList.remove('loading');
      setDemoMode(false);
      toast(payload.error || `ML error (${res.status})`, 'error');
      return;
    }
    setDemoMode(false);
    data = payload;
  } catch {
    setDemoMode(true);
    data = demoML();
  }
  btn.classList.remove('loading');

  // Show KPIs
  $('#mlKpiRow').style.display = '';
  $('#mlTotal').textContent     = data.total;
  $('#mlOutliers').textContent  = data.outliers;
  $('#mlHighScore').textContent = data.highScore;

  // Results table
  $('#mlResultsCard').style.display = '';
  const tbody = $('#mlTable tbody');
  const rows = data.results || [];
  tbody.innerHTML = rows.length
    ? rows.map(r => `
      <tr>
        <td>${r.event_id}</td>
        <td>${fmtTime(r.timestamp)}</td>
        <td>${fmt(r.user_uid)}</td>
        <td>${fmt(r.event_kind)}</td>
        <td>${r.score}</td>
        <td><span class="risk-${r.risk}">${r.risk}</span></td>
        <td>${r.reason}</td>
      </tr>`).join('')
    : `<tr><td colspan="7" style="text-align:center;">No events in database yet — trigger hardware events first, then re-run Isolation Forest.</td></tr>`;

  toast(
    data.total ? `Isolation Forest complete — ${data.outliers} outlier(s) found` : 'No events in database yet to analyze',
    data.total ? 'success' : 'info'
  );
});

// ═══════════════════════════════════════════════════════════
// LIGHTBOX
// ═══════════════════════════════════════════════════════════
window.openLightbox = function(src, eventData) {
  const lb = $('#lightbox');
  const img = $('#lightboxImg');
  let details = '';
  try {
    const e = typeof eventData === 'string' ? JSON.parse(eventData) : eventData;
    details = `
      <p><strong>Event #${e.event_id}</strong> — ${e.event_kind || ''}</p>
      <p>Tag: ${e.tag || '—'} · User: ${fmt(e.user_uid)} · IR Broken: ${fmtBool(e.ir_broken)}</p>
      <p>Qty Changed: ${fmt(e.qty_changed)} · Stock After: ${fmt(e.stock_after)}</p>
      <p>Time: ${fmtTime(e.timestamp)}</p>`;
  } catch { /* ignore */ }
  $('#lightboxDetails').innerHTML = details;
  img.style.display = 'block';
  img.onerror = () => {
    img.style.display = 'none';
    if (!$('#lightboxDetails').querySelector('.photo-missing-note')) {
      $('#lightboxDetails').insertAdjacentHTML('afterbegin', '<p class="photo-missing-note" style="color:var(--amber);margin-bottom:8px;">⚠ Evidence image file not found on disk (simulated or purged).</p>');
    }
  };
  img.src = src;
  lb.classList.remove('hidden');
};

window.closeLightbox = function(e) {
  $('#lightbox').classList.add('hidden');
};

// Close lightbox on Escape
document.addEventListener('keydown', (e) => {
  if (e.key === 'Escape') closeLightbox();
});

// ═══════════════════════════════════════════════════════════
// TOAST NOTIFICATIONS
// ═══════════════════════════════════════════════════════════
function toast(msg, type = 'info') {
  const container = $('#toastContainer');
  const el = document.createElement('div');
  el.className = `toast toast-${type}`;
  el.textContent = msg;
  container.appendChild(el);
  setTimeout(() => { el.style.opacity = '0'; setTimeout(() => el.remove(), 300); }, 3500);
}

// ═══════════════════════════════════════════════════════════
// Chart.js Global Defaults
// ═══════════════════════════════════════════════════════════
Chart.defaults.color = '#8a99b4';
Chart.defaults.borderColor = 'rgba(30,45,71,.4)';
Chart.defaults.font.family = "'Segoe UI', system-ui, sans-serif";
