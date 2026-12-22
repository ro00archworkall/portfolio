/**
 * Lighting normalisation for the homepage bands.
 *
 * Reads whatever is in src/bandimages/ RIGHT NOW and writes corrected copies to
 * src/normalized/. Runs before both `astro dev` and `astro build`, so moving an
 * image between bands re-targets both bands automatically — nothing is baked
 * against a snapshot of what used to be there.
 *
 *   src/bandimages/band-1/photo.jpg        <- you drop files here (untouched)
 *   src/normalized/band-1/photo.jpg        <- generated, gitignored
 *
 * WHAT IT DOES
 *
 * Each image is nudged toward the median lightness of the band it is in. Not
 * onto it — the variation between photos is the point, so images already close
 * to the median are left completely alone and the rest move only part of the
 * way.
 *
 * The correction is a GAMMA curve, not a brightness multiply. A multiply drives
 * highlights into pure white and stops, which flattens the photo and turns it
 * milky; gamma leaves pure black and pure white fixed and slides the midtones,
 * so nothing can clip however hard it is pushed.
 *
 * Targets are chosen in L* (perceptual lightness) so "halfway" means halfway to
 * the eye. The gamma itself is solved in pixel space. Because L* is a monotonic
 * function of the pixel value, the median commutes with the conversion — the
 * median of L* is exactly L* of the median pixel — so one median per image is
 * all this needs.
 */
import { mkdir, readdir, stat, writeFile, readFile, copyFile, rm } from 'node:fs/promises';
import { existsSync } from 'node:fs';
import path from 'node:path';
import sharp from 'sharp';

const ROOT = path.resolve(import.meta.dirname, '..');
const SRC = path.join(ROOT, 'src/bandimages');
const OUT = path.join(ROOT, 'src/normalized');
const MANIFEST = path.join(OUT, '.manifest.json');

/** Images within this many L* of their band's median are left untouched. The
 *  eye notices about 1-2 L*, so this is a deliberate tolerance, not a rounding
 *  error: it keeps a band from flattening into one exposure. */
const DEADZONE_L = 5;

/** How far an out-of-range image travels toward the median. 1.0 would make every
 *  photo identical; this leaves the band varied but coherent. */
const STRENGTH = 0.7;

/** Hard limit on the correction. Past this an image needs a real levels edit,
 *  not a curve, so it is corrected as far as the cap allows and reported. */
const MAX_GAMMA = 1.8;

/** An image with more than this fraction of near-white pixels is a drawing or a
 *  render on a white ground, not a photograph. Two reasons to leave those alone:
 *  their median saturates at 255 and carries no exposure information, and
 *  darkening a white ground to match a photo's midtones would wreck them. They
 *  are excluded from the band target too, so they cannot drag photographs
 *  toward white. Measured on this set the split is unambiguous — drawings sit at
 *  53% and up, photographs at 30% and below, with nothing in between. */
const GRAPHIC_WHITE_FRAC = 0.4;
const NEAR_WHITE = 245;

const RASTER = /\.(jpe?g|png|webp|avif)$/i;
const PASSTHROUGH = /\.(gif|svg)$/i;   // animated gif survives a copy, not a re-encode

/* ---------- perceptual helpers ---------- */

/** sRGB 0-255 -> CIE L* 0-100. */
function toLstar(v) {
  const c = v / 255;
  const lin = c <= 0.04045 ? c / 12.92 : ((c + 0.055) / 1.055) ** 2.4;
  return lin > 0.008856 ? 116 * Math.cbrt(lin) - 16 : 903.3 * lin;
}

/** CIE L* 0-100 -> sRGB 0-255. */
function fromLstar(L) {
  const lin = L > 8 ? ((L + 16) / 116) ** 3 : L / 903.3;
  const c = lin <= 0.0031308 ? lin * 12.92 : 1.055 * lin ** (1 / 2.4) - 0.055;
  return Math.min(255, Math.max(0, c * 255));
}

/* ---------- measurement ---------- */

/** Median grey level and near-white fraction, measured small so they reflect
 *  composition rather than noise. */
async function measure(file) {
  const { data } = await sharp(file)
    .greyscale()
    .resize(160, 160, { fit: 'inside' })
    .raw()
    .toBuffer({ resolveWithObject: true });
  const hist = new Uint32Array(256);
  let white = 0;
  for (const v of data) {
    hist[v]++;
    if (v >= NEAR_WHITE) white++;
  }
  let median = 128, run = 0;
  const half = data.length / 2;
  for (let v = 0; v < 256; v++) {
    run += hist[v];
    if (run >= half) { median = v; break; }
  }
  return { median, whiteFrac: white / data.length };
}

/* ---------- walk ---------- */

async function collect() {
  const out = [];
  for (const band of (await readdir(SRC, { withFileTypes: true })).filter((d) => d.isDirectory())) {
    if (!/^band-\d+$/.test(band.name)) continue;
    const bandDir = path.join(SRC, band.name);
    const scan = async (dir, rel) => {
      for (const e of await readdir(dir, { withFileTypes: true })) {
        if (e.name.startsWith('.')) continue;
        const full = path.join(dir, e.name);
        if (e.isDirectory()) await scan(full, path.join(rel, e.name));
        else if (RASTER.test(e.name) || PASSTHROUGH.test(e.name)) {
          out.push({ band: band.name, src: full, rel: path.join(band.name, rel, e.name) });
        }
      }
    };
    await scan(bandDir, '.');
  }
  return out;
}

/* ---------- main ---------- */

const dry = process.argv.includes('--dry');
const images = await collect();
if (!images.length) {
  console.log('[lighting] no images found');
  process.exit(0);
}

// Measure every raster image. Gifs pass through untouched and take no part in
// setting the target — an animation's median is not comparable to a photo's.
for (const img of images) {
  if (PASSTHROUGH.test(img.src)) { img.passthrough = 'animation'; continue; }
  const { median, whiteFrac } = await measure(img.src);
  img.grey = median;
  img.L = toLstar(median);
  img.whiteFrac = whiteFrac;
  if (whiteFrac > GRAPHIC_WHITE_FRAC) img.passthrough = 'drawing';
}

// Target per band, from whatever is in that band on this run. Only photographs
// vote and only photographs are adjusted.
const bands = new Map();
for (const img of images) {
  if (img.passthrough) continue;
  if (!bands.has(img.band)) bands.set(img.band, []);
  bands.get(img.band).push(img);
}
const targets = new Map();
for (const [band, members] of bands) {
  const ls = members.map((m) => m.L).sort((a, b) => a - b);
  targets.set(band, ls[Math.floor(ls.length / 2)]);
}

// Solve the gamma that lands each median on its partial target.
let clamped = 0;
for (const img of images) {
  if (img.passthrough) continue;
  const target = targets.get(img.band);
  const delta = target - img.L;
  if (Math.abs(delta) <= DEADZONE_L) {
    img.gamma = 1;
    continue;
  }
  const wantedL = img.L + STRENGTH * delta;
  // out = in^g fixes both endpoints, so a median already at pure black or pure
  // white cannot be moved by any gamma — clamp away from both before solving.
  const from = Math.min(0.999, Math.max(0.001, img.grey / 255));
  const to = Math.min(0.999, Math.max(0.001, fromLstar(wantedL) / 255));
  let g = Math.log(to) / Math.log(from);
  const lo = 1 / MAX_GAMMA;
  if (g < lo || g > MAX_GAMMA) {
    img.clampedFrom = g;
    g = Math.min(MAX_GAMMA, Math.max(lo, g));
    clamped++;
  }
  img.gamma = g;
}

/* ---------- report ---------- */

const drawings = images.filter((i) => i.passthrough === 'drawing').length;
const anims = images.filter((i) => i.passthrough === 'animation').length;
console.log(`\n[lighting] ${images.length} images: ${images.length - drawings - anims} photographs adjusted, ` +
  `${drawings} drawings and ${anims} animation(s) passed through untouched`);
for (const [band, members] of [...bands].sort()) {
  const t = targets.get(band);
  const touched = members.filter((m) => m.gamma !== 1);
  console.log(
    `  ${band}  n=${String(members.length).padStart(2)}  target L*=${t.toFixed(1)}  ` +
    `adjusted ${touched.length}/${members.length}`
  );
  for (const m of touched.sort((a, b) => a.gamma - b.gamma)) {
    const dir = m.gamma < 1 ? 'lighter' : 'darker ';
    const note = m.clampedFrom ? `  CAPPED (wanted ${m.clampedFrom.toFixed(2)})` : '';
    console.log(
      `       ${dir} gamma ${m.gamma.toFixed(2)}  L* ${m.L.toFixed(1)} -> ` +
      `${(m.L + STRENGTH * (t - m.L)).toFixed(1)}   ${path.basename(m.rel)}${note}`
    );
  }
}
if (clamped) console.log(`\n  ${clamped} image(s) hit the ${MAX_GAMMA} cap — those want a real levels edit.`);

if (dry) {
  console.log('\n[lighting] --dry, nothing written\n');
  process.exit(0);
}

/* ---------- write ---------- */

// Re-bake only what changed. The key includes the gamma, so adding an image to a
// band shifts that band's target and correctly invalidates its neighbours.
const prev = existsSync(MANIFEST) ? JSON.parse(await readFile(MANIFEST, 'utf8')) : {};
const next = {};
let wrote = 0, skipped = 0;

for (const img of images) {
  const st = await stat(img.src);
  const key = `${st.size}:${Math.round(st.mtimeMs)}:${(img.gamma ?? 1).toFixed(4)}`;
  const dest = path.join(OUT, img.rel);
  next[img.rel] = key;
  if (prev[img.rel] === key && existsSync(dest)) { skipped++; continue; }

  await mkdir(path.dirname(dest), { recursive: true });
  if (img.passthrough || img.gamma === 1) {
    await copyFile(img.src, dest);
  } else {
    // Map every channel through the curve. Done on raw pixels because sharp's
    // own gamma() is range-limited and applies its own encoding assumptions.
    const lut = Buffer.alloc(256);
    for (let v = 0; v < 256; v++) lut[v] = Math.round(255 * (v / 255) ** img.gamma);
    const { data, info } = await sharp(img.src).ensureAlpha().raw().toBuffer({ resolveWithObject: true });
    for (let i = 0; i < data.length; i += 4) {
      data[i] = lut[data[i]];
      data[i + 1] = lut[data[i + 1]];
      data[i + 2] = lut[data[i + 2]];   // alpha at i+3 left alone
    }
    const pipe = sharp(data, { raw: { width: info.width, height: info.height, channels: 4 } });
    await (/\.png$/i.test(dest) ? pipe.png() : /\.webp$/i.test(dest) ? pipe.webp()
      : /\.avif$/i.test(dest) ? pipe.avif() : pipe.flatten({ background: '#000' }).jpeg({ quality: 92 })
    ).toFile(dest);
  }
  wrote++;
}

// Drop outputs whose source is gone, so a deleted photo stops being rendered.
const live = new Set(images.map((i) => i.rel));
for (const rel of Object.keys(prev)) {
  if (!live.has(rel) && existsSync(path.join(OUT, rel))) await rm(path.join(OUT, rel));
}

await mkdir(OUT, { recursive: true });
await writeFile(MANIFEST, JSON.stringify(next, null, 1));
console.log(`\n[lighting] wrote ${wrote}, reused ${skipped} -> src/normalized/\n`);
