# Permit drawing program

Draws each counted permit as a building on its lot, to scale, as an SVG file. The [/permits](https://davidrsite.vercel.app/permits) page shows these drawings. This is the second of the three parts described in the [permit tracker's document](..).

![Several permitted buildings drawn in purple among their neighbors in grey](../../../docs/permit-cluster.jpg)

A group of nearby permits as this program draws them. The map program in [citymap/](../citymap) arranged them on their streets.

## What it produces

One SVG drawing per lot, at 1 pixel per foot, written to `website/public/projects/permits/massing/`. New buildings are drawn in purple, work on existing buildings in amber, and the surroundings in grey. Each drawing also carries its permit's address, unit count and neighborhood as data, which the page and the map program read.

The drawings are not saved in this repository. They are redrawn every time the website is built.

## How it works

For each permit in `permits_passed.csv`, the program does the following.

1. It downloads the lot's outline from the City of Detroit's public data service. If the lot's number has been retired, it uses the permit's location to find the current lot.
2. It decides the building type from the permit: townhomes if the use or description says so, otherwise apartments for 3 or more units, otherwise a house.
3. It decides how the building's shape is found, using the first of the four methods below that applies.
4. It adds the surroundings from city data: neighboring buildings, paved surfaces and streets. Street trees are added for illustration, because the city's public tree record covers only a small share of its street trees.
5. It writes the drawing.

The methods in step 3, in order:

| Order | Method             | When it is used                                                              | How the shape is found                                                                                                                         |
| ----- | ------------------ | ---------------------------------------------------------------------------- | ---------------------------------------------------------------------------------------------------------------------------------------------- |
| 1     | Existing building  | The permit is a renovation, a change of use or an addition                   | The city's recorded outline of the building on that lot, raised to the permit's number of floors at 12 feet each                               |
| 2     | Stated dimensions  | A new building whose description gives a size such as 20' x 49'              | A rectangle of that size, set back from the front and centered on the lot                                                                      |
| 3     | Stated square feet | A new building whose description gives a floor area                          | A rectangle of that area per floor, about twice as long as wide, placed the same way                                                           |
| 4     | Estimated          | A new building that states no size                                           | A typical size per unit multiplied by the number of units, divided across the floors: 1,400 square feet for a house, 900 for an apartment      |

Where several permits share one lot, or sit on neighboring lots with the same owner, the program draws them together as one shared site: the buildings are placed in rows on the combined land and appear in a single drawing.

As a general picture, more than half of the drawings are existing buildings drawn from the city's recorded outline. Of the new buildings, somewhat more than half state a size in their permit, and the rest are estimated. Only a few drawings are shared sites.

Within those methods, the building type changes the shape. Townhomes are a row cut into one slice per unit. Apartments of 3 or more floors are a block 64 feet deep where that fits the lot, and otherwise follow the lot's outline. Apartments of 1 or 2 floors are a shallow row along the street. Where an apartment permit lists its bedroom mix, the size per unit comes from that mix in place of the typical 900.

The program saves every response from the city's data service in a `data/` folder, so each is downloaded only once. `seed_data/` is a saved copy of those responses, so that a build starts with most of them and downloads only what is new.

## Files

| File or folder      | Contents                                                                                    |
| ------------------- | ------------------------------------------------------------------------------------------- |
| `main.cpp`          | Reads the options, loops over the permits and chooses the method for each                   |
| `geometry.h`        | The basic shapes: point, polygon and a building volume                                      |
| `csv.h`             | Reads the permit CSV                                                                        |
| `parcel.h`          | Downloads a lot's outline, and reads sizes, floors and unit counts out of a description     |
| `massing.h`         | The building-shape rules                                                                    |
| `site.h`            | Several permits placed together on one site                                                 |
| `context.h`         | The surroundings: neighboring buildings, paved surfaces, streets                            |
| `render.h`          | Writes the SVG drawings                                                                     |
| `nlohmann/json.hpp` | The JSON for Modern C++ library, used to read the city's responses                            |
| `update_massing.sh` | Compiles the program when its code has changed, then draws every permit                     |
| `vercel_cards.sh`   | Run by the website's build: copies `seed_data/` into `data/`, then runs `update_massing.sh` |
| `seed_data/`        | 1,111 saved responses from the city's data service                                                           |

## Running it

```
./update_massing.sh
```

It needs a C++17 compiler (`g++`) and `curl`. The first run downloads what `seed_data/` does not hold, which takes several minutes.

## Limits

- The building shapes are estimates made from the permit's fields. They are not the architect's design, and a drawn building can differ from the real one in shape, position and height.
- Most permits state no size. Their drawings rest on typical sizes per unit, not on anything measured for that building.
- Outlines of existing buildings come from the city's 2020 record. A building changed since then is drawn as it was.
- Every floor is drawn 12 feet tall.
- Street trees are illustrative. The city's public tree record covers only a small share of its street trees, so their positions are generated by a rule and are not real.
- The saved responses in `seed_data/` cover 237 of the 262 lots drawn on 2026-12-22. The rest are downloaded during the build, so a build depends on the city's data service being reachable.

## Credits

- Lot outlines, building outlines, paved surfaces and streets come from the City of Detroit's open data portal.
- [JSON for Modern C++](https://github.com/nlohmann/json) by Niels Lohmann, under the MIT License.
