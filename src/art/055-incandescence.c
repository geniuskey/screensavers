/*
 * 055 Incandescence — port of gallery/src/artworks/055-incandescence (v1.0.0).
 * Renderer: CPU heat equation in double precision (heat.ts), Planck/CIE table (planck.ts),
 * CPU glow gather + box blurs, one present fragment shader.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── heat.ts constants ───────────────────────────── */
#define SIGMA_SB 5.670374419e-8
#define STEEL_CONDUCTIVITY 30.0
#define STEEL_HEAT_CAPACITY (7850.0 * 600.0)
#define STEEL_MELTING 1811.0
#define CONVECTION 12.0
#define AMBIENT 300.0
#define FLAME_COUPLING 5000.0
#define GRID_W 256
#define GRID_H 160
#define CELL_MM 0.9375
#define COARSE 4
#define WARM_SECONDS 420.0
#define PRELUDE_SECONDS 14.0
#define WARM_START 700.0
#define CYCLE_SECONDS 48.0
#define RAMP_SECONDS 1.5
#define SAFETY 0.8
#define MAX_FLAMES 3

#define PLATE_HX 113.0
#define PLATE_HY 68.0
#define PLATE_CORNER 9.0
#define RING_OUTER 70.0
#define RING_INNER 38.0
#define BAR_HX 113.0
#define BAR_HY 15.0
#define BAR_CORNER 4.0

/* ─────────────────────────── artwork.ts constants ──────────────────────────── */
#define GLOW_PAD 20
#define GLOW_W (GRID_W / 2 + 2 * GLOW_PAD)
#define GLOW_H (GRID_H / 2 + 2 * GLOW_PAD)
#define NEAR_RADIUS 2
#define FAR_RADIUS 7
#define DISPLAY_SIZE 1024
#define SKIRT 3
#define FILL 0.94

/* ─────────────────────────── planck.ts constants ───────────────────────────── */
#define PLANCK_H 6.62607015e-34
#define LIGHT_C 299792458.0
#define BOLTZMANN_K 1.380649e-23
#define K_M 683.002
#define DRAPER_POINT 798.0
#define LUT_FROM 400.0
#define LUT_TO 2000.0
#define LUT_SIZE 512
#define REFERENCE_T 1500.0
#define TONE_POWER 0.4
#define TONE_GAIN 1.5
#define WHITE_KNEE 6.0

enum { SHAPE_PLATE = 0, SHAPE_RING = 1, SHAPE_BAR = 2 };

#define STATEMENT \
    "Put anything in a fire, a nail, a stone, a shard of a pot, and at the same heat they all " \
    "turn the same red. This puzzled the nineteenth century more than it puzzles us. Wedgwood " \
    "the potter had noticed it in his kilns; Draper measured in 1847 that every solid he tried " \
    "began to glow at about the same temperature; Kirchhoff proved that the light of a " \
    "perfectly absorbing body could depend on nothing but its temperature and asked what the " \
    "dependence was. The answer took forty years and, in the last weeks of 1900, Planck could " \
    "only reach it by supposing that a hot body gives up its energy in portions. This work " \
    "looks at the thing itself. A piece of steel lies in the dark, a flame passes over it, and " \
    "each place on it shows the colour that its temperature alone allows. The flame is not " \
    "drawn, because the flame is not the subject: the subject is what the metal does with the " \
    "heat after the flame has moved on."
static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform sampler2D uHeat;     // temperature, K, one texel per cell\n"
    "uniform sampler2D uTable;    // colour at luminance 1, ln(L / L_ref)\n"
    "uniform sampler2D uNear;     // glow, blurred a little\n"
    "uniform sampler2D uFar;      // glow, blurred a lot\n"
    "uniform vec2 uCentre;        // of the piece, pixels\n"
    "uniform float uPerMm;        // pixels per millimetre\n"
    "uniform float uTurned;       // 1 on an upright screen\n"
    "uniform int uShape;          // 0 plate, 1 ring, 2 bar\n"
    "uniform vec3 uPhases;\n"
    "uniform uint uSalt;\n"
    "uniform float uLnEmissivity;\n"
    "uniform float uExposure;     // stops\n"
    "uniform float uFloor;\n"
    "uniform float uBloom;\n"
    "uniform float uScale;\n"
    "uniform float uGround;\n"
    "uniform float uSmooth;       // 1: cubic spline, 0: bilinear\n"
    "out vec4 o;\n"
    "\n"
    "const ivec2 GRID = ivec2(256, 160);\n"
    "const float CELL = 0.9375;\n"
    "\n"
    "uint mixBits(uint x) {\n"
    "  x = (x ^ (x >> 16)) * 0x85ebca6bu;\n"
    "  x = (x ^ (x >> 13)) * 0xc2b2ae35u;\n"
    "  return x ^ (x >> 16);\n"
    "}\n"
    "float lattice(ivec2 c, uint salt) {\n"
    "  uint k = (uint(c.x) * 0x9e3779b1u) ^ (uint(c.y) * 0x85ebca77u) ^ salt;\n"
    "  return float(mixBits(k) >> 8) / 16777216.0;\n"
    "}\n"
    "float noise(vec2 p, uint salt) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  ivec2 c = ivec2(i);\n"
    "  return mix(\n"
    "    mix(lattice(c, salt), lattice(c + ivec2(1, 0), salt), f.x),\n"
    "    mix(lattice(c + ivec2(0, 1), salt), lattice(c + ivec2(1, 1), salt), f.x),\n"
    "    f.y);\n"
    "}\n"
    "\n"
    "float roundedBox(vec2 p, vec2 h, float r) {\n"
    "  vec2 q = abs(p) - h + r;\n"
    "  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
    "}\n"
    "\n"
    "// The same outline as heat.ts, in millimetres, negative inside.\n"
    "float outline(vec2 p) {\n"
    "  float wobble = 1.1 * sin(0.083 * p.x + uPhases.x) * sin(0.071 * p.y + uPhases.y)\n"
    "    + 0.6 * sin(0.21 * p.x + 0.17 * p.y + uPhases.z);\n"
    "  if (uShape == 1) {\n"
    "    float r = length(p);\n"
    "    return max(r - 70.0, 38.0 - r) + 0.6 * wobble;\n"
    "  }\n"
    "  if (uShape == 2) return roundedBox(p, vec2(113.0, 15.0), 4.0) + 0.5 * wobble;\n"
    "  return roundedBox(p, vec2(113.0, 68.0), 9.0) + wobble;\n"
    "}\n"
    "\n"
    "float cell(ivec2 c) {\n"
    "  return texelFetch(uHeat, clamp(c, ivec2(0), GRID - 1), 0).r;\n"
    "}\n"
    "\n"
    "// Temperature at a point given in cells.\n"
    "float temperature(vec2 g) {\n"
    "  vec2 q = g - 0.5;\n"
    "  vec2 i0 = floor(q);\n"
    "  vec2 f = q - i0;\n"
    "  ivec2 base = ivec2(i0);\n"
    "  if (uSmooth < 0.5) {\n"
    "    return mix(\n"
    "      mix(cell(base), cell(base + ivec2(1, 0)), f.x),\n"
    "      mix(cell(base + ivec2(0, 1)), cell(base + ivec2(1, 1)), f.x),\n"
    "      f.y);\n"
    "  }\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  w[2] = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  float value = 0.0;\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      value += w[a].x * w[b].y * cell(base + ivec2(a - 1, b - 1));\n"
    "    }\n"
    "  }\n"
    "  return value;\n"
    "}\n"
    "\n"
    "vec3 srgb(vec3 c) {\n"
    "  c = clamp(c, 0.0, 1.0);\n"
    "  return mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(vec3(0.0031308), c));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 d = (gl_FragCoord.xy - uCentre) / uPerMm;\n"
    "  vec2 p = uTurned > 0.5 ? vec2(d.y, -d.x) : d;\n"
    "  float edge = outline(p);\n"
    "  float aa = 0.75 / uPerMm;\n"
    "  float metal = 1.0 - smoothstep(-aa, aa, edge);\n"
    "\n"
    "  vec2 glowUv = (p / (2.0 * CELL) + 0.5 * vec2(168.0, 120.0)) / vec2(168.0, 120.0);\n"
    "  vec3 near = texture(uNear, glowUv).rgb;\n"
    "  vec3 far = texture(uFar, glowUv).rgb;\n"
    "\n"
    "  vec3 emitted = vec3(0.0);\n"
    "  float sheen = 0.0;\n"
    "  if (metal > 0.0) {\n"
    "    float T = temperature(p / CELL + 0.5 * vec2(GRID));\n"
    "    // Mill scale: islands of oxide that sit a little proud of the metal and run cooler,\n"
    "    // and the cracks between them where the metal under them shows.\n"
    "    vec2 w = p + 3.2 * vec2(noise(p / 11.0, uSalt ^ 0x8u), noise(p / 11.0 + 31.7, uSalt ^ 0x9u));\n"
    "    vec2 w2 = mat2(0.8, -0.6, 0.6, 0.8) * w;\n"
    "    float n = 0.5 * noise(w / 5.6, uSalt) + 0.3 * noise(w2 / 2.1, uSalt ^ 0x1u) + 0.2 * noise(w / 0.75, uSalt ^ 0x2u);\n"
    "    // Some of the piece has kept its scale and some has shed it.\n"
    "    float kept = noise(p / 34.0 + 3.1, uSalt ^ 0x7u);\n"
    "    float level = mix(0.44, 0.6, kept);\n"
    "    float island = smoothstep(level, level + 0.035, n);\n"
    "    float crack = 1.0 - smoothstep(0.0, 0.01, abs(n - level - 0.017));\n"
    "    float grain = noise(p / 0.33, uSalt ^ 0x3u) - 0.5;\n"
    "    float rolled = 0.6 * (noise(vec2(p.x / 43.0, p.y / 1.7), uSalt ^ 0x4u) - 0.5) + 0.4 * (noise(vec2(p.x / 16.0, p.y / 0.7), uSalt ^ 0xau) - 0.5);\n"
    "    // Close to the edge the scale has been knocked off.\n"
    "    float worn = smoothstep(-5.0, -0.5, edge);\n"
    "    float cooler = uScale * (42.0 * island * (1.0 - 0.6 * worn) * (0.6 + 0.8 * noise(w / 3.3, uSalt ^ 0xbu)) - 16.0 * crack);\n"
    "    float lnE = uLnEmissivity + uScale * (0.4 * grain + 0.45 * rolled);\n"
    "\n"
    "    float u = clamp((T - cooler - 400.0) / 1600.0, 0.0, 1.0);\n"
    "    vec4 c = texture(uTable, vec2(mix(0.0009765625, 0.9990234375, u), 0.5));\n"
    "    float drive = max(0.0, 1.5 * exp(0.4 * (c.a + lnE + uExposure * 0.6931472)) - uFloor);\n"
    "    float white = drive * drive / (drive * drive + 6.0);\n"
    "    emitted = metal * (1.0 - exp(-mix(c.rgb, vec3(1.0), white) * drive));\n"
    "    sheen = metal * (0.1 + 0.16 * (rolled + 0.5) + 0.1 * (1.0 - island));\n"
    "  }\n"
    "\n"
    "  // What the glow lends to its surroundings: a veil in the eye, a little light on the bench\n"
    "  // the piece lies on, and less on the dark scale of the piece itself.\n"
    "  float bench = 0.34 + 0.5 * noise(p / 3.7, uSalt ^ 0x5u) + 0.3 * noise(p / 0.9, uSalt ^ 0x6u);\n"
    "  vec3 lent = uBloom * (0.26 * near + 0.5 * far) + uGround * far * mix(0.55 * bench, sheen, metal);\n"
    "  // The bench is in the shadow of the piece right beside it.\n"
    "  lent *= 1.0 - 0.35 * uGround * (1.0 - metal) * exp(-max(edge, 0.0) / 2.5);\n"
    "  vec3 col = emitted + (1.0 - emitted) * lent;\n"
    "\n"
    "  col = srgb(col);\n"
    "  col += (lattice(ivec2(gl_FragCoord.xy), 0x7f4a7c15u) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

/* ──────────────────────────────── hashing ───────────────────────────────── */

static uint32_t hash32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static double unit_of(uint32_t seed, uint32_t label) {
  return (double)(hash32(seed ^ hash32(label + 0x9e3779b9u)) >> 8) / 16777216.0;
}

static double lattice(int ix, int iy, uint32_t salt) {
  return (double)(hash32(((uint32_t)ix * 0x9e3779b1u) ^ ((uint32_t)iy * 0x85ebca77u) ^ salt) >> 8) /
         16777216.0;
}

static double value_noise(double x, double y, uint32_t salt) {
  double fx0 = floor(x), fy0 = floor(y);
  int ix = (int)fx0, iy = (int)fy0;
  double fx = x - fx0, fy = y - fy0;
  fx = fx * fx * (3 - 2 * fx);
  fy = fy * fy * (3 - 2 * fy);
  double a = lattice(ix, iy, salt), b = lattice(ix + 1, iy, salt);
  double c = lattice(ix, iy + 1, salt), d = lattice(ix + 1, iy + 1, salt);
  return a + (b - a) * fx + (c - a) * fy + (a - b - c + d) * fx * fy;
}

/* ──────────────────────────────── geometry ──────────────────────────────── */

static void outline_phases(uint32_t seed, double out[3]) {
  out[0] = 6.2831853 * unit_of(seed, 11);
  out[1] = 6.2831853 * unit_of(seed, 12);
  out[2] = 6.2831853 * unit_of(seed, 13);
}

static double rounded_box(double x, double y, double hx, double hy, double r) {
  double qx = fabs(x) - hx + r, qy = fabs(y) - hy + r;
  double ox = fmax(qx, 0), oy = fmax(qy, 0);
  return sqrt(ox * ox + oy * oy) + fmin(fmax(qx, qy), 0) - r;
}

static double outline(int shape, double x, double y, const double ph[3]) {
  double wobble = 1.1 * sin(0.083 * x + ph[0]) * sin(0.071 * y + ph[1]) + 0.6 * sin(0.21 * x + 0.17 * y + ph[2]);
  if (shape == SHAPE_RING) {
    double r = sqrt(x * x + y * y);
    return fmax(r - RING_OUTER, RING_INNER - r) + 0.6 * wobble;
  }
  if (shape == SHAPE_BAR) return rounded_box(x, y, BAR_HX, BAR_HY, BAR_CORNER) + 0.5 * wobble;
  return rounded_box(x, y, PLATE_HX, PLATE_HY, PLATE_CORNER) + wobble;
}

static double relative_thickness(double x, double y, uint32_t seed, double uneven) {
  if (uneven <= 0) return 1;
  uint32_t salt = hash32(seed ^ 0x51ab3c7du);
  double n = 0.6 * (2 * value_noise(x / 31 + 7.3, y / 31 - 2.1, salt) - 1) +
             0.4 * (2 * value_noise(x / 11 - 4.7, y / 11 + 9.2, salt ^ 0x2545f491u) - 1);
  return fmin(1.6, fmax(0.4, 1 + 1.6 * uneven * n));
}

/* ────────────────────────────────── plate ───────────────────────────────── */

typedef struct {
  double diffusivity, heat_capacity, thickness, emissivity, convection, ambient;
} Medium;

typedef struct {
  double x, y, radius, coupling, temperature;
} Flame;

typedef struct {
  int width, height;
  double cell;
  int shape;
  uint8_t *mask;
  double *h, *T, *inverse, *cx, *cy, *flux, *gain, *feed;
  int cells;
  double volume, stiffness, thinnest;
} Plate;

static double plate_x(const Plate *p, int i) { return (i + 0.5 - p->width / 2.0) * p->cell; }
static double plate_y(const Plate *p, int j) { return (j + 0.5 - p->height / 2.0) * p->cell; }

static void plate_init(Plate *p, int w, int hh, double cell, int shape, uint32_t seed, double uneven) {
  memset(p, 0, sizeof *p);
  p->width = w;
  p->height = hh;
  p->cell = cell;
  p->shape = shape;
  size_t n = (size_t)w * hh;
  p->mask = calloc(n, 1);
  p->h = calloc(n, sizeof(double));
  p->T = calloc(n, sizeof(double));
  p->inverse = calloc(n, sizeof(double));
  p->cx = calloc(n, sizeof(double));
  p->cy = calloc(n, sizeof(double));
  p->flux = calloc(n, sizeof(double));
  p->gain = calloc(n, sizeof(double));
  p->feed = calloc(n, sizeof(double));
  double ph[3];
  outline_phases(seed, ph);
  int cells = 0;
  double volume = 0, thinnest = INFINITY;
  for (int j = 0; j < hh; j++) {
    for (int i = 0; i < w; i++) {
      double x = plate_x(p, i), y = plate_y(p, j);
      if (i == 0 || j == 0 || i == w - 1 || j == hh - 1) continue;
      if (outline(shape, x, y, ph) >= 0) continue;
      int k = j * w + i;
      double t = relative_thickness(x, y, seed, uneven);
      p->mask[k] = 1;
      p->h[k] = t;
      p->inverse[k] = 1 / t;
      cells++;
      volume += t;
      thinnest = fmin(thinnest, t);
    }
  }
  double stiffness = 0;
  for (int k = 0; k < (int)n; k++) {
    if (!p->mask[k]) continue;
    double a = p->h[k];
    if (p->mask[k + 1]) p->cx[k] = (2 * a * p->h[k + 1]) / (a + p->h[k + 1]);
    if (p->mask[k + w]) p->cy[k] = (2 * a * p->h[k + w]) / (a + p->h[k + w]);
  }
  for (int k = 0; k < (int)n; k++) {
    if (!p->mask[k]) continue;
    double sum = p->cx[k] + p->cy[k] + p->cx[k - 1] + p->cy[k - w];
    stiffness = fmax(stiffness, sum * p->inverse[k]);
  }
  p->cells = cells;
  p->volume = volume;
  p->stiffness = stiffness;
  p->thinnest = cells ? thinnest : 1;
}

static void plate_free(Plate *p) {
  free(p->mask); free(p->h); free(p->T); free(p->inverse); free(p->cx); free(p->cy);
  free(p->flux); free(p->gain); free(p->feed);
  memset(p, 0, sizeof *p);
}

static void plate_fill(Plate *p, double t) {
  for (int k = 0; k < p->width * p->height; k++) p->T[k] = t;
}

static double plate_stable_step(const Plate *p, const Medium *m, double coupling, double hottest) {
  double dx = p->cell * 1e-3;
  double conduction = (m->diffusivity / (dx * dx)) * p->stiffness;
  double faces = (coupling + 2 * (4 * m->emissivity * SIGMA_SB * hottest * hottest * hottest + m->convection)) /
                 (m->heat_capacity * m->thickness * p->thinnest);
  return SAFETY / (conduction + faces);
}

static void plate_step(Plate *p, double dt, const Medium *m, const Flame *flames, int nflames) {
  int w = p->width, hh = p->height, n = w * hh;
  double *T = p->T, *cx = p->cx, *cy = p->cy, *flux = p->flux, *gain = p->gain, *feed = p->feed;
  double dx = p->cell * 1e-3;
  double a = m->diffusivity / (dx * dx);
  double b = 1 / (m->heat_capacity * m->thickness);
  double es = m->emissivity * SIGMA_SB;
  double hc = m->convection, t0 = m->ambient, t04 = t0 * t0 * t0 * t0;

  int fed = 0;
  for (int q = 0; q < nflames; q++) {
    const Flame *f = &flames[q];
    if (!(f->coupling > 0)) continue;
    fed = 1;
    double reach = 4 * f->radius;
    int i0 = (int)fmax(0, floor((f->x - reach) / p->cell + w / 2.0));
    int i1 = (int)fmin(w - 1, ceil((f->x + reach) / p->cell + w / 2.0));
    int j0 = (int)fmax(0, floor((f->y - reach) / p->cell + hh / 2.0));
    int j1 = (int)fmin(hh - 1, ceil((f->y + reach) / p->cell + hh / 2.0));
    double s = -1 / (2 * f->radius * f->radius);
    for (int j = j0; j <= j1; j++) {
      double dy = plate_y(p, j) - f->y;
      for (int i = i0; i <= i1; i++) {
        double ddx = plate_x(p, i) - f->x;
        double g = f->coupling * exp(s * (ddx * ddx + dy * dy));
        int k = j * w + i;
        gain[k] += g;
        feed[k] += g * f->temperature;
      }
    }
  }

  memset(flux, 0, sizeof(double) * n);
  for (int j = 1; j < hh - 1; j++) {
    int row = j * w;
    for (int i = 1; i < w - 1; i++) {
      int k = row + i;
      double c = cx[k];
      if (c != 0) {
        double q = c * (T[k + 1] - T[k]);
        flux[k] += q;
        flux[k + 1] -= q;
      }
      double e = cy[k];
      if (e != 0) {
        double q = e * (T[k + w] - T[k]);
        flux[k] += q;
        flux[k + w] -= q;
      }
    }
  }
  for (int k = 0; k < n; k++) {
    if (!p->mask[k]) continue;
    double t = T[k], t2 = t * t;
    double loss = 2 * (es * (t2 * t2 - t04) + hc * (t - t0));
    double v = t + dt * p->inverse[k] * (a * flux[k] + b * (feed[k] - gain[k] * t - loss));
    T[k] = v > 0 ? v : t0;
  }
  if (fed) {
    memset(gain, 0, sizeof(double) * n);
    memset(feed, 0, sizeof(double) * n);
  }
}

static double plate_mean(const Plate *p) {
  double sum = 0;
  for (int k = 0; k < p->width * p->height; k++)
    if (p->mask[k]) sum += p->h[k] * p->T[k];
  return p->volume > 0 ? sum / p->volume : 0;
}

static void plate_adopt(Plate *p, const Plate *coarse) {
  double fallback = plate_mean(coarse);
  for (int j = 0; j < p->height; j++) {
    double v = plate_y(p, j) / coarse->cell + coarse->height / 2.0 - 0.5;
    double j0f = floor(v);
    int j0 = (int)j0f;
    double fy = v - j0f;
    for (int i = 0; i < p->width; i++) {
      int k = j * p->width + i;
      if (!p->mask[k]) {
        p->T[k] = fallback;
        continue;
      }
      double u = plate_x(p, i) / coarse->cell + coarse->width / 2.0 - 0.5;
      double i0f = floor(u);
      int i0 = (int)i0f;
      double fx = u - i0f;
      double sum = 0, weight = 0;
      for (int q = 0; q < 4; q++) {
        int ci = i0 + (q & 1), cj = j0 + (q >> 1);
        if (ci < 0 || cj < 0 || ci >= coarse->width || cj >= coarse->height) continue;
        int ck = cj * coarse->width + ci;
        if (!coarse->mask[ck]) continue;
        double wgt = ((q & 1) ? fx : 1 - fx) * ((q >> 1) ? fy : 1 - fy);
        sum += wgt * coarse->T[ck];
        weight += wgt;
      }
      p->T[k] = weight > 1e-9 ? sum / weight : fallback;
    }
  }
}

/* ───────────────────────────── the flame's way ──────────────────────────── */

#define TAU_D 6.283185307179586
#define WAY_PLATE_X 97.0
#define WAY_PLATE_Y 52.0
#define WAY_RING ((RING_OUTER + RING_INNER) / 2)
#define WAY_BAR 100.0

typedef struct { int shape; double c[7]; } Path;

static void make_path(Path *p, int shape, uint32_t seed, int index) {
#define UU(l) unit_of(seed, (uint32_t)(101 + 17 * index + (l)))
  p->shape = shape;
  if (shape == SHAPE_RING) {
    double c[6] = {TAU_D * UU(0), UU(1) < 0.5 ? -1 : 1, TAU_D * UU(2), TAU_D * UU(3), 0.23 + 0.12 * UU(4),
                   1.2 + 0.4 * UU(5)};
    memcpy(p->c, c, sizeof c);
    return;
  }
  if (shape == SHAPE_BAR) {
    double c[5] = {TAU_D * UU(0), TAU_D * UU(1), TAU_D * UU(2), 2.2 + 0.5 * UU(3), 0.7 + 0.5 * UU(4)};
    memcpy(p->c, c, sizeof c);
    return;
  }
  double minor = 0.28 + 0.14 * UU(0);
  double ratio = 1.55 + 1.4 * UU(1);
  double c[7] = {minor, ratio, TAU_D * UU(2), TAU_D * UU(3), TAU_D * UU(4), TAU_D * UU(5), UU(6) < 0.5 ? -1 : 1};
  memcpy(p->c, c, sizeof c);
#undef UU
}

static void path_point(const Path *path, double s, double out[2]) {
  const double *c = path->c;
  if (path->shape == SHAPE_RING) {
    double a = s / WAY_RING;
    double theta = c[0] + c[1] * (a + 0.8 * sin(c[4] * a + c[2]));
    double r = WAY_RING + 7 * sin(c[5] * a + c[3]);
    out[0] = r * cos(theta);
    out[1] = r * sin(theta);
    return;
  }
  if (path->shape == SHAPE_BAR) {
    double a = s / (WAY_BAR * 0.62);
    out[0] = WAY_BAR * (0.82 * sin(a + c[0]) + 0.18 * sin(c[3] * a + c[1]));
    out[1] = 5 * sin(c[4] * a + c[2]);
    return;
  }
  double minor = c[0], major = 1 - minor, ratio = c[1];
  double reach = sqrt((WAY_PLATE_X * WAY_PLATE_X + WAY_PLATE_Y * WAY_PLATE_Y) / 2) *
                 sqrt(major * major + minor * minor * ratio * ratio);
  double a = (c[6] * s) / reach;
  double x = major * cos(a + c[2]) + minor * cos(-ratio * a + c[3]) + 0.12 * cos(0.137 * a + c[4]);
  double y = major * sin(a + c[2]) + minor * sin(-ratio * a + c[3]) + 0.12 * sin(0.091 * a + c[5]);
  out[0] = (WAY_PLATE_X * x) / 1.12;
  out[1] = (WAY_PLATE_Y * y) / 1.12;
}

static double smooth01(double x) {
  double t = fmin(1, fmax(0, x));
  return t * t * (3 - 2 * t);
}

static double presence(double time, double offset, double rest) {
  if (rest <= 0) return 1;
  double u = fmod(time / CYCLE_SECONDS + offset, 1.0);
  if (u < 0) u += 1;
  double ramp = RAMP_SECONDS / CYCLE_SECONDS;
  double on = 1 - rest;
  return smooth01(u / ramp) * (1 - smooth01((u - on + ramp) / ramp));
}

/* ───────────────────────────────── the forge ────────────────────────────── */

typedef struct {
  int shape, flames;
  double flameT, spot, travel, rest, thickness, uneven, emissivity;
} ForgeParams;

typedef struct {
  Plate plate;
  ForgeParams params;
  double time;
  double travelled[MAX_FLAMES];
  Path paths[MAX_FLAMES];
  double offsets[MAX_FLAMES];
  Flame flames[MAX_FLAMES];
} Forge;

static Medium forge_medium(const Forge *f) {
  Medium m = {STEEL_CONDUCTIVITY / STEEL_HEAT_CAPACITY, STEEL_HEAT_CAPACITY, f->params.thickness * 1e-3,
              f->params.emissivity, CONVECTION, AMBIENT};
  return m;
}

static void forge_current_flames(Forge *fo) {
  const ForgeParams *p = &fo->params;
  for (int k = 0; k < MAX_FLAMES; k++) {
    Flame *f = &fo->flames[k];
    if (k >= p->flames) {
      f->coupling = 0;
      continue;
    }
    double pt[2];
    path_point(&fo->paths[k], fo->travelled[k], pt);
    f->x = pt[0];
    f->y = pt[1];
    f->radius = p->spot;
    f->temperature = p->flameT;
    f->coupling = FLAME_COUPLING * presence(fo->time, fo->offsets[k], p->rest);
  }
}

static int forge_substeps(const Forge *fo, const Plate *plate, double seconds) {
  Medium m = forge_medium(fo);
  /* MAX_FLAMES + 1: the original keeps room for the held (pointer) flame. */
  double limit = plate_stable_step(plate, &m, FLAME_COUPLING * (MAX_FLAMES + 1), fmax(fo->params.flameT, STEEL_MELTING));
  double n = ceil(seconds / limit - 1e-9);
  return n < 1 ? 1 : (int)n;
}

static void forge_run(Forge *fo, Plate *plate, double seconds) {
  if (!(seconds > 0)) return;
  int n = forge_substeps(fo, plate, seconds);
  double dt = seconds / n;
  Medium m = forge_medium(fo);
  for (int s = 0; s < n; s++) {
    fo->time += dt;
    for (int k = 0; k < MAX_FLAMES; k++) fo->travelled[k] += fo->params.travel * dt;
    forge_current_flames(fo);
    plate_step(plate, dt, &m, fo->flames, MAX_FLAMES);
  }
}

static void forge_init(Forge *fo, uint32_t seed, const ForgeParams *params) {
  memset(fo, 0, sizeof *fo);
  fo->params = *params;
  for (int k = 0; k < MAX_FLAMES; k++) {
    make_path(&fo->paths[k], params->shape, seed, k);
    fo->offsets[k] = k == 0 ? 0.3 : unit_of(seed, (uint32_t)(71 + k));
    fo->flames[k].radius = 1;
  }
  plate_init(&fo->plate, GRID_W, GRID_H, CELL_MM, params->shape, seed, params->uneven);
  Plate coarse;
  plate_init(&coarse, GRID_W / COARSE, GRID_H / COARSE, CELL_MM * COARSE, params->shape, seed, params->uneven);
  plate_fill(&coarse, WARM_START);
  forge_run(fo, &coarse, WARM_SECONDS);
  plate_adopt(&fo->plate, &coarse);
  plate_free(&coarse);
  forge_run(fo, &fo->plate, PRELUDE_SECONDS);
}

/* ─────────────────────────────── planck.ts ──────────────────────────────── */

static const double OBSERVER[] = {
    0.0014, 0.0000, 0.0065,  0.0042, 0.0001, 0.0201,  0.0143, 0.0004, 0.0679,  0.0435, 0.0012, 0.2074,
    0.1344, 0.0040, 0.6456,  0.2839, 0.0116, 1.3856,  0.3483, 0.0230, 1.7471,  0.3362, 0.0380, 1.7721,
    0.2908, 0.0600, 1.6692,  0.1954, 0.0910, 1.2876,  0.0956, 0.1390, 0.8130,  0.0320, 0.2080, 0.4652,
    0.0049, 0.3230, 0.2720,  0.0093, 0.5030, 0.1582,  0.0633, 0.7100, 0.0782,  0.1655, 0.8620, 0.0422,
    0.2904, 0.9540, 0.0203,  0.4334, 0.9950, 0.0087,  0.5945, 0.9950, 0.0039,  0.7621, 0.9520, 0.0021,
    0.9163, 0.8700, 0.0017,  1.0263, 0.7570, 0.0011,  1.0622, 0.6310, 0.0008,  1.0026, 0.5030, 0.0003,
    0.8544, 0.3810, 0.0002,  0.6424, 0.2650, 0.0000,  0.4479, 0.1750, 0.0000,  0.2835, 0.1070, 0.0000,
    0.1649, 0.0610, 0.0000,  0.0874, 0.0320, 0.0000,  0.0468, 0.0170, 0.0000,  0.0227, 0.0082, 0.0000,
    0.011359, 0.004102, 0,   0.005790, 0.002091, 0,   0.002899, 0.001047, 0,   0.001440, 0.000520, 0,
    0.000690, 0.000249, 0,   0.000332, 0.000120, 0,   0.000166, 0.000060, 0,   0.000083, 0.000030, 0,
    0.000042, 0.000015, 0,
};

static double planck(double lambda, double temperature) {
  const double C2 = (PLANCK_H * LIGHT_C) / BOLTZMANN_K;
  double x = C2 / (lambda * temperature);
  if (x > 700) return 0;
  return (2 * PLANCK_H * LIGHT_C * LIGHT_C) / (pow(lambda, 5) * expm1(x));
}

static void colour_matching(double nm, double out[3]) {
  double u = (nm - 380) / 10;
  int last = SS_COUNT(OBSERVER) / 3 - 1;
  if (u < 0 || u > last) {
    out[0] = out[1] = out[2] = 0;
    return;
  }
  int i = (int)floor(u);
  if (i > last - 1) i = last - 1;
  double f = u - i;
  for (int c = 0; c < 3; c++) out[c] = OBSERVER[3 * i + c] * (1 - f) + OBSERVER[3 * i + 3 + c] * f;
}

static void blackbody_xyz(double temperature, double out[3]) {
  const double step = 5;
  double X = 0, Y = 0, Z = 0;
  int count = (int)floor((780 - 380) / step + 0.5);
  for (int k = 0; k <= count; k++) {
    double nm = 380 + k * step;
    double w = (k == 0 || k == count ? 0.5 : 1) * step * 1e-9;
    double b = planck(nm * 1e-9, temperature) * w;
    double cm[3];
    colour_matching(nm, cm);
    X += b * cm[0];
    Y += b * cm[1];
    Z += b * cm[2];
  }
  out[0] = X; out[1] = Y; out[2] = Z;
}

static double luma(double r, double g, double b) { return 0.2126729 * r + 0.7151522 * g + 0.072175 * b; }

/* blackbodyColour: rgb at luminance 1 (gamut fitted), returns luminance in cd/m². */
static double blackbody_colour(double temperature, double rgb[3]) {
  double xyz[3];
  blackbody_xyz(temperature, xyz);
  double Y = xyz[1];
  if (!(Y > 0)) {
    rgb[0] = 1; rgb[1] = 0; rgb[2] = 0;
    return 0;
  }
  double X = xyz[0] / Y, Z = xyz[2] / Y;
  double r = 3.2404542 * X - 1.5371385 * 1 - 0.4985314 * Z;
  double g = -0.969266 * X + 1.8760108 * 1 + 0.041556 * Z;
  double b = 0.0556434 * X - 0.2040259 * 1 + 1.0572252 * Z;
  double y = luma(r, g, b);
  if (r >= 0 && g >= 0 && b >= 0) {
    rgb[0] = r; rgb[1] = g; rgb[2] = b;
  } else {
    double cr = fmax(r, 0), cg = fmax(g, 0), cb = fmax(b, 0);
    double clipped = luma(cr, cg, cb);
    if (!(clipped > 0) || !(y > 0)) {
      rgb[0] = rgb[1] = rgb[2] = 0;
    } else {
      double s = y / clipped;
      rgb[0] = cr * s; rgb[1] = cg * s; rgb[2] = cb * s;
    }
  }
  return K_M * Y;
}

static void bake_table(float *data) {
  double xyz[3];
  blackbody_xyz(REFERENCE_T, xyz);
  double reference = K_M * xyz[1];
  for (int k = 0; k < LUT_SIZE; k++) {
    double t = LUT_FROM + ((LUT_TO - LUT_FROM) * k) / (LUT_SIZE - 1);
    double rgb[3];
    double lum = blackbody_colour(t, rgb);
    data[4 * k] = (float)rgb[0];
    data[4 * k + 1] = (float)rgb[1];
    data[4 * k + 2] = (float)rgb[2];
    data[4 * k + 3] = (float)log(lum / reference);
  }
}

static void lookup(const float *table, double temperature, double out[4]) {
  double u = ((fmin(LUT_TO, fmax(LUT_FROM, temperature)) - LUT_FROM) / (LUT_TO - LUT_FROM)) * (LUT_SIZE - 1);
  int i = (int)floor(u);
  if (i > LUT_SIZE - 2) i = LUT_SIZE - 2;
  double f = u - i;
  for (int c = 0; c < 4; c++) out[c] = table[4 * i + c] * (1 - f) + table[4 * i + 4 + c] * f;
}

static double tone_floor(const float *table) {
  double c[4];
  lookup(table, DRAPER_POINT, c);
  return TONE_GAIN * exp(TONE_POWER * c[3]);
}

static void display_colour(const float *table, double temperature, double emissivity, double ev, double floor_,
                           float out[3]) {
  double c[4];
  lookup(table, temperature, c);
  double ln = c[3] + log(emissivity) + ev * 0.6931471805599453;
  double d = fmax(0, TONE_GAIN * exp(TONE_POWER * ln) - floor_);
  double w = (d * d) / (d * d + WHITE_KNEE);
  for (int i = 0; i < 3; i++) out[i] = (float)(1 - exp(-(c[i] + (1 - c[i]) * w) * d));
}

/* ──────────────────────────────── artwork ───────────────────────────────── */

static const ParamDef PARAMS[] = {
    {"shape", P_STR, 0, "plate"}, {"thickness", P_NUM, 3},  {"uneven", P_NUM, 0.2},
    {"emissivity", P_NUM, 0.8},   {"flames", P_NUM, 1},     {"flameT", P_NUM, 1700},
    {"spot", P_NUM, 14},          {"travel", P_NUM, 7},     {"rest", P_NUM, 0.25},
    {"pace", P_NUM, 1},           {"exposure", P_NUM, 0},   {"bloom", P_NUM, 0.5},
    {"scale", P_NUM, 0.6},        {"ground", P_NUM, 0.3},
};

static const RefDef REFS[] = {
    {179800, ""},
    {271828, "shape=ring"},
    {314159, "shape=bar flameT=1750"},
    {161803, "thickness=1 travel=10 spot=11 rest=0"},
    {141421, "flames=3 thickness=5 exposure=-0.5"},
    {173205, "scale=1 ground=0.6"},
};

/* Millimetres the frame leaves around each shape: width, height. */
static const double FRAME[3][2] = {
    {GRID_W * CELL_MM, GRID_H * CELL_MM},
    {2 * RING_OUTER + 28, 2 * RING_OUTER + 28},
    {GRID_W * CELL_MM, 96},
};

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, heat_tex, table_tex, near_tex, far_tex;
  float table[LUT_SIZE * 4];
  double floor_;
  float display[DISPLAY_SIZE * 3];
  Forge forge;
  int32_t source[GRID_W * GRID_H];
  float heat_data[GRID_W * GRID_H];
  float glow[GLOW_W * GLOW_H * 4];
  float scratch[GLOW_W * GLOW_H * 4];
  int stale;
  GLint u_heat, u_table, u_near, u_far, u_centre, u_permm, u_turned, u_shape, u_phases, u_salt, u_lnemis,
      u_exposure, u_floor, u_bloom, u_scale, u_ground, u_smooth;
} State;

/* Three passes of a box of the given radius along rows, then along columns, on r, g, b. */
static void blur(float *src, float *tmp, int width, int height, int radius) {
  float norm = 1.0f / (2 * radius + 1);
  for (int pass = 0; pass < 3; pass++) {
    for (int y = 0; y < height; y++) {
      int row = y * width * 4;
      for (int c = 0; c < 3; c++) {
        float sum = 0;
        for (int x = 0; x <= radius && x < width; x++) sum += src[row + 4 * x + c];
        for (int x = 0; x < width; x++) {
          tmp[row + 4 * x + c] = sum * norm;
          int add = x + radius + 1, drop = x - radius;
          if (add < width) sum += src[row + 4 * add + c];
          if (drop >= 0) sum -= src[row + 4 * drop + c];
        }
      }
    }
    for (int x = 0; x < width; x++) {
      for (int c = 0; c < 3; c++) {
        int col = 4 * x + c;
        float sum = 0;
        for (int y = 0; y <= radius && y < height; y++) sum += tmp[y * width * 4 + col];
        for (int y = 0; y < height; y++) {
          src[y * width * 4 + col] = sum * norm;
          int add = y + radius + 1, drop = y - radius;
          if (add < height) sum += tmp[add * width * 4 + col];
          if (drop >= 0) sum -= tmp[drop * width * 4 + col];
        }
      }
    }
  }
}

static void build_skirt(State *s) {
  const uint8_t *mask = s->forge.plate.mask;
  int n = GRID_W * GRID_H;
  int32_t *source = s->source;
  static int32_t next[GRID_W * GRID_H];
  for (int k = 0; k < n; k++) source[k] = mask[k] ? k : -1;
  for (int ring = 0; ring < SKIRT; ring++) {
    memcpy(next, source, sizeof(int32_t) * n);
    for (int j = 0; j < GRID_H; j++) {
      for (int i = 0; i < GRID_W; i++) {
        int k = j * GRID_W + i;
        if (source[k] >= 0) continue;
        for (int q = 0; q < 8 && next[k] < 0; q++) {
          int m = q < 4 ? q : q + 1;
          int ni = i + (m % 3) - 1, nj = j + m / 3 - 1;
          if (ni < 0 || nj < 0 || ni >= GRID_W || nj >= GRID_H) continue;
          int from = source[nj * GRID_W + ni];
          if (from >= 0) next[k] = from;
        }
      }
    }
    memcpy(source, next, sizeof(int32_t) * n);
  }
}

static void rebuild_display(State *s) {
  const Params *p = &s->ctx->params;
  double emissivity = P_num(p, "emissivity"), exposure = P_num(p, "exposure");
  for (int k = 0; k < DISPLAY_SIZE; k++) {
    double t = LUT_FROM + ((LUT_TO - LUT_FROM) * k) / (DISPLAY_SIZE - 1);
    display_colour(s->table, t, emissivity, exposure, s->floor_, &s->display[3 * k]);
  }
}

static int shape_index(const Params *p) {
  if (P_is(p, "shape", "ring")) return SHAPE_RING;
  if (P_is(p, "shape", "bar")) return SHAPE_BAR;
  return SHAPE_PLATE;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  bake_table(s->table);
  s->floor_ = tone_floor(s->table);
  rebuild_display(s);

  ForgeParams fp = {shape_index(p),         (int)P_num(p, "flames"),    P_num(p, "flameT"),
                    P_num(p, "spot"),       P_num(p, "travel"),         P_num(p, "rest"),
                    P_num(p, "thickness"),  P_num(p, "uneven"),         P_num(p, "emissivity")};
  forge_init(&s->forge, ctx->seed, &fp);
  build_skirt(s);
  s->stale = 1;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_heat, "uHeat"); U(u_table, "uTable"); U(u_near, "uNear"); U(u_far, "uFar");
  U(u_centre, "uCentre"); U(u_permm, "uPerMm"); U(u_turned, "uTurned"); U(u_shape, "uShape");
  U(u_phases, "uPhases"); U(u_salt, "uSalt"); U(u_lnemis, "uLnEmissivity"); U(u_exposure, "uExposure");
  U(u_floor, "uFloor"); U(u_bloom, "uBloom"); U(u_scale, "uScale"); U(u_ground, "uGround");
  U(u_smooth, "uSmooth");
#undef U
  s->table_tex = ss_texture(LUT_SIZE, 1, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, s->table);
  s->heat_tex = ss_texture(GRID_W, GRID_H, GL_R32F, GL_RED, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
  s->near_tex = ss_texture(GLOW_W, GLOW_H, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->far_tex = ss_texture(GLOW_W, GLOW_H, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  forge_run(&s->forge, &s->forge.plate, f->dt * P_num(&s->ctx->params, "pace"));
  s->stale = 1;
}

static void upload(State *s) {
  const double *T = s->forge.plate.T;
  const uint8_t *mask = s->forge.plate.mask;
  for (int k = 0; k < GRID_W * GRID_H; k++) {
    int from = s->source[k];
    s->heat_data[k] = from >= 0 ? (float)T[from] : 0.0f;
  }
  memset(s->glow, 0, sizeof s->glow);
  double to_index = (DISPLAY_SIZE - 1) / (LUT_TO - LUT_FROM);
  for (int j = 0; j < GRID_H; j++) {
    int row = ((j >> 1) + GLOW_PAD) * GLOW_W + GLOW_PAD;
    for (int i = 0; i < GRID_W; i++) {
      int k = j * GRID_W + i;
      if (!mask[k]) continue;
      int e = (int)floor((T[k] - LUT_FROM) * to_index + 0.5);
      e = e < 0 ? 0 : e > DISPLAY_SIZE - 1 ? DISPLAY_SIZE - 1 : e;
      int g = 4 * (row + (i >> 1));
      s->glow[g] += 0.25f * s->display[3 * e];
      s->glow[g + 1] += 0.25f * s->display[3 * e + 1];
      s->glow[g + 2] += 0.25f * s->display[3 * e + 2];
    }
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->heat_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_W, GRID_H, GL_RED, GL_FLOAT, s->heat_data);
  blur(s->glow, s->scratch, GLOW_W, GLOW_H, NEAR_RADIUS);
  glBindTexture(GL_TEXTURE_2D, s->near_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLOW_W, GLOW_H, GL_RGBA, GL_FLOAT, s->glow);
  blur(s->glow, s->scratch, GLOW_W, GLOW_H, FAR_RADIUS);
  glBindTexture(GL_TEXTURE_2D, s->far_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLOW_W, GLOW_H, GL_RGBA, GL_FLOAT, s->glow);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->stale = 0;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->stale) upload(s);

  int shape = s->forge.plate.shape;
  double fw = FRAME[shape][0], fh = FRAME[shape][1];
  int turned = c->h > c->w && fw > fh;
  double ww = turned ? fh : fw, hh = turned ? fw : fh;
  double per_mm = FILL * fmin(c->w / ww, c->h / hh);
  double ph[3];
  outline_phases(c->seed, ph);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  GLuint texs[4] = {s->heat_tex, s->table_tex, s->near_tex, s->far_tex};
  GLint locs[4] = {s->u_heat, s->u_table, s->u_near, s->u_far};
  for (int i = 0; i < 4; i++) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, texs[i]);
    glUniform1i(locs[i], i);
  }
  glUniform2f(s->u_centre, c->w / 2.0f, c->h / 2.0f);
  glUniform1f(s->u_permm, (float)per_mm);
  glUniform1f(s->u_turned, turned ? 1.0f : 0.0f);
  glUniform1i(s->u_shape, shape);
  glUniform3f(s->u_phases, (float)ph[0], (float)ph[1], (float)ph[2]);
  glUniform1ui(s->u_salt, hash32(c->seed ^ 0x3c6ef372u));
  glUniform1f(s->u_lnemis, (float)log(P_num(p, "emissivity")));
  glUniform1f(s->u_exposure, (float)P_num(p, "exposure"));
  glUniform1f(s->u_floor, (float)s->floor_);
  glUniform1f(s->u_bloom, (float)P_num(p, "bloom"));
  glUniform1f(s->u_scale, (float)P_num(p, "scale"));
  glUniform1f(s->u_ground, (float)P_num(p, "ground"));
  glUniform1f(s->u_smooth, c->quality == Q_LOW ? 0.0f : 1.0f);
  ss_fullscreen();
  for (int unit = 3; unit >= 0; unit--) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  plate_free(&s->forge.plate);
  glDeleteProgram(s->prog);
  GLuint texs[4] = {s->heat_tex, s->table_tex, s->near_tex, s->far_tex};
  glDeleteTextures(4, texs);
}

const ArtDesc ART = {
    .id = "055",
    .slug = "incandescence",
    .title = "Incandescence",
    .title_ko = "백열",
    .statement = STATEMENT,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* placement and uniforms are recomputed from ctx->w/h every frame */
    .destroy = destroy,
};
