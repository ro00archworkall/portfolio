# Permit data program

Counts the new housing units Detroit has permitted this year. It produces the data shown on the
/permits page of the website.

`pipeline_counts.py` does this in one run:

1. Downloads every building permit from the City of Detroit's public permit service.
2. Loads them into a temporary in-memory database and applies the counting rules, written as SQL,
   one after another. The rules remove permits of the wrong type, non-residential uses, permits
   with missing fields, unit counts of zero or above the cap, and duplicates.
3. Writes two files into the folder it is run from.
4. Prints a check that the permits removed by each rule and the permits that passed add up to the
   number downloaded.

## Output

| File | Contents |
|---|---|
| `permits_passed.csv` | The permits that passed every rule, one row each, with neighborhood |
| `permits_counts.csv` | One row per rule: how many permits that rule was the first to remove |

The website reads both from `website/public/projects/permits/`.

## Running it

```
python3 pipeline_counts.py
```

It needs Python 3 with `pandas` and `requests`. A run takes about a minute.

## Hand corrections

Three corrections to the city's records are written into the SQL. Each one only applies while the
city's value is still the one shown, so it stops having any effect once the city fixes the record.

| Added | Permit | City says | Counted as | Reason |
|---|---|---|---|---|
| 2026-10-17 | BLD2026-00616, 5250 Conner St (Building 1.01A) | 84 units | 42 | Its own use type and description say 42. 84 appears to be the combined count for Buildings 1.01A and 1.01B, and 1.01B has its own permit. |
| 2026-10-22 | BLD2025-00655, 3106 15th St | 10 units | 8 | Its description is an 8 unit townhouse building. Less certain than the first, since two of its fields say 10. |
| 2026-10-22 | BLD2026-01491, 1208 Woodward Ave | 1 unit | not counted | Interior build-out of one condo in a tower whose units were permitted in 2025. It adds no home. |

## Not in this repository yet

On the live site this program runs every hour on a Raspberry Pi. A separate script there runs it,
copies the two files into the website, writes `last_updated.txt` and pushes the change. That script
is not in this repository yet.
