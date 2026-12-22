"""
run_logit.py  —  Step 4

Flat multinomial logit (softmax) over 7 travel alternatives.

Alternatives (full-trip generalised cost = b_time*time + b_cost*cost + ASC):
  rail_walk   access by walk  + wait + rail + egress(walk)
  rail_bike   access by bike  + wait + rail + egress(walk)
  rail_drive  access by drive + wait + rail + egress(walk)  [park-and-ride]
  drive       drive all the way home→work
  walk        walk all the way
  bike        bike all the way
  loc         local transit — fixed utility constant U_local

Egress is a single shared walk term across all three rail paths.

Reads:
  corridor_od_filtered.csv   — filtered O-D pairs with station assignments
  corridor_with_times.csv    — station schedule (NB/SB elapsed times)

Writes:
  corridor_od_logit.csv        — per-pair probabilities + riders
  output_station_pairs.csv     — riders aggregated by station pair
  output_home_municipality.csv — riders aggregated by home zone
  output_work_municipality.csv — riders aggregated by work zone
"""

import numpy as np
import pandas as pd

# ── Model parameters ──────────────────────────────────────────────────────────

B_TIME            = 0.30    # disutility per minute (USDOT VOT $17.80/hr)
B_COST            = 1.00    # disutility per dollar (normalisation anchor)
ASC_RAIL          = 0.0
ASC_DRIVE         = 0.0
ASC_WALK          = 0.0
ASC_BIKE          = 0.0
# Local transit: distance-dependent utility V_loc = U_LOCAL_BASE - U_LOCAL_SLOPE * d_km
# Calibrated so corridor-wide transit share ≈ 4% (ACS 2021: Detroit MSA transit commute share).
# At d=5 km: -15.5 (competitive for inner-city pairs)
# At d=15 km: -20.5 (weak)
# At d=30 km: -28.0 (negligible)
U_LOCAL_BASE      = -14.0
U_LOCAL_SLOPE     =   0.5   # utility units per km of trip distance

# Cycling physical effort penalty beyond travel time (Wardman, Tight & Page 2007,
# Transportation Research A): cyclists perceive effort equivalent to ~3 min/km
# of additional discomfort above pure travel time, especially for commutes.
# 3 min/km × b_time=0.30 = 0.9 ≈ 1.0 utility units per km.
# Equivalent perceived cycling speed: 19.3 / (1 + 1.0/0.934) ≈ 9.3 km/h effective.
BIKE_EFFORT_PER_KM = 1.0    # utility units per km straight-line trip distance

HEADWAY_MIN       = 30.0
WAIT_MIN          = HEADWAY_MIN / 2   # 15.0

FARE_RAIL         = 5.00    # one-way fare ($)
PARKING_PNR       = 0.00    # park-and-ride at home station ($ / day)

# Destination parking by WORK station — applied to drive-all-the-way alternative only.
# Reflects actual daily parking rates at each employment cluster (2024 approx):
#   Ann Arbor: campus/downtown meters & structures  $8
#   Dearborn:  mixed surface/structure              $3
#   Detroit:   downtown New Center structures       $12
#   Royal Oak: surface lots, mostly market-rate     $2
#   Troy:      suburban office park, largely free   $1
#   Pontiac:   free surface lots                    $1
PARKING_BY_STATION = {
    0:  8.0,   # Ann Arbor
    1:  3.0,   # Dearborn
    2: 12.0,   # Detroit (New Ctr)
    3:  2.0,   # Royal Oak
    4:  1.0,   # Troy
    5:  1.0,   # Pontiac
}
COST_DRIVE_PERMILE= 0.21    # AAA 2024 variable out-of-pocket ($ / mile)

DETOUR_FACTOR     = 1.3     # straight-line → network distance multiplier
SPEED_WALK_KMH    = 4.8
SPEED_BIKE_KMH    = 19.3
SPEED_DRIVE_KMH   = 48.3    # urban network speed (signals + turns; not highway)
KM_PER_MILE       = 1.60934

STATION_NAMES = [
    "Ann Arbor",
    "Dearborn",
    "Detroit (New Ctr)",
    "Royal Oak",
    "Troy",
    "Pontiac",
]

# ── Helpers ───────────────────────────────────────────────────────────────────

def haversine_km(lat1, lon1, lat2, lon2):
    """Vectorised haversine distance in km."""
    R = 6371.0
    phi1, phi2 = np.radians(lat1), np.radians(lat2)
    dphi = np.radians(lat2 - lat1)
    dlam = np.radians(lon2 - lon1)
    a = np.sin(dphi / 2)**2 + np.cos(phi1) * np.cos(phi2) * np.sin(dlam / 2)**2
    return 2 * R * np.arcsin(np.sqrt(np.clip(a, 0, 1)))


def build_rail_time_matrix(times_csv):
    """
    Build 6×6 matrix of in-vehicle rail times (minutes, dwell excluded).
    NB (i < j): nb_arrive[j] - nb_depart[i]
    SB (i > j): sb_arrive[j] - sb_depart[i]
    """
    df = pd.read_csv(times_csv)
    stn = df[df["row_type"] == "STATION"].set_index("subdivision")

    n = len(STATION_NAMES)
    mat = np.zeros((n, n))
    for i, si in enumerate(STATION_NAMES):
        for j, sj in enumerate(STATION_NAMES):
            if i == j:
                continue
            if i < j:   # northbound
                mat[i, j] = stn.loc[sj, "elapsed_nb_arrive_min"] \
                           - stn.loc[si, "elapsed_nb_depart_min"]
            else:        # southbound
                mat[i, j] = stn.loc[sj, "elapsed_sb_arrive_min"] \
                           - stn.loc[si, "elapsed_sb_depart_min"]
    return mat


def softmax(V):
    """Numerically stable row-wise softmax. V shape: (N, K)."""
    V_max = V.max(axis=1, keepdims=True)
    ev = np.exp(V - V_max)
    return ev / ev.sum(axis=1, keepdims=True)


# ── Main ──────────────────────────────────────────────────────────────────────

def main():
    print("Loading inputs …")
    df = pd.read_csv("corridor_od_filtered.csv", dtype={
        "h_geocode": str, "w_geocode": str,
        "h_ctycsub": str, "w_ctycsub": str,
    })
    print(f"  {len(df):,} O-D pairs")

    rail_t = build_rail_time_matrix("corridor_with_times.csv")

    print("\nRail time matrix (minutes, in-vehicle, dwell excluded):")
    hdr = f"{'':>22}" + "".join(f"{n:>10}" for n in
                                ["AnnArb","Dearbrn","Detroit","RylOak","Troy","Pontiac"])
    print("  " + hdr)
    for i, name in enumerate(STATION_NAMES):
        row = f"  {name:<22}" + "".join(
            f"{rail_t[i,j]:>10.1f}" if i != j else f"{'—':>10}"
            for j in range(len(STATION_NAMES))
        )
        print(row)

    # ── Access / egress times ─────────────────────────────────────────────────
    d_h = df["h_dist_km"].values   # home block → home station (km)
    d_w = df["w_dist_km"].values   # work block → work station (km)

    t_access_walk  = (d_h * DETOUR_FACTOR / SPEED_WALK_KMH)  * 60
    t_access_bike  = (d_h * DETOUR_FACTOR / SPEED_BIKE_KMH)  * 60
    t_access_drive = (d_h * DETOUR_FACTOR / SPEED_DRIVE_KMH) * 60
    t_egress       = (d_w * DETOUR_FACTOR / SPEED_WALK_KMH)  * 60

    # ── Rail in-vehicle time (matrix lookup) ──────────────────────────────────
    hi = df["h_station_idx"].values.astype(int)
    wi = df["w_station_idx"].values.astype(int)
    t_rail = rail_t[hi, wi]

    # ── Full-trip distance for drive / walk / bike ────────────────────────────
    d_trip_km    = haversine_km(df["h_lat"].values, df["h_lon"].values,
                                df["w_lat"].values, df["w_lon"].values) * DETOUR_FACTOR
    d_trip_miles = d_trip_km / KM_PER_MILE

    # ── Utilities ─────────────────────────────────────────────────────────────
    t_rail_common = WAIT_MIN + t_rail + t_egress

    V_rw = ASC_RAIL  - B_TIME * (t_access_walk  + t_rail_common) - B_COST * FARE_RAIL
    V_rb = ASC_RAIL  - B_TIME * (t_access_bike  + t_rail_common) - B_COST * FARE_RAIL
    V_rd = ASC_RAIL  - B_TIME * (t_access_drive + t_rail_common) - B_COST * (FARE_RAIL + PARKING_PNR)
    parking_dest = np.array([PARKING_BY_STATION[i] for i in wi])
    V_dr = ASC_DRIVE - B_TIME * (d_trip_km / SPEED_DRIVE_KMH * 60) \
                     - B_COST * (d_trip_miles * COST_DRIVE_PERMILE + parking_dest)
    V_wk = ASC_WALK  - B_TIME * (d_trip_km / SPEED_WALK_KMH  * 60)
    V_bk = ASC_BIKE  - B_TIME * (d_trip_km / SPEED_BIKE_KMH  * 60) \
                     - BIKE_EFFORT_PER_KM * d_trip_km
    V_lc = U_LOCAL_BASE - U_LOCAL_SLOPE * d_trip_km

    # ── Softmax → probabilities ───────────────────────────────────────────────
    V_mat = np.column_stack([V_rw, V_rb, V_rd, V_dr, V_wk, V_bk, V_lc])
    P     = softmax(V_mat)

    labels = ["rail_walk", "rail_bike", "rail_drive", "drive", "walk", "bike", "loc"]
    P_rail = P[:, 0] + P[:, 1] + P[:, 2]

    jobs   = df["S000"].values
    riders = jobs * P_rail

    # ── Attach results to dataframe ───────────────────────────────────────────
    for k, lbl in enumerate(labels):
        df[f"P_{lbl}"] = P[:, k].round(6)
    df["P_rail"]  = P_rail.round(6)
    df["riders"]  = riders.round(4)

    # ── Write full per-pair output ────────────────────────────────────────────
    df.to_csv("corridor_od_logit.csv", index=False)

    # ── Aggregations ─────────────────────────────────────────────────────────
    stn_pairs = (df.groupby(["h_station", "w_station"])["riders"]
                   .sum().round(1).reset_index()
                   .sort_values("riders", ascending=False))
    stn_pairs.to_csv("output_station_pairs.csv", index=False)

    home_muni = (df.groupby(["h_zone", "h_zone_name"])["riders"]
                   .sum().round(1).reset_index()
                   .sort_values("riders", ascending=False))
    home_muni.to_csv("output_home_municipality.csv", index=False)

    work_muni = (df.groupby(["w_zone", "w_zone_name"])["riders"]
                   .sum().round(1).reset_index()
                   .sort_values("riders", ascending=False))
    work_muni.to_csv("output_work_municipality.csv", index=False)

    # ── Console summary ───────────────────────────────────────────────────────
    total_riders = riders.sum()
    total_jobs   = jobs.sum()

    print(f"\n{'─'*60}")
    print(f"RESULTS  (all parameters at trial/default values)")
    print(f"{'─'*60}")
    print(f"Eligible jobs in model:   {total_jobs:>10,.0f}")
    print(f"Total modelled riders:    {total_riders:>10,.1f}  per service day")
    print(f"Overall rail mode share:  {total_riders/total_jobs*100:>9.2f}%")

    print(f"\nMean probabilities across all pairs:")
    for k, lbl in enumerate(labels):
        print(f"  {lbl:<12}  {P[:, k].mean()*100:>6.2f}%")

    print(f"\nRiders by station pair (top 12):")
    print(f"  {'Home station':<22}  {'Work station':<22}  {'Riders':>8}")
    print(f"  {'─'*56}")
    for _, row in stn_pairs.head(12).iterrows():
        print(f"  {row['h_station']:<22}  {row['w_station']:<22}  {row['riders']:>8,.1f}")

    print(f"\nConsistency check (all three aggregations must match):")
    print(f"  Station pairs total:     {stn_pairs['riders'].sum():>10,.1f}")
    print(f"  Home municipality total: {home_muni['riders'].sum():>10,.1f}")
    print(f"  Work municipality total: {work_muni['riders'].sum():>10,.1f}")

    print(f"\nTop 10 home municipalities:")
    for _, row in home_muni.head(10).iterrows():
        print(f"  {row['h_zone_name']:<40}  {row['riders']:>8,.1f}")

    print(f"\nTop 10 work municipalities:")
    for _, row in work_muni.head(10).iterrows():
        print(f"  {row['w_zone_name']:<40}  {row['riders']:>8,.1f}")

    print(f"\nOutputs written:")
    print(f"  corridor_od_logit.csv")
    print(f"  output_station_pairs.csv")
    print(f"  output_home_municipality.csv")
    print(f"  output_work_municipality.csv")


if __name__ == "__main__":
    main()
