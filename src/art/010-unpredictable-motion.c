/*
 * 010 Unpredictable Motion — port of gallery/src/artworks/010-unpredictable-motion.
 * Renderer: Canvas 2D (core/c2d). The mechanics (pendulum.ts) are 64-bit and
 * use their own sin/cos, as in the original, so the chaos plays out the same.
 * The exposure is a float buffer developed on the CPU and put into a canvas.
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
#define DEG (TAU_ / 360)
#define MAX_STEP 0.01
#define RELEASE_JITTER_1 12.0
#define RELEASE_JITTER_2 24.0

#define GRAVITY 9.80665
#define SAMPLE_SPACING 0.5
#define HALF_LIGHT_SPEED 1.6
#define REFERENCE_COUNT 400.0
#define WHITE_POINT 60.0
#define FILM_GAMMA 0.45
#define TONES 2048
#define TONE_BITS 11
#define HUES 32
#define RENORMALISE_ABOVE 4096.0
#define FADE_SECONDS 5.0
#define APART M_PI
#define DITHER_SIZE 64
#define DITHER_AMPLITUDE 6.0
#define MAX_RODS 36
#define HALO_CELL 4
#define HALO_FROM 0.6
#define NHALO 3
static const double HALO[NHALO] = {0.3, 0.26, 0.22};
#define MIN_SPAN 0.3

static const ParamDef PARAMS[] = {
    {"angle", P_NUM, 120},   {"angle2", P_NUM, 120},  {"spread", P_NUM, 0.001},
    {"count", P_NUM, 400},   {"ratio", P_NUM, 1},     {"mass", P_NUM, 1},
    {"length", P_NUM, 5},    {"linger", P_NUM, 12},   {"cycle", P_NUM, 90},
    {"exposure", P_NUM, 4},  {"color", P_STR, 0, "exposure"}, {"palette", P_STR, 0, "silver"},
    {"gain", P_NUM, 1},      {"rods", P_NUM, 0},      {"scale", P_NUM, 0.92},
};

static const RefDef REFS[] = {
    {271441, ""},
    {271441, "ratio=2 mass=0.3 palette=aurora color=thread"},
    {271441, "angle=35 angle2=-60 spread=1 exposure=30 cycle=120 gain=0.4 scale=1.3 palette=gilt"},
    {271441, "spread=1 palette=rose color=thread"},
    {602214, "palette=ink"},
    {271441, "ratio=0.5 mass=3 palette=ember"},
};

/* ─────────────────────────────── pendulum.ts ──────────────────────────── */
static const double TWO_OVER_PI = 0.6366197723675814;
static const double PIO2_HI = 1.5707963267341256;
static const double PIO2_LO = 6.077100506506192e-11;
static const double S1 = -1.66666666666666324348e-1, S2 = 8.33333333332248946124e-3,
                    S3 = -1.98412698298579493134e-4, S4 = 2.75573137070700676789e-6,
                    S5 = -2.50507602534068634195e-8, S6 = 1.58969099521155010221e-10;
static const double C1 = 4.16666666666666019037e-2, C2 = -1.38888888888741095749e-3,
                    C3 = 2.48015872894767294178e-5, C4 = -2.75573143513906633035e-7,
                    C5 = 2.08757232129817482790e-9, C6 = -1.13596475577881948265e-11;

static void sin_cos(double x, double *so, double *co) {
  double k = floor(x * TWO_OVER_PI + 0.5);
  double r = x - k * PIO2_HI - k * PIO2_LO;
  double z = r * r;
  double s = r + r * z * (S1 + z * (S2 + z * (S3 + z * (S4 + z * (S5 + z * S6)))));
  double c = 1 - 0.5 * z + z * z * (C1 + z * (C2 + z * (C3 + z * (C4 + z * (C5 + z * C6)))));
  double q = k - 4 * floor(k * 0.25);
  if (q == 0) { *so = s; *co = c; }
  else if (q == 1) { *so = c; *co = -s; }
  else if (q == 2) { *so = -s; *co = -c; }
  else { *so = -c; *co = s; }
}
static double psin(double x) { double s, c; sin_cos(x, &s, &c); return s; }
static double pcos(double x) { double s, c; sin_cos(x, &s, &c); return c; }

typedef struct { double m1, m2, l1, l2, g; } System;
typedef struct { double halfWidth, top, bottom; } ReachBox;

static System system_of(double ratio, double mass) {
  System s = {1 / (1 + mass), mass / (1 + mass), 1 / (1 + ratio), ratio / (1 + ratio), 1};
  return s;
}

static void accelerate(const System *sys, double a1, double a2, double w1, double w2, double *acc1,
                       double *acc2) {
  double s1, c1, s2, c2;
  sin_cos(a1, &s1, &c1);
  sin_cos(a2, &s2, &c2);
  double sd = s1 * c2 - c1 * s2;
  double cd = c1 * c2 + s1 * s2;
  double pull = sys->l1 * w1 * w1 * sd - sys->g * s2;
  *acc1 = (-sys->m2 * cd * pull - sys->m2 * sys->l2 * w2 * w2 * sd - sys->g * s1) /
          (sys->l1 * (sys->m1 + sys->m2 * sd * sd));
  *acc2 = (pull - sys->l1 * *acc1 * cd) / sys->l2;
}

static double energy(const System *sys, double a1, double a2, double w1, double w2) {
  double m1 = sys->m1, m2 = sys->m2, l1 = sys->l1, l2 = sys->l2, g = sys->g;
  double kinetic = 0.5 * m1 * l1 * l1 * w1 * w1 +
                   0.5 * m2 * (l1 * l1 * w1 * w1 + l2 * l2 * w2 * w2 + 2 * l1 * l2 * w1 * w2 * pcos(a1 - a2));
  double potential = -(m1 + m2) * g * l1 * pcos(a1) - m2 * g * l2 * pcos(a2);
  return kinetic + potential;
}

static ReachBox reach_box(const System *sys, double e) {
  double m1 = sys->m1, m2 = sys->m2, l1 = sys->l1, l2 = sys->l2, g = sys->g;
  const int N = 240;
  double halfWidth = 0, top = l1 + l2, slack = 1e-9;
  for (int i = 0; i <= N; i++) {
    double s1, c1;
    sin_cos(((double)i / N) * (TAU_ / 2), &s1, &c1);
    double v1 = -(m1 + m2) * g * l1 * c1;
    for (int j = 0; j <= N; j++) {
      double s2, c2;
      sin_cos(((double)j / N) * (TAU_ / 2), &s2, &c2);
      if (v1 - m2 * g * l2 * c2 > e + slack) continue;
      double x = l1 * s1 + l2 * s2;
      double y = l1 * c1 + l2 * c2;
      if (x > halfWidth) halfWidth = x;
      if (y < top) top = y;
    }
  }
  ReachBox b = {halfWidth, top, l1 + l2};
  return b;
}

typedef struct { int count; double *a1, *a2, *w1, *w2; } Ensemble;

static void ens_alloc(Ensemble *e, int count) {
  free(e->a1); free(e->a2); free(e->w1); free(e->w2);
  e->count = count;
  e->a1 = calloc((size_t)count, sizeof(double));
  e->a2 = calloc((size_t)count, sizeof(double));
  e->w1 = calloc((size_t)count, sizeof(double));
  e->w2 = calloc((size_t)count, sizeof(double));
}

static void ens_release(Ensemble *ens, double theta1, double theta2, double spread) {
  int n = ens->count;
  for (int i = 0; i < n; i++) {
    double u = n > 1 ? (double)i / (n - 1) - 0.5 : 0;
    ens->a1[i] = theta1;
    ens->a2[i] = theta2 + u * spread;
    ens->w1[i] = 0;
    ens->w2[i] = 0;
  }
}

static void ens_step(const System *sys, Ensemble *ens, double h) {
  double half = 0.5 * h, sixth = h / 6;
  for (int i = 0; i < ens->count; i++) {
    double p1 = ens->a1[i], p2 = ens->a2[i], v1 = ens->w1[i], v2 = ens->w2[i];
    double k1a, k1b, k2a, k2b, k3a, k3b, acc1, acc2;
    accelerate(sys, p1, p2, v1, v2, &k1a, &k1b);
    double u1 = v1 + half * k1a, u2 = v2 + half * k1b;
    accelerate(sys, p1 + half * v1, p2 + half * v2, u1, u2, &k2a, &k2b);
    double x1 = v1 + half * k2a, x2 = v2 + half * k2b;
    accelerate(sys, p1 + half * u1, p2 + half * u2, x1, x2, &k3a, &k3b);
    double y1 = v1 + h * k3a, y2 = v2 + h * k3b;
    accelerate(sys, p1 + h * x1, p2 + h * x2, y1, y2, &acc1, &acc2);
    double n1 = p1 + sixth * (v1 + 2 * u1 + 2 * x1 + y1);
    double n2 = p2 + sixth * (v2 + 2 * u2 + 2 * x2 + y2);
    double m1 = v1 + sixth * (k1a + 2 * k2a + 2 * k3a + acc1);
    double m2 = v2 + sixth * (k1b + 2 * k2b + 2 * k3b + acc2);
    if (n1 - n1 == 0 && n2 - n2 == 0 && m1 - m1 == 0 && m2 - m2 == 0) {
      ens->a1[i] = n1; ens->a2[i] = n2; ens->w1[i] = m1; ens->w2[i] = m2;
    } else {
      ens->a1[i] = 0; ens->a2[i] = 0; ens->w1[i] = 0; ens->w2[i] = 0;
    }
  }
}

static double max_step(const System *sys) { return MAX_STEP * fmin(1, sys->m1 / sys->m2); }
static int substeps(const System *sys, double dt) {
  double n = ceil(dt / max_step(sys) - 1e-9);
  return n < 1 ? 1 : (int)n;
}

static double divergence(const Ensemble *ens) {
  int n = ens->count;
  if (n < 2) return 0;
  double mean = 0;
  for (int i = 0; i < n; i++) mean += ens->a2[i];
  mean /= n;
  double sum = 0;
  for (int i = 0; i < n; i++) {
    double d = ens->a2[i] - mean;
    sum += d * d;
  }
  return sqrt(sum / n);
}

static void release_of(uint32_t seed, int cycle, double angle1, double angle2, double *t1, double *t2) {
  Rng rng;
  rng_init(&rng, ss_hash32(seed ^ ((uint32_t)(cycle + 1) * 0x9e3779b1u)));
  double side = rng_next(&rng) < 0.5 ? -1 : 1;
  double j1 = rng_range(&rng, -RELEASE_JITTER_1, RELEASE_JITTER_1);
  double j2 = rng_range(&rng, -RELEASE_JITTER_2, RELEASE_JITTER_2);
  *t1 = side * (angle1 + j1) * DEG;
  *t2 = side * (angle2 + j2) * DEG;
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
typedef struct {
  const ArtCtx *ctx;
  System sys;
  Ensemble ens;
  double *px, *py;
  int cycle, cycleFrame, apartFrame;
  double energy0;
  ReachBox box;
  /* exposure */
  float *light, *hue;
  double gain;
  int bufW, bufH;
  double pivotX, pivotY, reach;
  int boxX, boxY, boxW, boxH;
  /* development */
  C2D *g, *film, *mips[NHALO];
  uint32_t *haloPixels;
  float *haloSum;
  int haloW, haloH;
  float spill[TONES];
  uint32_t haloInk;
  uint32_t *pixels;
  const Palette *pal;
  uint32_t *lut;
  int lutHues;
  float dither[DITHER_SIZE * DITHER_SIZE];
  C2DColor glint, rodStyle;
} State;

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

static uint32_t pack(double r, double g, double b, double a) {
  uint32_t R = (uint32_t)jround(fmin(1, fmax(0, r)) * 255);
  uint32_t G = (uint32_t)jround(fmin(1, fmax(0, g)) * 255);
  uint32_t B = (uint32_t)jround(fmin(1, fmax(0, b)) * 255);
  uint32_t A = (uint32_t)jround(fmin(1, fmax(0, a)) * 255);
  return (A << 24) | (B << 16) | (G << 8) | R; /* little-endian RGBA bytes */
}

static C2DColor css(const float *c) {
  return c2d_rgba8((int)jround(c[0] * 255), (int)jround(c[1] * 255), (int)jround(c[2] * 255), 1);
}

static void frame_of(const State *s, double width, double height, double *cx, double *cy, double *R) {
  double spanX = 2 * fmax(MIN_SPAN, s->box.halfWidth);
  double spanY = fmax(2 * MIN_SPAN, s->box.bottom - s->box.top);
  *R = P_num(&s->ctx->params, "scale") * fmin(width / spanX, height / spanY);
  *cx = width / 2;
  *cy = height / 2 - 0.5 * (s->box.top + s->box.bottom) * *R;
}

static void allocate(State *s, int keep) {
  const ArtCtx *ctx = s->ctx;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int pixelWidth = ctx->w, pixelHeight = ctx->h;
  double cx, cy, R;
  frame_of(s, width, height, &cx, &cy, &R);
  const int margin = 4;
  double halfWidth = s->box.halfWidth, top = s->box.top, bottom = s->box.bottom;
  int x0 = (int)fmax(0, floor((cx - halfWidth * R) * dpr) - margin);
  int y0 = (int)fmax(0, floor((cy + top * R) * dpr) - margin);
  int x1 = (int)fmin(pixelWidth, ceil((cx + halfWidth * R) * dpr) + margin);
  int y1 = (int)fmin(pixelHeight, ceil((cy + bottom * R) * dpr) + margin);
  int boxW = x1 - x0 > 2 ? x1 - x0 : 2;
  int boxH = y1 - y0 > 2 ? y1 - y0 : 2;
  static const double BUFFER_PIXELS[3] = {550000, 1000000, 1600000};
  double sc = fmin(1, sqrt(BUFFER_PIXELS[ctx->quality] / ((double)boxW * boxH)));
  int bufW = (int)fmax(2, jround(boxW * sc));
  int bufH = (int)fmax(2, jround(boxH * sc));
  double kx = (double)bufW / boxW, ky = (double)bufH / boxH;
  double pivotX = (cx * dpr - x0) * kx;
  double pivotY = (cy * dpr - y0) * ky;
  double reach = R * dpr * fmin(kx, ky);

  if (keep && s->light && bufW == s->bufW && bufH == s->bufH && x0 == s->boxX && y0 == s->boxY &&
      boxW == s->boxW && boxH == s->boxH && pivotX == s->pivotX && pivotY == s->pivotY && reach == s->reach)
    return;

  float *light = calloc((size_t)bufW * bufH, sizeof(float));
  float *hue = calloc((size_t)bufW * bufH, sizeof(float));
  if (keep && s->light && s->bufW > 1) {
    double ratio = reach / s->reach;
    for (int y = 0; y < bufH; y++) {
      double sy = jround(s->pivotY + ((y - pivotY) / reach) * s->reach);
      if (sy < 0 || sy >= s->bufH) continue;
      for (int x = 0; x < bufW; x++) {
        double sx = jround(s->pivotX + ((x - pivotX) / reach) * s->reach);
        if (sx < 0 || sx >= s->bufW) continue;
        size_t from = (size_t)sy * s->bufW + (size_t)sx;
        light[(size_t)y * bufW + x] = (float)(s->light[from] * ratio);
        hue[(size_t)y * bufW + x] = (float)(s->hue[from] * ratio);
      }
    }
  }
  free(s->light);
  free(s->hue);
  s->light = light;
  s->hue = hue;
  s->bufW = bufW;
  s->bufH = bufH;
  s->pivotX = pivotX;
  s->pivotY = pivotY;
  s->reach = reach;
  s->boxX = x0;
  s->boxY = y0;
  s->boxW = boxW;
  s->boxH = boxH;

  c2d_resize(s->film, bufW, bufH);
  free(s->pixels);
  s->pixels = calloc((size_t)bufW * bufH, sizeof(uint32_t));
  int w = (bufW + HALO_CELL - 1) / HALO_CELL, h = (bufH + HALO_CELL - 1) / HALO_CELL;
  s->haloW = w;
  s->haloH = h;
  free(s->haloSum);
  s->haloSum = calloc((size_t)w * h, sizeof(float));
  for (int i = 0; i < NHALO; i++) {
    c2d_resize(s->mips[i], w, h);
    w = w >> 1 > 1 ? w >> 1 : 1;
    h = h >> 1 > 1 ? h >> 1 : 1;
  }
  free(s->haloPixels);
  s->haloPixels = calloc((size_t)s->haloW * s->haloH, sizeof(uint32_t));
}

static void locate(State *s) {
  for (int i = 0; i < s->ens.count; i++) {
    s->px[i] = s->sys.l1 * psin(s->ens.a1[i]) + s->sys.l2 * psin(s->ens.a2[i]);
    s->py[i] = s->sys.l1 * pcos(s->ens.a1[i]) + s->sys.l2 * pcos(s->ens.a2[i]);
  }
}

static void let_go(State *s) {
  const Params *p = &s->ctx->params;
  s->sys = system_of(P_num(p, "ratio"), P_num(p, "mass"));
  double t1, t2;
  release_of(s->ctx->seed, s->cycle, P_num(p, "angle"), P_num(p, "angle2"), &t1, &t2);
  ens_release(&s->ens, t1, t2, P_num(p, "spread") * DEG);
  int mid = s->ens.count >> 1;
  s->energy0 = energy(&s->sys, s->ens.a1[mid], s->ens.a2[mid], 0, 0);
  s->box = reach_box(&s->sys, s->energy0);
  s->cycleFrame = 0;
  s->apartFrame = -1;
  s->gain = 1;
  allocate(s, 0);
  locate(s);
}

static void apply_palette(State *s) {
  const Params *p = &s->ctx->params;
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->pal = pal;
  int exposure = P_is(p, "color", "exposure");
  int hues = exposure ? 1 : HUES;
  free(s->lut);
  s->lut = calloc((size_t)hues * TONES, sizeof(uint32_t));
  enum { RAMP = 256 };
  static float ramp[RAMP][3];
  for (int i = 0; i < RAMP; i++) ss_sample_ramp(pal->stops, pal->nstops, (double)i / (RAMP - 1), ramp[i]);
  for (int ui = 0; ui < hues; ui++) {
    double u = hues > 1 ? (double)ui / (hues - 1) : 0;
    for (int q = 0; q < TONES; q++) {
      double lum = pow((double)q / (TONES - 1), 2 * FILM_GAMMA);
      double position, cover;
      if (exposure) {
        position = lum;
        cover = fmin(1, lum / 0.2);
      } else {
        double crowd = fmax(0, (lum - 0.55) / 0.45);
        double own = 0.08 + 0.8 * u;
        position = own + (1 - own) * crowd * crowd;
        cover = pow(fmin(1, lum / 0.42), 0.85);
      }
      if (ui == 0) {
        double over = fmax(0, (lum - HALO_FROM) / (1 - HALO_FROM));
        s->spill[q] = (float)(over * over);
      }
      int ri = (int)fmin(RAMP - 1, jround(position * (RAMP - 1)));
      const float *c = ramp[ri];
      s->lut[ui * TONES + q] = pack(c[0], c[1], c[2], cover);
    }
  }
  s->lutHues = hues;
  float tip[3], halo[3], rod[3];
  ss_hex(pal->stops[pal->nstops - 1], tip);
  s->glint = css(tip);
  ss_sample_ramp(pal->stops, pal->nstops, 0.8, halo);
  s->haloInk = pack(halo[0], halo[1], halo[2], 0) & 0xffffffu;
  ss_sample_ramp(pal->stops, pal->nstops, pal->dark ? 0.55 : 0.7, rod);
  s->rodStyle = css(rod);
}

static void build_dither(State *s) {
  uint32_t h = 0x9e3779b9u;
  for (int i = 0; i < DITHER_SIZE * DITHER_SIZE; i++) {
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12)) * 0x297a2d39u;
    h ^= h >> 15;
    s->dither[i] = (float)((h / 4294967296.0 - 0.5) * 2 * DITHER_AMPLITUDE);
    h = h + 0x9e3779b9u;
  }
}

static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  s->film = c2d_new(1, 1);
  for (int i = 0; i < NHALO; i++) s->mips[i] = c2d_new(1, 1);
  build_dither(s);
  apply_palette(s);
  /* reset() */
  int count = (int)jround(P_num(&ctx->params, "count"));
  if (count < 1) count = 1;
  ens_alloc(&s->ens, count);
  s->px = calloc((size_t)count, sizeof(double));
  s->py = calloc((size_t)count, sizeof(double));
  s->cycle = 0;
  let_go(s);
}

static int life_frames(const State *s, double dt) {
  const Params *p = &s->ctx->params;
  int longest = (int)fmax(1, jround(P_num(p, "cycle") / dt));
  if (s->apartFrame < 0) return longest;
  int lin = s->apartFrame + (int)jround(P_num(p, "linger") / dt);
  return longest < lin ? longest : lin;
}

static void renormalise(State *s) {
  double k = 1 / s->gain;
  size_t n = (size_t)s->bufW * s->bufH;
  for (size_t i = 0; i < n; i++) {
    double v = s->light[i] * k;
    if (v < 1e-5) {
      s->light[i] = 0;
      s->hue[i] = 0;
    } else {
      s->light[i] = (float)v;
      s->hue[i] = (float)(s->hue[i] * k);
    }
  }
  s->gain = 1;
}

static void expose(State *s, double h) {
  const Params *p = &s->ctx->params;
  const Ensemble *e = &s->ens;
  double l1 = s->sys.l1, l2 = s->sys.l2;
  int thread = P_is(p, "color", "thread");
  int tinted = !P_is(p, "color", "exposure");
  int count = e->count, bufW = s->bufW, bufH = s->bufH;
  double unit = s->gain * sqrt(REFERENCE_COUNT / count);
  int maxX = bufW - 1, maxY = bufH - 1;
  float *light = s->light, *hue = s->hue;
  for (int i = 0; i < count; i++) {
    double nx = l1 * psin(e->a1[i]) + l2 * psin(e->a2[i]);
    double ny = l1 * pcos(e->a1[i]) + l2 * pcos(e->a2[i]);
    double ox = s->px[i], oy = s->py[i];
    s->px[i] = nx;
    s->py[i] = ny;
    double dx = (nx - ox) * s->reach, dy = (ny - oy) * s->reach;
    double length = sqrt(dx * dx + dy * dy);
    if (length == 0) continue;
    double speed = length / (s->reach * h);
    double samples = ceil(length / SAMPLE_SPACING);
    double w = (unit * length) / (samples * (1 + speed / HALF_LIGHT_SPEED));
    double u = thread ? (count > 1 ? (double)i / (count - 1) : 0.5) : speed / (speed + 2.2);
    double wu = w * u;
    double x0 = s->pivotX + ox * s->reach, y0 = s->pivotY + oy * s->reach;
    double sx = dx / samples, sy = dy / samples;
    for (int k = 0; k < (int)samples; k++) {
      double x = x0 + sx * (k + 0.5), y = y0 + sy * (k + 0.5);
      double fx0 = floor(x), fy0 = floor(y);
      if (fx0 < 0 || fy0 < 0 || fx0 >= maxX || fy0 >= maxY) continue;
      int ix = (int)fx0, iy = (int)fy0;
      double fx = x - ix, fy = y - iy;
      size_t j = (size_t)iy * bufW + ix;
      double w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
      light[j] += w * w00;
      light[j + 1] += w * w10;
      light[j + bufW] += w * w01;
      light[j + bufW + 1] += w * w11;
      if (tinted) {
        hue[j] += wu * w00;
        hue[j + 1] += wu * w10;
        hue[j + bufW] += wu * w01;
        hue[j + bufW + 1] += wu * w11;
      }
    }
  }
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  const Params *p = &s->ctx->params;
  if (s->cycleFrame >= life_frames(s, f->dt)) {
    s->cycle++;
    let_go(s);
  }
  s->gain *= pow(2, f->dt / P_num(p, "exposure"));
  if (s->gain > RENORMALISE_ABOVE) renormalise(s);
  double dt = f->dt * sqrt(GRAVITY / P_num(p, "length"));
  int n = substeps(&s->sys, dt);
  double h = dt / n;
  for (int k = 0; k < n; k++) {
    ens_step(&s->sys, &s->ens, h);
    expose(s, h);
  }
  s->cycleFrame++;
  if (s->apartFrame < 0 && divergence(&s->ens) > APART) s->apartFrame = s->cycleFrame;
}

static int halo_on(const State *s) { return s->pal->dark && s->ctx->quality != Q_LOW; }

static void develop(State *s, double envelope) {
  const Params *p = &s->ctx->params;
  int bufW = s->bufW, bufH = s->bufH;
  double scale = (TONES - 1) * sqrt((P_num(p, "gain") * envelope) / (s->gain * WHITE_POINT));
  const double top = TONES - 1;
  const int mask = DITHER_SIZE - 1;
  int tinted = s->lutHues > 1;
  const double hueTop = HUES - 0.001;
  int halo = halo_on(s);
  if (halo) memset(s->haloSum, 0, sizeof(float) * (size_t)s->haloW * s->haloH);
  const int shift = 2;
  for (int y = 0; y < bufH; y++) {
    size_t row = (size_t)y * bufW;
    int noise = (y & mask) * DITHER_SIZE;
    size_t haloRow = (size_t)(y >> shift) * s->haloW;
    for (int x = 0; x < bufW; x++) {
      size_t j = row + x;
      double a = s->light[j];
      if (a <= 0) {
        s->pixels[j] = 0;
        continue;
      }
      double q = sqrt(a) * scale + s->dither[noise + (x & mask)];
      if (q > top) q = top;
      else if (q < 0) q = 0;
      int qi = (int)q;
      if (halo) s->haloSum[haloRow + (x >> shift)] += s->spill[qi];
      if (tinted) {
        double u = (s->hue[j] / a) * HUES;
        if (u > hueTop) u = hueTop;
        s->pixels[j] = s->lut[((int)u << TONE_BITS) | qi];
      } else {
        s->pixels[j] = s->lut[qi];
      }
    }
  }
}

static void draw_halo(State *s) {
  C2D *g = s->g;
  double norm = 255.0 / (HALO_CELL * HALO_CELL);
  size_t n = (size_t)s->haloW * s->haloH;
  for (size_t i = 0; i < n; i++) {
    uint32_t a = (uint32_t)fmin(255, jround(s->haloSum[i] * norm));
    s->haloPixels[i] = a == 0 ? 0 : ((a << 24) | s->haloInk);
  }
  c2d_put_image_data(s->mips[0], (const uint8_t *)s->haloPixels, s->haloW, s->haloH, 0, 0);
  for (int i = 1; i < NHALO; i++) {
    C2D *m = s->mips[i];
    c2d_clear_rect(m, 0, 0, c2d_width(m), c2d_height(m));
    c2d_image_smoothing(m, 1);
    c2d_draw_image_scaled(m, s->mips[i - 1], 0, 0, c2d_width(m), c2d_height(m));
  }
  double w = ((double)s->haloW * HALO_CELL * s->boxW) / s->bufW;
  double h = ((double)s->haloH * HALO_CELL * s->boxH) / s->bufH;
  c2d_composite(g, C2D_LIGHTER);
  for (int i = 0; i < NHALO; i++) {
    c2d_global_alpha(g, HALO[i]);
    c2d_draw_image_scaled(g, s->mips[i], s->boxX, s->boxY, w, h);
  }
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
}

static void draw_bodies(State *s, double width, double height, double dpr, double envelope) {
  C2D *g = s->g;
  const Params *p = &s->ctx->params;
  const Ensemble *e = &s->ens;
  int count = e->count;
  double l1 = s->sys.l1;
  double cx, cy, R;
  frame_of(s, width, height, &cx, &cy, &R);
  if (envelope <= 0) return;

  c2d_save(g);
  c2d_composite(g, s->pal->dark ? C2D_LIGHTER : C2D_SOURCE_OVER);
  double rods = P_num(p, "rods");
  if (rods > 0) {
    int shown = count < MAX_RODS ? count : MAX_RODS;
    c2d_stroke_color(g, s->rodStyle);
    c2d_line_width(g, fmax(0.75, 1 / dpr));
    c2d_line_join(g, C2D_ROUND_JOIN);
    c2d_global_alpha(g, fmin(1, (rods * envelope * (s->pal->dark ? 2.2 : 3)) / sqrt(shown)));
    for (int k = 0; k < shown; k++) {
      int i = shown > 1 ? (int)jround((double)k * (count - 1) / (shown - 1)) : 0;
      double ex = cx + l1 * psin(e->a1[i]) * R;
      double ey = cy + l1 * pcos(e->a1[i]) * R;
      c2d_begin_path(g);
      c2d_move_to(g, cx, cy);
      c2d_line_to(g, ex, ey);
      c2d_line_to(g, cx + s->px[i] * R, cy + s->py[i] * R);
      c2d_stroke(g);
    }
  }
  double r = fmax(0.7, fmin(1.5, R / 380));
  c2d_global_alpha(g, (s->pal->dark ? 0.6 : 0.8) * envelope);
  c2d_fill_color(g, s->glint);
  c2d_begin_path(g);
  for (int i = 0; i < count; i++) {
    double x = cx + s->px[i] * R, y = cy + s->py[i] * R;
    if (x < -4 || y < -4 || x > width + 4 || y > height + 4) continue;
    c2d_move_to(g, x + r, y);
    c2d_arc(g, x, y, r, 0, TAU_, 0);
  }
  c2d_fill(g);
  c2d_restore(g);
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  C2D *g = s->g;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;

  double left = (life_frames(s, f->dt) - s->cycleFrame) * f->dt;
  double t = fmin(1, fmax(0, left / FADE_SECONDS));
  double envelope = t * t * (3 - 2 * t);

  develop(s, envelope);
  c2d_put_image_data(s->film, (const uint8_t *)s->pixels, s->bufW, s->bufH, 0, 0);

  c2d_save(g);
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_fill_css(g, s->pal->background);
  c2d_fill_rect(g, 0, 0, ctx->w, ctx->h);
  c2d_image_smoothing(g, 1);
  c2d_image_smoothing_quality(g, C2D_SMOOTH_HIGH);
  c2d_draw_image_scaled(g, s->film, s->boxX, s->boxY, s->boxW, s->boxH);
  if (halo_on(s)) draw_halo(s);
  c2d_restore(g);

  draw_bodies(s, width, height, dpr, envelope);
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
  for (int i = 0; i < NHALO; i++) c2d_free(s->mips[i]);
  c2d_free(s->g);
  free(s->ens.a1); free(s->ens.a2); free(s->ens.w1); free(s->ens.w2);
  free(s->px); free(s->py);
  free(s->light); free(s->hue);
  free(s->pixels); free(s->haloPixels); free(s->haloSum);
  free(s->lut);
}

const ArtDesc ART = {
    .id = "010",
    .slug = "unpredictable-motion",
    .title = "Unpredictable Motion",
    .title_ko = "예측할 수 없는 운동",
    .statement =
        "A pendulum is the emblem of predictability: Galileo timed one against his pulse, and clocks were built "
        "on it for three centuries. Hang a second pendulum from the first and the emblem fails. Nothing has "
        "been added but a hinge. The equations are still short, still exact, still without any chance in them, "
        "and yet the motion cannot be forecast, because any difference in where it starts, however small, is "
        "multiplied tenfold every few seconds. This work lets four hundred such pendulums go from positions a "
        "thousandth of a degree apart — closer than any hand could set them — and records only their light. "
        "For a quarter of a minute they are one pendulum and draw one line. Then the line has width; then it "
        "is a sheet, folding; then there are four hundred lines and no two agree. Nothing went wrong in "
        "between. That is what the same law does with almost the same beginning.",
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
