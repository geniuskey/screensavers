/*
 * 022 Restless Matter — port of gallery/src/artworks/022-restless (v1.0.0).
 * Renderer: Canvas 2D (core/c2d). The mechanics (brownian.ts) are 64-bit and
 * use their own exp/ln/sin/cos, as in the original, so a seed gives the same
 * grains. The sheet is two float pigment layers painted on the CPU and put
 * into a canvas; the stain is a low-resolution copy multiplied over it.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdlib.h>
#include <string.h>

/* The gallery's arithmetic is IEEE double without fused multiply-adds. */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#define TAU_ 6.283185307179586

/* brownian.ts */
#define TWO32 4294967296.0
#define B_LN2 0.6931471805599453
#define LN2_HI 6.93147180369123816490e-1
#define LN2_LO 1.90821492927058770002e-10
#define SQRT_HALF 0.7071067811865476
#define SQRT_TWO 1.4142135623730951
#define QUARTER_PI 0.7853981633974483
#define SITE_MARGIN 0.14
#define SITE_CANDIDATES 16
#define SIZE_SPREAD 0.6
#define LIFE_SPREAD 0.3
#define GOLDEN 0.6180339887498949

/* artwork.ts */
#define SAMPLE_SPACING 0.5
#define RENORMALISE_ABOVE 4096.0
#define LEAVING 0.22
#define STAIN_SPAN 4.0
#define PRIME_HALF_LIVES 2.5
#define PRIME_STAIN_HALF_LIVES 2.5
#define PRIME_COARSE_STEP 0.25
#define PRIME_FINE_STEP (1.0 / 30)
#define PRIME_BUDGET 800000.0
#define TONES 512
#define TONE_BITS 9
#define DEEPEST 36.0
#define DITHER_SIZE 64
#define DITHER_AMPLITUDE 0.9
#define TOOTH_SIZE 128
#define TOOTH 0.34
#define WASH_CELL 4
#define WASH_LEVELS 4
#define INK 2.2
#define REFERENCE_GRAINS 432.0
#define REFERENCE_MEMORY 20.0
#define REFERENCE_UNIT 12.0
#define WASH 1.25
#define GRAIN_TILE 192

static const ParamDef PARAMS[] = {
    {"diffusion", P_NUM, 0.5},  {"tau", P_NUM, 0.06},     {"settle", P_NUM, 0},
    {"speed", P_NUM, 1},        {"drops", P_NUM, 9},      {"grains", P_NUM, 48},
    {"life", P_NUM, 90},        {"interval", P_NUM, 0},   {"memory", P_NUM, 20},
    {"pigment", P_STR, 0, "gamboge"}, {"ink", P_NUM, 1},  {"wash", P_NUM, 0.8},
    {"marks", P_NUM, 0.8},
};

static const RefDef REFS[] = {
    {190508, ""},
    {190508, "interval=1.5 grains=10 memory=45 pigment=sepia tau=0.02 marks=1"},
    {602214, "tau=0.01 memory=30"},
    {314159, "tau=2 pigment=soot grains=24 memory=40"},
    {271828, "pigment=hooker"},
    {161803, "settle=0.25 pigment=indigo memory=30"},
};

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

/* ─────────────────────────────── pigments.ts ──────────────────────────── */
typedef struct {
  const char *id;
  const char *paper;
  double a[3], b[3];
  double share;
} Pigments;

#define GAMBOGE_ {0.05, 0.27, 1.55}
#define PRUSSIAN_ {1.45, 0.62, 0.2}
#define SEPIA_ {0.62, 0.84, 1.08}
#define MADDER_ {0.1, 1.25, 0.7}
#define INDIGO_ {1.25, 0.85, 0.36}
#define SOOT_ {0.92, 0.94, 0.9}
static const Pigments PIGMENTS[] = {
    {"gamboge", "#f2ecdd", GAMBOGE_, GAMBOGE_, 0},   {"hooker", "#f1ecdf", GAMBOGE_, PRUSSIAN_, 0.36},
    {"madder", "#f2ece0", MADDER_, INDIGO_, 0.36},   {"sepia", "#f0e9da", SEPIA_, SEPIA_, 0},
    {"indigo", "#efebe0", INDIGO_, INDIGO_, 0},      {"soot", "#eeeae1", SOOT_, SOOT_, 0},
};

static const Pigments *get_pigments(const char *id) {
  for (int i = 0; i < SS_COUNT(PIGMENTS); i++)
    if (strcmp(PIGMENTS[i].id, id) == 0) return &PIGMENTS[i];
  return &PIGMENTS[0];
}

static void hex_rgb(const char *hex, double out[3]) {
  unsigned long n = strtoul(hex[0] == '#' ? hex + 1 : hex, NULL, 16);
  out[0] = ((n >> 16) & 255) / 255.0;
  out[1] = ((n >> 8) & 255) / 255.0;
  out[2] = (n & 255) / 255.0;
}
static double srgb_to_linear(double c) { return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4); }
static double linear_to_srgb(double c) { return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055; }

static void through_pigment(const Pigments *set, double da, double db, double out[3]) {
  double p[3];
  hex_rgb(set->paper, p);
  for (int c = 0; c < 3; c++) out[c] = linear_to_srgb(srgb_to_linear(p[c]) * exp(-(set->a[c] * da + set->b[c] * db)));
}

/* ─────────────────────────────── brownian.ts ──────────────────────────── */
static double bexp(double x) {
  if (x != x) return x;
  if (x > 709) return INFINITY;
  if (x < -745) return 0;
  double k = floor(x / B_LN2 + 0.5);
  double r = x - k * LN2_HI - k * LN2_LO;
  double s = 1;
  for (int n = 17; n >= 1; n--) s = 1 + (r * s) / n;
  double e = k;
  while (e > 0) {
    s *= 2;
    e--;
  }
  while (e < 0) {
    s *= 0.5;
    e++;
  }
  return s;
}

static double bln(double x) {
  if (!(x > 0)) return x == 0 ? -INFINITY : NAN;
  if (x == INFINITY) return x;
  double e = 0;
  while (x < SQRT_HALF) {
    x *= 2;
    e--;
  }
  while (x > SQRT_TWO) {
    x *= 0.5;
    e++;
  }
  double z = (x - 1) / (x + 1);
  double z2 = z * z;
  double s = 1.0 / 21;
  for (int n = 19; n >= 1; n -= 2) s = s * z2 + 1.0 / n;
  return 2 * z * s + e * B_LN2;
}

/* cos and sin of 2πu, u in [0, 1) */
static void circle(double u, double *co, double *si) {
  double t = u * 8;
  double octant = floor(t);
  double f = t - octant;
  int oc = (int)octant;
  int odd = (oc & 1) == 1;
  double a = (odd ? 1 - f : f) * QUARTER_PI;
  double a2 = a * a;
  double s = 1;
  for (int n = 16; n >= 2; n -= 2) s = 1 - (a2 * s) / (n * (n + 1));
  s *= a;
  double c = 1;
  for (int n = 15; n >= 1; n -= 2) c = 1 - (a2 * c) / (n * (n + 1));
  switch (oc & 7) {
  case 0: *co = c; *si = s; break;
  case 1: *co = s; *si = c; break;
  case 2: *co = -s; *si = c; break;
  case 3: *co = -c; *si = s; break;
  case 4: *co = -c; *si = -s; break;
  case 5: *co = -s; *si = -c; break;
  case 6: *co = s; *si = -c; break;
  default: *co = c; *si = -s;
  }
}

static uint32_t mix(uint32_t a, uint32_t b) {
  uint32_t k = b * 0xcc9e2d51u;
  k = (k << 15) | (k >> 17);
  k = k * 0x1b873593u;
  uint32_t h = a ^ k;
  h = (h << 13) | (h >> 19);
  h = h * 5u + 0xe6546b64u;
  h ^= h >> 16;
  h = h * 0x85ebca6bu;
  h ^= h >> 13;
  h = h * 0xc2b2ae35u;
  return h ^ (h >> 16);
}

static double uniform_(uint32_t key, uint32_t counter) { return mix(key, counter) / TWO32; }

static void gaussian_pair(uint32_t h1, uint32_t h2, double *g0, double *g1) {
  double r = sqrt(-2 * bln((h1 + 0.5) / TWO32));
  double c, s;
  circle(h2 / TWO32, &c, &s);
  *g0 = r * c;
  *g1 = r * s;
}

typedef struct { double diffusion, relaxation, driftX, driftY; } Medium;
typedef struct { double h, a, b, sv, kx, sx; } Kernel;

static double thermal_variance(const Medium *m) { return m->diffusion / m->relaxation; }

static void covariance(const Medium *m, double h, double *vv, double *xx, double *xv) {
  double tau = m->relaxation;
  double D = m->diffusion;
  double e = h / tau;
  if (e < 0.02) {
    double e2 = e * e;
    *vv = (D / tau) * e * (2 - 2 * e + (4.0 / 3) * e2 - (2.0 / 3) * e2 * e + (4.0 / 15) * e2 * e2);
    *xx = D * tau * e2 * e * (2.0 / 3 - e / 2 + (7.0 / 30) * e2 - e2 * e / 12 + (31.0 / 1260) * e2 * e2);
    *xv = D * e2 * (1 - e + (7.0 / 12) * e2 - e2 * e / 4 + (31.0 / 360) * e2 * e2);
    return;
  }
  double a = bexp(-e);
  *vv = (D / tau) * (1 - a * a);
  *xx = D * tau * (2 * e - 3 + 4 * a - a * a);
  *xv = D * (1 - a) * (1 - a);
}

static Kernel kernel_of(const Medium *m, double h) {
  double tau = m->relaxation;
  double e = h / tau;
  double a = bexp(-e);
  double vv, xx, xv;
  covariance(m, h, &vv, &xx, &xv);
  double sv = sqrt(vv);
  double kx = sv > 0 ? xv / sv : 0;
  double rest = xx - kx * kx;
  double oneMinusA = e < 0.02 ? e * (1 - e / 2 + (e * e) / 6 - (e * e * e) / 24 + (e * e * e * e) / 120) : 1 - a;
  Kernel k = {h, a, tau * oneMinusA, sv, kx, rest > 0 ? sqrt(rest) : 0};
  return k;
}

typedef struct {
  uint32_t seed;
  int drops, count;
  int *first;
  double *life, *age;
  int *cycle, *steps;
  double *siteX, *siteY, *lot;
  double *x, *y, *vx, *vy;
} Suspension;

static void sus_free(Suspension *s) {
  free(s->first); free(s->life); free(s->age); free(s->cycle); free(s->steps);
  free(s->siteX); free(s->siteY); free(s->lot);
  free(s->x); free(s->y); free(s->vx); free(s->vy);
  memset(s, 0, sizeof *s);
}

static void site_of(const Suspension *s, int k, int cycle, double *ox, double *oy, double *olot) {
  uint32_t key = mix(mix(s->seed, 0x51ed270bu + (uint32_t)k), (uint32_t)cycle);
  double span = 1 - 2 * SITE_MARGIN;
  double bestX = 0.5, bestY = 0.5, best = -1;
  for (int c = 0; c < SITE_CANDIDATES; c++) {
    double x = SITE_MARGIN + span * uniform_(key, 2 * c);
    double y = SITE_MARGIN + span * uniform_(key, 2 * c + 1);
    double nearest = 4;
    for (int j = 0; j < s->drops; j++) {
      if (j == k) continue;
      double youth = 1 - 0.5 * fmin(1, s->age[j] / s->life[j]);
      double dx = x - s->siteX[j];
      double dy = y - s->siteY[j];
      double d = (dx * dx + dy * dy) / (youth * youth);
      if (d < nearest) nearest = d;
    }
    if (nearest > best) {
      best = nearest;
      bestX = x;
      bestY = y;
    }
  }
  *ox = bestX;
  *oy = bestY;
  *olot = uniform_(key, 0xffff);
}

static uint32_t grain_key(uint32_t seed, int i, int cycle) {
  return mix(mix(seed ^ 0x2545f491u, (uint32_t)i), (uint32_t)cycle);
}

static void release(Suspension *s, const Medium *m, int k) {
  double sd = sqrt(thermal_variance(m));
  for (int i = s->first[k]; i < s->first[k + 1]; i++) {
    uint32_t key = grain_key(s->seed, i, s->cycle[k]);
    double g0, g1;
    gaussian_pair(mix(key, 0xfffffffeu), mix(key, 0xffffffffu), &g0, &g1);
    s->x[i] = 0;
    s->y[i] = 0;
    s->vx[i] = m->driftX + sd * g0;
    s->vy[i] = m->driftY + sd * g1;
  }
  s->age[k] = 0;
  s->steps[k] = 0;
}

static void create_suspension(Suspension *s, uint32_t seed, int drops, int grains, double life, const Medium *m,
                              double *stagger) {
  sus_free(s);
  s->first = calloc((size_t)drops + 1, sizeof(int));
  s->life = calloc((size_t)drops, sizeof(double));
  uint32_t sizeKey = mix(seed, 0x3c6ef372u);
  for (int k = 0; k < drops; k++) {
    double size = drops > 1 ? 1 + SIZE_SPREAD * (2 * uniform_(sizeKey, 3 * k) - 1) : 1;
    s->first[k + 1] = s->first[k] + (int)fmax(1, jround(grains * size));
    s->life[k] = life * (drops > 1 ? 1 + LIFE_SPREAD * (2 * uniform_(sizeKey, 3 * k + 1) - 1) : 1);
    double phase = uniform_(sizeKey, 0xabcdef) + k * GOLDEN;
    stagger[k] = s->life[k] * (phase - floor(phase));
  }
  int count = s->first[drops];
  s->seed = seed;
  s->drops = drops;
  s->count = count;
  s->age = calloc((size_t)drops, sizeof(double));
  s->cycle = calloc((size_t)drops, sizeof(int));
  s->steps = calloc((size_t)drops, sizeof(int));
  s->siteX = malloc(sizeof(double) * drops);
  s->siteY = malloc(sizeof(double) * drops);
  s->lot = calloc((size_t)drops, sizeof(double));
  for (int k = 0; k < drops; k++) s->siteX[k] = s->siteY[k] = -9;
  s->x = calloc((size_t)count, sizeof(double));
  s->y = calloc((size_t)count, sizeof(double));
  s->vx = calloc((size_t)count, sizeof(double));
  s->vy = calloc((size_t)count, sizeof(double));
  for (int k = 0; k < drops; k++) {
    s->age[k] = stagger[k];
    site_of(s, k, 0, &s->siteX[k], &s->siteY[k], &s->lot[k]);
  }
  for (int k = 0; k < drops; k++) release(s, m, k);
}

static void advance(Suspension *s, const Medium *m, const Kernel *kn, int k) {
  double a = kn->a, b = kn->b, sv = kn->sv, kx = kn->kx, sx = kn->sx, h = kn->h;
  double ux = m->driftX, uy = m->driftY;
  int cycle = s->cycle[k];
  uint32_t counter = 4u * (uint32_t)s->steps[k];
  for (int i = s->first[k]; i < s->first[k + 1]; i++) {
    uint32_t key = grain_key(s->seed, i, cycle);
    double n1x, n1y, g0, g1;
    gaussian_pair(mix(key, counter), mix(key, counter + 1), &n1x, &n1y);
    gaussian_pair(mix(key, counter + 2), mix(key, counter + 3), &g0, &g1);
    double wx = s->vx[i] - ux;
    double wy = s->vy[i] - uy;
    s->x[i] += ux * h + wx * b + kx * n1x + sx * g0;
    s->y[i] += uy * h + wy * b + kx * n1y + sx * g1;
    s->vx[i] = ux + wx * a + sv * n1x;
    s->vy[i] = uy + wy * a + sv * n1y;
  }
  s->steps[k]++;
  s->age[k] += h;
}

static void rebirth(Suspension *s, const Medium *m, int k) {
  s->cycle[k]++;
  s->age[k] = s->life[k];
  site_of(s, k, s->cycle[k], &s->siteX[k], &s->siteY[k], &s->lot[k]);
  release(s, m, k);
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
typedef struct {
  const ArtCtx *ctx;
  /* simulation */
  Suspension s;
  Medium medium;
  Kernel kernel;
  double *lastX, *lastY;
  double lifeBuilt;
  /* the sheet */
  float *layerA, *layerB, *stainA, *stainB;
  double gain, fade, stainGain, stainFade;
  double fadeH, fadeMemory;
  int bufW, bufH, cellW, cellH;
  /* painting */
  const Pigments *pig;
  C2D *g, *film, *washes[WASH_LEVELS], *grainTile;
  C2DPaint grain;
  uint32_t *pixels, *washPixels;
  uint32_t *lut, *washLut;
  float dither[DITHER_SIZE * DITHER_SIZE];
  float tooth[TOOTH_SIZE * TOOTH_SIZE];
  C2DColor markA, markB, edge;
} State;

static uint32_t pack(int r, int g, int b) {
  return (255u << 24) | ((uint32_t)b << 16) | ((uint32_t)g << 8) | (uint32_t)r; /* little-endian RGBA bytes */
}

static C2DColor css(const double *c) {
  return c2d_rgba8((int)jround(c[0] * 255), (int)jround(c[1] * 255), (int)jround(c[2] * 255), 1);
}

static void read_medium(State *s) {
  const Params *p = &s->ctx->params;
  s->medium.diffusion = P_num(p, "diffusion");
  s->medium.relaxation = P_num(p, "tau");
  s->medium.driftX = 0;
  s->medium.driftY = P_num(p, "settle");
}

static double unit_of(const State *s) { return sqrt((double)s->bufW * s->bufH) / 100; }

static double site_y(const State *s, int k) {
  double fall = (s->medium.driftY * s->lifeBuilt * unit_of(s)) / s->bufH;
  return s->s.siteY[k] * (1 - fmin(0.55, 0.6 * fall));
}

static double presence(const State *s, int k) {
  double t = (s->s.life[k] - s->s.age[k]) / (LEAVING * s->s.life[k]);
  if (t >= 1) return 1;
  if (t <= 0) return 0;
  return t * t * (3 - 2 * t);
}

static void mark(State *s, int k) {
  for (int i = s->s.first[k]; i < s->s.first[k + 1]; i++) {
    s->lastX[i] = s->s.x[i];
    s->lastY[i] = s->s.y[i];
  }
}

static void set_fade(State *s, double h) {
  double memory = P_num(&s->ctx->params, "memory");
  s->fade = bexp((h * B_LN2) / memory);
  s->stainFade = bexp((h * B_LN2) / (STAIN_SPAN * memory));
  s->fadeH = h;
  s->fadeMemory = memory;
}

static void renormalise(State *s) {
  double k = 1 / s->gain;
  size_t n = (size_t)s->bufW * s->bufH;
  float *layers[2] = {s->layerA, s->layerB};
  for (int l = 0; l < 2; l++) {
    float *layer = layers[l];
    for (size_t i = 0; i < n; i++) {
      double v = layer[i] * k;
      layer[i] = v < 2e-5 ? 0 : (float)v;
    }
  }
  s->gain = 1;
}

static void renormalise_stain(State *s) {
  double k = 1 / s->stainGain;
  size_t n = (size_t)s->cellW * s->cellH;
  float *layers[2] = {s->stainA, s->stainB};
  for (int l = 0; l < 2; l++) {
    float *layer = layers[l];
    for (size_t i = 0; i < n; i++) {
      double v = layer[i] * k;
      layer[i] = v < 2e-6 ? 0 : (float)v;
    }
  }
  s->stainGain = 1;
}

/* Stain the sheet along the way the grains of drop k have come since they were last recorded. */
static void record(State *s, int k, double h, int tracks) {
  const Params *p = &s->ctx->params;
  Suspension *su = &s->s;
  int bufW = s->bufW, bufH = s->bufH;
  double every = fmax(1, jround(P_num(p, "interval") / h));
  int step = su->steps[k];
  double unit = unit_of(s);
  double measure = presence(s, k) * (unit / REFERENCE_UNIT) *
                   sqrt((REFERENCE_GRAINS / su->count) * (REFERENCE_MEMORY / P_num(p, "memory")));
  double weight = s->gain * measure;
  if (weight <= 0 && every == 1) {
    mark(s, k);
    return;
  }
  int second = su->lot[k] < s->pig->share;
  float *layer = second ? s->layerB : s->layerA;
  float *stain = second ? s->stainB : s->stainA;
  double stainWeight = (s->stainGain * measure) / (WASH_CELL * WASH_CELL);
  int cellW = s->cellW, cellH = s->cellH;
  double ox = su->siteX[k] * bufW;
  double oy = site_y(s, k) * bufH;
  int maxX = bufW - 1, maxY = bufH - 1;
  uint64_t ev = (uint64_t)every;

  for (int i = su->first[k]; i < su->first[k + 1]; i++) {
    if (every > 1 && ((uint64_t)step + (uint64_t)((uint32_t)i * 0x9e3779b1u)) % ev != 0) continue;
    double x0 = ox + s->lastX[i] * unit;
    double y0 = oy + s->lastY[i] * unit;
    double x1 = ox + su->x[i] * unit;
    double y1 = oy + su->y[i] * unit;
    s->lastX[i] = su->x[i];
    s->lastY[i] = su->y[i];
    if (weight <= 0) continue;
    if ((x0 < 0 && x1 < 0) || (y0 < 0 && y1 < 0) || (x0 > maxX && x1 > maxX) || (y0 > maxY && y1 > maxY)) continue;
    double dx = x1 - x0, dy = y1 - y0;
    double length = sqrt(dx * dx + dy * dy);
    if (!(length > 0) || length > 4 * (bufW + bufH)) continue;
    double coarse = ceil(length / WASH_CELL);
    double cw = (stainWeight * length) / coarse;
    int nc = (int)coarse;
    for (int n = 0; n < nc; n++) {
      double cx = floor((x0 + (dx * (n + 0.5)) / coarse) / WASH_CELL);
      double cy = floor((y0 + (dy * (n + 0.5)) / coarse) / WASH_CELL);
      if (cx >= 0 && cy >= 0 && cx < cellW && cy < cellH) stain[(int)cy * cellW + (int)cx] += cw;
    }
    if (!tracks) continue;
    double samples = ceil(length / SAMPLE_SPACING);
    double w = (weight * length) / samples;
    double sx = dx / samples, sy = dy / samples;
    int ns = (int)samples;
    for (int n = 0; n < ns; n++) {
      double px = x0 + sx * (n + 0.5);
      double py = y0 + sy * (n + 0.5);
      double fx0 = floor(px), fy0 = floor(py);
      if (fx0 < 0 || fy0 < 0 || fx0 >= maxX || fy0 >= maxY) continue;
      int ix = (int)fx0, iy = (int)fy0;
      double fx = px - ix, fy = py - iy;
      size_t j = (size_t)iy * bufW + ix;
      layer[j] += w * (1 - fx) * (1 - fy);
      layer[j + 1] += w * fx * (1 - fy);
      layer[j + bufW] += w * (1 - fx) * fy;
      layer[j + bufW + 1] += w * fx * fy;
    }
  }
}

/* One interval h for the whole suspension. With `tracks` 0 only the stain is laid. */
static void sim_step(State *s, double h, int tracks) {
  Suspension *su = &s->s;
  s->gain *= s->fade;
  s->stainGain *= s->stainFade;
  if (s->gain > RENORMALISE_ABOVE) renormalise(s);
  if (s->stainGain > RENORMALISE_ABOVE) renormalise_stain(s);
  for (int k = 0; k < su->drops; k++) {
    if (su->age[k] >= su->life[k]) {
      rebirth(su, &s->medium, k);
      mark(s, k);
    }
    advance(su, &s->medium, &s->kernel, k);
    record(s, k, h, tracks);
  }
}

/* Bring the sheet to frame 0. */
static void prime(State *s, const double *stagger) {
  const Params *p = &s->ctx->params;
  Suspension *su = &s->s;
  double h = P_num(p, "speed") * s->ctx->timestep;
  double memory = P_num(p, "memory");
  for (int k = 0; k < su->drops; k++) {
    if (stagger[k] > 0) {
      Kernel kn = kernel_of(&s->medium, stagger[k]);
      advance(su, &s->medium, &kn, k);
    }
    mark(s, k);
  }
  double most = fmax(1, floor(PRIME_BUDGET / su->count));
  double fine = PRIME_HALF_LIVES * memory;
  double coarse = fmax(0, PRIME_STAIN_HALF_LIVES * STAIN_SPAN * memory - fine);
  double spans[2] = {coarse, fine};
  double steps[2] = {fmin(most, ceil(coarse / fmax(h, PRIME_COARSE_STEP))),
                     fmin(most, jround(fine / fmax(h, PRIME_FINE_STEP)))};
  for (int st = 0; st < 2; st++) {
    if (steps[st] < 1) continue;
    double hp = spans[st] / steps[st];
    s->kernel = kernel_of(&s->medium, hp);
    set_fade(s, hp);
    long n = (long)steps[st];
    for (long j = 0; j < n; j++) sim_step(s, hp, st == 1);
  }
}

/* Size the pigment layers to the canvas. With `keep`, what is already there is carried over. */
static void allocate(State *s, int keep) {
  const ArtCtx *ctx = s->ctx;
  int pixelWidth = ctx->w, pixelHeight = ctx->h;
  static const double BUFFER_PIXELS[3] = {550000, 1000000, 1500000};
  double scale = fmin(1, sqrt(BUFFER_PIXELS[ctx->quality] / ((double)pixelWidth * pixelHeight)));
  int bufW = (int)fmax(8, jround(pixelWidth * scale));
  int bufH = (int)fmax(8, jround(pixelHeight * scale));
  if (keep && bufW == s->bufW && bufH == s->bufH) return;

  float *layerA = calloc((size_t)bufW * bufH, sizeof(float));
  float *layerB = calloc((size_t)bufW * bufH, sizeof(float));
  if (keep && s->layerA && s->bufW > 1) {
    for (int y = 0; y < bufH; y++) {
      size_t from = (size_t)fmin(s->bufH - 1, floor(((y + 0.5) * s->bufH) / bufH)) * s->bufW;
      for (int x = 0; x < bufW; x++) {
        size_t sx = (size_t)fmin(s->bufW - 1, floor(((x + 0.5) * s->bufW) / bufW));
        layerA[(size_t)y * bufW + x] = s->layerA[from + sx];
        layerB[(size_t)y * bufW + x] = s->layerB[from + sx];
      }
    }
  }
  free(s->layerA);
  free(s->layerB);
  s->layerA = layerA;
  s->layerB = layerB;
  s->bufW = bufW;
  s->bufH = bufH;
  int cellW = (bufW + WASH_CELL - 1) / WASH_CELL;
  int cellH = (bufH + WASH_CELL - 1) / WASH_CELL;
  float *stainA = calloc((size_t)cellW * cellH, sizeof(float));
  float *stainB = calloc((size_t)cellW * cellH, sizeof(float));
  if (keep && s->stainA && s->cellW > 1) {
    for (int y = 0; y < cellH; y++) {
      size_t from = (size_t)fmin(s->cellH - 1, floor(((y + 0.5) * s->cellH) / cellH)) * s->cellW;
      for (int x = 0; x < cellW; x++) {
        size_t sx = (size_t)fmin(s->cellW - 1, floor(((x + 0.5) * s->cellW) / cellW));
        stainA[(size_t)y * cellW + x] = s->stainA[from + sx];
        stainB[(size_t)y * cellW + x] = s->stainB[from + sx];
      }
    }
  }
  free(s->stainA);
  free(s->stainB);
  s->stainA = stainA;
  s->stainB = stainB;
  s->cellW = cellW;
  s->cellH = cellH;

  c2d_resize(s->film, bufW, bufH);
  free(s->pixels);
  s->pixels = calloc((size_t)bufW * bufH, sizeof(uint32_t));
  int w = cellW, h = cellH;
  for (int i = 0; i < WASH_LEVELS; i++) {
    c2d_resize(s->washes[i], w, h);
    w = (int)fmax(1, (w + 1) / 2);
    h = (int)fmax(1, (h + 1) / 2);
  }
  free(s->washPixels);
  s->washPixels = calloc((size_t)cellW * cellH, sizeof(uint32_t));
}

static uint32_t *build_lut(const Pigments *set, const char *paperHex, int two) {
  static uint8_t encode[4096];
  for (int i = 0; i < 4096; i++) encode[i] = (uint8_t)jround(linear_to_srgb(i / 4095.0) * 255);
  double paper[3];
  hex_rgb(paperHex, paper);
  for (int c = 0; c < 3; c++) paper[c] = srgb_to_linear(paper[c]);
  size_t size = two ? (size_t)TONES * TONES : TONES;
  uint32_t *out = calloc(size, sizeof(uint32_t));
  static double ta[TONES][3], tb[TONES][3];
  for (int q = 0; q < TONES; q++) {
    double r = (double)q / (TONES - 1);
    double density = r * r * DEEPEST;
    for (int c = 0; c < 3; c++) {
      ta[q][c] = exp(-set->a[c] * density);
      tb[q][c] = exp(-set->b[c] * density);
    }
  }
  for (int qb = 0; qb < (two ? TONES : 1); qb++) {
    for (int qa = 0; qa < TONES; qa++) {
      int rgb[3];
      for (int c = 0; c < 3; c++) rgb[c] = encode[(int)jround(paper[c] * ta[qa][c] * tb[qb][c] * 4095)];
      out[(qb << TONE_BITS) | qa] = pack(rgb[0], rgb[1], rgb[2]);
    }
  }
  return out;
}

static void apply_pigments(State *s) {
  const Pigments *set = get_pigments(P_str(&s->ctx->params, "pigment"));
  s->pig = set;
  int two = set->share > 0;
  free(s->lut);
  free(s->washLut);
  s->lut = build_lut(set, set->paper, two);
  s->washLut = build_lut(set, "#ffffff", two);
  double c[3];
  through_pigment(set, 22, 0, c);
  s->markA = css(c);
  through_pigment(set, 0, 22, c);
  s->markB = css(c);
  double p[3];
  hex_rgb(set->paper, p);
  double e[3] = {0.86 + 0.08 * p[0], 0.84 + 0.08 * p[1], 0.8 + 0.08 * p[2]};
  s->edge = css(e);
}

static uint32_t tex_h;
static double tex_next(void) {
  uint32_t h = tex_h;
  h = (h ^ (h >> 15)) * 0x2c1b3c6du;
  h = (h ^ (h >> 12)) * 0x297a2d39u;
  h ^= h >> 15;
  double v = h / 4294967296.0;
  tex_h = h + 0x9e3779b9u;
  return v;
}

static void build_textures(State *s) {
  tex_h = 0x9e3779b9u;
  for (int i = 0; i < DITHER_SIZE * DITHER_SIZE; i++) s->dither[i] = (float)((tex_next() - 0.5) * 2 * DITHER_AMPLITUDE);
  const int n = TOOTH_SIZE;
  static float white[TOOTH_SIZE * TOOTH_SIZE];
  for (int i = 0; i < n * n; i++) white[i] = (float)(tex_next() - 0.5);
  for (int y = 0; y < n; y++) {
    for (int x = 0; x < n; x++) {
      double sum = 0;
      for (int dy = -1; dy <= 1; dy++)
        for (int dx = -1; dx <= 1; dx++) sum += white[((y + dy + n) % n) * n + ((x + dx + n) % n)];
      s->tooth[y * n + x] = (float)(1 + TOOTH * (1.4 * (sum / 3) + 0.6 * white[y * n + x]));
    }
  }
  static uint8_t data[GRAIN_TILE * GRAIN_TILE * 4];
  for (int i = 0; i < GRAIN_TILE * GRAIN_TILE; i++) {
    uint8_t v = tex_next() < 0.5 ? 255 : 0;
    data[i * 4] = v;
    data[i * 4 + 1] = v;
    data[i * 4 + 2] = v;
    data[i * 4 + 3] = (uint8_t)floor(tex_next() * 9);
  }
  s->grainTile = c2d_new(GRAIN_TILE, GRAIN_TILE);
  c2d_put_image_data(s->grainTile, data, GRAIN_TILE, GRAIN_TILE, 0, 0);
  s->grain = c2d_pattern(s->grainTile);
}

static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  s->film = c2d_new(1, 1);
  for (int i = 0; i < WASH_LEVELS; i++) s->washes[i] = c2d_new(1, 1);
  s->bufW = s->bufH = 1;
  s->cellW = s->cellH = 1;
  build_textures(s);
  apply_pigments(s);
  /* reset() */
  const Params *p = &ctx->params;
  read_medium(s);
  s->lifeBuilt = P_num(p, "life");
  int drops = (int)jround(P_num(p, "drops"));
  if (drops < 1) drops = 1;
  double *stagger = calloc((size_t)drops, sizeof(double));
  create_suspension(&s->s, ctx->seed, drops, (int)jround(P_num(p, "grains")), s->lifeBuilt, &s->medium, stagger);
  s->lastX = calloc((size_t)s->s.count, sizeof(double));
  s->lastY = calloc((size_t)s->s.count, sizeof(double));
  s->gain = 1;
  s->stainGain = 1;
  allocate(s, 0);
  prime(s, stagger);
  free(stagger);
  s->kernel = kernel_of(&s->medium, P_num(p, "speed") * ctx->timestep);
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  const Params *p = &s->ctx->params;
  double h = P_num(p, "speed") * f->dt;
  if (h != s->kernel.h) s->kernel = kernel_of(&s->medium, h);
  if (s->fadeH != h || s->fadeMemory != P_num(p, "memory")) set_fade(s, h);
  sim_step(s, h, 1);
}

/* The paper seen through the two pigment layers, into the film image. */
static void paint(State *s) {
  const Params *p = &s->ctx->params;
  int bufW = s->bufW, bufH = s->bufH;
  double strength = (INK * P_num(p, "ink")) / s->gain;
  double scale = ((TONES - 1) / sqrt(DEEPEST)) * sqrt(strength);
  const double top = TONES - 1;
  const int mask = DITHER_SIZE - 1, toothMask = TOOTH_SIZE - 1;
  int two = s->pig->share > 0;
  uint32_t paper = s->lut[0];
  const float *layerA = s->layerA, *layerB = s->layerB;
  uint32_t *pixels = s->pixels;
  for (int y = 0; y < bufH; y++) {
    size_t row = (size_t)y * bufW;
    int noise = (y & mask) * DITHER_SIZE;
    int rough = (y & toothMask) * TOOTH_SIZE;
    for (int x = 0; x < bufW; x++) {
      size_t j = row + x;
      double a = layerA[j];
      double b = two ? layerB[j] : 0;
      if (a <= 0 && b <= 0) {
        pixels[j] = paper;
        continue;
      }
      double t = s->tooth[rough + (x & toothMask)];
      double d = s->dither[noise + (x & mask)];
      double qa = sqrt(a * t) * scale + d;
      if (qa > top) qa = top;
      else if (qa < 0) qa = 0;
      if (two) {
        double qb = sqrt(b * t) * scale + d;
        if (qb > top) qb = top;
        else if (qb < 0) qb = 0;
        pixels[j] = s->lut[((int)qb << TONE_BITS) | (int)qa];
      } else {
        pixels[j] = s->lut[(int)qa];
      }
    }
  }
}

/* The stain: the pigment at low resolution, multiplied over the sheet at three widths. */
static void draw_wash(State *s, int pixelWidth, int pixelHeight) {
  const Params *p = &s->ctx->params;
  C2D *g = s->g;
  int two = s->pig->share > 0;
  double strength = (WASH * P_num(p, "wash") * INK * P_num(p, "ink")) /
                    (s->stainGain * STAIN_SPAN * (WASH_LEVELS - 1));
  double scale = ((TONES - 1) / sqrt(DEEPEST)) * sqrt(strength);
  const double top = TONES - 1;
  size_t n = (size_t)s->cellW * s->cellH;
  for (size_t i = 0; i < n; i++) {
    double qa = sqrt((double)s->stainA[i]) * scale;
    if (qa > top) qa = top;
    if (two) {
      double qb = sqrt((double)s->stainB[i]) * scale;
      if (qb > top) qb = top;
      s->washPixels[i] = s->washLut[((int)qb << TONE_BITS) | (int)qa];
    } else {
      s->washPixels[i] = s->washLut[(int)qa];
    }
  }
  c2d_put_image_data(s->washes[0], (const uint8_t *)s->washPixels, s->cellW, s->cellH, 0, 0);
  for (int i = 1; i < WASH_LEVELS; i++) {
    C2D *m = s->washes[i];
    c2d_image_smoothing(m, 1);
    c2d_image_smoothing_quality(m, C2D_SMOOTH_HIGH);
    c2d_draw_image_scaled(m, s->washes[i - 1], 0, 0, c2d_width(m), c2d_height(m));
  }
  double w = ((double)s->cellW * WASH_CELL * pixelWidth) / s->bufW;
  double h = ((double)s->cellH * WASH_CELL * pixelHeight) / s->bufH;
  c2d_composite(g, C2D_MULTIPLY);
  for (int i = 1; i < WASH_LEVELS; i++) c2d_draw_image_scaled(g, s->washes[i], 0, 0, w, h);
  c2d_composite(g, C2D_SOURCE_OVER);
}

/* The grains themselves, where they are now. */
static void draw_grains(State *s, double width, double height) {
  const Suspension *su = &s->s;
  double marks = P_num(&s->ctx->params, "marks");
  if (marks <= 0) return;
  C2D *g = s->g;
  double unit = sqrt(width * height) / 100;
  double r = fmax(0.65, fmin(1.7, unit * 0.115));
  int squares = su->count > 3000;
  c2d_save(g);
  for (int k = 0; k < su->drops; k++) {
    double alpha = marks * presence(s, k);
    if (alpha <= 0.004) continue;
    double ox = su->siteX[k] * width;
    double oy = site_y(s, k) * height;
    c2d_global_alpha(g, fmin(1, alpha));
    c2d_fill_color(g, su->lot[k] < s->pig->share ? s->markB : s->markA);
    c2d_begin_path(g);
    for (int i = su->first[k]; i < su->first[k + 1]; i++) {
      double x = ox + su->x[i] * unit;
      double y = oy + su->y[i] * unit;
      if (x < -4 || y < -4 || x > width + 4 || y > height + 4) continue;
      if (squares) {
        c2d_rect(g, x - r * 0.9, y - r * 0.9, r * 1.8, r * 1.8);
      } else {
        c2d_move_to(g, x + r, y);
        c2d_arc(g, x, y, r, 0, TAU_, 0);
      }
    }
    c2d_fill(g);
  }
  c2d_restore(g);
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  C2D *g = s->g;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int pixelWidth = ctx->w, pixelHeight = ctx->h;

  paint(s);
  c2d_put_image_data(s->film, (const uint8_t *)s->pixels, s->bufW, s->bufH, 0, 0);

  c2d_save(g);
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_image_smoothing(g, 1);
  c2d_image_smoothing_quality(g, C2D_SMOOTH_HIGH);
  c2d_draw_image_scaled(g, s->film, 0, 0, pixelWidth, pixelHeight);
  if (P_num(&ctx->params, "wash") > 0) draw_wash(s, pixelWidth, pixelHeight);
  c2d_restore(g);

  draw_grains(s, width, height);

  /* The light on the sheet falls off toward its edges, and the paper has a tooth. */
  c2d_save(g);
  c2d_composite(g, C2D_MULTIPLY);
  double r = 0.5 * hypot(width, height);
  C2DPaint gradient = c2d_radial_gradient(width / 2, height / 2, r * 0.4, width / 2, height / 2, r);
  c2d_add_stop(&gradient, 0, c2d_rgba8(255, 255, 255, 1));
  c2d_add_stop(&gradient, 1, s->edge);
  c2d_fill_paint(g, &gradient);
  c2d_fill_rect(g, 0, 0, width, height);
  c2d_restore(g);
  if (ctx->quality != Q_LOW) {
    c2d_save(g);
    c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
    c2d_fill_paint(g, &s->grain);
    c2d_fill_rect(g, 0, 0, pixelWidth, pixelHeight);
    c2d_restore(g);
  }
  c2d_present(g);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
  allocate(s, 1);
}

static void destroy(void *sp) {
  State *s = sp;
  c2d_free(s->film);
  for (int i = 0; i < WASH_LEVELS; i++) c2d_free(s->washes[i]);
  c2d_free(s->grainTile);
  c2d_free(s->g);
  sus_free(&s->s);
  free(s->lastX); free(s->lastY);
  free(s->layerA); free(s->layerB); free(s->stainA); free(s->stainB);
  free(s->pixels); free(s->washPixels);
  free(s->lut); free(s->washLut);
}

const ArtDesc ART = {
    .id = "022",
    .slug = "restless",
    .title = "Restless Matter",
    .title_ko = "멈추지 않는 것",
    .statement =
        "In 1827 Robert Brown watched grains from pollen trembling in water and could not make them stop. He "
        "tried dead plants, soot, glass, a chip of the Sphinx: everything fine enough trembled, for ever, "
        "with nothing to be seen pushing it. Eighty years later Einstein said what the pushing was — water "
        "itself, in pieces too small and too many to see, striking the grain from every side and never quite "
        "evenly — and Jean Perrin, following grains of gamboge under a microscope, counted the pieces. The "
        "grain is the only part of this that can be seen. Its path has no direction and, looked at closely, "
        "no length; all it has is a law for how far it gets, the square root of the time. This work lets "
        "drops of such grains go on a sheet and keeps what they leave. Each track is an accident. The stain "
        "they make together is not: it widens exactly as heat does. The crowd that does the pushing is "
        "nowhere in the picture.",
    .timestep = 0,
    .params = PARAMS,
    .nparams = SS_COUNT(PARAMS),
    .refs = REFS,
    .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
