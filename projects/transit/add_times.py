"""
add_times.py  (v3)

Reads corridor_track_segments.csv.  For each station:
  - carves a physics-based DECEL zone from the segment preceding it
  - carves a physics-based ACCEL zone from the segment following it
  - inserts a 2-minute STATION dwell row

Braking/acceleration distance: d = V²/(2a), a = 1.3 mph/s service deceleration
(APTA industry practice, midpoint of 1.2–1.5 mph/s range):
  79 mph → 0.67 mi   (Michigan Line, Class 4)
  60 mph → 0.38 mi   (CN Holly Sub, Class 3)
Effective speed through decel/accel zones = max_speed / 2.

Stations (CSV milepost scale):
  Ann Arbor         MP  0.00   (terminal — accel only)
  Dearborn          MP 39.57
  Detroit (New Ctr) MP 46.72
  Royal Oak         MP 55.65
  Troy              MP 60.22
  Pontiac           MP 68.20   (terminal — decel only)

Writes corridor_with_times.csv.
"""

import pandas as pd

# Service deceleration rate: 1.3 mph/s (APTA industry practice, midpoint of
# 1.2–1.5 mph/s range).  Braking distance d = V² / (2a):
#   79 mph → 0:  (115.93 ft/s)² / (2 × 1.907 ft/s²) = 3,524 ft = 0.67 mi
#   60 mph → 0:  (88.00 ft/s)² / (2 × 1.907 ft/s²)  = 2,031 ft = 0.38 mi
# Acceleration mirrors deceleration (same distance, same average speed V/2).
DECEL_79 = 0.67   # miles  — Michigan Line / Class 4 (79 mph)
DECEL_60 = 0.38   # miles  — CN Holly Sub / Class 3 (60 mph)

DWELL_MIN    = 2.0
CORRIDOR_END = 68.20
INPUT_CSV    = "corridor_track_segments.csv"
OUTPUT_CSV   = "corridor_with_times.csv"

# decel_mi = braking distance on the APPROACH to the station
# accel_mi = acceleration distance on DEPARTURE from the station
# Terminals use 0.0 for the non-applicable direction.
STATIONS = [
    {"name": "Ann Arbor",         "mp":  0.00, "decel_mi": 0.00,     "accel_mi": DECEL_79},
    {"name": "Dearborn",          "mp": 39.57, "decel_mi": DECEL_79, "accel_mi": DECEL_79},
    {"name": "Detroit (New Ctr)", "mp": 46.72, "decel_mi": DECEL_79, "accel_mi": DECEL_79},
    {"name": "Royal Oak",         "mp": 55.65, "decel_mi": DECEL_79, "accel_mi": DECEL_79},
    {"name": "Troy",              "mp": 60.22, "decel_mi": DECEL_79, "accel_mi": DECEL_79},
    {"name": "Pontiac",           "mp": 68.20, "decel_mi": DECEL_79, "accel_mi": 0.00},
]

STATION_MPs = {s["mp"]: s["name"] for s in STATIONS}


# ── Helpers ───────────────────────────────────────────────────────────────────

def decel_accel_ranges():
    """Return list of (zone_start, zone_end) that are decel/accel zones."""
    zones = []
    for s in STATIONS:
        mp = s["mp"]
        if s["decel_mi"] > 0:
            d_start = max(0.0, mp - s["decel_mi"])
            zones.append((d_start, mp))
        if s["accel_mi"] > 0:
            a_end = min(CORRIDOR_END, mp + s["accel_mi"])
            zones.append((mp, a_end))
    return zones


def in_decel_accel(mid, zones):
    for (a, b) in zones:
        if a <= mid <= b:
            return True
    return False


def split_at(seg, points):
    """
    Split a segment dict at each milepost in `points` that falls strictly
    inside (seg_start, seg_end).  Returns ordered list of segment dicts.
    """
    s = seg["mp_from_ann_arbor_start"]
    e = seg["mp_from_ann_arbor_end"]
    inner = sorted(p for p in points if s < round(p, 6) < e)
    if not inner:
        return [seg]
    bounds = [s] + inner + [e]
    result = []
    for i in range(len(bounds) - 1):
        sub = dict(seg)
        sub["mp_from_ann_arbor_start"] = round(bounds[i],   4)
        sub["mp_from_ann_arbor_end"]   = round(bounds[i+1], 4)
        sub["segment_miles"]           = round(bounds[i+1] - bounds[i], 4)
        result.append(sub)
    return result


def travel_time(miles, max_speed, is_da):
    """Minutes at max_speed (standard) or max_speed/2 (decel/accel)."""
    try:
        spd = float(max_speed)
    except (ValueError, TypeError):
        return 0.0
    if spd <= 0:
        return 0.0
    eff = spd / 2 if is_da else spd
    return round(float(miles) / eff * 60, 2)


def make_station_row(name, mp):
    return {
        "row_type":                    "STATION",
        "seg_type":                    "station",
        "segment_id":                  "",
        "subdivision":                 name,
        "owner_railroad":              "",
        "trackage_rights":             "",
        "mp_from_ann_arbor_start":     mp,
        "mp_from_ann_arbor_end":       mp,
        "segment_miles":               0.0,
        "num_tracks":                  "",
        "passenger_service":           "Y",
        "fra_class_est":               "",
        "max_speed_passenger_mph_est": "",
        "effective_speed_mph":         0,
        "seg_time_min":                0.0,
        "dwell_min":                   DWELL_MIN,
        "data_source":                 "station_mileposts.csv",
        "notes":                       f"{name} — 2-min dwell",
    }


# ── Main ──────────────────────────────────────────────────────────────────────

def main():
    df = pd.read_csv(INPUT_CSV)
    da_zones = decel_accel_ranges()

    # All split points = station MPs + decel-zone starts + accel-zone ends
    split_pts = set()
    for s in STATIONS:
        mp = s["mp"]
        split_pts.add(mp)
        if s["decel_mi"] > 0:
            split_pts.add(max(0.0, mp - s["decel_mi"]))
        if s["accel_mi"] > 0:
            split_pts.add(min(CORRIDOR_END, mp + s["accel_mi"]))

    # ── Phase 1: split all original segments at split points ──────────────────
    sub_segs = []
    for _, row in df.iterrows():
        sub_segs.extend(split_at(row.to_dict(), split_pts))

    # ── Phase 2: label each sub-segment and compute travel time ───────────────
    for seg in sub_segs:
        mid  = (seg["mp_from_ann_arbor_start"] + seg["mp_from_ann_arbor_end"]) / 2
        is_da = in_decel_accel(mid, da_zones)
        seg["row_type"] = "segment"
        seg["seg_type"] = "decel_accel" if is_da else "standard"
        try:
            max_spd = float(seg["max_speed_passenger_mph_est"])
        except (ValueError, TypeError):
            max_spd = 0.0
        seg["effective_speed_mph"] = max_spd / 2 if is_da else max_spd
        seg["seg_time_min"] = travel_time(
            seg["segment_miles"], max_spd, is_da
        )
        seg["dwell_min"] = 0.0

    # ── Phase 3: interleave station rows ──────────────────────────────────────
    ordered = []
    for seg in sub_segs:
        mp_start = round(seg["mp_from_ann_arbor_start"], 4)
        # Insert station row if one sits at this mp
        if mp_start in STATION_MPs:
            ordered.append(make_station_row(STATION_MPs[mp_start], mp_start))
        ordered.append(seg)

    # Pontiac sits at the corridor end (no segment starts after it)
    ordered.append(make_station_row(STATION_MPs[CORRIDOR_END], CORRIDOR_END))

    # ── Phase 4: sequential segment IDs ───────────────────────────────────────
    seg_n = 1
    for r in ordered:
        if r["row_type"] == "segment":
            r["segment_id"] = seg_n
            seg_n += 1
        else:
            r["segment_id"] = ""

    # ── Phase 5: NB elapsed times ─────────────────────────────────────────────
    elapsed = 0.0
    for r in ordered:
        r["elapsed_nb_arrive_min"] = round(elapsed, 2)
        elapsed += r.get("dwell_min", 0.0) + r.get("seg_time_min", 0.0)
        r["elapsed_nb_depart_min"] = round(elapsed, 2)

    total_min = elapsed

    # ── Phase 6: SB elapsed times (mirror of NB) ──────────────────────────────
    for r in ordered:
        r["elapsed_sb_arrive_min"] = round(total_min - r["elapsed_nb_depart_min"], 2)
        r["elapsed_sb_depart_min"] = round(total_min - r["elapsed_nb_arrive_min"],  2)

    # ── Write output ──────────────────────────────────────────────────────────
    cols = [
        "row_type", "seg_type", "segment_id",
        "subdivision", "owner_railroad", "trackage_rights",
        "mp_from_ann_arbor_start", "mp_from_ann_arbor_end", "segment_miles",
        "num_tracks", "passenger_service", "fra_class_est",
        "max_speed_passenger_mph_est", "effective_speed_mph",
        "seg_time_min", "dwell_min",
        "elapsed_nb_arrive_min", "elapsed_nb_depart_min",
        "elapsed_sb_arrive_min", "elapsed_sb_depart_min",
        "data_source", "notes",
    ]
    out = pd.DataFrame(ordered)[cols]
    out.to_csv(OUTPUT_CSV, index=False)

    # ── Summary ───────────────────────────────────────────────────────────────
    stations_df = out[out["row_type"] == "STATION"]
    n_seg  = (out["row_type"] == "segment").sum()
    n_std  = ((out["row_type"] == "segment") & (out["seg_type"] == "standard")).sum()
    n_da   = ((out["row_type"] == "segment") & (out["seg_type"] == "decel_accel")).sum()

    print(f"\nTotal one-way trip time: {total_min:.1f} min  ({total_min/60:.2f} hrs)")
    print(f"\n{'Station':<22} {'NB arrive':>10} {'NB depart':>10} "
          f"{'SB arrive':>10} {'SB depart':>10}")
    print("─" * 66)
    for _, r in stations_df.iterrows():
        print(f"{r['subdivision']:<22} "
              f"{r['elapsed_nb_arrive_min']:>10.1f} "
              f"{r['elapsed_nb_depart_min']:>10.1f} "
              f"{r['elapsed_sb_arrive_min']:>10.1f} "
              f"{r['elapsed_sb_depart_min']:>10.1f}")

    print(f"\nSegment rows: {n_seg}  ({n_std} standard, {n_da} decel/accel)")
    print(f"Station rows: {len(stations_df)}")
    print(f"Written to:   {OUTPUT_CSV}")


if __name__ == "__main__":
    main()
