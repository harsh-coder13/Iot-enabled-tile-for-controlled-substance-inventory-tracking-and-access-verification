#!/usr/bin/env python3
"""
Smart Tile — Pure Isolation Forest Behavioral Anomaly Detector
Evaluates inventory transactions using multidimensional unsupervised tree isolation.
Equipped with operational grace periods (15m shift buffer, restock separation, double-tap filter).
Outputs JSON matching the /api/ml/run contract.
"""

import json
import os
import sqlite3
from datetime import datetime

import numpy as np
from sklearn.ensemble import IsolationForest
from sklearn.preprocessing import StandardScaler

BASE_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DB_PATH = os.path.join(BASE_DIR, "smart_tile.db")

SHIFT_START_HOUR = 10.0   # 10:00 AM
SHIFT_END_HOUR = 17.0     # 5:00 PM
GRACE_BUFFER = 0.25       # 15 minutes buffer (9:45 AM - 5:15 PM)


def parse_ts(ts_str: str) -> datetime:
    if not ts_str:
        return datetime.now().astimezone()
    clean = ts_str.replace("Z", "+00:00")
    try:
        return datetime.fromisoformat(clean).astimezone()
    except ValueError:
        try:
            return datetime.fromisoformat(clean).astimezone()
        except ValueError:
            return datetime.now().astimezone()


def explain_anomaly(r: dict, dt: datetime, burst_count: int, user_gap_sec: float) -> str:
    """Post-hoc interpretability: translates the dominant behavioral signal into plain English.
    Does not affect Isolation Forest scoring or predictions."""
    hour_f = dt.hour + dt.minute / 60.0
    time_str = dt.strftime("%I:%M %p")
    abs_q = abs(r["qty_changed"] or 0)
    ir = r["ir_broken"] or 0
    uid = r["user_uid"] or ""

    # Sunday closure
    if dt.weekday() == 6:
        return f"Sunday access (warehouse closed) at {time_str}"

    # Extreme off-hours (deep night or early dawn)
    if hour_f < 6.0 or hour_f >= 22.0:
        badge = uid if uid else "Unauthenticated"
        return f"Off-hours access at {time_str} by badge {badge} (shift: 10 AM – 5 PM)"

    # Swap / Idle IR pattern: IR beam broken with zero net weight removal
    if ir == 1 and abs_q == 0:
        if uid:
            return f"IR beam broken with zero net removal by {uid} (possible item swap)"
        return f"Idle IR beam breach at {time_str} without badge tap"

    # Rapid burst siphoning: multiple withdrawals by same user in under 15m
    if burst_count >= 3 or (user_gap_sec < 180 and user_gap_sec > 6.0):
        return f"Rapid repeat burst: {int(burst_count)} withdrawals in under 15 mins"

    # Unregistered badge or unexpected hardware tag
    if (r["tag"] or "").upper() == "ANOMALY" and not uid:
        return f"Unregistered badge or unauthenticated action at {time_str}"

    # Moderate off-hours (outside 10-17)
    if hour_f < (SHIFT_START_HOUR - GRACE_BUFFER) or hour_f >= (SHIFT_END_HOUR + GRACE_BUFFER):
        badge = uid if uid else "Unauthenticated"
        return f"Off-hours transaction at {time_str} by {badge}"

    return "Statistical outlier identified by tree depth"


def extract_feature_matrix(rows, parsed_dts):
    """Build the 12-feature matrix per chronological event:
    [0] hour_f          — fractional hour of day (0.0–23.98)
    [1] is_outside_shift— 1 if outside 09:45–17:15 grace-buffered shift
    [2] off_dist        — hours outside the shift boundary (0 inside shift)
    [3] is_sunday       — 1 if Sunday (warehouse closed)
    [4] burst_cnt       — same-user events in prior 15 mins (ignores <6s double-taps)
    [5] is_rapid        — 1 if same-user gap is between 6s and 5 mins
    [6] is_unauth       — 1 if no user RFID UID was presented
    [7] is_zero_qty_ir  — 1 if IR beam broke with 0 net weight change (swap/loiter)
    [8] ir_broken       — 1 if IR beam sensor triggered
    [9] with_qty        — units removed (0 for restocks/zero-change)
    [10] is_restock     — 1 if net stock increased
    [11] temp_c         — ambient temperature (°C)
    """
    user_last_dt = {}
    user_rolling_15m = []
    user_gaps = []

    for idx, r in enumerate(rows):
        dt = parsed_dts[idx]
        uid = (r["user_uid"] or "").strip()

        if uid and uid in user_last_dt:
            gap = (dt - user_last_dt[uid]).total_seconds()
            user_gaps.append(max(0.0, gap))
        else:
            user_gaps.append(86400.0)

        if uid:
            user_last_dt[uid] = dt

        # Ignore accidental double-taps (< 6 seconds) from burst count
        count_15m = 1
        for back_idx in range(idx - 1, -1, -1):
            back_gap = (dt - parsed_dts[back_idx]).total_seconds()
            if back_gap > 900:
                break
            back_uid = (rows[back_idx]["user_uid"] or "").strip()
            if uid and back_uid == uid and back_gap > 6:
                count_15m += 1
        user_rolling_15m.append(count_15m)

    features = []
    for idx, r in enumerate(rows):
        dt = parsed_dts[idx]
        hour_f = dt.hour + dt.minute / 60.0

        # Grace buffer: 9:45 AM to 5:15 PM
        shift_min = SHIFT_START_HOUR - GRACE_BUFFER
        shift_max = SHIFT_END_HOUR + GRACE_BUFFER
        is_outside_shift = 1.0 if (hour_f < shift_min or hour_f >= shift_max) else 0.0

        if hour_f < shift_min:
            off_dist = shift_min - hour_f
        elif hour_f >= shift_max:
            off_dist = hour_f - shift_max
        else:
            off_dist = 0.0

        is_sunday = 1.0 if dt.weekday() == 6 else 0.0
        burst_cnt = float(user_rolling_15m[idx])
        is_rapid = 1.0 if (user_gaps[idx] < 300.0 and user_gaps[idx] > 6.0) else 0.0
        is_unauth = 1.0 if (not r["user_uid"] or not str(r["user_uid"]).strip()) else 0.0

        raw_qty = r["qty_changed"] or 0
        is_restock = 1.0 if raw_qty > 0 else 0.0
        # Withdrawals quantity
        with_qty = float(abs(raw_qty)) if raw_qty < 0 else 0.0
        is_zero_qty_ir = 1.0 if (raw_qty == 0 and (r["ir_broken"] or 0) == 1) else 0.0
        ir_broken = float(r["ir_broken"] or 0)
        temp_c = float(r["temp_c"] or 26.0)

        features.append([
            hour_f,
            is_outside_shift,
            off_dist,
            is_sunday,
            burst_cnt,
            is_rapid,
            is_unauth,
            is_zero_qty_ir,
            ir_broken,
            with_qty,
            is_restock,
            temp_c,
        ])

    return np.array(features, dtype=float), user_rolling_15m, user_gaps


def main():
    if not os.path.exists(DB_PATH):
        print(json.dumps({"total": 0, "outliers": 0, "highScore": "—", "results": []}))
        return

    conn = sqlite3.connect(f"file:{DB_PATH}?mode=ro", uri=True)
    conn.row_factory = sqlite3.Row
    try:
        rows = [
            dict(r)
            for r in conn.execute(
                """
                SELECT event_id, timestamp, tag, event_kind, user_uid,
                       ir_broken, qty_changed, stock_after, temp_c
                FROM events
                ORDER BY timestamp ASC, event_id ASC
                """
            ).fetchall()
        ]
    finally:
        conn.close()

    total = len(rows)
    if total == 0:
        print(json.dumps({"total": 0, "outliers": 0, "highScore": "—", "results": []}))
        return

    # Sort chronologically in Python so mixed UTC (...Z) hardware logs and local synthetic timestamps align
    paired = sorted(
        ((parse_ts(r["timestamp"]), r) for r in rows),
        key=lambda item: (item[0], item[1]["event_id"]),
    )
    parsed_dts = [item[0] for item in paired]
    rows = [item[1] for item in paired]
    X, user_rolling_15m, user_gaps = extract_feature_matrix(rows, parsed_dts)

    scaler = StandardScaler()
    X_scaled = scaler.fit_transform(X)

    # contamination=0.08 assumes ~8% baseline anomaly rate across mixed warehouse logs
    model = IsolationForest(
        n_estimators=150,
        contamination=0.08,
        max_samples="auto",
        random_state=42,
    )
    preds = model.fit_predict(X_scaled)
    raw_dec = model.decision_function(X_scaled)

    # Invert decision_function (lower/negative = shorter tree path = more anomalous) into [0, 1] risk
    d_min, d_max = float(np.min(raw_dec)), float(np.max(raw_dec))
    if d_max - d_min > 1e-9:
        scores = 1.0 - (raw_dec - d_min) / (d_max - d_min)
    else:
        scores = np.zeros(total, dtype=float)

    results = []
    outliers = 0

    for idx, r in enumerate(rows):
        score = float(scores[idx])
        is_outlier = (preds[idx] == -1) or (score >= 0.55)

        if is_outlier:
            outliers += 1

        if score >= 0.70:
            risk = "HIGH"
        elif score >= 0.45:
            risk = "MEDIUM"
        else:
            risk = "LOW"

        if is_outlier:
            reason = explain_anomaly(r, parsed_dts[idx], user_rolling_15m[idx], user_gaps[idx])
        elif (r["tag"] or "").upper() != "AUTHORIZED":
            reason = f"Within statistical baseline (flagged by hardware: {r['tag']})"
        else:
            reason = "Routine authorized transaction"

        results.append({
            "event_id": r["event_id"],
            "timestamp": r["timestamp"],
            "user_uid": r["user_uid"],
            "event_kind": r["event_kind"],
            "score": f"{score:.2f}",
            "risk": risk,
            "reason": reason,
        })

    results.sort(key=lambda item: float(item["score"]), reverse=True)
    high_score = results[0]["score"] if results else "—"

    print(json.dumps({
        "total": total,
        "outliers": outliers,
        "highScore": high_score,
        "results": results,
    }))


if __name__ == "__main__":
    main()
