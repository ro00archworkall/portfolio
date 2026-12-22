```
━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
  ANN ARBOR – DEARBORN – DETROIT – ROYAL OAK – TROY – PONTIAC
  Commuter Rail  ·  Sketch Ridership Model  ·  LODES 2021  ·  Flat MNL v4
━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

INPUT
|
  mi_od_main_JT01_2021.csv   LODES8 block→block home-work flows, Michigan
  mi_xwalk.csv.gz            block FIPS → coordinates, county, municipality
  corridor_track_segments    hand-built milepost / speed table for 6 stations
|

PARAMETERS
|
  b_time           =  0.30  util/min       [USDOT VOT $17.80/hr]
  b_cost           =  1.00  util/$          anchor
  detour_factor    =  1.30  ×straight-line
  wait_rail        =  15    min             headway 30 min → wait = headway/2
  fare_rail        =  $5.00 one-way
  parking_PnR      =  $0.00                park-and-ride at home station
  parking_dest     →  BY STATION           Ann Arbor $8 · Dearborn $3 · Detroit $12
                                           Royal Oak $2 · Troy $1 · Pontiac $1
  cost_drive       =  $0.21/mile           [AAA 2024 variable out-of-pocket]
  speed_walk       =  4.8   km/h
  speed_bike       =  19.3  km/h
  speed_drive      =  48.3  km/h           urban network (signals + turns)
  bike_effort      =  1.00  util/km        [Wardman et al. 2007; ≈3 min/km penalty]
  U_local_base     =  −14.0
  U_local_slope    =  −0.50 util/km        distance-dependent; calibrated to ACS 1.2%
|

━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

STEP_1   ZONE ASSIGNMENT
|
  block in Detroit        →  SPATIAL JOIN  council district boundary --------→  zone = "Detroit District N"
  block outside Detroit   →  CROSSWALK     ctycsub (county subdivision) -----→  zone = municipality name
|
  Detroit splits into 7 council districts; all other municipalities are single zones
|

STEP_2   STATION ASSIGNMENT  (run once on all unique blocks, home and work)
|
  for each block B:
  |
    s(B)        →  NEAREST of 6 stations  [UTM17N metres] ----------------→  integer 0–5
    d_access(B) =  euclidean(B, s(B)) × 1.3  [km] ------------------------→  stored per block
|

STEP_3   CATCHMENT + VALIDITY FILTER  (per LODES pair, 3.45M → ~491K)
|
  d_access(home) → ≤ 24.1 km  &&
  d_access(work) → ≤ 24.1 km  &&
  s(home) ≠ s(work)  --------------------------------------------------→  KEEP
  ELSE  ----------------------------------------------------------------→  DROP
|
  24.1 km = 15-mile drive catchment
  s(home) ≠ s(work) subsumes no-backtracking on a linear corridor
|

STEP_4   UTILITY CONSTRUCTION  (per surviving pair)
|
  a       =  d_access(home) × 1.3 / speed_[mode]  × 60   [access time, min; mode varies per alt]
  e       =  d_access(work) × 1.3 / speed_walk    × 60   [egress time, min; walk only, shared across all rail]
  t_rail  =  schedule: elapsed_arrive[s_work] − elapsed_depart[s_home]
  d_trip  =  euclidean(home, work) × 1.3                 [full-trip km]
  d_mi    =  d_trip / 1.609
  |
  RAIL ALTERNATIVES  ──  all three share (wait + t_rail + e); differ only in access mode
  |
    U_rail_walk   =  −b_time × (a_walk  + wait + t_rail + e)  −  b_cost × fare
    U_rail_bike   =  −b_time × (a_bike  + wait + t_rail + e)  −  b_cost × fare
    U_rail_drive  =  −b_time × (a_drive + wait + t_rail + e)  −  b_cost × (fare + parking_PnR)
  |
  NON-RAIL ALTERNATIVES  ──  door-to-door, no station interaction
  |
    U_drive   =  −b_time × (d_trip / speed_drive × 60)  −  b_cost × (d_mi × $0.21 + parking_dest)
    U_walk    =  −b_time × (d_trip / speed_walk  × 60)
    U_bike    =  −b_time × (d_trip / speed_bike  × 60)  −  bike_effort × d_trip
    U_local   =  −14.0  −  0.50 × d_trip                          [fixed; no route modeled]
|

STEP_5   FLAT SOFTMAX  (7 alternatives, no nesting)
|
  P[m]    =  exp(U_m) / Σ_k exp(U_k)   k ∈ {rail_walk, rail_bike, rail_drive,
                                              drive, walk, bike, local}
  P_rail  =  P[rail_walk] + P[rail_bike] + P[rail_drive]
|

STEP_6   RIDERSHIP  (fractional; never argmax)
|
  riders[home, work]  =  T_wh × P_rail
|

STEP_7   AGGREGATION  →  three independent tallies, must sum to same total
|
  BY STATION PAIR   →  Σ riders   group by  s(home) × s(work)  --------→  output_station_pairs
  BY HOME ZONE      →  Σ riders   group by  zone(home)  ----------------→  output_home_municipality
  BY WORK ZONE      →  Σ riders   group by  zone(work)  ----------------→  output_work_municipality
  |
  consistency check:  all three grand totals MUST match exactly
|

RESULT
  ~31,568 riders/day  ·  6.07% rail share  ·  520K eligible jobs in model

━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━

SENSITIVITY   NESTED LOGIT  ──  IIA guard (not yet executed)
|
  The 3 rail alternatives share a train; flat MNL slightly overstates combined
  rail share because IIA treats them as independent. Guard: collapse via logsum.
  |
    IV_rail(λ)  =  λ × ln( exp(U_rw/λ) + exp(U_rb/λ) + exp(U_rd/λ) )
    top-level  →  softmax over  { IV_rail, U_drive, U_walk, U_bike, U_local }
  |
  λ = 1.0  →  reproduces flat model exactly (unit-scale logsum)
  λ = 0.8  →  moderate correlation correction
  λ = 0.6  →  strong correction
  |
  small Σ riders movement across λ  →  IIA immaterial; flat result stands
  large movement                     →  adopt nest; report both
|

━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━━
```
