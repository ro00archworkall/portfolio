# Detroit permit tracker

Counts the new housing units the City of Detroit has permitted since the start of 2026, and draws them. It produces everything shown on the [/permits](https://davidrsite.vercel.app/permits) page.

The project has three parts:

1. Counting: `pipeline_counts.py`, in this folder, downloads the city's permits and applies the counting rules.
2. Drawing: the program in [massing/](massing) draws each counted permit as a building on its lot.
3. Mapping: the program in [citymap/](citymap) places those drawings on a map of the city.

This document covers the counting. The other two parts have their own documents in their folders.

## What it produces

| File                 | Contents                                                                       |
| -------------------- | ------------------------------------------------------------------------------ |
| `permits_passed.csv` | The permits that passed every rule, one row each, with neighborhood            |
| `permits_counts.csv` | One row per rule, with the number of permits that rule was the first to remove |

The website reads both from `website/public/projects/permits/`. The drawing program in [massing/](massing) and the map program in [citymap/](citymap) also read `permits_passed.csv`.

## How it works

`pipeline_counts.py` does the following in one run.

1. It downloads every building permit issued since 2026-01-01 from the City of Detroit's public permit service.
2. It loads them into a temporary database held in memory and applies the counting rules, written as SQL, in the order below.
3. It writes the two files into the folder it is run from.
4. It prints a check that the permits removed by each rule, plus the permits that passed, add up to the number downloaded.

The counting rules, in order:

| Order | Rule             | What it does                                                                                                                                                                 |
| ----- | ---------------- | ---------------------------------------------------------------------------------------------------------------------------------------------------------------------------- |
| 1     | Hand corrections | Applies the three corrections listed below                                                                                                                                   |
| 2     | Permit type      | Removes permit types that add no home: alterations, revisions, violation corrections, fire repair, fire insurance escrow, accessory structures, foundation only, and "other" |
| 3     | Description      | Removes permits whose description matches one of four phrases that mark work adding no home, such as a fire alarm                                                            |
| 4     | Proposed use     | Removes permits whose proposed use is on a list of non-residential uses. Labels townhouses, and labels permits in single-family and two-family zoning as houses              |
| 5     | Unit count       | Removes permits whose unit count is blank, zero or above 1,999. Where the count is unusable but the description says "rehab N unit", N is used                               |
| 6     | Missing fields   | Removes permits missing a parcel, current use, proposed use, permit type, address, unit count or description                                                                 |
| 7     | Duplicates       | Keeps one permit per parcel for houses. For everything else, keeps one permit where several share the same units, floors, fee, estimated cost, submitted date and address    |

A foundation permit is removed under rule 2 because the building permit that follows it carries the same unit count. Left in, a project built in phases would be counted once per phase.

Three corrections to the city's records are written into the SQL. Each one applies only while the city's value is still the one shown, so it stops having any effect once the city fixes the record.

| Added      | Permit                                         | City says | Counted as  | Reason                                                                                                                                   |
| ---------- | ---------------------------------------------- | --------- | ----------- | ---------------------------------------------------------------------------------------------------------------------------------------- |
| 2026-10-17 | BLD2026-00616, 5250 Conner St (Building 1.01A) | 84 units  | 42          | Its own use type and description say 42. 84 appears to be the combined count for Buildings 1.01A and 1.01B, and 1.01B has its own permit |
| 2026-10-22 | BLD2025-00655, 3106 15th St                    | 10 units  | 8           | Its description is an 8 unit townhouse building. Less certain than the first, since two of its fields say 10                             |
| 2026-10-22 | BLD2026-01491, 1208 Woodward Ave               | 1 unit    | not counted | Interior build-out of one condo in a tower whose units were permitted in 2025. It adds no home                                           |

On the live site this program runs every hour. The two files are copied into the website, the time is written to `last_updated.txt`, and the change is pushed, which rebuilds the site with new drawings and a new map.

## Files

| File or folder       | Contents                                                  |
| -------------------- | --------------------------------------------------------- |
| `pipeline_counts.py` | The whole program: the download, the SQL rules, the check |
| [massing/](massing)  | The program that draws each permit                        |
| [citymap/](citymap)  | The program that places the drawings on a map of the city |

## Running it

```
python3 pipeline_counts.py
```

It needs Python 3 with `pandas` and `requests`. A run takes about a minute.

## Limits

- The count is of permits issued, not of homes completed. A permitted building may be delayed or never built.
- The result is only as good as the city's records. Three records known to be wrong are corrected by hand, as listed above; others may exist.
- Rules 2 to 4 are lists of exact values. A new permit type or use that the city starts using is counted until it is added to a list.
- A renovation that covers a small part of an existing building, such as one condo in a tower, is not yet handled by a general rule. One such permit is removed by hand.
- The script that runs this program every hour is on a separate computer and is not in this repository.

## Credits

Permit records come from the City of Detroit's open data portal.
