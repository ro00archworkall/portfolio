"""
extract_od.py

DuckDB extraction pipeline — Step 2 of the build order.

Reads:
  mi_od_main_JT01_2021.csv   — LODES8 block-level home→work O-D flows (Michigan)
  mi_xwalk.csv.gz            — LODES8 geographic crosswalk

Joins xwalk to both ends of every O-D pair to attach:
  - block centroid coordinates (blklatdd / blklondd)
  - county FIPS (cty)
  - county subdivision (ctycsub / ctycsubname)

Filters to flows where BOTH home AND work blocks are in the three-county
corridor region: Washtenaw (26161), Wayne (26163), Oakland (26125).

Flags Detroit city blocks (ctycsub = 2616322000) so the next step
(geopandas) knows which blocks need a council-district spatial join
instead of using ctycsub as the zone.

Writes: corridor_od_blocks.csv
"""

import duckdb
import time

INPUT_OD    = "mi_od_main_JT01_2021.csv"
INPUT_XWALK = "mi_xwalk.csv.gz"
OUTPUT_CSV  = "corridor_od_blocks.csv"

DETROIT_CTYCSUB   = '2616322000'

# Bounding box: 24.1 km buffer around the outermost corridor stations.
# Ann Arbor (42.2792, -83.7312) to Pontiac (42.6381, -83.2908)
# +/- 0.22 deg lat, 0.30 deg lon at this latitude.
# County-free: catchment filter in assign_stations.py is the real gate.
LAT_MIN, LAT_MAX = 42.06, 42.86
LON_MIN, LON_MAX = -84.03, -82.78

QUERY = f"""
COPY (
    SELECT
        od.h_geocode,
        od.w_geocode,
        CAST(od.S000 AS INTEGER)   AS S000,

        -- Home block
        xh.blklatdd                AS h_lat,
        xh.blklondd                AS h_lon,
        xh.cty                     AS h_cty,
        xh.ctycsub                 AS h_ctycsub,
        xh.ctycsubname             AS h_ctycsubname,
        (xh.ctycsub = '{DETROIT_CTYCSUB}') AS h_is_detroit,

        -- Work block
        xw.blklatdd                AS w_lat,
        xw.blklondd                AS w_lon,
        xw.cty                     AS w_cty,
        xw.ctycsub                 AS w_ctycsub,
        xw.ctycsubname             AS w_ctycsubname,
        (xw.ctycsub = '{DETROIT_CTYCSUB}') AS w_is_detroit

    FROM read_csv_auto('{INPUT_OD}',    all_varchar=true) AS od
    JOIN read_csv_auto('{INPUT_XWALK}', all_varchar=true) AS xh
         ON od.h_geocode = xh.tabblk2020
    JOIN read_csv_auto('{INPUT_XWALK}', all_varchar=true) AS xw
         ON od.w_geocode = xw.tabblk2020
    WHERE CAST(xh.blklatdd AS DOUBLE) BETWEEN {LAT_MIN} AND {LAT_MAX}
      AND CAST(xh.blklondd AS DOUBLE) BETWEEN {LON_MIN} AND {LON_MAX}
      AND CAST(xw.blklatdd AS DOUBLE) BETWEEN {LAT_MIN} AND {LAT_MAX}
      AND CAST(xw.blklondd AS DOUBLE) BETWEEN {LON_MIN} AND {LON_MAX}
) TO '{OUTPUT_CSV}' (HEADER, DELIMITER ',');
"""


def main():
    t0 = time.time()
    con = duckdb.connect()
    con.execute(QUERY)
    con.close()
    elapsed = time.time() - t0

    # Summary pass on the output
    con2 = duckdb.connect()
    stats = con2.execute(f"""
        SELECT
            COUNT(*)                                          AS n_rows,
            COUNT(DISTINCT h_geocode)                        AS unique_h_blocks,
            COUNT(DISTINCT w_geocode)                        AS unique_w_blocks,
            SUM(S000)                                        AS total_jobs,
            SUM(CASE WHEN h_is_detroit THEN S000 ELSE 0 END) AS jobs_h_detroit,
            SUM(CASE WHEN w_is_detroit THEN S000 ELSE 0 END) AS jobs_w_detroit,
            SUM(CASE WHEN h_cty='26161' THEN S000 ELSE 0 END) AS jobs_h_washtenaw,
            SUM(CASE WHEN h_cty='26163' THEN S000 ELSE 0 END) AS jobs_h_wayne,
            SUM(CASE WHEN h_cty='26125' THEN S000 ELSE 0 END) AS jobs_h_oakland,
            SUM(CASE WHEN h_cty='26099' THEN S000 ELSE 0 END) AS jobs_h_macomb
        FROM read_csv_auto('{OUTPUT_CSV}')
    """).fetchone()
    con2.close()

    (n_rows, u_h, u_w, total, det_h, det_w,
     wash_h, wayne_h, oak_h, macomb_h) = stats

    print(f"\nExtraction complete ({elapsed:.1f}s)")
    print(f"\n  O-D pairs (rows):    {n_rows:>10,}")
    print(f"  Unique home blocks:  {u_h:>10,}")
    print(f"  Unique work blocks:  {u_w:>10,}")
    print(f"  Total jobs (S000):   {total:>10,}")
    print(f"\n  Home-end county split (by FIPS, for reference):")
    print(f"    Washtenaw (26161):  {wash_h:>8,}")
    print(f"    Wayne     (26163):  {wayne_h:>8,}")
    print(f"    Oakland   (26125):  {oak_h:>8,}")
    print(f"    Macomb    (26099):  {macomb_h:>8,}")
    print(f"    Other:              {total - wash_h - wayne_h - oak_h - macomb_h:>8,}")
    print(f"\n  Detroit blocks (need council-district join):")
    print(f"    Home end:  {det_h:>8,} jobs")
    print(f"    Work end:  {det_w:>8,} jobs")
    print(f"\n  Written to: {OUTPUT_CSV}")


if __name__ == "__main__":
    main()
