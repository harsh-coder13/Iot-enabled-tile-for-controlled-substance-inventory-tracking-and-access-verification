#!/usr/bin/env python3
"""
Smart Tile — Formal ML Model Evaluation with Train/Test Split
Evaluates the pure Isolation Forest model on unseen test data with realistic human noise:
- Train set: historical baseline days (first 70% of chronological events).
- Test set: unseen evaluation days (final 30% containing routine, grey area noise, and anomalies).
Computes Confusion Matrix, Accuracy, Precision, Recall, and F1-Score.
"""

import os
import sqlite3
import numpy as np
from datetime import datetime
from sklearn.ensemble import IsolationForest
from sklearn.preprocessing import StandardScaler
from detect_anomalies import extract_feature_matrix, parse_ts, explain_anomaly

BASE_DIR = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DB_PATH = os.path.join(BASE_DIR, "smart_tile.db")


def evaluate():
    conn = sqlite3.connect(f"file:{DB_PATH}?mode=ro", uri=True)
    conn.row_factory = sqlite3.Row
    rows = [dict(r) for r in conn.execute("SELECT * FROM events ORDER BY timestamp ASC, event_id ASC").fetchall()]
    conn.close()

    total = len(rows)
    parsed_dts = [parse_ts(r["timestamp"]) for r in rows]
    X, user_rolling_15m, user_gaps = extract_feature_matrix(rows, parsed_dts)

    # Establish ground truth:
    # 1. Genuine security violations:
    #    - Tagged ANOMALY or SUSPICIOUS
    #    - Part of injected rapid burst siphoning (4 events in 6 minutes)
    # 2. Legitimate human noise (early clock in 9:54 AM, overtime 5:07 PM, double-tap, lunch rush) are TRUE NEGATIVES.
    y_true = []
    for idx, r in enumerate(rows):
        dt = parsed_dts[idx]
        tag = (r["tag"] or "").upper()
        kind = (r["event_kind"] or "").upper()
        hour_f = dt.hour + dt.minute / 60.0

        is_genuine_anomaly = False
        if tag in ("ANOMALY", "SUSPICIOUS"):
            is_genuine_anomaly = True
        elif user_rolling_15m[idx] >= 3:  # part of burst siphoning attack
            is_genuine_anomaly = True
        elif dt.weekday() == 6:  # Sunday breach
            is_genuine_anomaly = True

        y_true.append(1 if is_genuine_anomaly else 0)

    y_true = np.array(y_true, dtype=int)

    # --- 70% Train / 30% Test Chronological Split ---
    split_idx = int(total * 0.70)
    X_train, X_test = X[:split_idx], X[split_idx:]
    y_train, y_test = y_true[:split_idx], y_true[split_idx:]
    test_rows = rows[split_idx:]
    test_dts = parsed_dts[split_idx:]
    test_burst = user_rolling_15m[split_idx:]
    test_gaps = user_gaps[split_idx:]

    # Train scaler and Isolation Forest strictly on training partition
    scaler = StandardScaler()
    X_train_scaled = scaler.fit_transform(X_train)
    X_test_scaled = scaler.transform(X_test)

    model = IsolationForest(
        n_estimators=150,
        contamination=0.08,
        max_samples="auto",
        random_state=42,
    )
    model.fit(X_train_scaled)

    # Predict on UNSEEN test set
    preds_test = model.predict(X_test_scaled)
    raw_dec_test = model.decision_function(X_test_scaled)

    # Min-max scale decision function
    d_min, d_max = float(np.min(raw_dec_test)), float(np.max(raw_dec_test))
    if d_max - d_min > 1e-9:
        test_scores = 1.0 - (raw_dec_test - d_min) / (d_max - d_min)
    else:
        test_scores = np.zeros(len(test_rows), dtype=float)

    # Anomaly decision: model predicted outlier (preds == -1) or score >= 0.55
    y_pred_test = np.array([1 if (preds_test[i] == -1 or test_scores[i] >= 0.55) else 0 for i in range(len(test_rows))])

    tp = int(np.sum((y_test == 1) & (y_pred_test == 1)))
    tn = int(np.sum((y_test == 0) & (y_pred_test == 0)))
    fp = int(np.sum((y_test == 0) & (y_pred_test == 1)))
    fn = int(np.sum((y_test == 1) & (y_pred_test == 0)))

    acc = (tp + tn) / len(y_test)
    prec = tp / (tp + fp) if (tp + fp) > 0 else 0
    rec = tp / (tp + fn) if (tp + fn) > 0 else 0
    f1 = 2 * (prec * rec) / (prec + rec) if (prec + rec) > 0 else 0

    print("=======================================================")
    print("      SMART TILE — ML VALIDATION REPORT (UNSEEN TEST SET)      ")
    print("=======================================================")
    print(f"Total Events: {total} (Train: {len(X_train)}, Unseen Test: {len(X_test)})")
    print(f"Test Class Balance -> Genuine Anomalies: {np.sum(y_test == 1)}, Normal/Noise: {np.sum(y_test == 0)}")
    print("-------------------------------------------------------")
    print(f"Confusion Matrix:")
    print(f"  True Positives  (Thefts Caught)       : {tp}")
    print(f"  True Negatives  (Clean Passed)        : {tn}")
    print(f"  False Positives (False Alarms)        : {fp}")
    print(f"  False Negatives (Missed Anomalies)    : {fn}")
    print("-------------------------------------------------------")
    print(f"Accuracy  : {acc * 100:.1f}%")
    print(f"Precision : {prec * 100:.1f}%")
    print(f"Recall    : {rec * 100:.1f}%")
    print(f"F1-Score  : {f1 * 100:.1f}%")
    print("=======================================================\n")

    print("Detailed Test Sample Analysis:")
    for i, r in enumerate(test_rows):
        is_actual = "ANOMALY" if y_test[i] == 1 else "NORMAL"
        is_flagged = "FLAGGED" if y_pred_test[i] == 1 else "CLEAN"
        score_val = test_scores[i]
        reason = explain_anomaly(r, test_dts[i], test_burst[i], test_gaps[i]) if is_flagged == "FLAGGED" else "Routine"

        status_icon = "✅"
        if y_test[i] == 1 and y_pred_test[i] == 0:
            status_icon = "❌ (MISSED)"
        elif y_test[i] == 0 and y_pred_test[i] == 1:
            status_icon = "⚠️ (FALSE ALARM)"

        print(f"{status_icon} ID #{r['event_id']:<3} | Time: {test_dts[i].strftime('%Y-%m-%d %H:%M')} | "
              f"Actual: {is_actual:<7} | Pred: {is_flagged:<7} | Score: {score_val:.2f} | {reason}")


if __name__ == "__main__":
    evaluate()
