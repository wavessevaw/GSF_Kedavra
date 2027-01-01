#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""Read Gamescope counters and optional battery/memory gauges. Only write CSV to stdout."""
import argparse
import csv
import json
import math
import os
from pathlib import Path
import sys
import time

# Input samples, device identifiers, app_id, filenames and game names never enter CSV.
VECTOR = ("vector_real", "vector_project", "vector_between", "vector_hold",
          "vector_fallback", "vector_retimed", "vector_intent", "vector_miss")
TIMING = ("continuum_slots", "continuum_edges", "continuum_budget_skips")
OPTIONAL = VECTOR + TIMING + (
    "vector_mlp", "pulse_joint_pairs", "pulse_joint_uses", "pulse_turns",
    "pulse_lead_samples", "input_braked", "input_retimed", "beat_gaps", "beat_repaints",
    "beat_late_skips", "predict_current_pair", "predict_pressure", "predict_project",
    "predict_bridge", "predict_settle", "predict_samples", "projection_checks",
    "projection_misses", "over_budget", "analysis_pairs", "unsupported", "ring_miss",
    "resync", "degrade", "flip_cut")
PRESENT = ("flips", "sources", "flip_real", "flip_gen", "flip_repeat",
           "flip_unknown", "flip_missed", "flip_uneven")
CONTEXT = ("app_id", "refresh_ns", "width", "height", "transfer", "policy",
           "req_multiplier", "req_base_fps", "req_auto_floor", "cap_fps", "predictive_version")
INPUTS = {"off", "unavailable", "denied", "ambiguous", "gamepad", "virtual"}


def counter(x):
    return type(x) is int and 0 <= x < (1 << 64)


def delta(a, b, name):
    x, y = a.get(name), b.get(name)
    if counter(x) and counter(y) and x <= y:
        return y - x


def predictor_ms(a, b, samples):
    if not samples or a.get("timestamps") is not True or b.get("timestamps") is not True:
        return None
    x, y = a.get("predict_us_sum"), b.get("predict_us_sum")
    if all(counter(v) or (type(v) is float and math.isfinite(v)) for v in (x, y)) and 0 <= x <= y:
        return (y - x) / (1000 * samples)


class Windows:
    """Consume adjacent snapshots. Empty cells stand for missing or inconsistent data."""
    def __init__(self):
        self.prev = None
        self.segment = 0

    def feed(self, s):
        if (not isinstance(s, dict) or s.get("steam_ui") is not False or
                s.get("state") != "active" or not s.get("app_id") or
                not counter(s.get("time_ns")) or not counter(s.get("refresh_ns")) or
                not s["refresh_ns"] or not all(counter(s.get(k)) for k in PRESENT)):
            self.prev = None
            return
        a = self.prev
        if a is None or any(a.get(k) != s.get(k) for k in CONTEXT) or ("vector_real" in a) != ("vector_real" in s):
            self.prev = s.copy()
            self.segment += 1
            return
        dt = (s["time_ns"] - a["time_ns"]) / 1e9
        if 0 <= dt < .2:
            return  # same status file, or less than the minimum useful interval
        self.prev = s.copy()
        counts = {k: delta(a, s, k) for k in PRESENT}
        if not .2 <= dt <= 5 or None in counts.values():
            self.segment += 1
            return

        period = s["refresh_ns"]
        known = counts["flip_real"] + counts["flip_gen"]
        shown = known + counts["flip_repeat"] + counts["flip_unknown"]
        r = {"segment": self.segment, "seconds": dt, "refresh_hz": 1e9 / period,
             "cap_fps": s.get("cap_fps") if counter(s.get("cap_fps")) else None,
             "sdr": int(s["transfer"] == "sdr") if "transfer" in s else None,
             "source_fps": counts["sources"] / dt, "known_display_fps": known / dt,
             "pace_pct": None, "regular_new": None, "slots": None, **counts}
        elapsed = delta(a, s, "flip_ns")
        good = delta(a, s, "flip_ontime")
        # Follow Decky's Rates.update. Never credit unclassified or repeated flips.
        if (a.get("flip_ns") and elapsed and good is not None and
                counts["flip_unknown"] == 0 and shown == counts["flips"] and
                good <= min(known, shown - counts["flip_uneven"]) and
                abs(elapsed - dt * 1e9) <= 1.5 * period):
            slots = max(shown + counts["flip_missed"], round(elapsed / period))
            if slots:
                r.update(regular_new=good, slots=slots, pace_pct=100 * good / slots)
        r.update({k: delta(a, s, k) for k in OPTIONAL})
        r["predict_ms"] = predictor_ms(a, s, r["predict_samples"])
        p95 = s.get("warp_p95_us")
        r["warp_p95_us"] = p95 if type(p95) in (float,int) and math.isfinite(p95) and 0 < p95 < 1e6 else None
        enabled = s.get("coverage_enabled")
        r["coverage_enabled"] = int(enabled) if type(enabled) is bool else None
        source = s.get("input_source")
        r["input_source"] = source if isinstance(source, str) and source in INPUTS else None
        for key in ("input_confidence", "input_pairs", "predict_delay_slots"):
            r[key] = s.get(key) if counter(s.get(key)) else None
        return r


def gauges(power_supply=Path("/sys/class/power_supply"), meminfo=Path("/proc/meminfo")):
    """Optional point samples only. Battery discharge includes the whole device."""
    watts = available = None
    try:
        for line in meminfo.read_text().splitlines():
            if line.startswith("MemAvailable:"):
                available = int(line.split()[1]) / 1024
                break
    except (OSError, ValueError, IndexError):
        pass
    try:
        batteries = list(power_supply.glob("BAT*"))
        if len(batteries) == 1 and (batteries[0] / "status").read_text().strip() == "Discharging":
            power = int((batteries[0] / "power_now").read_text())
            if power > 0:
                watts = power / 1e6
    except (OSError, ValueError):
        pass
    return {"battery_discharge_w": watts, "mem_available_mib": available}


def summarize(rows):
    """Combine valid intervals in a single run. Also report actual coverage."""
    groups = {}
    for r in rows:
        groups.setdefault(int(r["segment"]), []).append(r)
    for segment, windows in groups.items():
        def total(key, subset=windows):
            return sum(float(row[key]) for row in subset)
        duration = total("seconds")
        out = {"segment": segment, "seconds": duration, "source_fps": total("sources") / duration,
               "known_display_fps": (total("flip_real")+total("flip_gen")) / duration}
        for key in ("flip_repeat", "flip_unknown", "flip_missed", "flip_uneven", *VECTOR, *TIMING):
            subset = [r for r in windows if r.get(key) not in ("", None)]
            out[key] = int(total(key)) if len(subset) == len(windows) else None
        timed = [r for r in windows if r["slots"] not in ("", None)]
        out["pace_coverage_s"] = total("seconds", timed)
        out["pace_pct"] = 100 * total("regular_new", timed) / total("slots", timed) if timed else None
        for key, weight in (("predict_ms", "predict_samples"), ("battery_discharge_w", "seconds")):
            subset = [r for r in windows if r.get(key) not in ("", None)]
            count = total(weight, subset)
            out[key] = sum(float(r[key])*float(r[weight]) for r in subset) / count if count else None
            out[key + "_coverage_s"] = total("seconds", subset)
        yield out


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("seconds", type=int, nargs="?", default=120)
    runtime = Path(os.environ.get("XDG_RUNTIME_DIR") or "/run/user/" + str(os.getuid()))
    parser.add_argument("--status", type=Path, default=runtime / "kedavra-status.json")
    parser.add_argument("--summary", type=Path, help="print one weighted CSV summary per active segment")
    args = parser.parse_args()
    if args.summary:
        with args.summary.open(newline="") as src:
            writer = None
            for row in summarize(csv.DictReader(src)):
                if writer is None:
                    writer = csv.DictWriter(sys.stdout, fieldnames=row.keys())
                    writer.writeheader()
                writer.writerow(row)
            if writer is None:
                raise SystemExit("No usable rows")
        return
    if args.seconds <= 0:
        parser.error("seconds must be positive")
    w = Windows()
    deadline = time.monotonic() + args.seconds
    writer = None
    while time.monotonic() < deadline:
        try:
            s = json.loads(args.status.read_text())
        except (OSError, ValueError):
            s = None
        row = w.feed(s)
        if row:
            row.update(gauges())
            if writer is None:
                writer = csv.DictWriter(sys.stdout, fieldnames=row.keys())
                writer.writeheader()
            writer.writerow(row)
            sys.stdout.flush()
        time.sleep(.5)
    if writer is None:
        raise SystemExit("No usable active game intervals in " + str(args.status))


if __name__ == "__main__":
    main()
