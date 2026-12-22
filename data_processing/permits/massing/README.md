# Permit drawing program

Draws each permitted building on its lot, to scale (1 pixel per foot), as an SVG file. The /permits
page of the website shows these drawings.

For each permit in `permits_passed.csv` the program looks up the lot's outline from the City of
Detroit's public data service, works out a plausible building shape for the permit's unit count
and type, and draws the building with its surroundings. The building shapes are estimates made
from the permit's fields. They are not the architect's design.

## Files

| File | Contents |
|---|---|
| `geometry.h` | The basic shapes: point, polygon, and a building volume |
| `csv.h` | Reads the permit CSV |
| `parcel.h` | Downloads a lot's outline and the permit's location, and saves each reply |
| `massing.h` | The building-shape rules |
| `site.h` | Several permits on one lot, placed together in one drawing |
| `context.h` | The surroundings: neighboring buildings, paved surfaces, streets |
| `render.h` | Writes the SVG drawings |
| `main.cpp` | Reads the options and loops over the permits |
| `nlohmann/json.hpp` | The "JSON for Modern C++" library by Niels Lohmann (MIT license), used to read the city's replies |
| `update_massing.sh` | Compiles the program when its code has changed, then draws every permit |
| `vercel_cards.sh` | Run by the website's build: starts from the saved city data, then runs `update_massing.sh` |

## Running it

```
./update_massing.sh
```

It needs a C++17 compiler (`g++`) and `curl`. Drawings are written to
`website/public/projects/permits/massing/`. Replies from the city are kept in `data/` so each is
downloaded only once.
