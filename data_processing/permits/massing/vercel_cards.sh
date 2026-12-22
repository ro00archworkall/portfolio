#!/bin/sh
# Vercel build step: draw the permit cards from the latest permit CSV, so the Pi only supplies data.
# Runs before `astro build` (see package.json), which reads the cards from public/permits/massing/.
#
# Starts from the committed city-data snapshot (seed_data/: parcels, buildings, surfaces, streets), so
# only permits newer than the snapshot download anything; refresh the snapshot now and then by copying
# a filled massing/data/ into seed_data/ and committing it.
#
# If drawing fails, this exits with an error, the build fails, and Vercel keeps serving the last good
# deployment (the cards are not in git, so there is nothing older to fall back to).
set -eu
cd "$(dirname "$0")"                                   # massing/
rm -rf data && cp -R seed_data data
./update_massing.sh
echo "new downloads beyond the snapshot: $(( $(ls data | wc -l) - $(ls seed_data | wc -l) ))"
