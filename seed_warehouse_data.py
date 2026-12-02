#!/usr/bin/env python3
"""
Smart Tile — Realistic Synthetic Warehouse Data Generator with Human Noise
Simulates a functioning warehouse with realistic "grey area" variations:
- Normal operating shift: 10:00 AM – 5:00 PM (Monday through Saturday).
- Legitimate employees: '13 6B 9B FA', '13 35 63 FA', '94 65 92 49'.
- Clean routine transactions and regular restocking.
- Realistic Human Noise (Grey Areas):
  * Shift boundary fuzz: clocking in at 9:55 AM or finishing up at 5:08 PM.
  * Accidental double-tap: employee taps badge twice within 4 seconds.
  * Lunch rush: multiple distinct employees using the tile within 5 minutes.
- Injected Security Anomalies:
  * Night theft (02:18 AM)
  * Early dawn breach (04:35 AM)
  * Midnight idle IR beam loitering (01:12 AM)
  * Dummy item swap during shift (IR broken, 0 net weight change)
  * Rapid repeat siphoning burst (4 consecutive withdrawals in 6 mins by same user)
  * Sunday off-hours warehouse breach
  * Unregistered badge tap (intruder)
"""

import os
import random
import sqlite3
from datetime import datetime, timedelta

BASE_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DB_PATH = os.path.join(BASE_DIR, "smart_tile.db")

USERS = ["13 6B 9B FA", "13 35 63 FA", "94 65 92 49"]
UNIT_G = 50.0  # nominal 50 grams per unit


def generate_data(num_days=7):
    conn = sqlite3.connect(DB_PATH)
    cur = conn.cursor()

    cur.execute("DELETE FROM events")
    cur.execute("DELETE FROM telemetry")

    now = datetime.now().replace(microsecond=0)
    start_date = (now - timedelta(days=num_days - 1)).replace(hour=0, minute=0, second=0)

    stock = 25
    events = []
    telemetry = []

    for day_offset in range(num_days):
        current_day = start_date + timedelta(days=day_offset)
        is_sunday = current_day.weekday() == 6

        # --- A. Telemetry snapshots across the day (every 30 mins) ---
        for half_hour in range(48):
            tel_time = current_day + timedelta(minutes=half_hour * 30)
            if tel_time > now:
                break
            hour_f = tel_time.hour + tel_time.minute / 60.0
            temp_var = 23.5 + 7.0 * (0.5 * (1.0 - (abs(hour_f - 14.0) / 10.0)))
            temp_c = round(max(22.0, min(32.5, temp_var + random.uniform(-0.6, 0.6))), 1)
            press_hpa = round(1012.0 + random.uniform(-2.5, 2.5), 1)
            weight_g = round(stock * UNIT_G + random.uniform(-1.5, 1.5), 1)

            telemetry.append((
                tel_time.isoformat(),
                "MONITORING",
                weight_g,
                stock,
                temp_c,
                press_hpa
            ))

        # --- B. Warehouse Events ---
        if is_sunday:
            # Sunday breach anomaly: Warehouse is closed, someone takes 2 units at 14:20
            event_time = current_day.replace(hour=14, minute=20, second=15)
            if event_time <= now:
                qty = -2
                stock = max(1, stock + qty)
                events.append((
                    event_time.isoformat(),
                    "ANOMALY",
                    "UNAUTHORIZED_WITHDRAWAL",
                    "13 35 63 FA",
                    1,
                    qty,
                    stock,
                    28.2,
                    "/images/EVT_SUN_THEFT.jpg"
                ))
            continue

        # Weekdays: Routine Operations between 10:00 AM and 5:00 PM
        # Restock if low
        if stock < 10:
            restock_time = current_day.replace(hour=10, minute=12, second=0)
            if restock_time <= now:
                restock_qty = 15
                stock += restock_qty
                events.append((
                    restock_time.isoformat(),
                    "AUTHORIZED",
                    "ITEM_RESTOCK",
                    "13 6B 9B FA",
                    1,
                    restock_qty,
                    stock,
                    26.4,
                    None
                ))

        # 1. Normal shift withdrawals (~12 to 16 per day)
        num_routine = random.randint(12, 16)
        step_minutes = int((7 * 60) / (num_routine + 1))

        for i in range(num_routine):
            minute_offset = (i + 1) * step_minutes + random.randint(-10, 10)
            minute_offset = max(8, min(412, minute_offset))
            evt_time = current_day.replace(hour=10, minute=0, second=0) + timedelta(minutes=minute_offset)
            if evt_time > now:
                break

            qty = random.choice([-1, -1, -1, -2])
            if stock + qty < 2:
                stock += 15
                events.append((
                    evt_time.isoformat(),
                    "AUTHORIZED",
                    "ITEM_RESTOCK",
                    "13 6B 9B FA",
                    1,
                    15,
                    stock,
                    28.5,
                    None
                ))
                continue

            stock += qty
            user = random.choice(USERS)
            temp = round(26.0 + (evt_time.hour - 10) * 0.7 + random.uniform(-0.5, 0.5), 1)

            events.append((
                evt_time.isoformat(),
                "AUTHORIZED",
                "AUTHORIZED_WITHDRAWAL",
                user,
                1,
                qty,
                stock,
                temp,
                None
            ))

        # --- C. Realistic Human Noise (Borderline/Grey Area Events) ---
        # Noise 1: Shift boundary fuzz — early arrival (09:54 AM) on Day -6
        if day_offset == 1:
            early_norm = current_day.replace(hour=9, minute=54, second=20)
            if early_norm <= now:
                stock = max(1, stock - 1)
                events.append((
                    early_norm.isoformat(),
                    "AUTHORIZED",
                    "AUTHORIZED_WITHDRAWAL",
                    "13 35 63 FA",
                    1,
                    -1,
                    stock,
                    25.1,
                    None
                ))

        # Noise 2: Shift boundary fuzz — late overtime (05:07 PM) on Day -4
        if day_offset == 3:
            late_norm = current_day.replace(hour=17, minute=7, second=45)
            if late_norm <= now:
                stock = max(1, stock - 1)
                events.append((
                    late_norm.isoformat(),
                    "AUTHORIZED",
                    "AUTHORIZED_WITHDRAWAL",
                    "94 65 92 49",
                    1,
                    -1,
                    stock,
                    29.5,
                    None
                ))

        # Noise 3: Accidental double-tap — user taps card twice in 4 seconds on Day -3
        if day_offset == 4:
            tap1_time = current_day.replace(hour=11, minute=30, second=10)
            tap2_time = current_day.replace(hour=11, minute=30, second=14)
            if tap2_time <= now:
                stock = max(1, stock - 1)
                events.append((
                    tap1_time.isoformat(),
                    "AUTHORIZED",
                    "AUTHORIZED_WITHDRAWAL",
                    "13 6B 9B FA",
                    1,
                    -1,
                    stock,
                    27.4,
                    None
                ))
                # Second tap: 0 items taken, legitimate human mistake
                events.append((
                    tap2_time.isoformat(),
                    "AUTHORIZED",
                    "AUTHORIZED_WITHDRAWAL",
                    "13 6B 9B FA",
                    0,
                    0,
                    stock,
                    27.4,
                    None
                ))

        # Noise 4: Lunch rush cluster — 3 distinct workers legitimately withdraw within 4 mins on Day -2
        if day_offset == 5:
            rush_start = current_day.replace(hour=13, minute=15, second=0)
            for r_idx, r_user in enumerate(USERS):
                r_time = rush_start + timedelta(seconds=r_idx * 75)
                if r_time <= now:
                    stock = max(1, stock - 1)
                    events.append((
                        r_time.isoformat(),
                        "AUTHORIZED",
                        "AUTHORIZED_WITHDRAWAL",
                        r_user,
                        1,
                        -1,
                        stock,
                        28.9,
                        None
                    ))

        # --- D. Injected Clear Security Anomalies ---
        # Anomaly 1: Night Theft at 02:18 AM on Day -5
        if day_offset == 2:
            night_time = current_day.replace(hour=2, minute=18, second=10)
            if night_time <= now:
                qty = -2
                stock = max(1, stock + qty)
                events.append((
                    night_time.isoformat(),
                    "ANOMALY",
                    "UNAUTHORIZED_WITHDRAWAL",
                    "13 6B 9B FA",
                    1,
                    qty,
                    stock,
                    23.8,
                    "/images/EVT_NIGHT_THEFT.jpg"
                ))

        # Anomaly 2: Midnight Idle IR Loitering at 01:12 AM on Day -4
        if day_offset == 3:
            loiter_time = current_day.replace(hour=1, minute=12, second=45)
            if loiter_time <= now:
                events.append((
                    loiter_time.isoformat(),
                    "SUSPICIOUS",
                    "IDLE_IR_TRIGGER",
                    None,
                    1,
                    0,
                    stock,
                    23.2,
                    "/images/EVT_IDLE_IR.jpg"
                ))

        # Anomaly 3: Multi-item rapid siphoning burst at 02:40 PM on Day -3
        # (same worker taking 1 item 4 times in 6 minutes)
        if day_offset == 4:
            burst_user = "13 35 63 FA"
            burst_start = current_day.replace(hour=14, minute=40, second=10)
            burst_deltas = [0, 90, 185, 310]
            for b_idx, d_sec in enumerate(burst_deltas):
                b_time = burst_start + timedelta(seconds=d_sec)
                if b_time <= now:
                    stock = max(1, stock - 1)
                    events.append((
                        b_time.isoformat(),
                        "AUTHORIZED",
                        "AUTHORIZED_WITHDRAWAL",
                        burst_user,
                        1,
                        -1,
                        stock,
                        29.8,
                        None
                    ))

        # Anomaly 4: Dummy item swap at 03:20 PM on Day -2
        # (hand in beam, but 0 net weight change)
        if day_offset == 5:
            swap_time = current_day.replace(hour=15, minute=20, second=30)
            if swap_time <= now:
                events.append((
                    swap_time.isoformat(),
                    "SUSPICIOUS",
                    "POSSIBLE_ITEM_SWAP",
                    "94 65 92 49",
                    1,
                    0,
                    stock,
                    30.1,
                    "/images/EVT_ITEM_SWAP.jpg"
                ))

        # Anomaly 5: Unregistered badge intruder at 11:45 PM on Day -1
        if day_offset == 6:
            unauth_time = current_day.replace(hour=23, minute=45, second=20)
            if unauth_time <= now:
                events.append((
                    unauth_time.isoformat(),
                    "ANOMALY",
                    "UNAUTHORIZED_RFID",
                    "E2 8A 19 CC",
                    0,
                    0,
                    stock,
                    24.6,
                    "/images/EVT_UNAUTH_RFID.jpg"
                ))

        # Anomaly 6: Early dawn theft at 04:35 AM on Day 0 (Today)
        if day_offset == 6:
            early_theft = current_day.replace(hour=4, minute=35, second=5)
            if early_theft <= now:
                qty = -2
                stock = max(1, stock + qty)
                events.append((
                    early_theft.isoformat(),
                    "ANOMALY",
                    "UNAUTHORIZED_WITHDRAWAL",
                    "13 6B 9B FA",
                    1,
                    qty,
                    stock,
                    23.9,
                    "/images/EVT_EARLY_BREACH.jpg"
                ))

    # Sort strictly chronologically
    events.sort(key=lambda x: x[0])
    telemetry.sort(key=lambda x: x[0])

    cur.executemany(
        """
        INSERT INTO telemetry (timestamp, tile_state, weight_g, stock_count, temp_c, pressure_hpa)
        VALUES (?, ?, ?, ?, ?, ?)
        """,
        telemetry
    )

    cur.executemany(
        """
        INSERT INTO events (timestamp, tag, event_kind, user_uid, ir_broken, qty_changed, stock_after, temp_c, photo_proof)
        VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?)
        """,
        events
    )

    conn.commit()
    conn.close()

    print(f"Generated {len(events)} events (routine + human noise + security anomalies) & {len(telemetry)} telemetry records.")


if __name__ == "__main__":
    generate_data(7)
