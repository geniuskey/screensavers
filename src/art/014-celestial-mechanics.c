/*
 * 014 Celestial Mechanics — port of gallery/src/artworks/014-celestial-mechanics (v1.0.0).
 * Renderer: Canvas 2D (core/c2d). The mechanics (nbody.ts) are 64-bit and use
 * only + − × ÷ and sqrt, as in the original, so a seed gives the same sky.
 * The plate is a float light buffer developed on the CPU and put into a canvas.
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

/* nbody.ts */
#define LIGHTEST (1.0 / 16)
#define MOON_MASS_0 0.04
#define MOON_MASS_1 0.2
#define MOON_ORBIT_0 0.24
#define MOON_ORBIT_1 0.36
#define MOON_ECC 0.5
#define SPACING_JITTER 0.18
#define MAX_SPAN 30.0
#define SOFTENING 0.03
#define MAX_PLANETS 8
#define MAX_MOONS 4
#define MAXB (1 + MAX_PLANETS + MAX_MOONS)
#define STEPS_PER_ORBIT 200.0
#define MAX_SUBSTEPS 64
#define W1 1.3512071919596578
#define W0 -1.7024143839193155
enum { STAR = 0, PLANET = 1, MOON = 2 };

/* artwork.ts */
#define SAMPLE_SPACING 0.5
#define HALF_LIGHT_SPEED 1.5
#define STAR_LIGHT 0.9
#define PLANET_LIGHT 1.0
#define MOON_LIGHT 0.55
#define FAINTEST 0.6
#define STAR_WIDTH 0.55
#define WHITE_POINT 6.0
#define PLATE_GAMMA 0.45
#define TONES 2048
#define TONE_BITS 11
#define HUES 32
#define RENORMALISE_ABOVE 4096.0
#define FADE_IN 2.5
#define FADE_OUT 5.0
#define PREROLL_HALF_LIVES 2.5
#define PREROLL_MAX 150.0
#define ENERGY_TOLERANCE 1e-3
#define ESCAPE 1.7
#define OFFSET 0.035
#define FIT 0.93
#define FILL 0.4
#define MAX_FILL 1.7
#define DITHER_SIZE 64
#define DITHER_AMPLITUDE 6.0
#define HALO_CELL 4
#define HALO_FROM 0.4
#define NHALO 3
static const double HALO[NHALO] = {0.16, 0.14, 0.12};
#define WASH_SIZE 320
#define WASH_DEPTH 0.2
#define WASH_LIFT 0.08
#define VIGNETTE 0.26
#define GRAIN_SIZE 128

static const ParamDef PARAMS[] = {
    {"planets", P_NUM, 5},          {"mass", P_NUM, 0.003},       {"ecc", P_NUM, 0.12},
    {"moons", P_NUM, 3},            {"spacing", P_NUM, 4},        {"from", P_STR, 0, "planet"},
    {"home", P_NUM, 2},             {"year", P_NUM, 12},          {"exposure", P_NUM, 75},
    {"cycle", P_NUM, 180},          {"color", P_STR, 0, "light"}, {"palette", P_STR, 0, "cyanotype"},
    {"gain", P_NUM, 1},             {"scale", P_NUM, 1},
};

static const RefDef REFS[] = {
    {168717, ""},
    {168717, "from=star mass=0.01 moons=4 planets=4 scale=1.1"},
    {602214, "mass=0.01 moons=4 planets=4 home=1"},
    {314159, "palette=ink planets=6 home=3"},
    {141421, "palette=prism color=body planets=7 home=4 moons=2"},
    {577215, "exposure=300 year=6 palette=gilt moons=0 mass=0.0003 planets=4"},
};

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

/* ─────────────────────────────── nbody.ts ─────────────────────────────── */
typedef struct {
  int count;
  double m[MAXB], x[MAXB], y[MAXB], vx[MAXB], vy[MAXB], ax[MAXB], ay[MAXB];
  double eps2;
} Bodies;

static void accelerations(Bodies *b) {
  int count = b->count;
  for (int i = 0; i < count; i++) {
    b->ax[i] = 0;
    b->ay[i] = 0;
  }
  for (int i = 0; i < count; i++) {
    double xi = b->x[i], yi = b->y[i], mi = b->m[i];
    for (int j = i + 1; j < count; j++) {
      double dx = b->x[j] - xi;
      double dy = b->y[j] - yi;
      double r2 = dx * dx + dy * dy + b->eps2;
      double inv = 1 / (r2 * sqrt(r2));
      double fx = dx * inv, fy = dy * inv;
      b->ax[i] += b->m[j] * fx;
      b->ay[i] += b->m[j] * fy;
      b->ax[j] -= mi * fx;
      b->ay[j] -= mi * fy;
    }
  }
}

static void drift(Bodies *b, double h) {
  for (int i = 0; i < b->count; i++) {
    b->x[i] += h * b->vx[i];
    b->y[i] += h * b->vy[i];
  }
}

static void kick(Bodies *b, double h) {
  accelerations(b);
  for (int i = 0; i < b->count; i++) {
    b->vx[i] += h * b->ax[i];
    b->vy[i] += h * b->ay[i];
  }
}

static void nb_step(Bodies *b, double h) {
  double c1 = 0.5 * W1 * h;
  double c2 = 0.5 * (W0 + W1) * h;
  drift(b, c1);
  kick(b, W1 * h);
  drift(b, c2);
  kick(b, W0 * h);
  drift(b, c2);
  kick(b, W1 * h);
  drift(b, c1);
}

static double energy(const Bodies *b) {
  double e = 0;
  for (int i = 0; i < b->count; i++) {
    e += 0.5 * b->m[i] * (b->vx[i] * b->vx[i] + b->vy[i] * b->vy[i]);
    for (int j = i + 1; j < b->count; j++) {
      double dx = b->x[j] - b->x[i], dy = b->y[j] - b->y[i];
      e -= (b->m[i] * b->m[j]) / sqrt(dx * dx + dy * dy + b->eps2);
    }
  }
  return e;
}

static void to_barycentre(Bodies *b) {
  double sx = 0, sy = 0, px = 0, py = 0, sm = 0;
  for (int i = 0; i < b->count; i++) {
    sm += b->m[i];
    sx += b->m[i] * b->x[i];
    sy += b->m[i] * b->y[i];
    px += b->m[i] * b->vx[i];
    py += b->m[i] * b->vy[i];
  }
  double cx = sx / sm, cy = sy / sm;
  double total = 0;
  for (int i = 0; i < b->count; i++) total += b->m[i];
  for (int i = 0; i < b->count; i++) {
    b->x[i] -= cx;
    b->y[i] -= cy;
    b->vx[i] -= px / total;
    b->vy[i] -= py / total;
  }
}

static double reach_of(const Bodies *b) {
  double r2 = 0;
  for (int i = 0; i < b->count; i++) r2 = fmax(r2, b->x[i] * b->x[i] + b->y[i] * b->y[i]);
  return sqrt(r2);
}

static int all_finite(const Bodies *b) {
  for (int i = 0; i < b->count; i++) {
    double v = b->x[i] + b->y[i] + b->vx[i] + b->vy[i];
    if (!(v - v == 0)) return 0;
  }
  return 1;
}

static double kepler_period(double mu, double a) { return TAU_ * a * sqrt(a / mu); }

static void kepler_state(double mu, double a, double e, double cw, double sw, double cf, double sf, double out[4]) {
  double p = a * (1 - e * e);
  double r = p / (1 + e * cf);
  double k = sqrt(mu / p);
  double px = r * cf, py = r * sf;
  double qx = -k * sf, qy = k * (e + cf);
  out[0] = px * cw - py * sw;
  out[1] = px * sw + py * cw;
  out[2] = qx * cw - qy * sw;
  out[3] = qx * sw + qy * cw;
}

static double cbrt_newton(double v) {
  if (!(v > 0)) return 0;
  double x = v > 1 ? v : 1;
  for (int i = 0; i < 96; i++) x = (2 * x + v / (x * x)) / 3;
  return x;
}

static void direction(Rng *rng, double *ox, double *oy) {
  for (;;) {
    double x = 2 * rng_next(rng) - 1;
    double y = 2 * rng_next(rng) - 1;
    double s = x * x + y * y;
    if (s > 1 || s < 1e-4) continue;
    double n = sqrt(s);
    *ox = x / n;
    *oy = y / n;
    return;
  }
}

static double hill(double m, double M) { return cbrt_newton(m / (3 * M)); }

typedef struct { double a, e, period; } Orbit;

typedef struct {
  Bodies bodies;
  uint8_t kind[MAXB];
  int parent[MAXB];
  int planets[MAX_PLANETS];
  int nplanets;
  Orbit orbit[MAXB];
  double extent, fastest, softening;
} Sky;

typedef struct { double planets, mass, ecc, moons, spacing; } SkySettings;

static void create_sky(uint32_t seed, int life, const SkySettings *st, Sky *sky) {
  Rng rng;
  rng_init(&rng, ss_hash32(seed ^ ((uint32_t)(life + 1) * 0x9e3779b1u)));
  int wanted = (int)fmax(2, fmin(MAX_PLANETS, jround(st->planets)));
  int moonsWanted = (int)fmax(0, fmin(MAX_MOONS, jround(st->moons)));
  double ecc = fmax(0, fmin(0.9, st->ecc));

  int heavy = rng_int(&rng, 0, wanted - 1);
  double mass[MAX_PLANETS], eccs[MAX_PLANETS];
  for (int k = 0; k < wanted; k++) {
    double u = rng_next(&rng);
    double f = 1 / (1 + (1 / sqrt(LIGHTEST) - 1) * u);
    mass[k] = st->mass * (k == heavy ? 1 : f * f);
    eccs[k] = ecc * (0.25 + 0.75 * rng_next(&rng));
  }
  /* rank of each planet by mass, heaviest first (ties by index) */
  int order[MAX_PLANETS];
  for (int k = 0; k < wanted; k++) order[k] = k;
  for (int i = 1; i < wanted; i++) {
    int v = order[i], j = i;
    while (j > 0) {
      int w = order[j - 1];
      double d = mass[v] - mass[w];
      if (d > 0 || (d == 0 && v < w)) {
        order[j] = w;
        j--;
      } else {
        break;
      }
    }
    order[j] = v;
  }
  double moonMass[MAX_PLANETS] = {0}, moonOrbit[MAX_PLANETS] = {0}, moonEcc[MAX_PLANETS] = {0};
  for (int k = 0; k < wanted; k++) {
    double u = rng_next(&rng);
    double q = MOON_MASS_0 + (MOON_MASS_1 - MOON_MASS_0) * u * u;
    double f = MOON_ORBIT_0 + (MOON_ORBIT_1 - MOON_ORBIT_0) * rng_next(&rng);
    double e = MOON_ECC * ecc * rng_next(&rng);
    int rank = 0;
    while (order[rank] != k) rank++;
    if (rank < moonsWanted) {
      moonMass[k] = q * mass[k];
      moonOrbit[k] = f;
      moonEcc[k] = e;
    }
  }

  double axis[MAX_PLANETS];
  axis[0] = 1;
  for (int k = 1; k < wanted; k++) {
    double pair = mass[k - 1] + moonMass[k - 1] + mass[k] + moonMass[k];
    double gap = st->spacing * hill(pair, 1) * (1 + SPACING_JITTER * rng_next(&rng));
    axis[k] = (axis[k - 1] * (1 + eccs[k - 1]) * (1 + gap)) / (1 - eccs[k]);
  }
  int kept = wanted;
  while (kept > 2 && axis[kept - 1] * sqrt(axis[kept - 1]) > MAX_SPAN) kept--;

  int count = 1 + kept;
  for (int k = 0; k < kept; k++)
    if (moonMass[k] > 0) count++;
  memset(sky, 0, sizeof *sky);
  Bodies *b = &sky->bodies;
  b->count = count;
  for (int i = 0; i < count; i++) sky->parent[i] = -1;

  b->m[0] = 1;
  sky->kind[0] = STAR;
  int n = 1;
  double inside = 1, extent = 0, fastest = INFINITY, tightest = INFINITY;
#define NOTE(I_, MU_, A_, E_)                                              \
  do {                                                                     \
    double p_ = kepler_period((MU_), (A_));                                \
    sky->orbit[(I_)].a = (A_);                                             \
    sky->orbit[(I_)].e = (E_);                                             \
    sky->orbit[(I_)].period = p_;                                          \
    fastest = fmin(fastest, p_ * (1 - (E_)) * sqrt(1 - (E_)));             \
    tightest = fmin(tightest, (A_) * (1 - (E_)));                          \
  } while (0)

  for (int k = 0; k < kept; k++) {
    double system = mass[k] + moonMass[k];
    double mu = inside + system;
    double cw, sw, cf, sf, rs[4];
    direction(&rng, &cw, &sw);
    direction(&rng, &cf, &sf);
    kepler_state(mu, axis[k], eccs[k], cw, sw, cf, sf, rs);
    double back = system / mu;
    for (int i = 0; i < n; i++) {
      b->x[i] -= back * rs[0];
      b->y[i] -= back * rs[1];
      b->vx[i] -= back * rs[2];
      b->vy[i] -= back * rs[3];
    }
    double fwd = inside / mu;
    int p = n++;
    b->m[p] = mass[k];
    b->x[p] = fwd * rs[0];
    b->y[p] = fwd * rs[1];
    b->vx[p] = fwd * rs[2];
    b->vy[p] = fwd * rs[3];
    sky->kind[p] = PLANET;
    sky->planets[sky->nplanets++] = p;
    NOTE(p, mu, axis[k], eccs[k]);
    double far = axis[k] * (1 + eccs[k]);

    if (moonMass[k] > 0) {
      int q = n++;
      double am = moonOrbit[k] * hill(system, inside) * axis[k] * (1 - eccs[k]);
      double mw, ms, mf, mg, ms4[4];
      direction(&rng, &mw, &ms);
      direction(&rng, &mf, &mg);
      kepler_state(system, am, moonEcc[k], mw, ms, mf, mg, ms4);
      double toMoon = mass[k] / system;
      double toPlanet = moonMass[k] / system;
      b->m[q] = moonMass[k];
      b->x[q] = b->x[p] + toMoon * ms4[0];
      b->y[q] = b->y[p] + toMoon * ms4[1];
      b->vx[q] = b->vx[p] + toMoon * ms4[2];
      b->vy[q] = b->vy[p] + toMoon * ms4[3];
      b->x[p] -= toPlanet * ms4[0];
      b->y[p] -= toPlanet * ms4[1];
      b->vx[p] -= toPlanet * ms4[2];
      b->vy[p] -= toPlanet * ms4[3];
      sky->kind[q] = MOON;
      sky->parent[q] = p;
      NOTE(q, system, am, moonEcc[k]);
      far += am * (1 + moonEcc[k]);
    }
    extent = fmax(extent, far);
    inside = mu;
  }
#undef NOTE
  to_barycentre(b);
  double softening = SOFTENING * tightest;
  b->eps2 = softening * softening;
  accelerations(b);
  sky->extent = extent;
  sky->fastest = fastest;
  sky->softening = softening;
}

static void seen_from(const Bodies *b, int home, double *ox, double *oy) {
  double hx = b->x[home], hy = b->y[home];
  for (int i = 0; i < b->count; i++) {
    ox[i] = b->x[i] - hx;
    oy[i] = b->y[i] - hy;
  }
}

static double frame_extent(const Sky *sky, int home) {
  const Orbit *o = &sky->orbit[home];
  return sky->extent + o->a * (1 + o->e);
}

static int substeps(const Sky *sky, double dt) {
  double n = ceil((dt * STEPS_PER_ORBIT) / sky->fastest);
  return (int)fmax(1, fmin(MAX_SUBSTEPS, n));
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
typedef struct {
  const ArtCtx *ctx;
  /* simulation */
  Sky sky;
  int life;
  long lifeFrame, endFrame;
  double energy0;
  int home, clock;
  double extent, offX, offY;
  double px[MAXB], py[MAXB], qx[MAXB], qy[MAXB], lastX[MAXB], lastY[MAXB];
  double weight[MAXB], tint[MAXB];
  /* plate */
  float *light, *hue;
  double gain;
  int bufW, bufH;
  double cx, cy, unit;
  /* development */
  C2D *g, *film, *wash, *grain, *mips[NHALO];
  C2DPaint grainPattern;
  int have_image, have_grain;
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
  float glint[3];
} State;

static uint32_t pack(double r, double g, double b, double a) {
  uint32_t R = (uint32_t)jround(fmin(1, fmax(0, r)) * 255);
  uint32_t G = (uint32_t)jround(fmin(1, fmax(0, g)) * 255);
  uint32_t B = (uint32_t)jround(fmin(1, fmax(0, b)) * 255);
  uint32_t A = (uint32_t)jround(fmin(1, fmax(0, a)) * 255);
  return (A << 24) | (B << 16) | (G << 8) | R; /* little-endian RGBA bytes */
}

static C2DColor css(const float *c, double alpha) {
  return c2d_rgba8((int)jround(c[0] * 255), (int)jround(c[1] * 255), (int)jround(c[2] * 255), alpha);
}

static double value_noise(double x, double y, uint32_t salt) {
  double ix = floor(x), iy = floor(y);
  double fx = x - ix, fy = y - iy;
  double ux = fx * fx * (3 - 2 * fx);
  double uy = fy * fy * (3 - 2 * fy);
  uint32_t i0 = (uint32_t)(int32_t)ix, j0 = (uint32_t)(int32_t)iy;
#define AT(I_, J_) (ss_hash32(((I_) * 0x1f123bb5u) ^ ((J_) * 0x5f356495u) ^ salt) / 4294967296.0)
  double a = AT(i0, j0);
  double b = AT(i0 + 1, j0);
  double c = AT(i0, j0 + 1);
  double d = AT(i0 + 1, j0 + 1);
#undef AT
  return a + (b - a) * ux + (c - a) * uy + (a - b - c + d) * ux * uy;
}

static void paint_wash(State *s) {
  const ArtCtx *ctx = s->ctx;
  int pw = ctx->w, ph = ctx->h;
  int w = (int)fmax(2, jround(pw >= ph ? WASH_SIZE : ((double)WASH_SIZE * pw) / ph));
  int h = (int)fmax(2, jround(pw >= ph ? ((double)WASH_SIZE * ph) / pw : WASH_SIZE));
  c2d_resize(s->wash, w, h);
  uint32_t *out = malloc(sizeof(uint32_t) * (size_t)w * h);
  float ground[3], lift[3];
  ss_hex(s->pal->background, ground);
  ss_hex(s->pal->stops[0], lift);
  int dark = s->pal->dark;
  int shrt = w < h ? w : h;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      double u = (double)x / shrt, v = (double)y / shrt;
      double cloud = value_noise(u * 2.3, v * 2.3, 11) * 0.6 + value_noise(u * 5.1, v * 5.1, 23) * 0.4;
      double brush = value_noise(u * 0.9, v * 13, 37) * 0.65 + value_noise(u * 1.7, v * 37, 51) * 0.35;
      double dx = (2.0 * x) / (w - 1) - 1;
      double dy = (2.0 * y) / (h - 1) - 1;
      double edge = fmin(1, 0.5 * (dx * dx + dy * dy));
      double tone = (cloud - 0.5) * 1.2 + (brush - 0.5) * 0.9;
      double up = (dark ? WASH_LIFT : 0) + fmax(0, tone) * WASH_DEPTH * (dark ? 1 : 0.35);
      double down = fmin(1, fmax(0, -tone) * WASH_DEPTH + edge * edge * VIGNETTE * (dark ? 1 : 0.3));
      double r = (ground[0] + (lift[0] - ground[0]) * up) * (1 - down);
      double gg = (ground[1] + (lift[1] - ground[1]) * up) * (1 - down);
      double bb = (ground[2] + (lift[2] - ground[2]) * up) * (1 - down);
      out[y * w + x] = pack(r, gg, bb, 1);
    }
  }
  c2d_put_image_data(s->wash, (const uint8_t *)out, w, h, 0, 0);
  free(out);

  static uint32_t specks[GRAIN_SIZE * GRAIN_SIZE];
  for (uint32_t i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
    double n = ss_hash32(i ^ 0x51ed270bu) / 4294967296.0 - 0.5;
    double m = ss_hash32(i ^ 0x2545f491u) / 4294967296.0;
    double a = fabs(n) * (dark ? 0.085 : 0.06) * (0.4 + 0.6 * m);
    specks[i] = n > 0 ? pack(lift[0], lift[1], lift[2], a) : pack(0, 0, 0, a);
  }
  c2d_resize(s->grain, GRAIN_SIZE, GRAIN_SIZE);
  c2d_put_image_data(s->grain, (const uint8_t *)specks, GRAIN_SIZE, GRAIN_SIZE, 0, 0);
  s->grainPattern = c2d_pattern(s->grain);
  s->have_grain = 1;
}

static void allocate(State *s, int keep) {
  const ArtCtx *ctx = s->ctx;
  int pixelWidth = ctx->w, pixelHeight = ctx->h;
  static const double BUFFER_PIXELS[3] = {550000, 1000000, 1600000};
  double sc = fmin(1, sqrt(BUFFER_PIXELS[ctx->quality] / ((double)pixelWidth * pixelHeight)));
  int bufW = (int)fmax(2, jround(pixelWidth * sc));
  int bufH = (int)fmax(2, jround(pixelHeight * sc));
  double shrt = bufW < bufH ? bufW : bufH;
  double lng = bufW > bufH ? bufW : bufH;
  double fill = fmin(MAX_FILL, pow(lng / shrt, FILL));
  double unit = (P_num(&ctx->params, "scale") * FIT * fill * 0.5 * shrt) / s->extent;
  double cx = 0.5 * bufW + s->offX * shrt;
  double cy = 0.5 * bufH + s->offY * shrt;

  if (keep && s->light && bufW == s->bufW && bufH == s->bufH && cx == s->cx && cy == s->cy && unit == s->unit)
    return;

  float *light = calloc((size_t)bufW * bufH, sizeof(float));
  float *hue = calloc((size_t)bufW * bufH, sizeof(float));
  if (keep && s->light && s->bufW > 1) {
    double ratio = unit / s->unit;
    for (int y = 0; y < bufH; y++) {
      double sy = jround(s->cy + ((y - cy) / unit) * s->unit);
      if (sy < 0 || sy >= s->bufH) continue;
      for (int x = 0; x < bufW; x++) {
        double sx = jround(s->cx + ((x - cx) / unit) * s->unit);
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
  s->cx = cx;
  s->cy = cy;
  s->unit = unit;
  if (bufW == s->bufW && bufH == s->bufH && s->have_image) return;
  s->bufW = bufW;
  s->bufH = bufH;

  c2d_resize(s->film, bufW, bufH);
  free(s->pixels);
  s->pixels = calloc((size_t)bufW * bufH, sizeof(uint32_t));
  s->have_image = 1;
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
  paint_wash(s);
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

/* Simulated time per second: the home planet's year lasts `year` seconds. */
static double tempo(const State *s) { return s->sky.orbit[s->clock].period / P_num(&s->ctx->params, "year"); }

/* Record the path every body travelled during the last step, as seen from the plate. */
static void expose(State *s, double h) {
  const Sky *sky = &s->sky;
  int tinted = P_is(&s->ctx->params, "color", "body");
  int count = sky->bodies.count;
  const Orbit *o = &sky->orbit[s->clock];
  double unit = s->unit, cx = s->cx, cy = s->cy;
  double pace = ((TAU_ * o->a) / o->period) * unit * HALF_LIGHT_SPEED;
  int bufW = s->bufW, bufH = s->bufH;
  int maxX = bufW - 1, maxY = bufH - 1;
  float *light = s->light, *hue = s->hue;

  for (int i = 0; i < count; i++) {
    if (i == s->home) continue;
    double x0 = cx + s->qx[i] * unit;
    double y0 = cy - s->qy[i] * unit;
    double dx = (s->px[i] - s->qx[i]) * unit;
    double dy = -(s->py[i] - s->qy[i]) * unit;
    double length = sqrt(dx * dx + dy * dy);
    if (!(length > 0) || length > 4 * (bufW + bufH)) continue;
    double x1 = x0 + dx, y1 = y0 + dy;
    if ((x0 < -2 && x1 < -2) || (y0 < -2 && y1 < -2) || (x0 > bufW + 2 && x1 > bufW + 2) ||
        (y0 > bufH + 2 && y1 > bufH + 2))
      continue;
    double speed = length / h;
    double samples = ceil(length / SAMPLE_SPACING);
    double w = (s->gain * s->weight[i] * length) / (samples * (1 + speed / pace));
    double wu = w * s->tint[i];
    double sx = dx / samples, sy = dy / samples;
    int lines = sky->kind[i] == STAR ? 3 : 1;
    double nx = (-dy / length) * STAR_WIDTH;
    double ny = (dx / length) * STAR_WIDTH;
    int ns = (int)samples;
    for (int l = 0; l < lines; l++) {
      double shift = l - (lines - 1) / 2.0;
      double ax = x0 + nx * shift, ay = y0 + ny * shift;
      for (int k = 0; k < ns; k++) {
        double x = ax + sx * (k + 0.5), y = ay + sy * (k + 0.5);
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
}

/* One frame of simulated time: step the bodies and record where they went. */
static void advance(State *s, double dt) {
  Sky *sky = &s->sky;
  s->gain *= pow(2, dt / P_num(&s->ctx->params, "exposure"));
  if (s->gain > RENORMALISE_ABOVE) renormalise(s);
  int count = sky->bodies.count;
  memcpy(s->lastX, s->px, sizeof(double) * count);
  memcpy(s->lastY, s->py, sizeof(double) * count);
  double span = dt * tempo(s);
  int n = substeps(sky, span);
  double h = span / n;
  Bodies *b = &sky->bodies;
  for (int k = 0; k < n; k++) {
    nb_step(b, h);
    if (!all_finite(b)) return;
    memcpy(s->qx, s->px, sizeof(double) * count);
    memcpy(s->qy, s->py, sizeof(double) * count);
    seen_from(b, s->home, s->px, s->py);
    expose(s, h);
  }
}

/* Begin the life numbered `s->life`: compose a sky and expose a fresh plate to it. */
static void begin(State *s) {
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  SkySettings st = {P_num(p, "planets"), P_num(p, "mass"), P_num(p, "ecc"), P_num(p, "moons"), P_num(p, "spacing")};
  create_sky(ctx->seed, s->life, &st, &s->sky);
  Sky *sky = &s->sky;
  Bodies *b = &sky->bodies;
  int n = b->count;
  int hi = (int)fmin(jround(P_num(p, "home")), sky->nplanets);
  if (hi < 1) hi = 1;
  s->clock = sky->planets[hi - 1];
  s->home = P_is(p, "from", "star") ? 0 : s->clock;
  s->extent = frame_extent(sky, s->home);
  s->energy0 = energy(b);
  s->lifeFrame = 0;
  s->endFrame = -1;

  Rng rng;
  rng_init(&rng, ss_hash32(ctx->seed ^ ((uint32_t)(s->life + 1) * 0x632be5abu)));
  s->offX = (2 * rng_next(&rng) - 1) * OFFSET;
  s->offY = (2 * rng_next(&rng) - 1) * OFFSET;

  double heaviest = -INFINITY, lightest = INFINITY;
  for (int k = 0; k < sky->nplanets; k++) {
    heaviest = fmax(heaviest, b->m[sky->planets[k]]);
    lightest = fmin(lightest, b->m[sky->planets[k]]);
  }
  for (int i = 0; i < n; i++) {
    if (sky->kind[i] == STAR) {
      s->weight[i] = STAR_LIGHT / 3;
      s->tint[i] = 1;
    } else {
      int pl = sky->kind[i] == MOON ? sky->parent[i] : i;
      int rank = 0;
      while (rank < sky->nplanets && sky->planets[rank] != pl) rank++;
      double share = heaviest > lightest ? (b->m[pl] - lightest) / (heaviest - lightest) : 1;
      s->weight[i] = sky->kind[i] == MOON ? MOON_LIGHT : PLANET_LIGHT * (FAINTEST + (1 - FAINTEST) * share);
      s->tint[i] = sky->nplanets > 1 ? (0.86 * rank) / (sky->nplanets - 1) : 0.4;
    }
  }

  s->gain = 1;
  allocate(s, 0);
  seen_from(b, s->home, s->px, s->py);
  memcpy(s->lastX, s->px, sizeof(double) * n);
  memcpy(s->lastY, s->py, sizeof(double) * n);

  /* The plate has been out for a while already. */
  double dt = ctx->timestep;
  double seconds = fmin(PREROLL_MAX, PREROLL_HALF_LIVES * P_num(p, "exposure"));
  long frames = (long)jround(seconds / dt);
  for (long f = 0; f < frames; f++) advance(s, dt);
}

static void apply_palette(State *s) {
  const Params *p = &s->ctx->params;
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->pal = pal;
  int byBody = P_is(p, "color", "body");
  int hues = byBody ? HUES : 1;
  free(s->lut);
  s->lut = calloc((size_t)hues * TONES, sizeof(uint32_t));
  enum { RAMP = 256 };
  static float ramp[RAMP][3];
  for (int i = 0; i < RAMP; i++) ss_sample_ramp(pal->stops, pal->nstops, (double)i / (RAMP - 1), ramp[i]);
  for (int ui = 0; ui < hues; ui++) {
    double u = hues > 1 ? (double)ui / (hues - 1) : 0;
    for (int q = 0; q < TONES; q++) {
      double lum = pow((double)q / (TONES - 1), 2 * PLATE_GAMMA);
      double position, cover;
      if (!byBody) {
        position = fmin(1, 0.12 + lum / 0.62);
        cover = fmin(1, lum / 0.2);
      } else {
        double crowd = fmax(0, (lum - 0.5) / 0.5);
        position = u + (1 - u) * crowd * crowd;
        cover = pow(fmin(1, lum / 0.45), 0.85);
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
  ss_hex(pal->stops[pal->nstops - 1], s->glint);
  float halo[3];
  ss_sample_ramp(pal->stops, pal->nstops, 0.7, halo);
  s->haloInk = pack(halo[0], halo[1], halo[2], 0) & 0xffffffu;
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
  s->wash = c2d_new(1, 1);
  s->grain = c2d_new(1, 1);
  for (int i = 0; i < NHALO; i++) s->mips[i] = c2d_new(1, 1);
  s->bufW = s->bufH = 1;
  build_dither(s);
  apply_palette(s);
  /* reset() */
  s->life = 0;
  begin(s);
}

/* Length of the present life in frames. */
static long life_frames(const State *s, double dt) {
  const Params *p = &s->ctx->params;
  long longest = (long)fmax(1, jround(P_num(p, "cycle") / dt));
  if (s->endFrame < 0) return longest;
  long out = s->endFrame + (long)jround(FADE_OUT / dt);
  return longest < out ? longest : out;
}

/* Is the sky still together, and still computed to tolerance? */
static int holds(const State *s) {
  const Sky *sky = &s->sky;
  const Bodies *b = &sky->bodies;
  if (!all_finite(b)) return 0;
  if (reach_of(b) > ESCAPE * sky->extent) return 0;
  return fabs(energy(b) - s->energy0) <= ENERGY_TOLERANCE * fabs(s->energy0);
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  if (s->lifeFrame >= life_frames(s, f->dt)) {
    s->life++;
    begin(s);
  }
  advance(s, f->dt);
  s->lifeFrame++;
  if (s->endFrame < 0 && !holds(s)) s->endFrame = s->lifeFrame;
}

static int halo_on(const State *s) { return s->pal->dark && s->ctx->quality != Q_LOW; }

/* Tone-map the light buffer into the film image. */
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
  const int shift = 2; /* log2(HALO_CELL) */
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
        else if (!(u >= 0)) u = 0;
        s->pixels[j] = s->lut[((int)u << TONE_BITS) | qi];
      } else {
        s->pixels[j] = s->lut[qi];
      }
    }
  }
}

/* Light spilled round the brightest lines, as a lens would. */
static void draw_halo(State *s, double width, double height) {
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
  double w = ((double)s->haloW * HALO_CELL * width) / s->bufW;
  double h = ((double)s->haloH * HALO_CELL * height) / s->bufH;
  c2d_composite(g, C2D_LIGHTER);
  for (int i = 0; i < NHALO; i++) {
    c2d_global_alpha(g, HALO[i]);
    c2d_draw_image_scaled(g, s->mips[i], 0, 0, w, h);
  }
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
}

/* The bodies themselves: a point of light where each one is now. */
static void draw_bodies(State *s, double alpha, double envelope, double k) {
  if (envelope <= 0) return;
  C2D *g = s->g;
  const Sky *sky = &s->sky;
  const Bodies *b = &sky->bodies;
  int pixelWidth = s->ctx->w, pixelHeight = s->ctx->h;
  double shrt = pixelWidth < pixelHeight ? pixelWidth : pixelHeight;
  double base = fmax(1.1, shrt / 620);
  int dark = s->pal->dark;
  double heaviest = -INFINITY;
  for (int i = 0; i < sky->nplanets; i++) heaviest = fmax(heaviest, b->m[sky->planets[i]]);

  c2d_composite(g, dark ? C2D_LIGHTER : C2D_SOURCE_OVER);
  for (int i = 0; i < b->count; i++) {
    if (i == s->home) continue;
    double sx = s->lastX[i] + (s->px[i] - s->lastX[i]) * alpha;
    double sy = s->lastY[i] + (s->py[i] - s->lastY[i]) * alpha;
    double x = (s->cx + sx * s->unit) * k;
    double y = (s->cy - sy * s->unit) * k;
    if (!(x > -40 && y > -40 && x < pixelWidth + 40 && y < pixelHeight + 40)) continue;
    int kind = sky->kind[i];
    if (kind == STAR) {
      double r = base * 9;
      C2DPaint gr = c2d_radial_gradient(x, y, 0, x, y, r);
      c2d_add_stop(&gr, 0, css(s->glint, (dark ? 0.55 : 0.5) * envelope));
      c2d_add_stop(&gr, 0.25, css(s->glint, (dark ? 0.2 : 0.22) * envelope));
      c2d_add_stop(&gr, 1, css(s->glint, 0));
      c2d_fill_paint(g, &gr);
      c2d_fill_rect(g, x - r, y - r, 2 * r, 2 * r);
      c2d_fill_color(g, css(s->glint, 0.95 * envelope));
      c2d_begin_path(g);
      c2d_arc(g, x, y, base * 2.1, 0, TAU_, 0);
      c2d_fill(g);
    } else {
      int pl = kind == MOON ? sky->parent[i] : i;
      double size = kind == MOON ? 0.75 : 1.05 + 0.6 * sqrt(b->m[pl] / heaviest);
      c2d_fill_color(g, css(s->glint, (kind == MOON ? 0.7 : 0.9) * envelope));
      c2d_begin_path(g);
      c2d_arc(g, x, y, base * size, 0, TAU_, 0);
      c2d_fill(g);
    }
  }
  c2d_composite(g, C2D_SOURCE_OVER);
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  C2D *g = s->g;
  int pixelWidth = ctx->w, pixelHeight = ctx->h;

  double since = s->lifeFrame * f->dt;
  double left = (life_frames(s, f->dt) - s->lifeFrame) * f->dt;
  double rise = fmin(1, fmax(0, since / FADE_IN));
  double fall = fmin(1, fmax(0, left / FADE_OUT));
  double t = fmin(rise, fall);
  double envelope = t * t * (3 - 2 * t);

  develop(s, envelope);
  c2d_put_image_data(s->film, (const uint8_t *)s->pixels, s->bufW, s->bufH, 0, 0);

  c2d_save(g);
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_image_smoothing(g, 1);
  c2d_image_smoothing_quality(g, C2D_SMOOTH_HIGH);
  c2d_fill_css(g, s->pal->background);
  c2d_fill_rect(g, 0, 0, pixelWidth, pixelHeight);
  if (c2d_width(s->wash) > 1) c2d_draw_image_scaled(g, s->wash, 0, 0, pixelWidth, pixelHeight);
  if (s->have_grain) {
    c2d_fill_paint(g, &s->grainPattern);
    c2d_fill_rect(g, 0, 0, pixelWidth, pixelHeight);
  }
  c2d_draw_image_scaled(g, s->film, 0, 0, pixelWidth, pixelHeight);
  if (halo_on(s)) draw_halo(s, pixelWidth, pixelHeight);
  draw_bodies(s, f->alpha, envelope, (double)pixelWidth / s->bufW);
  c2d_restore(g);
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
  c2d_free(s->wash);
  c2d_free(s->grain);
  for (int i = 0; i < NHALO; i++) c2d_free(s->mips[i]);
  c2d_free(s->g);
  free(s->light);
  free(s->hue);
  free(s->pixels);
  free(s->haloPixels);
  free(s->haloSum);
  free(s->lut);
}

const ArtDesc ART = {
    .id = "014",
    .slug = "celestial-mechanics",
    .title = "Celestial Mechanics",
    .title_ko = "천체의 운행",
    .statement =
        "For most of history the planets were a scandal. The stars turned together, night after night, like one "
        "thing; five lights did not. They crept eastward, slowed, stopped, went back, stopped again and went on, "
        "each to its own measure, and the word for them was wanderers. It took two thousand years of circles "
        "carried on circles to keep account of them, and then one sentence to dissolve the account: every body "
        "pulls on every other, in proportion to their masses and inversely as the square of the distance. Nothing "
        "in that sentence loops. The loops belong to the place they are seen from. This work computes a small sky "
        "from the sentence alone — a star, planets, moons, each one answering all the others at every instant — "
        "and then does what astronomers had to do, and looks at it from one of the planets. The plate remembers "
        "about a minute. What gathers on it is the old scandal, drawn without anyone intending it; move the plate "
        "to the star and it is a few rings.",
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
