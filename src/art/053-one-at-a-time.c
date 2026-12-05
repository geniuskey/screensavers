/*
 * 053 One at a Time — port of gallery/src/artworks/053-one-at-a-time (v1.0.0).
 * Single photons through a row of slits: exact Fresnel densities sampled by
 * rejection on the CPU, marks laid into a plate as point sprites, developed.
 */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF /* keep the photon stream bit-exact with the JS doubles */
#endif
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

static const char *POINT_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec3 aPoint;   // x, y in plate units; arrival time (s)\n"
    "uniform vec2 uAxisX;      // clip-space image of the plate's x axis\n"
    "uniform vec2 uAxisY;\n"
    "uniform vec2 uOffset;\n"
    "uniform float uSigma;     // px\n"
    "uniform float uGain;\n"
    "uniform float uNow;\n"
    "uniform int uMode;\n"
    "uniform vec2 uSizeRange;\n"
    "out float vAmp;\n"
    "out float vSharp;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = aPoint.xy + uOffset;\n"
    "  gl_Position = vec4(p.x * uAxisX + p.y * uAxisY, 0.0, 1.0);\n"
    "  // No two detections are equally strong: a pulse-height spread, fixed per photon.\n"
    "  float h = float(pcg(uint(gl_VertexID))) * (1.0 / 4294967295.0);\n"
    "  float pulse = 0.62 + 0.76 * h * h;\n"
    "  float sigma = uSigma * (0.86 + 0.28 * h);\n"
    "  float amp = uGain * pulse;\n"
    "  if (uMode == 2) {\n"
    "    float age = uNow - aPoint.z;\n"
    "    if (age < 0.0 || age > 1.10) {\n"
    "      gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "      amp = 0.0;\n"
    "    }\n"
    "    float bloom = exp(-age / 0.16);\n"
    "    float fall = 1.0 - smoothstep(0.55, 1.10, age);\n"
    "    sigma *= 1.0 + 1.9 * bloom;\n"
    "    amp *= (0.55 * exp(-age / 0.3) + 0.9 * bloom) * fall;\n"
    "  }\n"
    "  // A mark narrower than a pixel is drawn one pixel wide and proportionally fainter.\n"
    "  float shown = max(sigma, 0.55);\n"
    "  amp *= (sigma * sigma) / (shown * shown);\n"
    "  float size = clamp(ceil(6.0 * shown) + 1.0, uSizeRange.x, uSizeRange.y);\n"
    "  gl_PointSize = size;\n"
    "  vAmp = amp;\n"
    "  vSharp = 0.125 * size * size / (shown * shown);\n"
    "}\n";

static const char *POINT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in float vAmp;\n"
    "in float vSharp;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 q = gl_PointCoord * 2.0 - 1.0;\n"
    "  float r2 = dot(q, q);\n"
    "  // Gaussian, brought to zero at the rim of the sprite.\n"
    "  float g = exp(-vSharp * r2) * (1.0 - smoothstep(0.7, 1.0, r2));\n"
    "  o = vec4(vAmp * g);\n"
    "}\n";

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uPlate;\n"
    "uniform sampler2D uHalo;\n"
    "uniform vec2 uRes;\n"
    "uniform float uPresence;\n"
    "uniform float uHaloGain;\n"
    "uniform vec3 uGround;\n"
    "uniform vec3 uMark;\n"
    "uniform vec3 uCore;\n"
    "uniform vec3 uGlow;\n"
    "uniform float uFrame;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float hash(ivec2 p) {\n"
    "  return float(pcg(uint(p.x) + pcg(uint(p.y)))) * (1.0 / 4294967295.0);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  float counts = texture(uPlate, vUv).r * (1.0 / 0.25) * uPresence;\n"
    "  float halo = texture(uHalo, vUv).r * uPresence;\n"
    "  // One photon is already clearly there; several on one spot approach white.\n"
    "  float v = 1.0 - exp(-1.05 * counts);\n"
    "  float deep = 1.0 - exp(-0.3 * counts);\n"
    "  vec3 col = uGround + mix(uMark, uCore, deep * deep) * v;\n"
    "  col += uGlow * (1.0 - exp(-uHaloGain * halo));\n"
    "  col += (hash(ivec2(gl_FragCoord.xy) + ivec2(int(uFrame) * 13, 0)) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

static const char *FLASH_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec3 uTint;\n"
    "in float vAmp;\n"
    "in float vSharp;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 q = gl_PointCoord * 2.0 - 1.0;\n"
    "  float r2 = dot(q, q);\n"
    "  float g = exp(-vSharp * r2) * (1.0 - smoothstep(0.7, 1.0, r2));\n"
    "  o = vec4(uTint * (vAmp * g), 1.0);\n"
    "}\n";

#define STATEMENT \
    "Light arrives in grains. What reaches the plate is always one point, here and nowhere " \
    "else, and where the next one will fall is not hidden from us: it is not decided. Yet the " \
    "points are not scattered anyhow. Let enough of them arrive and they stand in bands, bright " \
    "where the two ways through the slits agree and empty where they cancel, although only one " \
    "photon was ever in the apparatus and there was nothing for it to cancel with but itself. " \
    "The pattern is in no single arrival. It is not on the plate after ten, and after ten " \
    "thousand it was always going to be there. And if anything, anywhere, keeps a record of " \
    "which slit each photon used, the same slits and the same light leave no bands at all. What " \
    "light leaves on matter here is a tally, and the tally knows something that none of its " \
    "marks does."

/* ──────────────────────────────── photons.ts ────────────────────────────── */

#define HALF_PI (M_PI / 2)
#define SERIES_BELOW 1.6

static double js_round(double x) { return floor(x + 0.5); }

static void fresnel(double x, double *oc, double *os) {
  double ax = fabs(x);
  double c, s;
  if (ax < 1e-8) {
    c = ax;
    s = 0;
  } else if (ax <= SERIES_BELOW) {
    double z = HALF_PI * ax * ax;
    double term = ax;
    c = ax;
    s = 0;
    for (int k = 1; k < 200; k++) {
      term *= z / k;
      double part = term / (2 * k + 1);
      double sign = (k >> 1) & 1 ? -1 : 1;
      if (k & 1) s += sign * part;
      else c += sign * part;
      if (part < 1e-18 * ax) break;
    }
  } else {
    double pix2 = M_PI * ax * ax;
    double bRe = 1;
    const double bIm = -pix2;
    double den = bRe * bRe + bIm * bIm;
    double dRe = bRe / den, dIm = -bIm / den;
    double hRe = dRe, hIm = dIm;
    double cRe = 1e300, cIm = 0;
    int n = -1;
    for (int k = 2; k < 400; k++) {
      n += 2;
      double a = -n * (n + 1);
      bRe += 4;
      double tRe = a * dRe + bRe, tIm = a * dIm + bIm;
      den = tRe * tRe + tIm * tIm;
      dRe = tRe / den;
      dIm = -tIm / den;
      den = cRe * cRe + cIm * cIm;
      double uRe = bRe + (a * cRe) / den;
      double uIm = bIm - (a * cIm) / den;
      cRe = uRe;
      cIm = uIm;
      double delRe = cRe * dRe - cIm * dIm;
      double delIm = cRe * dIm + cIm * dRe;
      double nRe = hRe * delRe - hIm * delIm;
      hIm = hRe * delIm + hIm * delRe;
      hRe = nRe;
      if (fabs(delRe - 1) + fabs(delIm) < 2e-16) break;
    }
    double gRe = ax * (hRe + hIm), gIm = ax * (hIm - hRe);
    double co = cos(0.5 * pix2), si = sin(0.5 * pix2);
    double pRe = 1 - (co * gRe - si * gIm);
    double pIm = -(co * gIm + si * gRe);
    c = 0.5 * (pRe - pIm);
    s = 0.5 * (pRe + pIm);
  }
  if (x < 0) {
    *oc = -c;
    *os = -s;
  } else {
    *oc = c;
    *os = s;
  }
}

static void row_density(int n, double width, double pitch, double lamL, double x, double *coh, double *inc) {
  double k = sqrt(2 / lamL);
  double re = 0, im = 0, sum = 0;
  for (int j = 0; j < n; j++) {
    double centre = (j - (n - 1) / 2.0) * pitch;
    double c1, s1, c2, s2;
    fresnel(k * (centre - width / 2 - x), &c1, &s1);
    fresnel(k * (centre + width / 2 - x), &c2, &s2);
    double dc = c2 - c1, ds = s2 - s1;
    re += dc;
    im += ds;
    sum += dc * dc + ds * ds;
  }
  *coh = 0.5 * (re * re + im * im);
  *inc = 0.5 * sum;
}

#define HAT_MARGIN 1.08
#define HAT_FLOOR 1e-3

typedef struct {
  double lo, hi;
  int bins;
  double mass;
  double *hat, *cum;
  /* the density: one row of openings */
  int n;
  double width, pitch, lamL;
  int incoherent;
} Sampler;

static double sampler_density(const Sampler *s, double x) {
  double coh, inc;
  row_density(s->n, s->width, s->pitch, s->lamL, x, &coh, &inc);
  return s->incoherent ? inc : coh;
}

static void sampler_init(Sampler *s, double lo, double hi, const double *nodes, int count) {
  int bins = (count - 1) >> 1;
  s->lo = lo;
  s->hi = hi;
  s->bins = bins;
  s->hat = calloc(bins, sizeof(double));
  s->cum = calloc(bins + 1, sizeof(double));
  double peak = 0;
  for (int i = 0; i < count; i++)
    if (nodes[i] > peak) peak = nodes[i];
  double floor_ = HAT_FLOOR * peak;
  double w = (hi - lo) / bins;
  double simpson = 0;
  for (int i = 0; i < bins; i++) {
    double a = nodes[2 * i], m = nodes[2 * i + 1], b = nodes[2 * i + 2];
    simpson += a + 4 * m + b;
    s->hat[i] = HAT_MARGIN * fmax(a, fmax(m, b)) + floor_;
    s->cum[i + 1] = s->cum[i] + s->hat[i];
  }
  s->mass = (simpson * w) / 6;
}

static void sampler_free(Sampler *s) {
  free(s->hat);
  free(s->cum);
}

static double sampler_sample(const Sampler *s, Rng *rng) {
  const double *cum = s->cum;
  double total = cum[s->bins];
  double w = (s->hi - s->lo) / s->bins;
  for (;;) {
    double u = rng_next(rng) * total;
    int a = 0, b = s->bins;
    while (b - a > 1) {
      int mid = (a + b) >> 1;
      if (cum[mid] <= u) a = mid;
      else b = mid;
    }
    double x = s->lo + (a + fmin(0.9999999999999999, (u - cum[a]) / s->hat[a])) * w;
    if (rng_next(rng) * s->hat[a] <= sampler_density(s, x)) return x;
  }
}

static int bins_for(double span, double lamL, double window) {
  double wanted = ceil((window * span * 8) / lamL);
  int bins = 2048;
  while (bins < wanted && bins < 16384) bins *= 2;
  return bins;
}

typedef struct {
  Sampler coh, inc;
  int same;
} RowSamplers;

static void build_row(RowSamplers *r, int n, double width, double pitch, double lamL, double half) {
  double span = (n - 1) * pitch + width;
  int bins = bins_for(span, lamL, 2 * half);
  int count = 2 * bins + 1;
  double *coh = malloc(sizeof(double) * count), *inc = malloc(sizeof(double) * count);
  double step = half / bins;
  for (int i = 0; i < count; i++) row_density(n, width, pitch, lamL, -half + i * step, &coh[i], &inc[i]);
  sampler_init(&r->coh, -half, half, coh, count);
  r->coh.n = n; r->coh.width = width; r->coh.pitch = pitch; r->coh.lamL = lamL; r->coh.incoherent = 0;
  r->same = n == 1;
  if (!r->same) {
    sampler_init(&r->inc, -half, half, inc, count);
    r->inc.n = n; r->inc.width = width; r->inc.pitch = pitch; r->inc.lamL = lamL; r->inc.incoherent = 1;
  }
  free(coh);
  free(inc);
}

static const Sampler *row_inc(const RowSamplers *r) { return r->same ? &r->coh : &r->inc; }

static void row_free(RowSamplers *r) {
  sampler_free(&r->coh);
  if (!r->same) sampler_free(&r->inc);
}

#define PLATE 24.0
#define HALF_X (2 * PLATE)
#define HALF_Y (PLATE / 2)

typedef struct {
  int slits, rows;
  double d, a, b, lambda, L, gamma, dark;
} Device;

typedef struct {
  Device device;
  double lamL;
  RowSamplers x, y;
  double pCoh;
} PlateModel;

static void model_init(PlateModel *m, const Device *device) {
  m->device = *device;
  double lamL = device->lambda * device->L * 1e-3;
  m->lamL = lamL;
  build_row(&m->x, device->slits, device->a, device->d, lamL, HALF_X);
  if (device->rows > 1) build_row(&m->y, device->rows, device->a, device->d, lamL, HALF_Y);
  else build_row(&m->y, 1, device->b, device->d, lamL, HALF_Y);
  double height = device->rows > 1 ? device->a : device->b;
  double whole = device->slits * device->a * device->rows * height;
  double caughtCoh = (m->x.coh.mass * m->y.coh.mass) / whole;
  double caughtInc = (row_inc(&m->x)->mass * row_inc(&m->y)->mass) / whole;
  double wc = device->gamma * caughtCoh;
  double wi = (1 - device->gamma) * caughtInc;
  m->pCoh = wc + wi > 0 ? wc / (wc + wi) : 1;
}

static void model_free(PlateModel *m) {
  row_free(&m->x);
  row_free(&m->y);
}

static void model_sample(const PlateModel *m, Rng *rng, double *out) {
  if (rng_next(rng) < m->device.dark) {
    out[0] = rng_range(rng, -HALF_X, HALF_X);
    out[1] = rng_range(rng, -HALF_Y, HALF_Y);
    return;
  }
  if (rng_next(rng) < m->pCoh) {
    out[0] = sampler_sample(&m->x.coh, rng);
    out[1] = sampler_sample(&m->y.coh, rng);
  } else {
    out[0] = sampler_sample(row_inc(&m->x), rng);
    out[1] = sampler_sample(row_inc(&m->y), rng);
  }
}

#define R0 5.0
#define TAU (12 / 0.69314718055994530942) /* 12 / Math.LN2 */
#define RMAX 1200.0

static double cumulative(double t) {
  double tc = TAU * log(RMAX / R0);
  if (t <= tc) return R0 * TAU * expm1(t / TAU);
  return TAU * (RMAX - R0) + RMAX * (t - tc);
}

static double inverse_cumulative(double n) {
  double tc = TAU * log(RMAX / R0);
  double nc = TAU * (RMAX - R0);
  if (n <= nc) return TAU * log1p(n / (R0 * TAU));
  return tc + (n - nc) / RMAX;
}

static double unit_gap(Rng *rng) { return -log(1 - rng_next(rng)); }

#define HOLD 20.0
#define FADE 7.0
#define DARK 1.5

enum { PH_EXPOSE, PH_HOLD, PH_FADE };

static Device device_for(uint32_t seed, int index, const Device *base, int vary) {
  if (!vary || index == 0) return *base;
  Rng root;
  rng_init(&root, seed);
  Rng r1 = rng_fork_num(&root, (uint32_t)index);
  Rng rng = rng_fork_str(&r1, "device");
  Device device = *base;
  int lattice = rng_next(&rng) < 0.15;
  if (lattice) {
    static const int L[4] = {2, 3, 3, 4};
    device.slits = L[(int)floor(rng_next(&rng) * 4)];
    device.rows = device.slits;
  } else {
    static const int S[9] = {2, 2, 2, 2, 3, 3, 4, 5, 7};
    device.slits = S[(int)floor(rng_next(&rng) * 9)];
    device.rows = 1;
  }
  device.d = js_round(100 * 0.15 * pow(0.42 / 0.15, rng_next(&rng))) / 100;
  device.a = fmin(0.1, fmax(0.02, js_round((200 * device.d) / rng_range(&rng, 3.5, 7)) / 200));
  device.lambda = 5 * js_round(rng_range(&rng, 420, 680) / 5);
  double u = rng_next(&rng);
  device.gamma = u < 0.6 ? 1 : u < 0.8 ? js_round(100 * rng_range(&rng, 0.3, 0.7)) / 100 : 0;
  return device;
}

typedef struct {
  int index;
  PlateModel model;
  int target;
  float *points;
  double offsetX, offsetY;
  int count;
  double clock;
  int phase;
  double timer;
  int done;
  double op, next;
  Rng arrivals, places;
} Exposure;

static void exposure_collect(Exposure *e, double t0, double t1, double op0, double op1) {
  double spot[2];
  while (e->next <= op1 && e->count < e->target) {
    int at = e->count * 3;
    model_sample(&e->model, &e->places, spot);
    e->points[at] = (float)(spot[0] / PLATE);
    e->points[at + 1] = (float)(spot[1] / PLATE);
    e->points[at + 2] = (float)(op1 > op0 ? t0 + ((t1 - t0) * (e->next - op0)) / (op1 - op0) : t1);
    e->count++;
    e->next += unit_gap(&e->arrivals);
  }
  e->op = op1;
  if (e->count >= e->target) {
    e->phase = PH_HOLD;
    e->timer = 0;
  }
}

static void exposure_init(Exposure *e, uint32_t seed, int index, const Device *device, double target,
                          double preexpose) {
  memset(e, 0, sizeof *e);
  e->index = index;
  model_init(&e->model, device);
  e->target = (int)fmax(1, floor(target));
  e->points = calloc((size_t)e->target * 3, sizeof(float));
  Rng base;
  rng_init(&base, seed);
  Rng root = rng_fork_num(&base, (uint32_t)index);
  e->arrivals = rng_fork_str(&root, "arrivals");
  e->places = rng_fork_str(&root, "places");
  Rng where = rng_fork_str(&root, "wall");
  e->offsetX = rng_range(&where, -0.03, 0.03);
  e->offsetY = rng_range(&where, -0.03, 0.03);
  e->next = unit_gap(&e->arrivals);
  e->phase = PH_EXPOSE;
  if (preexpose > 0) {
    e->clock = inverse_cumulative(fmin(preexpose, e->target));
    e->op = cumulative(e->clock);
    exposure_collect(e, -1e3, -1e3, 0, e->op);
  } else {
    e->clock = -DARK;
  }
}

static void exposure_free(Exposure *e) {
  model_free(&e->model);
  free(e->points);
}

static double exposure_presence(const Exposure *e) {
  if (e->phase != PH_FADE) return 1;
  double u = fmin(1, e->timer / FADE);
  return 1 - u * u * (3 - 2 * u);
}

static void exposure_step(Exposure *e, double dt, double pace) {
  if (e->done) return;
  if (e->phase == PH_EXPOSE) {
    double t0 = e->clock, t1 = t0 + dt;
    e->clock = t1;
    if (t1 <= 0) return;
    double from = fmax(0, t0);
    double grown = pace * (cumulative(t1) - cumulative(from));
    exposure_collect(e, from, t1, e->op, e->op + grown);
    return;
  }
  e->clock += dt;
  e->timer += dt;
  if (e->phase == PH_HOLD) {
    if (e->timer >= HOLD) {
      e->phase = PH_FADE;
      e->timer = 0;
    }
  } else if (e->timer >= FADE) {
    e->done = 1;
  }
}

/* ──────────────────────────────── artwork.ts ────────────────────────────── */

#define PREEXPOSE 0.045
#define FRESH 1.1
#define MARK 0.25
#define HALO_SCALE 4

typedef struct {
  float ground[3], mark[3], core[3], glow[3], flash[3];
} Tone;

typedef struct {
  const char *id;
  const char *hex[5];
} ToneDef;

static const ToneDef TONES[4] = {
    {"silver", {"#030406", "#b9d0f4", "#f8fbff", "#0a1322", "#c4dcff"}},
    {"phosphor", {"#020503", "#a4e8b4", "#f1fff0", "#06180d", "#b8ffc8"}},
    {"amber", {"#060403", "#f0c48a", "#fff6e4", "#1d1006", "#ffd9a0"}},
    {"violet", {"#040308", "#c3b4f6", "#f8f4ff", "#120c26", "#d2c4ff"}},
};

static Tone get_tone(const char *id) {
  const ToneDef *def = &TONES[0];
  for (int i = 0; i < 4; i++)
    if (strcmp(TONES[i].id, id) == 0) def = &TONES[i];
  Tone t;
  float *dst[5] = {t.ground, t.mark, t.core, t.glow, t.flash};
  for (int k = 0; k < 5; k++) {
    unsigned n = (unsigned)strtoul(def->hex[k] + 1, NULL, 16);
    dst[k][0] = ((n >> 16) & 255) / 255.0f;
    dst[k][1] = ((n >> 8) & 255) / 255.0f;
    dst[k][2] = (n & 255) / 255.0f;
  }
  return t;
}

static const ParamDef PARAMS[] = {
    {"slits", P_NUM, 2},        {"d", P_NUM, 0.25},      {"a", P_NUM, 0.05},     {"length", P_NUM, 16},
    {"rows", P_NUM, 1},         {"lambda", P_NUM, 550},  {"distance", P_NUM, 1}, {"gamma", P_NUM, 1},
    {"exposure", P_NUM, 60000}, {"dark", P_NUM, 0.02},   {"vary", P_BOOL, 1},    {"pace", P_NUM, 1},
    {"grain", P_NUM, 1},        {"tone", P_STR, 0, "silver"},
};

static const RefDef REFS[] = {
    {530000, ""},
    {530000, ""},
    {530000, "gamma=0"},
    {530001, "slits=5 d=0.2 a=0.04 tone=amber"},
    {530002, "slits=3 rows=3 d=0.2 a=0.04 exposure=90000 tone=phosphor"},
    {530003, "slits=3 d=0.5 a=0.1 lambda=400 distance=0.5 tone=violet"},
};

typedef struct {
  GLuint texture, fbo;
  int width, height;
} Target;

typedef struct {
  const ArtCtx *ctx;
  GLuint markProg, flashProg, presentProg;
  GLuint pointVao, pointBuf;
  int bufferPhotons;
  float sizeRange[2];
  int havePlate, haveHalo;
  Target plateT, haloT;
  Device base;
  int vary;
  double exposure;
  Exposure *plate;
  Tone tone;
  int drawnPlate, drawn;
  GLint m_axisX, m_axisY, m_offset, m_sigma, m_gain, m_now, m_mode, m_sizeRange;
  GLint f_axisX, f_axisY, f_offset, f_sigma, f_gain, f_now, f_mode, f_sizeRange, f_tint;
  GLint p_plate, p_halo, p_res, p_presence, p_haloGain, p_ground, p_mark, p_core, p_glow, p_frame;
} State;

static void release_targets(State *s) {
  Target *ts[2] = {&s->plateT, &s->haloT};
  int have[2] = {s->havePlate, s->haveHalo};
  for (int k = 0; k < 2; k++) {
    if (!have[k]) continue;
    glDeleteFramebuffers(1, &ts[k]->fbo);
    glDeleteTextures(1, &ts[k]->texture);
  }
  s->havePlate = s->haveHalo = 0;
  s->drawnPlate = -1;
}

static Target make_target(int width, int height) {
  Target t;
  t.texture = ss_texture(width, height, GL_R16F, GL_RED, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glBindTexture(GL_TEXTURE_2D, 0);
  t.fbo = ss_fbo(t.texture);
  t.width = width;
  t.height = height;
  return t;
}

static void ensure_targets(State *s) {
  int w = s->ctx->w, h = s->ctx->h;
  if (!s->havePlate) {
    s->plateT = make_target(w, h);
    s->havePlate = 1;
  }
  if (!s->haveHalo && s->ctx->quality != Q_LOW) {
    s->haloT = make_target((int)fmax(1, ceil((double)w / HALO_SCALE)), (int)fmax(1, ceil((double)h / HALO_SCALE)));
    s->haveHalo = 1;
  }
}

static double mark_sigma(const State *s) {
  int w = s->ctx->w, h = s->ctx->h;
  return P_num(&s->ctx->params, "grain") * (w < h ? w : h) * 0.00105;
}

static void set_point_uniforms(const State *s, int flash, int width, int height, double sigma, double gain, int mode,
                               double now) {
  const Exposure *plate = s->plate;
  GLint ax = flash ? s->f_axisX : s->m_axisX, ay = flash ? s->f_axisY : s->m_axisY;
  if (width >= height) {
    glUniform2f(ax, (float)(2.0 * height / width), 0);
    glUniform2f(ay, 0, 2);
  } else {
    glUniform2f(ax, 0, (float)(-2.0 * width / height));
    glUniform2f(ay, 2, 0);
  }
  glUniform2f(flash ? s->f_offset : s->m_offset, (float)plate->offsetX, (float)plate->offsetY);
  glUniform1f(flash ? s->f_sigma : s->m_sigma, (float)sigma);
  glUniform1f(flash ? s->f_gain : s->m_gain, (float)gain);
  glUniform1f(flash ? s->f_now : s->m_now, (float)now);
  glUniform1i(flash ? s->f_mode : s->m_mode, mode);
  glUniform2f(flash ? s->f_sizeRange : s->m_sizeRange, s->sizeRange[0], s->sizeRange[1]);
}

static void new_plate(State *s, int index, double preexpose) {
  Device d = device_for(s->ctx->seed, index, &s->base, s->vary);
  Exposure *e = malloc(sizeof(Exposure));
  exposure_init(e, s->ctx->seed, index, &d, s->exposure, preexpose);
  s->plate = e;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  GLfloat range[2] = {1, 64};
  glGetFloatv(GL_POINT_SIZE_RANGE, range);
  s->sizeRange[0] = fmaxf(1, range[0]);
  s->sizeRange[1] = fmaxf(8, range[1]);
  s->markProg = ss_program(POINT_VERTEX, POINT_FRAGMENT);
  s->flashProg = ss_program(POINT_VERTEX, FLASH_FRAGMENT);
  s->presentProg = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(prog, name, str) s->name = glGetUniformLocation(s->prog, str)
  U(markProg, m_axisX, "uAxisX"); U(markProg, m_axisY, "uAxisY"); U(markProg, m_offset, "uOffset");
  U(markProg, m_sigma, "uSigma"); U(markProg, m_gain, "uGain"); U(markProg, m_now, "uNow");
  U(markProg, m_mode, "uMode"); U(markProg, m_sizeRange, "uSizeRange");
  U(flashProg, f_axisX, "uAxisX"); U(flashProg, f_axisY, "uAxisY"); U(flashProg, f_offset, "uOffset");
  U(flashProg, f_sigma, "uSigma"); U(flashProg, f_gain, "uGain"); U(flashProg, f_now, "uNow");
  U(flashProg, f_mode, "uMode"); U(flashProg, f_sizeRange, "uSizeRange"); U(flashProg, f_tint, "uTint");
  U(presentProg, p_plate, "uPlate"); U(presentProg, p_halo, "uHalo"); U(presentProg, p_res, "uRes");
  U(presentProg, p_presence, "uPresence"); U(presentProg, p_haloGain, "uHaloGain");
  U(presentProg, p_ground, "uGround"); U(presentProg, p_mark, "uMark"); U(presentProg, p_core, "uCore");
  U(presentProg, p_glow, "uGlow"); U(presentProg, p_frame, "uFrame");
#undef U
  glGenVertexArrays(1, &s->pointVao);
  glGenBuffers(1, &s->pointBuf);
  glBindVertexArray(s->pointVao);
  glBindBuffer(GL_ARRAY_BUFFER, s->pointBuf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, (const void *)0);
  glBindVertexArray(0);

  /* reset() */
  s->base.slits = (int)P_num(p, "slits");
  s->base.rows = (int)P_num(p, "rows");
  s->base.d = P_num(p, "d");
  s->base.a = fmin(P_num(p, "a"), 0.8 * P_num(p, "d"));
  s->base.b = P_num(p, "length");
  s->base.lambda = P_num(p, "lambda");
  s->base.L = P_num(p, "distance");
  s->base.gamma = P_num(p, "gamma");
  s->base.dark = P_num(p, "dark");
  s->vary = P_bool(p, "vary");
  s->exposure = P_num(p, "exposure");
  new_plate(s, 0, js_round(PREEXPOSE * s->exposure));
  s->tone = get_tone(P_str(p, "tone"));
  s->bufferPhotons = (int)s->exposure;
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(s->bufferPhotons * 12), NULL, GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  s->drawnPlate = -1;
  s->drawn = 0;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  exposure_step(s->plate, f->dt, P_num(&s->ctx->params, "pace"));
  if (s->plate->done) {
    int index = s->plate->index + 1;
    exposure_free(s->plate);
    free(s->plate);
    new_plate(s, index, 0);
  }
}

static void develop(State *s) {
  const Exposure *plate = s->plate;
  int from = s->drawn;
  if (s->drawnPlate != plate->index) {
    from = 0;
    Target *ts[2] = {&s->plateT, s->haveHalo ? &s->haloT : NULL};
    for (int k = 0; k < 2; k++) {
      if (!ts[k]) continue;
      glBindFramebuffer(GL_FRAMEBUFFER, ts[k]->fbo);
      glViewport(0, 0, ts[k]->width, ts[k]->height);
      glClearColor(0, 0, 0, 0);
      glClear(GL_COLOR_BUFFER_BIT);
    }
    s->drawnPlate = plate->index;
  }
  int to = plate->count;
  if (to > from) {
    int W = s->ctx->w, H = s->ctx->h;
    glBindBuffer(GL_ARRAY_BUFFER, s->pointBuf);
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)from * 12, (GLsizeiptr)(to - from) * 12, plate->points + from * 3);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUseProgram(s->markProg);
    glBindVertexArray(s->pointVao);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    glEnable(GL_PROGRAM_POINT_SIZE);
    double sigma = mark_sigma(s);
    glBindFramebuffer(GL_FRAMEBUFFER, s->plateT.fbo);
    glViewport(0, 0, s->plateT.width, s->plateT.height);
    set_point_uniforms(s, 0, W, H, sigma, MARK, 0, 0);
    glDrawArrays(GL_POINTS, from, to - from);
    if (s->haveHalo) {
      glBindFramebuffer(GL_FRAMEBUFFER, s->haloT.fbo);
      glViewport(0, 0, s->haloT.width, s->haloT.height);
      double wide = fmax(0.9, (5 * sigma) / HALO_SCALE);
      set_point_uniforms(s, 0, W, H, wide, (MARK * sigma * sigma) / (wide * wide * HALO_SCALE * HALO_SCALE), 1, 0);
      glDrawArrays(GL_POINTS, from, to - from);
    }
    glDisable(GL_PROGRAM_POINT_SIZE);
    glDisable(GL_BLEND);
    glBindVertexArray(0);
  }
  s->drawn = to;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  ensure_targets(s);
  develop(s);
  const Exposure *plate = s->plate;
  const Tone *tone = &s->tone;
  int W = c->w, H = c->h;
  double presence = exposure_presence(plate);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glDisable(GL_BLEND);
  glUseProgram(s->presentProg);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->plateT.texture);
  glUniform1i(s->p_plate, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->haveHalo ? s->haloT.texture : s->plateT.texture);
  glUniform1i(s->p_halo, 1);
  glUniform2f(s->p_res, (float)W, (float)H);
  glUniform1f(s->p_presence, (float)(presence * presence));
  glUniform1f(s->p_haloGain, s->haveHalo ? (float)(1.6 / MARK) : 0.0f);
  glUniform3fv(s->p_ground, 1, tone->ground);
  glUniform3fv(s->p_mark, 1, tone->mark);
  glUniform3fv(s->p_core, 1, tone->core);
  glUniform3fv(s->p_glow, 1, tone->glow);
  glUniform1f(s->p_frame, (float)(f->frame % 61));
  ss_fullscreen();

  if (plate->phase == PH_EXPOSE && plate->count > 0) {
    double now = plate->clock + f->alpha * f->dt;
    int first = plate->count;
    while (first > 0 && plate->points[(first - 1) * 3 + 2] > now - FRESH) first--;
    if (first < plate->count) {
      glUseProgram(s->flashProg);
      glEnable(GL_BLEND);
      glBlendFunc(GL_ONE, GL_ONE);
      glEnable(GL_PROGRAM_POINT_SIZE);
      set_point_uniforms(s, 1, W, H, mark_sigma(s), 1, 2, now);
      glUniform3fv(s->f_tint, 1, tone->flash);
      glBindVertexArray(s->pointVao);
      glDrawArrays(GL_POINTS, first, plate->count - first);
      glDisable(GL_PROGRAM_POINT_SIZE);
      glDisable(GL_BLEND);
    }
  }
  glBindVertexArray(0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  release_targets(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release_targets(s);
  if (s->plate) {
    exposure_free(s->plate);
    free(s->plate);
  }
  glDeleteProgram(s->markProg);
  glDeleteProgram(s->flashProg);
  glDeleteProgram(s->presentProg);
  glDeleteVertexArrays(1, &s->pointVao);
  glDeleteBuffers(1, &s->pointBuf);
}

const ArtDesc ART = {
    .id = "053",
    .slug = "one-at-a-time",
    .title = "One at a Time",
    .title_ko = "한 번에 하나",
    .statement = STATEMENT,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
