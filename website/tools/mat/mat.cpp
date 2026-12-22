// mat.cpp: writes public/homepage/cutting-mat.svg, the 25.5 x 18 in cutting mat behind
// the homepage bands (see the cutting-mat block in src/pages/index.astro).
//
// Not part of the Vercel build: the SVG is committed. After changing anything
// here, rebuild it from the repo root and commit both files:
//
//   clang++ -std=c++17 -O2 tools/mat/mat.cpp -o tools/mat/mat && tools/mat/mat
//
// Every drawing unit is one inch (the SVG viewBox is 0 0 25.5 18), so a number
// below reads directly as inches. The mat's own origin is the bottom-left
// corner (like the printed rulers); svgY() flips that to SVG's top-left origin.
//
// Layer order, back to front: base color, distress, grid, protractor, rulers.
// Each is its own <g id="..."> so layers can be added, hidden, or restyled
// without touching the others.

#include <cmath>
#include <cstdio>
#include <random>
#include <string>

// ---- Size -----------------------------------------------------------------
const double W = 25.5;  // mat width, inches: 51 half-inch columns, one per page grid column
const double H = 18.0;  // mat height, inches

// ---- Colors ---------------------------------------------------------------
const char* BASE_COLOR   = "#4A6B63";  // photo of the real mat (#3F665C), a little lighter and grayer
const char* LINE_COLOR   = "#FFFFFF";
const double LINE_OPACITY = 0.55;      // all printing (grid, protractor, rulers)

// ---- Distress -------------------------------------------------------------
const unsigned SEED       = 1871;  // change for a different (but repeatable) mat
const int    CUT_CLUSTERS = 7;     // working areas where blade marks gather
const int    CUTS_EACH    = 22;
const int    WORN_PATCHES = 6;     // large soft lighter areas
const int    GLUE_SPOTS   = 3;     // small hazy whitish smudges
const double GRAIN_FREQ   = 25.0;  // speckles per inch, roughly
const double GRAIN_OPACITY = 0.10;

// ---- Grid -----------------------------------------------------------------
const double MINOR_STEP = 0.5;    // half-inch squares
const double MINOR_W    = 0.012;  // line widths, inches
const double MAJOR_W    = 0.022;  // every whole inch

// ---- Protractor (center and radii are estimates from the photos) ----------
const double PRO_X      = W / 2;  // center, mat coordinates
const double PRO_Y      = 1.0;
const double ARC_STEP   = 2.0;    // arcs at 2, 4, 6, 8, 10 in
const double ARC_MAX    = 10.0;
const double RAY_STEP   = 15.0;   // a straight line every 15 degrees
const double LABEL_STEP = 30.0;   // a label every 30 degrees
const double LABEL_R    = 9.2;    // labels sit just inside the outer arc
const double PRO_W      = 0.015;

// ---- Rulers ---------------------------------------------------------------
const double TICK_W     = 0.012;
const char*  FONT       = "Inter, Helvetica, Arial, sans-serif";
const double INCH_FONT  = 0.26;   // ruler number height, inches
const double CM_FONT    = 0.13;
const double PRO_FONT   = 0.34;
const double CM         = 1.0 / 2.54;

// ---------------------------------------------------------------------------

FILE* out;

double svgY(double y) { return H - y; }

void line(double x1, double y1, double x2, double y2, double w) {
    fprintf(out, "<line x1=\"%.4f\" y1=\"%.4f\" x2=\"%.4f\" y2=\"%.4f\" stroke-width=\"%.4f\"/>\n",
            x1, svgY(y1), x2, svgY(y2), w);
}

// Text centered on (x, y), turned `rot` degrees clockwise.
void text(double x, double y, double size, double rot, const std::string& s) {
    fprintf(out, "<text stroke=\"none\" x=\"%.4f\" y=\"%.4f\" font-size=\"%.3f\" transform=\"rotate(%.1f %.4f %.4f)\">%s</text>\n",
            x, svgY(y), size, rot, x, svgY(y), s.c_str());
}

void drawGrid() {
    fprintf(out, "<g id=\"grid\" stroke=\"%s\">\n", LINE_COLOR);
    for (double x = MINOR_STEP; x < W; x += MINOR_STEP) {
        bool major = std::fmod(x, 1.0) == 0.0;
        line(x, 0, x, H, major ? MAJOR_W : MINOR_W);
    }
    for (double y = MINOR_STEP; y < H; y += MINOR_STEP) {
        bool major = std::fmod(y, 1.0) == 0.0;
        line(0, y, W, y, major ? MAJOR_W : MINOR_W);
    }
    fprintf(out, "</g>\n");
}

void drawProtractor() {
    // Upper half only: semicircle arcs, and rays from 0 to 180 degrees that run
    // from the center to past the mat edge (the clip trims them).
    fprintf(out, "<g id=\"protractor\" stroke=\"%s\" fill=\"none\" clip-path=\"url(#mat)\">\n", LINE_COLOR);
    for (double r = ARC_STEP; r <= ARC_MAX; r += ARC_STEP)
        fprintf(out, "<path d=\"M %.4f %.4f A %.4f %.4f 0 0 1 %.4f %.4f\" stroke-width=\"%.4f\"/>\n",
                PRO_X - r, svgY(PRO_Y), r, r, PRO_X + r, svgY(PRO_Y), PRO_W);
    const double FAR = W + H;  // longer than any path across the mat
    for (double a = 0; a <= 180; a += RAY_STEP) {
        double rad = a * M_PI / 180.0;
        line(PRO_X, PRO_Y, PRO_X + FAR * std::cos(rad), PRO_Y + FAR * std::sin(rad), PRO_W);
    }
    fprintf(out, "</g>\n");

    // Degree labels, upper half only, each turned to run along its ray.
    fprintf(out, "<g id=\"protractor-labels\" fill=\"%s\" font-family=\"%s\" text-anchor=\"middle\" dominant-baseline=\"central\">\n",
            LINE_COLOR, FONT);
    for (double a = LABEL_STEP; a < 180; a += LABEL_STEP) {
        double rad = a * M_PI / 180.0;
        text(PRO_X + LABEL_R * std::cos(rad), PRO_Y + LABEL_R * std::sin(rad),
             PRO_FONT, 90.0 - a, std::to_string((int)a));
    }
    fprintf(out, "</g>\n");
}

// Tick length by position: whole unit longest, then half, quarter, eighth.
double inchTick(int eighths) {
    if (eighths % 8 == 0) return 0.25;
    if (eighths % 4 == 0) return 0.18;
    if (eighths % 2 == 0) return 0.12;
    return 0.07;
}

double cmTick(int mm) {
    if (mm % 10 == 0) return 0.20;
    if (mm % 5 == 0)  return 0.13;
    return 0.07;
}

void drawRulers() {
    fprintf(out, "<g id=\"rulers\" stroke=\"%s\" fill=\"%s\" font-family=\"%s\" text-anchor=\"middle\" dominant-baseline=\"central\">\n",
            LINE_COLOR, LINE_COLOR, FONT);

    // Bottom edge: inches, counting right from the bottom-left corner.
    for (int e = 1; e < W * 8; e++) line(e / 8.0, 0, e / 8.0, inchTick(e), TICK_W);
    for (int i = 1; i < W; i++) text(i - 0.17, 0.42, INCH_FONT, 0, std::to_string(i));

    // Left edge: inches, counting up from the same corner.
    for (int e = 1; e < H * 8; e++) line(0, e / 8.0, inchTick(e), e / 8.0, TICK_W);
    for (int i = 1; i < H; i++) text(0.42, i - 0.17, INCH_FONT, 0, std::to_string(i));

    // Corner label.
    text(0.42, 0.42, INCH_FONT * 0.8, 0, "inch");

    // Top edge: same as the bottom (inches, counting right), mirrored downward.
    for (int e = 1; e < W * 8; e++) line(e / 8.0, H, e / 8.0, H - inchTick(e), TICK_W);
    for (int i = 1; i < W; i++) text(i - 0.17, H - 0.42, INCH_FONT, 0, std::to_string(i));

    // Right edge: centimeters, counting down from the top-right corner.
    for (int mm = 1; mm < H / CM * 10; mm++) {
        double y = H - mm * CM / 10.0;
        line(W, y, W - cmTick(mm), y, TICK_W);
    }
    for (int c = 1; c < H / CM; c++) text(W - 0.32, H - c * CM, CM_FONT, -90, std::to_string(c));

    fprintf(out, "</g>\n");
}

std::mt19937 rng(SEED);

double rand(double lo, double hi) { return std::uniform_real_distribution<double>(lo, hi)(rng); }

// A soft blotch: an ellipse filled with a gradient that fades to nothing.
void blotch(const char* gradient, double x, double y, double rx, double ry) {
    fprintf(out, "<ellipse cx=\"%.3f\" cy=\"%.3f\" rx=\"%.3f\" ry=\"%.3f\" fill=\"url(#%s)\" transform=\"rotate(%.0f %.3f %.3f)\"/>\n",
            x, svgY(y), rx, ry, gradient, rand(0, 180), x, svgY(y));
}

// Wear under the printing: grain, worn patches, glue, and blade marks.
void drawDistress() {
    fprintf(out, "<defs>\n");
    // Grain: noise turned into white specks (alpha = 3 * noise - 1.5 keeps only the bright half).
    fprintf(out, "<filter id=\"grain\" x=\"0\" y=\"0\" width=\"1\" height=\"1\">"
                 "<feTurbulence type=\"fractalNoise\" baseFrequency=\"%.1f\" numOctaves=\"2\" seed=\"%u\"/>"
                 "<feColorMatrix type=\"matrix\" values=\"0 0 0 0 1  0 0 0 0 1  0 0 0 0 1  3 0 0 0 -1.5\"/></filter>\n",
            GRAIN_FREQ, SEED);
    fprintf(out, "<radialGradient id=\"wear\"><stop offset=\"0\" stop-color=\"#fff\" stop-opacity=\"0.10\"/>"
                 "<stop offset=\"1\" stop-color=\"#fff\" stop-opacity=\"0\"/></radialGradient>\n");
    fprintf(out, "<radialGradient id=\"glue\"><stop offset=\"0\" stop-color=\"#fff\" stop-opacity=\"0.22\"/>"
                 "<stop offset=\"0.6\" stop-color=\"#fff\" stop-opacity=\"0.10\"/>"
                 "<stop offset=\"1\" stop-color=\"#fff\" stop-opacity=\"0\"/></radialGradient>\n");
    fprintf(out, "</defs>\n");

    fprintf(out, "<g id=\"distress\" clip-path=\"url(#mat)\">\n");
    fprintf(out, "<rect width=\"%g\" height=\"%g\" filter=\"url(#grain)\" opacity=\"%.2f\"/>\n", W, H, GRAIN_OPACITY);

    for (int i = 0; i < WORN_PATCHES; i++)
        blotch("wear", rand(3, W - 3), rand(2, H - 2), rand(2, 5), rand(1.5, 3.5));
    for (int i = 0; i < GLUE_SPOTS; i++)
        blotch("glue", rand(2, W - 2), rand(2, H - 2), rand(0.4, 1.2), rand(0.3, 0.8));

    // Blade marks: mostly along the grid (cuts follow a ruler), a few at odd angles.
    fprintf(out, "<g stroke=\"#fff\" stroke-linecap=\"round\">\n");
    for (int c = 0; c < CUT_CLUSTERS; c++) {
        double cx = rand(2, W - 2), cy = rand(2, H - 2);
        for (int i = 0; i < CUTS_EACH; i++) {
            double r = rand(0, 1);
            double angle = r < 0.4 ? 0 : r < 0.75 ? 90 : rand(0, 180);
            angle = (angle + rand(-2, 2)) * M_PI / 180.0;
            double len = rand(0.2, 2.5);
            double x = cx + rand(-1.5, 1.5), y = cy + rand(-1.5, 1.5);
            double dx = std::cos(angle) * len / 2, dy = std::sin(angle) * len / 2;
            fprintf(out, "<line x1=\"%.3f\" y1=\"%.3f\" x2=\"%.3f\" y2=\"%.3f\" stroke-width=\"%.4f\" stroke-opacity=\"%.2f\"/>\n",
                    x - dx, svgY(y - dy), x + dx, svgY(y + dy), rand(0.004, 0.01), rand(0.08, 0.25));
        }
    }
    fprintf(out, "</g>\n</g>\n");
}

int main() {
    const char* OUT_PATH = "public/homepage/cutting-mat.svg";  // relative to website/ (run the program from there)
    out = fopen(OUT_PATH, "w");
    if (!out) { perror(OUT_PATH); return 1; }

    fprintf(out, "<svg xmlns=\"http://www.w3.org/2000/svg\" viewBox=\"0 0 %g %g\">\n", W, H);
    fprintf(out, "<defs><clipPath id=\"mat\"><rect width=\"%g\" height=\"%g\"/></clipPath></defs>\n", W, H);
    fprintf(out, "<rect id=\"base\" width=\"%g\" height=\"%g\" fill=\"%s\"/>\n", W, H, BASE_COLOR);
    drawDistress();
    fprintf(out, "<g id=\"printing\" opacity=\"%.2f\">\n", LINE_OPACITY);
    drawGrid();
    drawProtractor();
    drawRulers();
    fprintf(out, "</g>\n</svg>\n");

    fclose(out);
    printf("wrote %s\n", OUT_PATH);
    return 0;
}
