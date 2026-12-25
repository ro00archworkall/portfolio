"""
pipeline_counts.py

Fetches Detroit building permits from the ArcGIS API, runs the full cleaning
pipeline, and produces two CSVs:

  permits_passed.csv   — all permits that cleared every gate, full columns
                         including neighborhood, for front end data displays
                         and neighborhood aggregations

  permits_counts.csv   — one row per pipeline diagram gate with the count of
                         permits FIRST caught at that gate. Cascading conditions
                         ensure each row is counted in exactly one bucket so
                         all counts sum to raw_total. Logic is pure SQL — no
                         Python reimplementation of filter rules.

Cascade logic:
  Each stage adds a "passes prior gates" condition so only rows that
  survived all earlier gates are counted as newly excluded here.

  PASS_1  = Permit IS NOT NULL AND DofW IS NOT NULL
  PASS_2  = PASS_1 AND New_use IS NOT NULL
  PASS_3  = PASS_2 AND Units IS NOT NULL
  PASS_3F = PASS_3 AND ParcelID IS NOT NULL AND Current IS NOT NULL AND Ad IS NOT NULL
"""

import requests
import pandas as pd
import sqlite3
import time
import sys
from datetime import datetime

# ── CONFIG ───────────────────────────────────────────────────────────────────
BASE = "https://services2.arcgis.com/qvkbeam7Wirps6zC/arcgis/rest/services/bseed_building_permits/FeatureServer/0/query"
OUT_PASSED = "permits_passed.csv"
OUT_COUNTS = "permits_counts.csv"

# ── FETCH ─────────────────────────────────────────────────────────────────────
def fetch_all():
    rows, offset = [], 0
    while True:
        params = {
            "where": "issued_date >= '2026-01-01 00:00:00'",
            "outFields": "*",
            "f": "json",
            "resultOffset": offset,
            "resultRecordCount": 1000,
            "orderByFields": "ObjectId ASC"
        }
        r = requests.get(BASE, params=params, timeout=60)
        r.raise_for_status()
        data = r.json()
        if "error" in data:
            sys.exit(f"API error: {data['error']}")
        batch = [f["attributes"] for f in data.get("features", [])]
        rows.extend(batch)
        print(f"  {len(rows)} rows fetched...", flush=True)
        if len(batch) < 1000:
            break
        offset += 1000
        time.sleep(0.2)
    return rows

# ── COLUMN RENAME MAP ─────────────────────────────────────────────────────────
RENAME = {
    "parcel_id":                      "Parcel ID",
    "address":                        "Address",
    "num_units":                      "Number of Units",
    "issued_date":                    "Issued Date",
    "permit_type":                    "Permit Type",
    "current_use_type":               "Current Building Use Type",
    "proposed_use_type":              "Proposed Building Use Type",
    "num_stories":                    "Number of Stories",
    "amt_permit_cost":                "Permit Fee Amount",
    "work_description":               "Description of Work",
    "submitted_date":                 "Submitted Date",
    "zoning_designation":             "Zoning Designation",
    "amt_estimated_contractor_cost":  "Contractor Estimated Cost",
    "neighborhood":                   "neighborhood",
    "council_district":               "council_district",
    "zip_code":                       "zip_code",
}

# ── CTE DEFINITIONS ───────────────────────────────────────────────────────────
CTE_FIELDS = """
CTE_Fields AS (
    SELECT
        "Parcel ID"                        AS ParcelID,
        "Address"                          AS Ad,
        -- One-off data correction (2026-10-17): the city's record for BLD2026-00616 (5250 Conner St,
        -- Building 1.01A) has 84 units, but its own use type and description say 42. It is the permit
        -- that paid the fees for Buildings 1.01A and 1.01B together, so the 84 looks like their combined
        -- count, and 1.01B (BLD2026-00839, 42 units) is counted again on its own. Applies only while the
        -- city's field still reads 84; if they correct it, this does nothing. See README.md.
        -- Same kind of fix (2026-10-22): BLD2025-00655 (3106 15th St, "Phase III, Bldg TH") says 10 units in its
        -- unit field and use type, but its description builds an "8 Unit Townhouse Bldg (Eight 2 Bed/1.5 Bath
        -- Units)". Uses 8 while the city's field still reads 10. See README.md.
        CASE WHEN record_id = 'BLD2026-00616' AND CAST("Number of Units" AS INTEGER) = 84 THEN 42
             WHEN record_id = 'BLD2025-00655' AND CAST("Number of Units" AS INTEGER) = 10 THEN 8
             ELSE "Number of Units" END AS Units,
        SUBSTR("Issued Date", 1, 4)        AS Date,
        "Permit Type"                      AS Permit,
        "Current Building Use Type"        AS Current,
        "Proposed Building Use Type"       AS New_use,
        "Number of Stories"                AS Floors,
        "Permit Fee Amount"                AS Fee,
        "Description of Work"             AS DofW,
        "Issued Date"                      AS ID,
        "Submitted Date"                   AS SD,
        SUBSTR("Zoning Designation", 1, 2) AS ZD,
        "Contractor Estimated Cost"        AS CEC,
        -- One-off data correction (2026-12-25): the city leaves the neighborhood blank on both permits for
        -- 321 Edmund Pl (BLD2026-00769, 57 units, and BLD2025-01774). Their coordinates fall inside the Brush
        -- Park outline. Applies only while the city's field is still blank.
        CASE WHEN record_id IN ('BLD2026-00769', 'BLD2025-01774') AND TRIM(COALESCE(neighborhood, '')) = ''
             THEN 'Brush Park' ELSE neighborhood END AS neighborhood,
        council_district,
        zip_code
    FROM detroit_permits
    -- One-off removal (2026-10-22): BLD2026-01491 (1208 Woodward Ave, 1 unit) is the interior
    -- build-out of one condo on the 37th floor of a 45-story tower whose 97 units were permitted in
    -- 2025 (BLD2024-01604); it adds no home. Stand-in until a general rule for partial renovations (see Limits in README.md).
    WHERE record_id IS NOT 'BLD2026-01491'
)"""

CTE_TYPE_NULL = """
CTE_TypeandDofWNull AS (
    SELECT
        ParcelID, Ad, Units, Date,
        CASE
            WHEN Permit IN (
                'Alteration','New Revision','Alter Revision',
                'Other','Correct Violation','Fire Insurance Escrow','Fire Repair',
                'Accessory/Utility Structure',
                -- A foundation permit delivers no dwelling units; the superstructure
                -- permit that follows carries the same count. Left in, a phased
                -- project counts once per phase and a bare pad counts as homes.
                'Foundation Only'
            ) THEN NULL
            ELSE Permit
        END AS Permit,
        Current,
        CASE
            WHEN LOWER(DofW) LIKE '%fire alarm%'
                OR LOWER(DofW) LIKE '%add additional r-1 occupancy/use of hotel%'
                OR LOWER(DofW) LIKE '%exterior/interior alterations to an existing multi-family dwelling as per plans%'
                OR LOWER(DofW) LIKE '%change of occupancy/use to restaurant%'
            THEN NULL
            ELSE DofW
        END AS DofW,
        New_use, Floors, Fee, ID, SD, ZD, CEC,
        neighborhood, council_district, zip_code
    FROM CTE_Fields
)"""

CTE_USE_FIX = """
CTE_UseFix AS (
    SELECT
        ParcelID, Ad, Units, Date, Permit, Current,
        Floors, Fee, DofW, ID, SD, ZD, CEC,
        neighborhood, council_district, zip_code,
        CASE
            WHEN New_use IN (
                'A2, B, R2 and S2','Bank','RESTAURANT','Telecom Facility',
                'Office building','Retail','Same/ No change','Same','Coffee Shop',
                'Beauty Shop','No Change','SAME','No change','Standard Restaurant',
                'Hotel/Bar/Restaurant','coffee shop','Hotel','B',
                'Same/ No Change of Use','COMMERCIAL','RETAIL','commercial',
                'same','Scoreboard on PAL property','STANDARD RESTAURANT','URBAN GARDEN',
                'Office','Business','Towing Service Storage Yard','General Trade Service Facility',
                'Child Care Facility','retail / Hair salon','UBAN GARDEN','Child Care Center',
                'Retail (Tobacco Specialty Retail Store)','Education','Cabaret C',
                'Public Building (Fire Station)','Pool Hall','Garden',
                'Food Catering/Low-Impact Manufacturing (Ice Manufacturing)',
                'Indoor Recreation Facility','Outdoor recreation facility',
                'Water Works, Pumping Station','DANCE STUDIO','High-impact Manufacturing Facility',
                '0','RETAIL-STORES AND OFFICE','fast food restaurant with drive thru',
                'Outdoor Recreation Facility','Gas Station w/accessory Carry-Out Restaurant',
                'Retail w/Carry-Out Restaurant','Merchant','LAUNDROMAT',
                'Commissary (Commercial Kitchen)','Agriculture','Nail Salon',
                'Motor Vehicle Filling Station/Retail',
                'Drive-Through Facilities (2 Drive-Through Lanes)',
                'Microbrewery/Restaurant, Standard w/ Onsite Consumption','Urban Agriculture',
                'Pizza Restaurant Carryout location','Warehouse',
                'Studio (Music & Art/Photography)','retail-restaurant','Bake Shop, Retail',
                'Dental Clinic','Dental Office','Driving Education School','Fast-Food Restaurant',
                'Marijuana Grower Facility/Marijuana Processor Facility',
                'Retail Sales of New Merchandise','OUTDOOR RECREATION FACILITY','City Park',
                'Community Garden','Community outdoor Space','Group Daycare','Urban rain garden',
                'Agriculture - Urban Farm/Garden','Garage','Artist Studio',
                'Joe Louis Greenway/Public Space','community garden','Urban Garden',
                'Urban Garden w/Accessory Structure','Accessory Parking Lot',
                'Religious Institution/Child Care Center','urban garden',
                'HOTEL W/ASSEMBLY SPACES/ROOF TERRACE RESTAURANT',
                'Restaurant & Establishment for the sale of beer or alcoholic liquor for consumption on the premises',
                'Recreation, Indoor Commercial and Health Club (Sauna/Cold Plunge)--'
            ) THEN NULL
            WHEN LOWER(New_use) LIKE '%townhouse%'
                OR LOWER(New_use) LIKE '%town house%'
                OR LOWER(New_use) LIKE '%town home%'
                OR New_use LIKE 'Townhouse (Condominium)'
            THEN 'Townhouse'
            WHEN ZD = 'R1' OR ZD = 'R2'
            THEN 'Single_or_Two_Family_House'
            ELSE New_use
        END AS New_use
    FROM CTE_TypeandDofWNull
)"""

CTE_UNIT_FILTER = """
CTE_UnitFilter AS (
    SELECT
        ParcelID, Ad, Date, Permit, Current, New_use,
        Floors, Fee, DofW, ID, SD, ZD, CEC,
        neighborhood, council_district, zip_code,
        CASE
            WHEN ZD = 'R1-Single-Family Residential' THEN 1
            WHEN ZD = 'R2-Two-Family Residential'    THEN 2
            WHEN New_use = 'Townhouse' AND CAST(Units AS INTEGER) = 1 THEN 1
            WHEN (Units IS NULL
                OR TRIM(CAST(Units AS TEXT)) = ''
                OR CAST(TRIM(CAST(Units AS TEXT)) AS INTEGER) = 0
                OR CAST(TRIM(CAST(Units AS TEXT)) AS INTEGER) > 1999)
                AND LOWER(DofW) LIKE '%rehab % unit%'
            THEN CAST(
                TRIM(SUBSTR(
                    LOWER(DofW),
                    INSTR(LOWER(DofW), 'rehab ') + 6,
                    INSTR(SUBSTR(LOWER(DofW), INSTR(LOWER(DofW), 'rehab ') + 6), ' ') - 1
                )) AS INTEGER)
            WHEN Units IS NULL
                OR TRIM(CAST(Units AS TEXT)) = ''
                OR CAST(TRIM(CAST(Units AS TEXT)) AS INTEGER) > 1999
                OR CAST(TRIM(CAST(Units AS TEXT)) AS INTEGER) = 0
            THEN NULL
            ELSE CAST(TRIM(CAST(Units AS TEXT)) AS INTEGER)
        END AS Units
    FROM CTE_UseFix
)"""

CTE_ADDRESS_FIX = """
CTE_AddressFix AS (
    SELECT
        ParcelID,
        CASE
            WHEN New_use = 'Townhouse' AND Units = 1 AND DofW LIKE '%AKA%'
            THEN Ad || '|' || TRIM(SUBSTR(DofW, INSTR(DofW, 'AKA') + 4))
            ELSE Ad
        END AS Ad,
        Units, Date, Permit, Current, New_use,
        Floors, Fee, DofW, ID, SD, ZD, CEC,
        neighborhood, council_district, zip_code
    FROM CTE_UnitFilter
)"""

CTE_DEDUP = """
CTE_Dedup AS (
    SELECT
        ParcelID, Ad, Units, Date, Permit, Current, New_use,
        Floors, Fee, DofW, ID, SD, ZD, CEC,
        neighborhood, council_district, zip_code,
        ROW_NUMBER() OVER (
            PARTITION BY
                CASE
                    WHEN New_use = 'Single_or_Two_Family_House' THEN ParcelID
                    ELSE CAST(Units AS TEXT) || '|' ||
                         CAST(Floors AS TEXT) || '|' ||
                         CAST(Fee AS TEXT) || '|' ||
                         CAST(CEC AS TEXT) || '|' ||
                         CAST(SD AS TEXT) || '|' ||
                         CAST(Ad AS TEXT)
                END
            ORDER BY Units
        ) AS rn
    FROM CTE_AddressFix
    WHERE ParcelID IS NOT NULL
      AND Current  IS NOT NULL
      AND New_use  IS NOT NULL
      AND Permit   IS NOT NULL
      AND Ad       IS NOT NULL
      AND Units    IS NOT NULL
      AND DofW     IS NOT NULL
)"""

CTE_FINAL = """
CTE_Final AS (
    SELECT * FROM CTE_Dedup WHERE rn = 1
)"""

# ── FULL PIPELINE OUTPUT QUERY ────────────────────────────────────────────────
FULL_PIPELINE_SQL = f"""
WITH
{CTE_FIELDS},
{CTE_TYPE_NULL},
{CTE_USE_FIX},
{CTE_UNIT_FILTER},
{CTE_ADDRESS_FIX},
{CTE_DEDUP},
{CTE_FINAL}
SELECT
    ParcelID, Ad, Units, Date, Permit, Current, New_use,
    Floors, Fee, DofW, ID AS IssuedDate, SD AS SubmittedDate,
    ZD, CEC, neighborhood, council_district, zip_code
FROM CTE_Final
ORDER BY IssuedDate, Units DESC;
"""

# ── CASCADE CONDITIONS ────────────────────────────────────────────────────────
# Each condition captures rows that survived ALL prior gates.
# Adding these to a count query ensures each row is counted in exactly one bucket.

# Survives stage 1 (type + dofw filters)
PASS_1 = "Permit IS NOT NULL AND DofW IS NOT NULL"

# Survives stage 2 (use fix)
PASS_2 = f"{PASS_1} AND New_use IS NOT NULL"

# Survives stage 3 (unit filter)
PASS_3 = f"{PASS_2} AND Units IS NOT NULL"

# Survives stage 4 null checks (all required fields non-null)
PASS_3F = f"{PASS_3} AND ParcelID IS NOT NULL AND Current IS NOT NULL AND Ad IS NOT NULL"

# ── COUNT QUERY BUILDER ───────────────────────────────────────────────────────
def q(*ctes, where):
    return f"WITH {', '.join(c.strip().lstrip(',') for c in ctes)} SELECT COUNT(*) {where}"

# ── COUNT QUERIES — cascading, one per diagram gate ───────────────────────────
COUNT_QUERIES = {

    # Raw total
    "raw_total": f"WITH {CTE_FIELDS} SELECT COUNT(*) FROM CTE_Fields",

    # ── Stage 1: CTE_TypeandDofWNull ──────────────────────────────────────
    # No prior pass condition needed — these are first gates
    "excluded_permit_type": q(
        CTE_FIELDS, CTE_TYPE_NULL,
        where="FROM CTE_TypeandDofWNull WHERE Permit IS NULL"),

    "excluded_dofw_pattern": q(
        CTE_FIELDS, CTE_TYPE_NULL,
        where="FROM CTE_TypeandDofWNull WHERE Permit IS NOT NULL AND DofW IS NULL"),

    # ── Stage 2: CTE_UseFix ───────────────────────────────────────────────
    # Add PASS_1 to only count rows that survived stage 1
    "excluded_use_nonresidential": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"FROM CTE_UseFix WHERE {PASS_1} AND New_use IS NULL"),

    "classified_townhouse": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"FROM CTE_UseFix WHERE {PASS_1} AND New_use = 'Townhouse'"),

    "classified_sf_zd_r1": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"FROM CTE_UseFix WHERE {PASS_1} AND New_use = 'Single_or_Two_Family_House' AND ZD = 'R1'"),

    "classified_sf_zd_r2": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"FROM CTE_UseFix WHERE {PASS_1} AND New_use = 'Single_or_Two_Family_House' AND ZD = 'R2'"),

    # ── Stage 3: CTE_UnitFilter ───────────────────────────────────────────
    # Add PASS_2 to only count rows that survived stages 1 and 2
    "unit_inferred_R1": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER,
        where=f"FROM CTE_UnitFilter WHERE {PASS_2} AND ZD = 'R1-Single-Family Residential' AND Units = 1"),

    "unit_inferred_R2": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER,
        where=f"FROM CTE_UnitFilter WHERE {PASS_2} AND ZD = 'R2-Two-Family Residential' AND Units = 2"),

    "unit_inferred_townhouse": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER,
        where=f"FROM CTE_UnitFilter WHERE {PASS_2} AND New_use = 'Townhouse' AND Units = 1"),

    "unit_inferred_rehab_dofw": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER,
        where=f"""FROM CTE_UnitFilter
                 WHERE {PASS_2}
                   AND Units IS NOT NULL
                   AND LOWER(DofW) LIKE '%rehab % unit%'
                   AND ZD NOT IN ('R1-Single-Family Residential','R2-Two-Family Residential')
                   AND New_use != 'Townhouse'"""),

    # Unit exclusions — rows that pass stage 2 but fail unit validation
    # Queried from CTE_UseFix (before the CASE runs) with PASS_2 condition
    "excluded_units_over_cap": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"""FROM CTE_UseFix
                 WHERE {PASS_2}
                   AND Units IS NOT NULL
                   AND TRIM(CAST(Units AS TEXT)) != ''
                   AND CAST(TRIM(CAST(Units AS TEXT)) AS INTEGER) > 1999"""),

    "excluded_units_zero": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"""FROM CTE_UseFix
                 WHERE {PASS_2}
                   AND Units IS NOT NULL
                   AND TRIM(CAST(Units AS TEXT)) != ''
                   AND CAST(TRIM(CAST(Units AS TEXT)) AS INTEGER) = 0
                   AND NOT (LOWER(DofW) LIKE '%rehab % unit%')"""),

    "excluded_units_null": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"""FROM CTE_UseFix
                 WHERE {PASS_2}
                   AND Units IS NULL
                   AND NOT (LOWER(DofW) LIKE '%rehab % unit%')"""),

    "excluded_units_blank": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX,
        where=f"""FROM CTE_UseFix
                 WHERE {PASS_2}
                   AND Units IS NOT NULL
                   AND TRIM(CAST(Units AS TEXT)) = ''
                   AND NOT (LOWER(DofW) LIKE '%rehab % unit%')"""),

    # ── Stage 4: CTE_AddressFix enrichment ───────────────────────────────
    # Not an exclusion — just a count of enriched rows
    "enriched_aka_address": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND Ad LIKE '%|%'"),

    # ── Stage 5: CTE_Dedup WHERE null checks ─────────────────────────────
    # Each query adds the prior field's pass condition so rows are counted
    # in the FIRST null check they fail — matching the WHERE clause order.
    # Queried from CTE_AddressFix (input to the WHERE clause).
    "excluded_null_parcelid": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND ParcelID IS NULL"),

    "excluded_null_current": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND ParcelID IS NOT NULL AND Current IS NULL"),

    "excluded_null_newuse": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND ParcelID IS NOT NULL AND Current IS NOT NULL AND New_use IS NULL"),

    "excluded_null_permit": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND ParcelID IS NOT NULL AND Current IS NOT NULL AND New_use IS NOT NULL AND Permit IS NULL"),

    "excluded_null_ad": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND ParcelID IS NOT NULL AND Current IS NOT NULL AND New_use IS NOT NULL AND Permit IS NOT NULL AND Ad IS NULL"),

    "excluded_null_units": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND ParcelID IS NOT NULL AND Current IS NOT NULL AND New_use IS NOT NULL AND Permit IS NOT NULL AND Ad IS NOT NULL AND Units IS NULL"),

    "excluded_null_dofw": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER, CTE_ADDRESS_FIX,
        where=f"FROM CTE_AddressFix WHERE {PASS_3} AND ParcelID IS NOT NULL AND Current IS NOT NULL AND New_use IS NOT NULL AND Permit IS NOT NULL AND Ad IS NOT NULL AND Units IS NOT NULL AND DofW IS NULL"),

    # ── Stage 6: CTE_Dedup ROW_NUMBER ────────────────────────────────────
    "excluded_duplicate": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER,
        CTE_ADDRESS_FIX, CTE_DEDUP,
        where="FROM CTE_Dedup WHERE rn > 1"),

    # ── Final ─────────────────────────────────────────────────────────────
    "passed_permits": q(
        CTE_FIELDS, CTE_TYPE_NULL, CTE_USE_FIX, CTE_UNIT_FILTER,
        CTE_ADDRESS_FIX, CTE_DEDUP, CTE_FINAL,
        where="FROM CTE_Final"),

    "passed_units_total": f"""
        WITH {CTE_FIELDS}, {CTE_TYPE_NULL}, {CTE_USE_FIX}, {CTE_UNIT_FILTER},
             {CTE_ADDRESS_FIX}, {CTE_DEDUP}, {CTE_FINAL}
        SELECT COALESCE(SUM(Units), 0) FROM CTE_Final""",
}

# ── EXCLUSION GATES — used for summation check ────────────────────────────────
# Classification and enrichment gates don't remove rows so are excluded from sum
EXCLUSION_GATES = {
    "excluded_permit_type", "excluded_dofw_pattern",
    "excluded_use_nonresidential",
    "excluded_units_over_cap", "excluded_units_zero",
    "excluded_units_null", "excluded_units_blank",
    "excluded_null_parcelid", "excluded_null_current",
    "excluded_null_newuse", "excluded_null_permit",
    "excluded_null_ad", "excluded_null_units", "excluded_null_dofw",
    "excluded_duplicate",
    "passed_permits",
}

# ── MAIN ──────────────────────────────────────────────────────────────────────
if __name__ == "__main__":

    print("Fetching permits from ArcGIS API...")
    rows = fetch_all()
    print(f"Downloaded {len(rows)} raw permits.\n")

    if not rows:
        sys.exit("No data returned.")

    df = pd.DataFrame(rows)
    df = df.rename(columns={k: v for k, v in RENAME.items() if k in df.columns})

    conn = sqlite3.connect(":memory:")
    df.to_sql("detroit_permits", conn, index=False, if_exists="replace")

    # Full pipeline → passed permits CSV
    print("Running full pipeline SQL...")
    passed = pd.read_sql_query(FULL_PIPELINE_SQL, conn)
    passed.to_csv(OUT_PASSED, index=False)
    print(f"  {len(passed)} permits passed. Saved to {OUT_PASSED}\n")

    # Gate count queries
    print("Running gate count queries...")
    counts = []
    run_at = datetime.utcnow().strftime("%Y-%m-%dT%H:%M:%SZ")
    results = {}

    for gate, sql in COUNT_QUERIES.items():
        val = conn.execute(sql.strip()).fetchone()[0]
        val = int(val) if val is not None else 0
        counts.append({"gate": gate, "count": val, "run_at": run_at})
        results[gate] = val
        print(f"  {gate:<45} {val}")

    conn.close()

    pd.DataFrame(counts).to_csv(OUT_COUNTS, index=False)
    print(f"\nGate counts saved to {OUT_COUNTS}")

    # Summation check
    raw = results.get("raw_total", 0)
    total = sum(v for k, v in results.items() if k in EXCLUSION_GATES)
    print(f"\nSummation check:")
    print(f"  raw_total:                   {raw}")
    print(f"  sum of all buckets:          {total}")
    print(f"  difference (should be 0):    {raw - total}")
