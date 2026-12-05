/*
 * 042 The Shell — port of gallery/src/artworks/042-the-shell (v1.0.0).
 * Renderer: three.js in the gallery, rebuilt on ss3d.h.
 *
 * Simulation (shell.ts): Raup's coiling model for the form, the Meinhardt–
 * Klingler reaction–diffusion lip (explicit Euler, double precision) writing
 * a 512×4096 RGBA8 record texture one row at a time.
 *
 * Drawing: the mesh is drawn twice (outer FrontSide, inner BackSide) with a
 * hand-built MeshPhysicalMaterial (three r187 physical chunk path: GGX +
 * multiscatter compensation from three's own 16×16 DFG LUT, Burley clearcoat)
 * patched with the artwork's SHELL_MAP / SHELL_NORMAL / SHELL_OUT. Light:
 * a PMREM of the "room" (ray-cast into a cubemap, then three's spherical
 * blur, GGX VNDF and integration prefilters) plus two directional lights,
 * the key one with PCF shadows (hardware compare, 5 Vogel taps rotated by
 * IGN). Scene → 4× MSAA half-float target → Finish (own shoulder + sRGB).
 */
#include "../core/ss.h"
#include "../core/ss3d.h"

#include <stdlib.h>
#include <string.h>

#ifndef GL_TEXTURE_CUBE_MAP_SEAMLESS
#define GL_TEXTURE_CUBE_MAP_SEAMLESS 0x884F
#endif

#define TAU SS_TAU

/* ───────────────────────────── shell.ts ─────────────────────────────── */

#define RECORD_WIDTH 512
#define RECORD_ROWS 4096
#define CELLS_MIN 16
#define HORMONE_FLOOR 1e-4
#define DECAY_CEILING 0.9
#define FADE_IN 150
#define FADE_OUT 170
#define START 0.55

static uint32_t sh_hash32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}
static double sh_unit(uint32_t seed, uint32_t index) {
  return sh_hash32(sh_hash32(seed ^ 0x9e3779b9u) + index * 0x61c88647u) / 4294967296.0;
}

enum { K_SUBSTRATE, K_INHIBITOR };
typedef struct {
  int kinetics;
  double rho, rho0, mu, da, sigma, nu, db, kappa, rhoC, eta, h0;
} Reaction;

enum { R_STRIPES, R_WAVES, R_ARCHES, R_TENTS };
static const Reaction REGIMES[4] = {
    {K_SUBSTRATE, 0.01, 0.001, 0.01, 0.002, 0.015, 0, 0.4, 0, 0, 0, 0},
    {K_SUBSTRATE, 0.1, 0.005, 0.1, 0.004, 0.012, 0, 0, 1, 0, 0, 0},
    {K_SUBSTRATE, 0.1, 0.0025, 0.1, 0.01, 0.11, 0.002, 0.05, 0.5, 0, 0, 0},
    {K_INHIBITOR, 0.1, 0.0001, 0.1, 0.015, 0.0002, 0.014, 0, 0.25, 0.1, 0.1, 0.1},
};

typedef struct {
  int n;
  double *a, *b, *a2, *b2, *rho, *sigma;
  double c;
  long steps;
  const Reaction *reaction;
} ShLip;

static void lip_init(ShLip *l, const Reaction *r, int n) {
  l->reaction = r;
  l->n = n;
  l->a = calloc((size_t)n * 6, sizeof(double));
  l->b = l->a + n;
  l->a2 = l->b + n;
  l->b2 = l->a2 + n;
  l->rho = l->b2 + n;
  l->sigma = l->rho + n;
  for (int i = 0; i < n; i++) {
    l->rho[i] = r->rho;
    l->sigma[i] = r->sigma;
  }
  l->c = 1;
  l->steps = 0;
}
static void lip_free(ShLip *l) {
  free(l->a);
  l->a = NULL;
}

static void lip_step(ShLip *l) {
  int n = l->n, last = n - 1;
  double *a = l->a, *b = l->b, *a2 = l->a2, *b2 = l->b2, *rho = l->rho, *sigma = l->sigma;
  const Reaction *R = l->reaction;
  double mu = R->mu, nu = R->nu, da = R->da, db = R->db, kappa = R->kappa, rho0 = R->rho0, h0 = R->h0;
  if (R->kinetics == K_SUBSTRATE) {
    for (int i = 0; i < n; i++) {
      double ai = a[i], bi = b[i];
      int lf = i > 0 ? i - 1 : 0, rt = i < last ? i + 1 : last;
      double sq = ai * ai;
      double made = fmin(bi, rho[i] * bi * (sq / (1 + kappa * sq) + rho0));
      a2[i] = ai + made - mu * ai + da * (a[lf] + a[rt] - 2 * ai);
      b2[i] = bi + sigma[i] - made - nu * bi + db * (b[lf] + b[rt] - 2 * bi);
    }
  } else {
    double decay = fmin(DECAY_CEILING, nu / l->c);
    double sum = 0;
    for (int i = 0; i < n; i++) {
      double ai = a[i], bi = b[i];
      int lf = i > 0 ? i - 1 : 0, rt = i < last ? i + 1 : last;
      double sq = ai * ai;
      double au = sq / (1 + kappa * sq);
      a2[i] = ai + (rho[i] / (bi + h0)) * (au + rho0) - mu * ai + da * (a[lf] + a[rt] - 2 * ai);
      b2[i] = bi + sigma[i] + rho[i] * au - decay * bi + db * (b[lf] + b[rt] - 2 * bi);
      sum += ai;
    }
    l->c = fmax(HORMONE_FLOOR, l->c + (R->rhoC * sum) / n - R->eta * l->c);
  }
  for (int i = 0; i < n; i++) {
    a[i] = a2[i] > 0 ? a2[i] : 0;
    b[i] = b2[i] > 0 ? b2[i] : 0;
  }
  l->steps++;
}

typedef struct { double w, d, t, s; } Form;
typedef struct { int periods; double floor_, sharp; } Profile;

typedef struct {
  const char *id;
  Form form;
  double span, maxWhorls;
  int regime, cells, steps, warmup;
  int has_profile;
  Profile profile;
  double lo, hi, lean;
  const char *ground, *pigment, *tint, *inside;
} Species;

static const Species SPECIES[5] = {
    {"olive", {1.42, 0.0, 5.0, 4.4}, 60, 8, R_TENTS, 300, 4096, 1500, 0, {0, 0, 0}, 0.2, 1.0, 0.42,
     "#f3e7d3", "#4f2416", "#cf9a5e", "#f6e9df"},
    {"volute", {1.55, 0.02, 4.6, 3.2}, 60, 8, R_ARCHES, 220, 10000, 600, 1, {6, 0.3, 4}, 0.3, 1.8, 0.4,
     "#f4e7cb", "#4a2313", "#e0b47a", "#f6dcc6"},
    {"waved", {1.6, 0.03, 4.2, 3.2}, 60, 8, R_WAVES, 200, 24000, 900, 1, {4, 0.55, 1}, 0.08, 0.6, 0.4,
     "#f6ecd8", "#8a4a1e", "#ecd2a4", "#f8e3d0"},
    {"banded", {1.5, 0.08, 1.7, 1.15}, 50, 9, R_STRIPES, 150, 20000, 6000, 0, {0, 0, 0}, 1.2, 4.5, 0.35,
     "#f2e9cc", "#3a2418", "#e6cf9a", "#efe2d4"},
    {"nautilus", {3.1, 0.0, 0, 1.2}, 60, 4, R_WAVES, 180, 14000, 900, 1, {1, 0.5, 1}, 0.08, 0.6, 1.25,
     "#f6f1e6", "#9a4a22", "#efe0c4", "#f2ece6"},
};

/* shell.ts srgb(): "#rrggbb" → linear. */
static void sh_srgb(const char *hex, float out[3]) {
  unsigned v = (unsigned)strtoul(hex + 1, NULL, 16);
  unsigned ch[3] = {(v >> 16) & 255, (v >> 8) & 255, v & 255};
  for (int i = 0; i < 3; i++) {
    double x = ch[i] / 255.0;
    out[i] = (float)(x <= 0.04045 ? x / 12.92 : pow((x + 0.055) / 1.055, 2.4));
  }
}

static double tube_radius(double d) { return (1 - d) / (1 + d); }

static void equal_arc_angles(double s, int count, double *out) {
  enum { FINE = 2048 };
  static double cum[FINE + 1];
  double px = -1, py = 0;
  cum[0] = 0;
  for (int i = 1; i <= FINE; i++) {
    double phi = M_PI + (TAU * i) / FINE;
    double x = cos(phi), y = s * sin(phi);
    cum[i] = cum[i - 1] + hypot(x - px, y - py);
    px = x;
    py = y;
  }
  int k = 0;
  for (int j = 0; j <= count; j++) {
    double target = (cum[FINE] * j) / count;
    while (k < FINE - 1 && cum[k + 1] < target) k++;
    double span = cum[k + 1] - cum[k];
    double f = span > 0 ? (target - cum[k]) / span : 0;
    out[j] = M_PI + (TAU * (k + fmin(1, fmax(0, f)))) / FINE;
  }
  out[0] = M_PI;
  out[count] = 3 * M_PI;
}

static void surface_point(const Form *form, double thetaMax, double theta, double phi, double *out, double *normal) {
  double k = log(form->w) / TAU;
  double scale = exp(k * (theta - thetaMax));
  double rho = tube_radius(form->d);
  double cp = cos(phi), sp = sin(phi);
  double gr = 1 + rho * cp;
  double gy = -form->t + form->s * rho * sp;
  double ct = cos(theta), st = sin(theta);
  out[0] = scale * gr * ct;
  out[1] = scale * gy;
  out[2] = scale * gr * st;
  if (normal) {
    double dgr = -rho * sp;
    double dgy = form->s * rho * cp;
    double nr = dgy * gr, ny = -dgr * gr, nt = k * (dgr * gy - dgy * gr);
    double len = sqrt(nr * nr + ny * ny + nt * nt);
    if (len == 0) len = 1;
    nr /= len;
    ny /= len;
    nt /= len;
    normal[0] = nr * ct - nt * st;
    normal[1] = ny;
    normal[2] = nr * st + nt * ct;
  }
}

static void growth_direction(const Form *form, double theta, double phi, double *out) {
  double k = log(form->w) / TAU;
  double rho = tube_radius(form->d);
  double gr = 1 + rho * cos(phi);
  double gy = -form->t + form->s * rho * sin(phi);
  double len = sqrt(k * gr * k * gr + k * gy * k * gy + gr * gr);
  if (len == 0) len = 1;
  double ct = cos(theta), st = sin(theta);
  out[0] = (k * gr * ct - gr * st) / len;
  out[1] = (k * gy) / len;
  out[2] = (k * gr * st + gr * ct) / len;
}

typedef struct { double centre, radius; } Bounds;

static Bounds bounds_of(const Form *form, double thetaMax) {
  static double samples[97 * 64 * 2];
  double p[3];
  double turns = fmin(thetaMax, TAU);
  double yMin = 0, yMax = 0;
  int ns = 0;
  for (int i = 0; i <= 96; i++) {
    double theta = thetaMax - (turns * i) / 96;
    for (int j = 0; j < 64; j++) {
      surface_point(form, thetaMax, theta, (TAU * j) / 64, p, NULL);
      samples[ns++] = hypot(p[0], p[2]);
      samples[ns++] = p[1];
      if (p[1] < yMin) yMin = p[1];
      if (p[1] > yMax) yMax = p[1];
    }
  }
  Bounds b;
  b.centre = (yMin + yMax) / 2;
  b.radius = 0;
  for (int i = 0; i < ns; i += 2) b.radius = fmax(b.radius, hypot(samples[i], samples[i + 1] - b.centre));
  return b;
}

typedef struct {
  int species;      /* -1: series */
  int custom;
  Form form;
  double noise, pace, cells;
} Settings;

typedef struct {
  const Species *species;
  Form form;
  double whorls, thetaMax, startSize;
  Bounds bounds;
  uint32_t seed;
} Individual;

static void series_order(uint32_t seed, int *order) {
  for (int i = 0; i < 5; i++) order[i] = i;
  for (int i = 4; i > 1; i--) {
    int j = 1 + (int)floor(sh_unit(seed ^ 0x51edu, (uint32_t)i) * i);
    int tmp = order[i];
    order[i] = order[j];
    order[j] = tmp;
  }
}

static void individual_of(uint32_t seed, long cycle, const Settings *st, Individual *out) {
  int order[5];
  series_order(seed, order);
  const Species *sp = st->species >= 0 ? &SPECIES[st->species] : &SPECIES[order[((cycle % 5) + 5) % 5]];
  uint32_t own = sh_hash32(seed ^ ((uint32_t)(cycle + 1) * 0x9e3779b1u));
  Form form;
  if (st->custom) form = st->form;
  else {
    double jw = 1 + 0.05 * (2 * sh_unit(own, 1) - 1);
    double jt = 1 + 0.05 * (2 * sh_unit(own, 2) - 1);
    form.w = 1 + (sp->form.w - 1) * jw;
    form.d = sp->form.d;
    form.t = sp->form.t * jt;
    form.s = sp->form.s;
  }
  double n = log(1 / (1 / sp->span)) / log(form.w);
  double whorls = fmax(0.75, fmin(sp->maxWhorls, n));
  out->species = sp;
  out->form = form;
  out->whorls = whorls;
  out->thetaMax = TAU * whorls;
  out->startSize = pow(form.w, -whorls);
  out->bounds = bounds_of(&form, out->thetaMax);
  out->seed = own;
}

static double sigma_profile(const Species *sp, double x, double phase) {
  if (!sp->has_profile) return 1;
  const Profile *p = &sp->profile;
  double crest = pow(0.5 + 0.5 * cos(TAU * (p->periods * x + phase)), p->sharp);
  return p->floor_ + (1 - p->floor_) * crest;
}

static double deposit(double a, double lo, double hi) {
  double t = (a - lo) / (hi - lo);
  return t <= 0 ? 0 : t >= 1 ? 1 : t * t * (3 - 2 * t);
}

static double growth_line(uint32_t seed, int row) {
  double slow = row / 9.0;
  int i = (int)floor(slow);
  double f = slow - i;
  double u = f * f * (3 - 2 * f);
  double wave = sh_unit(seed ^ 0x6c1eu, (uint32_t)i) * (1 - u) + sh_unit(seed ^ 0x6c1eu, (uint32_t)(i + 1)) * u;
  double fine = sh_unit(seed ^ 0x2b7fu, (uint32_t)(row >> 1));
  double pause = sh_unit(seed ^ 0x7a11u, (uint32_t)(row / 3)) < 0.02 ? 0.3 : 0;
  return fmax(0, fmin(1, 0.5 + 0.55 * (wave - 0.5) + 0.2 * (fine - 0.5) - pause));
}

static double catmull(double p0, double p1, double p2, double p3, double t) {
  double t2 = t * t, t3 = t2 * t;
  return 0.5 * (2 * p1 + (p2 - p0) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (3 * p1 - p0 - 3 * p2 + p3) * t3);
}

typedef struct {
  Individual ind;
  ShLip lip;
  uint8_t *pixels;       /* RECORD_WIDTH × RECORD_ROWS × 4, owned by the state */
  int rows, rowsTotal, stepsPerRow, cells;
  double bMax, noise;
  double *sum, *spread;
} Specimen;

static void specimen_free(Specimen *s) {
  lip_free(&s->lip);
  free(s->sum);
  s->sum = s->spread = NULL;
}

static void specimen_init(Specimen *sp, const Individual *ind, const Settings *st, uint8_t *pixels) {
  sp->ind = *ind;
  const Species *species = ind->species;
  uint32_t seed = ind->seed;
  const Reaction *reaction = &REGIMES[species->regime];
  sp->cells = (int)fmax(CELLS_MIN, floor(species->cells * st->cells + 0.5));
  double steps = fmax(64, species->steps * st->pace);
  sp->stepsPerRow = (int)fmax(1, ceil(steps / RECORD_ROWS));
  sp->rowsTotal = (int)fmax(2, fmin(RECORD_ROWS, ceil(steps / sp->stepsPerRow)));
  sp->noise = st->noise / 100;
  sp->rows = 0;
  sp->bMax = 1e-6;
  int n = sp->cells;
  lip_init(&sp->lip, reaction, n);
  sp->pixels = pixels;
  memset(pixels, 0, (size_t)RECORD_WIDTH * RECORD_ROWS * 4);
  sp->sum = calloc((size_t)n * 2, sizeof(double));
  sp->spread = sp->sum + n;
  ShLip *lip = &sp->lip;
  double phase = sh_unit(seed, 11);
  for (int i = 0; i < n; i++) {
    lip->rho[i] = reaction->rho * (1 + sp->noise * (2 * sh_unit(seed, (uint32_t)(100 + i)) - 1));
    lip->sigma[i] = reaction->sigma * sigma_profile(species, (i + 0.5) / n, phase);
  }
  if (reaction->kinetics == K_SUBSTRATE) {
    double start = reaction->kappa > 0 ? 0.1 : 1;
    for (int i = 0; i < n; i++) {
      lip->a[i] = start * (1 + 0.02 * (2 * sh_unit(seed, (uint32_t)(5000 + i)) - 1));
      lip->b[i] = 1;
    }
  } else {
    for (int i = 0; i < n; i++) lip->b[i] = reaction->h0;
    lip->c = 1;
    lip->a[(int)floor(sh_unit(seed, 20) * n)] = 1;
  }
  for (int k = 0; k < species->warmup; k++) lip_step(lip);
}

static double specimen_rows_per_cell(const Specimen *sp) {
  const Form *form = &sp->ind.form;
  double startSize = sp->ind.startSize;
  double rho = tube_radius(form->d);
  double perimeter = TAU * rho * sqrt((1 + form->s * form->s) / 2);
  double k = log(form->w) / TAU;
  double path = (sqrt(1 + k * k * (1 + form->t * form->t)) * (1 - startSize)) / k;
  return perimeter / sp->cells / (path / (sp->rowsTotal - 1));
}

static double specimen_row_at(const Specimen *sp, double theta) {
  double s0 = sp->ind.startSize;
  double size = exp((log(sp->ind.form.w) * (theta - sp->ind.thetaMax)) / TAU);
  return fmax(0, fmin(1, (size - s0) / (1 - s0))) * (sp->rowsTotal - 1);
}

static void specimen_record(Specimen *sp, int row) {
  ShLip *lip = &sp->lip;
  int n = lip->n, end = n - 1;
  double *p = sp->spread, *raw = sp->sum, *b = lip->b;
  for (int i = 0; i < n; i++) {
    int l1 = i > 0 ? i - 1 : 0;
    int l2 = l1 > 0 ? l1 - 1 : 0;
    int r1 = i < end ? i + 1 : end;
    int r2 = r1 < end ? r1 + 1 : end;
    p[i] = (raw[l2] + 4 * raw[l1] + 6 * raw[i] + 4 * raw[r1] + raw[r2]) / 16;
  }
  for (int i = 0; i < n; i++)
    if (b[i] > sp->bMax) sp->bMax = b[i];
  double invB = 1 / sp->bMax;
  uint8_t relief = (uint8_t)floor(255 * growth_line(sp->ind.seed, row) + 0.5);
  uint8_t *out = sp->pixels + (size_t)row * RECORD_WIDTH * 4;
  int last = n - 1;
  double scale = (double)n / RECORD_WIDTH;
  for (int x = 0; x < RECORD_WIDTH; x++) {
    double q = (x + 0.5) * scale - 0.5;
    int i1 = (int)fmax(0, fmin(last, floor(q)));
    double f = fmax(0, fmin(1, q - i1));
    int i0 = i1 > 0 ? i1 - 1 : 0;
    int i2 = i1 < last ? i1 + 1 : last;
    int i3 = i2 < last ? i2 + 1 : last;
    double pv = fmax(0, fmin(1, catmull(p[i0], p[i1], p[i2], p[i3], f)));
    double bv = b[i1] + (b[i2] - b[i1]) * f;
    out[0] = (uint8_t)floor(255 * pv + 0.5);
    out[1] = (uint8_t)floor(255 * fmin(1, bv * invB) + 0.5);
    out[2] = relief;
    out[3] = 255;
    out += 4;
  }
}

static void specimen_grow_to(Specimen *sp, double rows) {
  int target = (int)fmin(sp->rowsTotal, fmax(0, floor(rows)));
  const Species *species = sp->ind.species;
  ShLip *lip = &sp->lip;
  int n = lip->n;
  while (sp->rows < target) {
    memset(sp->sum, 0, (size_t)n * sizeof(double));
    for (int k = 0; k < sp->stepsPerRow; k++) {
      lip_step(lip);
      for (int i = 0; i < n; i++) sp->sum[i] += deposit(lip->a[i], species->lo, species->hi);
    }
    double inv = 1.0 / sp->stepsPerRow;
    for (int i = 0; i < n; i++) sp->sum[i] *= inv;
    specimen_record(sp, sp->rows);
    sp->rows++;
  }
}

typedef struct {
  long cycle;
  double growth;
  int resting;
  double presence;
} Moment;

static double smooth01(double x) {
  double t = x < 0 ? 0 : x > 1 ? 1 : x;
  return t * t * (3 - 2 * t);
}

static Moment moment_at(long n, long grow, long rest) {
  long length = grow + rest;
  long cycle = (long)floor((double)n / length);
  long m = n - cycle * length;
  Moment mo;
  mo.cycle = cycle;
  mo.growth = fmin(1, (double)m / grow);
  double fadeOut = fmin(FADE_OUT, rest / 2.0);
  mo.presence = fmin(smooth01((m + 1) / (double)FADE_IN), smooth01((length - m) / fadeOut));
  mo.resting = m >= grow;
  return mo;
}

static double size_at(const Individual *ind, double growth) {
  return ind->startSize + (1 - ind->startSize) * fmin(1, fmax(0, growth));
}

static double theta_of_size(const Individual *ind, double size) {
  double theta = ind->thetaMax + (TAU * log(size)) / log(ind->form.w);
  return fmax(0, fmin(ind->thetaMax, theta));
}

/* ───────────────────────────── artwork.ts ───────────────────────────── */

#define FOV 24.0
#define FILL 1.0
#define FOLLOW 0.6
#define SWAY_AZ 173.0
#define SWAY_EL 241.0
#define RELIEF 0.9
static const float GROUND[3] = {0.0105f, 0.0088f, 0.0078f};

/* Glazes other than the animal's own: ground, pigment, tint, inside. */
static const char *GLAZES[3][4] = {
    {"#eef0ee", "#17337f", "#cfdcf0", "#eef1f2"},   /* cobalt */
    {"#c9d9c6", "#35594b", "#aecdb9", "#d5e2d2"},   /* celadon */
    {"#ece7dc", "#161412", "#cfc8ba", "#e9e4da"},   /* ink */
};

/* three r187 DFG LUT (src/renderers/shaders/DFGLUTData.js): 16×16 RG16F. */
static const uint16_t DFG_LUT[16 * 16 * 2] = {
    0x30b5, 0x3ad1, 0x314c, 0x3a4d, 0x33d2, 0x391c, 0x35ef, 0x3828, 0x37f3, 0x36a6, 0x38d1, 0x3539, 0x3979, 0x3410, 0x39f8, 0x3252,
    0x3a53, 0x30f0, 0x3a94, 0x2fc9, 0x3abf, 0x2e35, 0x3ada, 0x2d05, 0x3ae8, 0x2c1f, 0x3aed, 0x2ae0, 0x3aea, 0x29d1, 0x3ae1, 0x28ff,
    0x3638, 0x38e4, 0x364a, 0x38ce, 0x3699, 0x385e, 0x374e, 0x372c, 0x3839, 0x35a4, 0x38dc, 0x3462, 0x396e, 0x32c4, 0x39de, 0x3134,
    0x3a2b, 0x3003, 0x3a59, 0x2e3a, 0x3a6d, 0x2ce1, 0x3a6e, 0x2bba, 0x3a5f, 0x2a33, 0x3a49, 0x290a, 0x3a2d, 0x2826, 0x3a0a, 0x26e8,
    0x3894, 0x36d7, 0x3897, 0x36c9, 0x38a3, 0x3675, 0x38bc, 0x35ac, 0x38ee, 0x349c, 0x393e, 0x3332, 0x3997, 0x3186, 0x39e2, 0x3038,
    0x3a13, 0x2e75, 0x3a29, 0x2cf5, 0x3a2d, 0x2bac, 0x3a21, 0x29ff, 0x3a04, 0x28bc, 0x39dc, 0x2790, 0x39ad, 0x261a, 0x3978, 0x24fa,
    0x39ac, 0x34a8, 0x39ac, 0x34a3, 0x39ae, 0x3480, 0x39ae, 0x3423, 0x39b1, 0x330e, 0x39c2, 0x31a9, 0x39e0, 0x3063, 0x39fc, 0x2eb5,
    0x3a0c, 0x2d1d, 0x3a14, 0x2bcf, 0x3a07, 0x29ff, 0x39e9, 0x28a3, 0x39be, 0x273c, 0x3989, 0x25b3, 0x394a, 0x2488, 0x3907, 0x2345,
    0x3a77, 0x3223, 0x3a76, 0x321f, 0x3a73, 0x3204, 0x3a6a, 0x31b3, 0x3a58, 0x3114, 0x3a45, 0x303b, 0x3a34, 0x2eb6, 0x3a26, 0x2d31,
    0x3a1e, 0x2bef, 0x3a0b, 0x2a0d, 0x39ec, 0x28a1, 0x39c0, 0x271b, 0x3987, 0x2580, 0x3944, 0x2449, 0x38fa, 0x22bd, 0x38ac, 0x2155,
    0x3b07, 0x2fca, 0x3b06, 0x2fca, 0x3b00, 0x2fb8, 0x3af4, 0x2f7c, 0x3adb, 0x2eea, 0x3ab4, 0x2e00, 0x3a85, 0x2cec, 0x3a5e, 0x2bc5,
    0x3a36, 0x2a00, 0x3a0d, 0x2899, 0x39dc, 0x2707, 0x39a0, 0x2562, 0x395a, 0x2424, 0x390b, 0x2268, 0x38b7, 0x20fd, 0x385f, 0x1fd1,
    0x3b69, 0x2cb9, 0x3b68, 0x2cbb, 0x3b62, 0x2cbb, 0x3b56, 0x2cae, 0x3b3b, 0x2c78, 0x3b0d, 0x2c0a, 0x3acf, 0x2ae3, 0x3a92, 0x2998,
    0x3a54, 0x2867, 0x3a17, 0x26d0, 0x39d3, 0x253c, 0x3989, 0x2402, 0x3935, 0x2226, 0x38dc, 0x20bd, 0x387d, 0x1f54, 0x381d, 0x1db3,
    0x3ba9, 0x296b, 0x3ba8, 0x296f, 0x3ba3, 0x297b, 0x3b98, 0x2987, 0x3b7f, 0x2976, 0x3b4e, 0x2927, 0x3b0e, 0x2895, 0x3ac2, 0x27b7,
    0x3a73, 0x263b, 0x3a23, 0x24e7, 0x39d0, 0x239b, 0x3976, 0x21d9, 0x3917, 0x207e, 0x38b2, 0x1ee7, 0x384b, 0x1d53, 0x37c7, 0x1c1e,
    0x3bd2, 0x25cb, 0x3bd1, 0x25d3, 0x3bcd, 0x25f0, 0x3bc2, 0x261f, 0x3bad, 0x2645, 0x3b7d, 0x262d, 0x3b3e, 0x25c4, 0x3aec, 0x250f,
    0x3a93, 0x243a, 0x3a32, 0x22ce, 0x39d0, 0x215b, 0x3969, 0x202a, 0x38fe, 0x1e6e, 0x388f, 0x1cf1, 0x381f, 0x1b9b, 0x3762, 0x19dd,
    0x3be9, 0x21ab, 0x3be9, 0x21b7, 0x3be5, 0x21e5, 0x3bdd, 0x2241, 0x3bc9, 0x22a7, 0x3ba0, 0x22ec, 0x3b62, 0x22cd, 0x3b0f, 0x2247,
    0x3aae, 0x2175, 0x3a44, 0x2088, 0x39d4, 0x1f49, 0x3960, 0x1dbe, 0x38e9, 0x1c77, 0x3870, 0x1ae8, 0x37f1, 0x1953, 0x3708, 0x181b,
    0x3bf6, 0x1cea, 0x3bf6, 0x1cfb, 0x3bf3, 0x1d38, 0x3bec, 0x1dbd, 0x3bda, 0x1e7c, 0x3bb7, 0x1f25, 0x3b7d, 0x1f79, 0x3b2c, 0x1f4c,
    0x3ac6, 0x1ea6, 0x3a55, 0x1dbb, 0x39da, 0x1cbd, 0x395a, 0x1b9d, 0x38d8, 0x1a00, 0x3855, 0x18ac, 0x37ab, 0x173c, 0x36b7, 0x1598,
    0x3bfc, 0x1736, 0x3bfc, 0x1759, 0x3bf9, 0x17e7, 0x3bf4, 0x1896, 0x3be4, 0x1997, 0x3bc6, 0x1aa8, 0x3b91, 0x1b84, 0x3b43, 0x1bd2,
    0x3ade, 0x1b8a, 0x3a65, 0x1acd, 0x39e2, 0x19d3, 0x3957, 0x18cd, 0x38ca, 0x17b3, 0x383e, 0x1613, 0x376d, 0x14bf, 0x366f, 0x135e,
    0x3bff, 0x101b, 0x3bff, 0x1039, 0x3bfc, 0x10c8, 0x3bf9, 0x1226, 0x3bea, 0x1428, 0x3bcf, 0x1584, 0x3b9f, 0x16c5, 0x3b54, 0x179a,
    0x3af0, 0x17ce, 0x3a76, 0x1771, 0x39ea, 0x16a4, 0x3956, 0x15a7, 0x38bf, 0x14a7, 0x3829, 0x1379, 0x3735, 0x11ea, 0x362d, 0x10a1,
    0x3c00, 0x061b, 0x3c00, 0x066a, 0x3bfe, 0x081c, 0x3bfa, 0x0a4c, 0x3bed, 0x0d16, 0x3bd5, 0x0fb3, 0x3ba9, 0x114d, 0x3b63, 0x127c,
    0x3b01, 0x132f, 0x3a85, 0x1344, 0x39f4, 0x12d2, 0x3957, 0x120d, 0x38b5, 0x1122, 0x3817, 0x103c, 0x3703, 0x0ed3, 0x35f0, 0x0d6d,
    0x3c00, 0x007a, 0x3c00, 0x0089, 0x3bfe, 0x011d, 0x3bfb, 0x027c, 0x3bf0, 0x04fa, 0x3bda, 0x0881, 0x3bb1, 0x0acd, 0x3b6f, 0x0c97,
    0x3b10, 0x0d7b, 0x3a93, 0x0df1, 0x39fe, 0x0def, 0x3959, 0x0d8a, 0x38af, 0x0ce9, 0x3808, 0x0c31, 0x36d5, 0x0af0, 0x35b9, 0x09a3,
    0x3c00, 0x0000, 0x3c00, 0x0001, 0x3bff, 0x0015, 0x3bfb, 0x0059, 0x3bf2, 0x00fd, 0x3bdd, 0x01df, 0x3bb7, 0x031c, 0x3b79, 0x047c,
    0x3b1d, 0x05d4, 0x3aa0, 0x06d5, 0x3a08, 0x075a, 0x395d, 0x075e, 0x38aa, 0x06f7, 0x37f4, 0x0648, 0x36ac, 0x0576, 0x3586, 0x049f,
};

/* ── the shell material: MeshPhysicalMaterial (r187 chunks) + the artwork's patches ── */

static const char *SHELL_VERTEX =
    "layout(location = 3) in vec3 grow;\n"
    "uniform mat4 directionalShadowMatrix;\n"
    "uniform float shadowNormalBias;\n"
    "uniform float uFlip;\n"
    "varying vec3 vViewPosition;\n"
    "varying vec3 vNormal;\n"
    "varying vec2 vMapUv;\n"
    "varying vec3 vGrow;\n"
    "varying vec4 vDirectionalShadowCoord;\n"
    "void main() {\n"
    "  vMapUv = uv;\n"
    "  vec3 transformedNormal = normalMatrix * normal;\n"
    "  transformedNormal *= uFlip;\n"   /* FLIP_SIDED */
    "  vNormal = normalize( transformedNormal );\n"
    "  vec3 transformed = vec3( position );\n"
    "  vGrow = (modelViewMatrix * vec4(grow, 0.0)).xyz;\n"
    "  vec4 mvPosition = modelViewMatrix * vec4( transformed, 1.0 );\n"
    "  gl_Position = projectionMatrix * mvPosition;\n"
    "  vViewPosition = - mvPosition.xyz;\n"
    "  vec4 worldPosition = modelMatrix * vec4( transformed, 1.0 );\n"
    "  vec3 shadowWorldNormal = normalize( ( vec4( transformedNormal, 0.0 ) * viewMatrix ).xyz );\n"
    "  vec4 shadowWorldPosition = worldPosition + vec4( shadowWorldNormal * shadowNormalBias, 0 );\n"
    "  vDirectionalShadowCoord = directionalShadowMatrix * shadowWorldPosition;\n"
    "}\n";

static const char *SHELL_FRAGMENT =
    "#define PI 3.141592653589793\n"
    "#define PI2 6.283185307179586\n"
    "#define RECIPROCAL_PI 0.3183098861837907\n"
    "#define EPSILON 1e-6\n"
    "#define saturate( a ) clamp( a, 0.0, 1.0 )\n"
    "float pow2( const in float x ) { return x*x; }\n"
    "float pow4( const in float x ) { float x2 = x*x; return x2*x2; }\n"
    "uniform sampler2D map;\n"
    "uniform sampler2D dfgLUT;\n"
    "uniform samplerCube envMap;\n"
    "uniform sampler2DShadow directionalShadowMap;\n"
    "uniform float roughness;\n"
    "uniform float clearcoat;\n"
    "uniform float clearcoatRoughness;\n"
    "uniform float ior;\n"
    "uniform float envMapMaxLod;\n"
    "uniform vec3 uKeyDir;\n"
    "uniform vec3 uKeyColor;\n"
    "uniform vec3 uRimDir;\n"
    "uniform vec3 uRimColor;\n"
    "uniform vec2 shadowMapSize;\n"
    "uniform float shadowBias;\n"
    "uniform float shadowRadius;\n"
    "varying vec3 vViewPosition;\n"
    "varying vec3 vNormal;\n"
    "varying vec2 vMapUv;\n"
    "varying vec4 vDirectionalShadowCoord;\n"
    /* SHELL_PARS */
    "uniform vec3 uGroundC;\n"
    "uniform vec3 uPigmentC;\n"
    "uniform vec3 uTintC;\n"
    "uniform vec4 uLook;    // pigment ramp from, to; tint amount; relief\n"
    "uniform vec4 uGrow;    // v of the lip, 1 / ln W, inside (0/1), unused\n"
    "uniform vec3 uSize;    // relative size of the shell at v: uSize.x + uSize.y * v; z: bleed, in v, at full size\n"
    "float shellOcclusion = 1.0;\n"
    "varying vec3 vGrow;\n"
    /* common / bsdfs / lights_physical_pars_fragment */
    "vec3 F_Schlick( const in vec3 f0, const in float f90, const in float dotVH ) {\n"
    "  float fresnel = exp2( ( - 5.55473 * dotVH - 6.98316 ) * dotVH );\n"
    "  return f0 * ( 1.0 - fresnel ) + ( f90 * fresnel );\n"
    "}\n"
    "float V_GGX_SmithCorrelated( const in float alpha, const in float dotNL, const in float dotNV ) {\n"
    "  float a2 = pow2( alpha );\n"
    "  float gv = dotNL * sqrt( a2 + ( 1.0 - a2 ) * pow2( dotNV ) );\n"
    "  float gl = dotNV * sqrt( a2 + ( 1.0 - a2 ) * pow2( dotNL ) );\n"
    "  return 0.5 / max( gv + gl, EPSILON );\n"
    "}\n"
    "float D_GGX( const in float alpha, const in float dotNH ) {\n"
    "  float a2 = pow2( alpha );\n"
    "  float denom = pow2( dotNH ) * ( a2 - 1.0 ) + 1.0;\n"
    "  return RECIPROCAL_PI * a2 / pow2( denom );\n"
    "}\n"
    "vec3 BRDF_GGX( const in vec3 lightDir, const in vec3 viewDir, const in vec3 normal, const in vec3 f0, const in float f90, const in float rough ) {\n"
    "  float alpha = pow2( max( rough, 0.045 ) );\n"
    "  vec3 halfDir = normalize( lightDir + viewDir );\n"
    "  float dotNL = saturate( dot( normal, lightDir ) );\n"
    "  float dotNV = saturate( dot( normal, viewDir ) );\n"
    "  float dotNH = saturate( dot( normal, halfDir ) );\n"
    "  float dotVH = saturate( dot( viewDir, halfDir ) );\n"
    "  vec3 F = F_Schlick( f0, f90, dotVH );\n"
    "  float V = V_GGX_SmithCorrelated( alpha, dotNL, dotNV );\n"
    "  float D = D_GGX( alpha, dotNH );\n"
    "  return F * ( V * D );\n"
    "}\n"
    "vec3 EnvironmentBRDF( const in vec3 normal, const in vec3 viewDir, const in vec3 specularColor, const in float specularF90, const in float rough ) {\n"
    "  float dotNV = saturate( dot( normal, viewDir ) );\n"
    "  vec2 fab = texture2D( dfgLUT, vec2( rough, dotNV ) ).rg;\n"
    "  return specularColor * fab.x + specularF90 * fab.y;\n"
    "}\n"
    /* envmap_common_pars_fragment / envmap_physical_pars_fragment (PMREM cube) */
    "float roughnessToMip( const in float rough ) {\n"
    "  float r = clamp( rough, 0.0, 1.0 );\n"
    "  return envMapMaxLod * r * ( 2.0 - r );\n"
    "}\n"
    "vec3 getIBLIrradiance( const in vec3 normal ) {\n"
    "  vec3 worldNormal = normalize( ( vec4( normal, 0.0 ) * viewMatrix ).xyz );\n"
    "  return PI * textureLod( envMap, worldNormal, envMapMaxLod ).rgb;\n"
    "}\n"
    "vec3 getIBLRadiance( const in vec3 viewDir, const in vec3 normal, const in float rough ) {\n"
    "  vec3 reflectVec = reflect( - viewDir, normal );\n"
    "  reflectVec = normalize( mix( reflectVec, normal, pow4( rough ) ) );\n"
    "  reflectVec = normalize( ( vec4( reflectVec, 0.0 ) * viewMatrix ).xyz );\n"
    "  return textureLod( envMap, reflectVec, roughnessToMip( rough ) ).rgb;\n"
    "}\n"
    /* shadowmap_pars_fragment (PCF) */
    "float interleavedGradientNoise( vec2 position ) {\n"
    "  return fract( 52.9829189 * fract( dot( position, vec2( 0.06711056, 0.00583715 ) ) ) );\n"
    "}\n"
    "vec2 vogelDiskSample( int sampleIndex, int samplesCount, float phi ) {\n"
    "  const float goldenAngle = 2.399963229728653;\n"
    "  float r = sqrt( ( float( sampleIndex ) + 0.5 ) / float( samplesCount ) );\n"
    "  float theta = float( sampleIndex ) * goldenAngle + phi;\n"
    "  return vec2( cos( theta ), sin( theta ) ) * r;\n"
    "}\n"
    "float getShadow( sampler2DShadow shadowMap, vec2 shadowMapSize, float shadowBias, float shadowRadius, vec4 shadowCoord ) {\n"
    "  float shadow = 1.0;\n"
    "  shadowCoord.xyz /= shadowCoord.w;\n"
    "  shadowCoord.z += shadowBias;\n"
    "  bool inFrustum = shadowCoord.x >= 0.0 && shadowCoord.x <= 1.0 && shadowCoord.y >= 0.0 && shadowCoord.y <= 1.0;\n"
    "  bool frustumTest = inFrustum && shadowCoord.z <= 1.0;\n"
    "  if ( frustumTest ) {\n"
    "    vec2 texelSize = vec2( 1.0 ) / shadowMapSize;\n"
    "    vec2 radius = shadowRadius * texelSize;\n"
    "    float phi = interleavedGradientNoise( gl_FragCoord.xy ) * PI2;\n"
    "    shadow = (\n"
    "      texture( shadowMap, vec3( shadowCoord.xy + vogelDiskSample( 0, 5, phi ) * radius, shadowCoord.z ) ) +\n"
    "      texture( shadowMap, vec3( shadowCoord.xy + vogelDiskSample( 1, 5, phi ) * radius, shadowCoord.z ) ) +\n"
    "      texture( shadowMap, vec3( shadowCoord.xy + vogelDiskSample( 2, 5, phi ) * radius, shadowCoord.z ) ) +\n"
    "      texture( shadowMap, vec3( shadowCoord.xy + vogelDiskSample( 3, 5, phi ) * radius, shadowCoord.z ) ) +\n"
    "      texture( shadowMap, vec3( shadowCoord.xy + vogelDiskSample( 4, 5, phi ) * radius, shadowCoord.z ) )\n"
    "    ) * 0.2;\n"
    "  }\n"
    "  return shadow;\n"
    "}\n"
    "void main() {\n"
    "  vec4 diffuseColor = vec4( 1.0 );\n"
    /* SHELL_MAP (replaces <map_fragment>) */
    "vec4 rec = texture2D(map, vMapUv);\n"
    "{\n"
    "  // Turns between this point and the lip.\n"
    "  float behind = max(0.0, log((uSize.x + uSize.y * uGrow.x) / (uSize.x + uSize.y * vMapUv.y)) * uGrow.y);\n"
    "  if (uGrow.z > 0.5) {\n"
    "    // The inside: no pigment, and darker the deeper one looks into the opening.\n"
    "    shellOcclusion = 0.06 + 0.94 * exp(-3.2 * behind);\n"
    "    diffuseColor.rgb = uGroundC * 0.82;\n"
    "  } else {\n"
    "    // The pigment bleeds a little along the direction of growth, as far as it was spread across the cells.\n"
    "    float reach = uSize.z * (uSize.x + uSize.y * vMapUv.y);\n"
    "    float dens = 0.375 * rec.r\n"
    "      + 0.25 * (texture2D(map, vMapUv + vec2(0.0, reach)).r + texture2D(map, vMapUv - vec2(0.0, reach)).r)\n"
    "      + 0.0625 * (texture2D(map, vMapUv + vec2(0.0, 2.0 * reach)).r + texture2D(map, vMapUv - vec2(0.0, 2.0 * reach)).r);\n"
    "    float pig = smoothstep(uLook.x, uLook.y, dens);\n"
    "    vec3 base = mix(uGroundC, uTintC, uLook.z * rec.g);\n"
    "    // Pigment absorbs: thin, it stains the ground; dense, it reaches its own colour and a little past it.\n"
    "    vec3 absorb = -log(max(uPigmentC / max(uGroundC, vec3(1e-3)), vec3(1e-3)));\n"
    "    diffuseColor.rgb = base * exp(-absorb * (pig + 0.25 * smoothstep(0.5, 1.0, dens)));\n"
    "  }\n"
    "}\n"
    "  float roughnessFactor = roughness;\n"
    "  float metalnessFactor = 0.0;\n"
    /* normal_fragment_begin (not DOUBLE_SIDED) */
    "  float faceDirection = gl_FrontFacing ? 1.0 : - 1.0;\n"
    "  vec3 normal = normalize( vNormal );\n"
    "  vec3 nonPerturbedNormal = normal;\n"
    /* SHELL_NORMAL (its <normal_fragment_maps> is empty here) */
    "{\n"
    "  // Growth lines: a height that changes only from row to row, so it tilts the\n"
    "  // surface only along the direction of growth. Drawn, not computed.\n"
    "  float rows = float(textureSize(map, 0).y);\n"
    "  float fine = clamp(1.6 - 0.6 * fwidth(vMapUv.y) * rows, 0.0, 1.0);\n"
    "  vec4 ahead = texture2D(map, vMapUv + vec2(0.0, 0.75 / rows));\n"
    "  vec4 back = texture2D(map, vMapUv - vec2(0.0, 0.75 / rows));\n"
    "  float slope = uLook.w * fine * ((ahead.b - back.b) - 0.5 * (ahead.r - back.r));\n"
    "  normal = normalize(normal - slope * faceDirection * normalize(vGrow));\n"
    "}\n"
    /* clearcoat_normal_fragment_begin */
    "  vec3 clearcoatNormal = nonPerturbedNormal;\n"
    /* lights_physical_fragment */
    "  vec3 dxy = max( abs( dFdx( nonPerturbedNormal ) ), abs( dFdy( nonPerturbedNormal ) ) );\n"
    "  float geometryRoughness = max( max( dxy.x, dxy.y ), dxy.z );\n"
    "  vec3 mDiffuse = diffuseColor.rgb * ( 1.0 - metalnessFactor );\n"
    "  float mRoughness = min( max( roughnessFactor, 0.045 ) + geometryRoughness, 1.0 );\n"
    "  vec3 mSpecular = min( pow2( ( ior - 1.0 ) / ( ior + 1.0 ) ) * vec3( 1.0 ), vec3( 1.0 ) );\n"
    "  float mF90 = 1.0;\n"
    "  float mClearcoat = saturate( clearcoat );\n"
    "  float mCcRoughness = min( max( clearcoatRoughness, 0.045 ) + geometryRoughness, 1.0 );\n"
    "  vec3 ccF0 = vec3( 0.04 );\n"
    "  float ccF90 = 1.0;\n"
    /* lights_fragment_begin */
    "  vec3 geometryNormal = normal;\n"
    "  vec3 geometryViewDir = normalize( vViewPosition );\n"
    "  vec3 geometryClearcoatNormal = clearcoatNormal;\n"
    "  float dotNVms = saturate( dot( geometryNormal, geometryViewDir ) );\n"
    "  vec2 dfg = texture2D( dfgLUT, vec2( mRoughness, dotNVms ) ).rg;\n"
    "  vec3 msComp = 1.0 + mSpecular * ( 1.0 / ( dfg.x + dfg.y ) - 1.0 );\n"
    "  vec3 directDiffuse = vec3( 0.0 ), directSpecular = vec3( 0.0 ), ccDirect = vec3( 0.0 );\n"
    "  for ( int i = 0; i < 2; i ++ ) {\n"
    "    vec3 L = i == 0 ? uKeyDir : uRimDir;\n"
    "    vec3 color = i == 0 ? uKeyColor : uRimColor;\n"
    "    if ( i == 0 ) color *= getShadow( directionalShadowMap, shadowMapSize, shadowBias, shadowRadius, vDirectionalShadowCoord );\n"
    /* RE_Direct_Physical */
    "    float dotNL = saturate( dot( geometryNormal, L ) );\n"
    "    vec3 irradiance = dotNL * color;\n"
    "    float dotNLcc = saturate( dot( geometryClearcoatNormal, L ) );\n"
    "    ccDirect += dotNLcc * color * BRDF_GGX( L, geometryViewDir, geometryClearcoatNormal, ccF0, ccF90, mCcRoughness );\n"
    "    directSpecular += irradiance * BRDF_GGX( L, geometryViewDir, geometryNormal, mSpecular, mF90, mRoughness ) * msComp;\n"
    "    vec3 halfDir = normalize( L + geometryViewDir );\n"
    "    float dotVH = saturate( dot( geometryViewDir, halfDir ) );\n"
    "    vec3 F = F_Schlick( mSpecular, mF90, dotVH );\n"
    "    directDiffuse += irradiance * RECIPROCAL_PI * mDiffuse * ( 1.0 - F );\n"
    "  }\n"
    /* lights_fragment_maps */
    "  vec3 iblIrradiance = getIBLIrradiance( geometryNormal );\n"
    "  vec3 radiance = getIBLRadiance( geometryViewDir, geometryNormal, mRoughness );\n"
    "  vec3 clearcoatRadiance = getIBLRadiance( geometryViewDir, geometryClearcoatNormal, mCcRoughness );\n"
    /* RE_IndirectSpecular_Physical (ambient irradiance is zero: RE_IndirectDiffuse adds nothing) */
    "  vec3 ccIndirect = clearcoatRadiance * EnvironmentBRDF( geometryClearcoatNormal, geometryViewDir, ccF0, ccF90, mCcRoughness );\n"
    "  vec3 FssEss = mSpecular * dfg.x + mF90 * dfg.y;\n"
    "  float Ess = dfg.x + dfg.y;\n"
    "  float Ems = 1.0 - Ess;\n"
    "  vec3 Favg = mSpecular + ( 1.0 - mSpecular ) * 0.047619;\n"
    "  vec3 Fms = FssEss * Favg / ( 1.0 - Ems * Favg );\n"
    "  vec3 singleScattering = FssEss;\n"
    "  vec3 multiScattering = Fms * Ems;\n"
    "  vec3 indDiffuseAlbedo = mDiffuse * ( 1.0 - singleScattering - multiScattering );\n"
    "  vec3 cosineWeightedIrradiance = iblIrradiance * RECIPROCAL_PI;\n"
    "  vec3 indirectSpecular = radiance * singleScattering + multiScattering * cosineWeightedIrradiance;\n"
    "  vec3 indirectDiffuse = indDiffuseAlbedo * cosineWeightedIrradiance;\n"
    "  vec3 outgoingLight = directDiffuse + indirectDiffuse + directSpecular + indirectSpecular;\n"
    "  float dotNVcc = saturate( dot( geometryClearcoatNormal, geometryViewDir ) );\n"
    "  vec3 Fcc = F_Schlick( ccF0, ccF90, dotNVcc );\n"
    "  outgoingLight = outgoingLight * ( 1.0 - mClearcoat * Fcc ) + ( ccDirect + ccIndirect ) * mClearcoat;\n"
    /* SHELL_OUT */
    "  outgoingLight *= shellOcclusion;\n"
    "  gl_FragColor = vec4( outgoingLight, 1.0 );\n"
    "}\n";

/* MeshDepthMaterial into a depth texture for the key light. */
static const char *DEPTH_VERTEX =
    "#version 300 es\n"
    "layout(location = 0) in vec3 position;\n"
    "uniform mat4 uShadowViewProj;\n"
    "uniform mat4 modelMatrix;\n"
    "void main() { gl_Position = uShadowViewProj * modelMatrix * vec4(position, 1.0); }\n";
static const char *DEPTH_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 o;\n"
    "void main() { o = vec4(1.0); }\n";

/* FinishShader, verbatim. */
static const char *FINISH_FRAGMENT =
    "uniform sampler2D tDiffuse;\n"
    "uniform vec3 uGround;\n"
    "uniform float uAspect;\n"
    "uniform float uPresence;\n"
    "uniform float uExposure;\n"
    "uniform float uFrame;\n"
    "varying vec2 vUv;\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "vec3 encode(vec3 c) {\n"
    "  return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));\n"
    "}\n"
    "void main() {\n"
    "  vec3 c = max(texture2D(tDiffuse, vUv).rgb, 0.0) * (uExposure * uPresence);\n"
    "  vec2 d = (vUv - 0.5) * vec2(max(uAspect, 1.0), max(1.0 / uAspect, 1.0));\n"
    "  float r2 = dot(d, d);\n"
    "  // The ground: a pool of dim light behind the shell, a little below centre.\n"
    "  vec2 g = d - vec2(0.0, -0.06);\n"
    "  c += uGround * (0.5 + 2.4 * exp(-dot(g, g) * 5.5) * (0.35 + 0.65 * uPresence));\n"
    "  float peak = max(c.r, max(c.g, c.b));\n"
    "  c *= (1.0 - exp(-peak)) / max(peak, 1e-5);\n"
    "  c = mix(c, vec3(1.0), smoothstep(0.86, 1.0, 1.0 - exp(-peak)) * 0.45);\n"
    "  c *= 1.0 - 0.4 * smoothstep(0.15, 1.0, r2 * 2.0);\n"
    "  c = encode(c);\n"
    "  float n = hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5;\n"
    "  gl_FragColor = vec4(c + n / 255.0, 1.0);\n"
    "}\n";

/* ── PMREMGenerator (r187): every pass draws one cube face; the face's world
 *    direction stands in for three's cube_vert vWorldDirection. ── */

static const char *CUBE_PRELUDE =
    "#define PI 3.141592653589793\n"
    "uniform int uFace;\n"
    "varying vec2 vUv;\n"
    "vec3 faceDirection( vec2 st ) {\n"
    "  float sc = 2.0 * st.x - 1.0, tc = 2.0 * st.y - 1.0;\n"
    "  if ( uFace == 0 ) return vec3( 1.0, - tc, - sc );\n"
    "  if ( uFace == 1 ) return vec3( - 1.0, - tc, sc );\n"
    "  if ( uFace == 2 ) return vec3( sc, 1.0, tc );\n"
    "  if ( uFace == 3 ) return vec3( sc, - 1.0, - tc );\n"
    "  if ( uFace == 4 ) return vec3( sc, - tc, 1.0 );\n"
    "  return vec3( - sc, - tc, - 1.0 );\n"
    "}\n"
    "#define vWorldDirection faceDirection( vUv )\n";

/* The room (buildRoom), ray-cast from the cube camera at the origin. */
static const char *ROOM_FRAGMENT =
    "uniform mat3 uRot[5];\n"
    "uniform vec3 uPos[5];\n"
    "uniform vec3 uHalf[5];\n"
    "uniform vec3 uCol[5];\n"
    "uniform vec3 uWall;\n"
    "void main() {\n"
    "  vec3 d = normalize( vWorldDirection );\n"
    "  float best = 1e9;\n"
    "  vec3 col = uWall;\n"
    "  for ( int i = 0; i < 5; i ++ ) {\n"
    "    mat3 inv = transpose( uRot[ i ] );\n"
    "    vec3 o = inv * ( - uPos[ i ] );\n"
    "    vec3 dl = inv * d;\n"
    "    dl = sign( dl ) * max( abs( dl ), vec3( 1e-9 ) );\n"
    "    vec3 t1 = ( - uHalf[ i ] - o ) / dl;\n"
    "    vec3 t2 = ( uHalf[ i ] - o ) / dl;\n"
    "    vec3 tn = min( t1, t2 ), tf = max( t1, t2 );\n"
    "    float a = max( max( tn.x, tn.y ), tn.z );\n"
    "    float b = min( min( tf.x, tf.y ), tf.z );\n"
    "    if ( a <= b && a > 0.1 && a < best ) { best = a; col = uCol[ i ]; }\n"
    "  }\n"
    "  gl_FragColor = vec4( col, 1.0 );\n"
    "}\n";

static const char *BLUR_FRAGMENT =
    "#define SAMPLES 20\n"
    "#define GOLDEN_ANGLE 2.39996322973\n"
    "uniform samplerCube envMap;\n"
    "uniform float sigma;\n"
    "void main() {\n"
    "  vec3 outputDirection = normalize( vWorldDirection );\n"
    "  vec3 up = abs( outputDirection.z ) < 0.999 ? vec3( 0.0, 0.0, 1.0 ) : vec3( 1.0, 0.0, 0.0 );\n"
    "  vec3 tangent = normalize( cross( up, outputDirection ) );\n"
    "  vec3 bitangent = cross( outputDirection, tangent );\n"
    "  float thetaMax = min( 3.0 * sigma, PI );\n"
    "  float truncation = 1.0 - exp( - 0.5 * thetaMax * thetaMax / ( sigma * sigma ) );\n"
    "  vec3 accumColor = vec3( 0.0 );\n"
    "  float accumWeight = 0.0;\n"
    "  for ( int i = 0; i < SAMPLES; i ++ ) {\n"
    "    float stratum = ( float( i ) + 0.5 ) / float( SAMPLES );\n"
    "    float theta = sigma * sqrt( - 2.0 * log( 1.0 - stratum * truncation ) );\n"
    "    float phi = float( i ) * GOLDEN_ANGLE;\n"
    "    vec3 offset = cos( phi ) * tangent + sin( phi ) * bitangent;\n"
    "    vec3 sampleDirection = cos( theta ) * outputDirection + sin( theta ) * offset;\n"
    "    float weight = sin( theta ) / theta;\n"
    "    accumColor += weight * textureLod( envMap, sampleDirection, 0.0 ).rgb;\n"
    "    accumWeight += weight;\n"
    "  }\n"
    "  gl_FragColor = vec4( accumColor / accumWeight, 1.0 );\n"
    "}\n";

static const char *GGX_FRAGMENT =
    "#define GGX_SAMPLES 256u\n"
    "uniform samplerCube envMap;\n"
    "uniform float roughness;\n"
    "uniform float lodBias;\n"
    "float radicalInverse_VdC( uint bits ) {\n"
    "  bits = ( bits << 16u ) | ( bits >> 16u );\n"
    "  bits = ( ( bits & 0x55555555u ) << 1u ) | ( ( bits & 0xAAAAAAAAu ) >> 1u );\n"
    "  bits = ( ( bits & 0x33333333u ) << 2u ) | ( ( bits & 0xCCCCCCCCu ) >> 2u );\n"
    "  bits = ( ( bits & 0x0F0F0F0Fu ) << 4u ) | ( ( bits & 0xF0F0F0F0u ) >> 4u );\n"
    "  bits = ( ( bits & 0x00FF00FFu ) << 8u ) | ( ( bits & 0xFF00FF00u ) >> 8u );\n"
    "  return float( bits ) * 2.3283064365386963e-10;\n"
    "}\n"
    "vec2 hammersley( uint i, uint N ) {\n"
    "  return vec2( float( i ) / float( N ), radicalInverse_VdC( i ) );\n"
    "}\n"
    "void main() {\n"
    "  vec3 N = normalize( vWorldDirection );\n"
    "  if ( roughness < 0.001 ) {\n"
    "    gl_FragColor = vec4( textureLod( envMap, N, 0.0 ).rgb, 1.0 );\n"
    "    return;\n"
    "  }\n"
    "  float alpha = roughness * roughness;\n"
    "  float alpha2 = alpha * alpha;\n"
    "  vec3 up = abs( N.z ) < 0.999 ? vec3( 0.0, 0.0, 1.0 ) : vec3( 1.0, 0.0, 0.0 );\n"
    "  vec3 tangent = normalize( cross( up, N ) );\n"
    "  vec3 bitangent = cross( N, tangent );\n"
    "  vec3 prefilteredColor = vec3( 0.0 );\n"
    "  float totalWeight = 0.0;\n"
    "  for ( uint i = 0u; i < GGX_SAMPLES; i ++ ) {\n"
    "    vec2 Xi = hammersley( i, GGX_SAMPLES );\n"
    "    float invQ = 1.0 / ( 1.0 - Xi.x + alpha2 * Xi.x );\n"
    "    float NdotL = ( 1.0 - Xi.x - alpha2 * Xi.x ) * invQ;\n"
    "    if ( NdotL > 0.0 ) {\n"
    "      float phi = 2.0 * PI * Xi.y;\n"
    "      float sinTheta = 2.0 * alpha * sqrt( Xi.x * ( 1.0 - Xi.x ) ) * invQ;\n"
    "      vec3 L = N * NdotL + ( tangent * cos( phi ) + bitangent * sin( phi ) ) * sinTheta;\n"
    "      float d = alpha2 * invQ;\n"
    "      float lod = max( log2( d ) + lodBias, 0.0 );\n"
    "      prefilteredColor += textureLod( envMap, L, lod ).rgb * NdotL;\n"
    "      totalWeight += NdotL;\n"
    "    }\n"
    "  }\n"
    "  gl_FragColor = vec4( prefilteredColor / totalWeight, 1.0 );\n"
    "}\n";

static const char *INTEGRATION_FRAGMENT =
    "uniform samplerCube envMap;\n"
    "uniform float roughness;\n"
    "uniform float sourceLod;\n"
    "uniform int sourceSize;\n"
    "void main() {\n"
    "  vec3 N = normalize( vWorldDirection );\n"
    "  float alpha = roughness * roughness;\n"
    "  float alpha2 = alpha * alpha;\n"
    "  float texelSize = 2.0 / float( sourceSize );\n"
    "  vec3 prefilteredColor = vec3( 0.0 );\n"
    "  float totalWeight = 0.0;\n"
    "  for ( int face = 0; face < 3; face ++ ) {\n"
    "    for ( int y = 0; y < sourceSize; y ++ ) {\n"
    "      for ( int x = 0; x < sourceSize; x ++ ) {\n"
    "        vec2 uv = ( vec2( x, y ) + 0.5 ) * texelSize - 1.0;\n"
    "        vec3 texelDirection = face == 0 ? vec3( 1.0, uv ) : ( face == 1 ? vec3( uv.x, 1.0, uv.y ) : vec3( uv, 1.0 ) );\n"
    "        float invDistance = inversesqrt( 1.0 + dot( uv, uv ) );\n"
    "        float NdotL = dot( N, texelDirection );\n"
    "        texelDirection *= NdotL < 0.0 ? - 1.0 : 1.0;\n"
    "        NdotL = abs( NdotL ) * invDistance;\n"
    "        float d = 1.0 + alpha2 + ( alpha2 - 1.0 ) * NdotL;\n"
    "        float weight = NdotL * invDistance * invDistance * invDistance / ( d * d );\n"
    "        prefilteredColor += textureLod( envMap, texelDirection, sourceLod ).rgb * weight;\n"
    "        totalWeight += weight;\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  gl_FragColor = vec4( prefilteredColor / totalWeight, 1.0 );\n"
    "}\n";

/* ───────────────────────────── parameters ───────────────────────────── */

static const ParamDef PARAMS[] = {
    {"species", P_STR, 0, "series"},
    {"noise", P_NUM, 2.5, NULL},
    {"pace", P_NUM, 1, NULL},
    {"cells", P_NUM, 1, NULL},
    {"shape", P_STR, 0, "own"},
    {"w", P_NUM, 2, NULL},
    {"d", P_NUM, 0.05, NULL},
    {"t", P_NUM, 2, NULL},
    {"s", P_NUM, 1.5, NULL},
    {"grow", P_NUM, 80, NULL},
    {"rest", P_NUM, 24, NULL},
    {"turn", P_NUM, 90, NULL},
    {"glaze", P_STR, 0, "natural"},
    {"gloss", P_NUM, 0.7, NULL},
};

/* The gallery's reference frames: a 1300, b 2300, c 2000, d 2500, e 1900, f 2400. */
static const RefDef REFS[] = {
    {196610, ""},
    {180402, "species=volute"},
    {175103, "species=nautilus"},
    {162208, "species=banded"},
    {171717, "species=waved glaze=cobalt"},
    {150935, "shape=raup w=1.9 d=0.6 t=0 s=1 glaze=ink"},
};

/* ─────────────────────────────── state ──────────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  int w, h;
  Quality quality;
  Settings settings;
  long grow_frames, rest_frames;

  /* model */
  long step;
  Moment moment;
  int have;                 /* individual / specimen exist */
  Individual ind;
  Specimen spec;
  long generation;          /* bumped for every new individual */
  double theta, size;
  uint8_t *pixels;

  /* mesh */
  int meshRows, meshCols;
  double *angles;
  float *pos, *nor, *uvs, *grw;
  GLuint vao, vbo[4], ibo;
  long builtFor, uploadedFor;
  int uploadedRows, lipRow, drawCount;

  /* GL */
  GLuint shell_prog, depth_prog, finish_prog;
  GLuint record, dfg;
  GLuint env;               /* PMREM cube */
  int env_size, env_max_lod;
  GLuint shadow_tex, shadow_fbo;
  int shadow_size;
  S3Target scene;
} State;

/* ─────────────────────────────── model ──────────────────────────────── */

static void advance(State *s, long n) {
  Moment m = moment_at(n + (long)floor(START * s->grow_frames + 0.5), s->grow_frames, s->rest_frames);
  if (!s->have || m.cycle != s->moment.cycle) {
    if (s->have) specimen_free(&s->spec);
    individual_of(s->ctx->seed, m.cycle, &s->settings, &s->ind);
    specimen_init(&s->spec, &s->ind, &s->settings, s->pixels);
    s->have = 1;
    s->generation++;
  }
  s->moment = m;
  s->size = size_at(&s->ind, m.growth);
  s->theta = theta_of_size(&s->ind, s->size);
  specimen_grow_to(&s->spec, ceil(specimen_row_at(&s->spec, s->theta)) + 3);
}

/* ─────────────────────────────── mesh ───────────────────────────────── */

static void free_geometry(State *s) {
  if (s->vao) glDeleteVertexArrays(1, &s->vao);
  if (s->vbo[0]) glDeleteBuffers(4, s->vbo);
  if (s->ibo) glDeleteBuffers(1, &s->ibo);
  s->vao = s->ibo = 0;
  memset(s->vbo, 0, sizeof s->vbo);
  free(s->pos);
  free(s->angles);
  s->pos = s->nor = s->uvs = s->grw = NULL;
  s->angles = NULL;
}

static void build_geometry(State *s) {
  free_geometry(s);
  int rows = s->meshRows + 1, cols = s->meshCols + 1;
  size_t nv = (size_t)rows * cols;
  s->pos = calloc(nv * 11, sizeof(float));
  s->nor = s->pos + nv * 3;
  s->grw = s->nor + nv * 3;
  s->uvs = s->grw + nv * 3;
  s->angles = calloc((size_t)cols, sizeof(double));
  size_t ni = (size_t)s->meshRows * s->meshCols * 6;
  uint32_t *index = malloc(ni * sizeof(uint32_t));
  size_t o = 0;
  for (int i = 0; i < s->meshRows; i++)
    for (int j = 0; j < s->meshCols; j++) {
      uint32_t a = (uint32_t)(i * cols + j), b = a + 1, c = a + (uint32_t)cols, d = c + 1;
      index[o++] = a; index[o++] = b; index[o++] = c;
      index[o++] = b; index[o++] = d; index[o++] = c;
    }
  glGenVertexArrays(1, &s->vao);
  glBindVertexArray(s->vao);
  glGenBuffers(4, s->vbo);
  static const int SIZES[4] = {3, 3, 2, 3};
  static const int LOCS[4] = {0, 1, 2, 3};
  for (int k = 0; k < 4; k++) {
    glBindBuffer(GL_ARRAY_BUFFER, s->vbo[k]);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(nv * SIZES[k] * sizeof(float)), NULL, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(LOCS[k]);
    glVertexAttribPointer(LOCS[k], SIZES[k], GL_FLOAT, GL_FALSE, 0, (void *)0);
  }
  glGenBuffers(1, &s->ibo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->ibo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)(ni * sizeof(uint32_t)), index, GL_STATIC_DRAW);
  glBindVertexArray(0);
  free(index);
  s->builtFor = -1;
}

static void lay_row(State *s, int row, double theta) {
  int cols = s->meshCols + 1;
  const Individual *ind = &s->ind;
  double v = (specimen_row_at(&s->spec, theta) + 0.5) / RECORD_ROWS;
  double p[3], n[3], g[3];
  for (int j = 0; j < cols; j++) {
    size_t o = ((size_t)row * cols + j) * 3;
    surface_point(&ind->form, ind->thetaMax, theta, s->angles[j], p, n);
    growth_direction(&ind->form, theta, s->angles[j], g);
    for (int k = 0; k < 3; k++) {
      s->pos[o + k] = (float)p[k];
      s->nor[o + k] = (float)n[k];
      s->grw[o + k] = (float)g[k];
    }
    size_t q = ((size_t)row * cols + j) * 2;
    s->uvs[q] = (float)j / s->meshCols;
    s->uvs[q + 1] = (float)v;
  }
}

static void upload_rows(State *s, int from, int count) {
  int cols = s->meshCols + 1;
  float *src[4] = {s->pos, s->nor, s->uvs, s->grw};
  static const int SIZES[4] = {3, 3, 2, 3};
  for (int k = 0; k < 4; k++) {
    glBindBuffer(GL_ARRAY_BUFFER, s->vbo[k]);
    size_t off = (size_t)from * cols * SIZES[k];
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(off * sizeof(float)),
                    (GLsizeiptr)((size_t)count * cols * SIZES[k] * sizeof(float)), src[k] + off);
  }
}

static void sync(State *s) {
  if (!s->have) return;
  const Individual *ind = &s->ind;
  if (s->builtFor != s->generation) {
    equal_arc_angles(ind->form.s, s->meshCols, s->angles);
    for (int i = 0; i <= s->meshRows; i++) lay_row(s, i, (ind->thetaMax * i) / s->meshRows);
    upload_rows(s, 0, s->meshRows + 1);
    s->builtFor = s->generation;
    s->lipRow = -1;
  }
  double dTheta = ind->thetaMax / s->meshRows;
  int whole = (int)fmin(s->meshRows - 1, floor(s->theta / dTheta));
  int lip = whole + 1;
  if (s->lipRow >= 0 && s->lipRow != lip) {
    lay_row(s, s->lipRow, dTheta * s->lipRow);
    upload_rows(s, s->lipRow, 1);
  }
  lay_row(s, lip, fmax(s->theta, dTheta * whole + 1e-6));
  upload_rows(s, lip, 1);
  s->lipRow = lip;
  s->drawCount = lip * s->meshCols * 6;

  /* The record. */
  glBindTexture(GL_TEXTURE_2D, s->record);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  if (s->uploadedFor != s->generation) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, RECORD_WIDTH, RECORD_ROWS, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
    s->uploadedFor = s->generation;
    s->uploadedRows = s->spec.rows;
  } else if (s->spec.rows > s->uploadedRows) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, s->uploadedRows, RECORD_WIDTH, s->spec.rows - s->uploadedRows, GL_RGBA,
                    GL_UNSIGNED_BYTE, s->pixels + (size_t)s->uploadedRows * RECORD_WIDTH * 4);
    s->uploadedRows = s->spec.rows;
  }
}

/* ─────────────────────────────── PMREM ──────────────────────────────── */

static GLuint cube_texture(int size, int levels) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_CUBE_MAP, t);
  for (int l = 0; l < levels; l++)
    for (int f = 0; f < 6; f++)
      glTexImage2D(GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, l, GL_RGBA16F, size >> l, size >> l, 0, GL_RGBA, GL_HALF_FLOAT,
                   NULL);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_BASE_LEVEL, 0);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAX_LEVEL, levels - 1);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_CUBE_MAP, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
  return t;
}

static GLuint cube_program(const char *fs) {
  char *src = s3__cat(CUBE_PRELUDE, NULL, fs);
  GLuint p = s3_pass_program(src);
  free(src);
  return p;
}

/* Draw `prog` into every face of `dst` at mip `lod`, sampling `src` (if any) on unit 0. */
static void render_cube(GLuint fbo, GLuint prog, GLuint dst, int size, int lod, GLuint src) {
  glUseProgram(prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_CUBE_MAP, src);
  GLint u_env = glGetUniformLocation(prog, "envMap");
  if (u_env >= 0) glUniform1i(u_env, 0);
  GLint u_face = glGetUniformLocation(prog, "uFace");
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  glViewport(0, 0, size >> lod, size >> lod);
  for (int f = 0; f < 6; f++) {
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_CUBE_MAP_POSITIVE_X + f, dst, lod);
    glUniform1i(u_face, f);
    ss_fullscreen();
  }
}

/* buildRoom() + PMREMGenerator.fromScene(room, 0.035). */
static void build_environment(State *s) {
  int size = s->quality == Q_LOW ? 128 : 256;
  int log2s = 0;
  while ((1 << log2s) < size) log2s++;
  int maxLod = log2s - 3;   /* LOD_MIN = 3 */
  s->env_size = size;
  s->env_max_lod = maxLod;

  GLuint source = cube_texture(size, log2s + 1);
  GLuint pmrem = cube_texture(size, maxLod + 1);
  GLuint fbo;
  glGenFramebuffers(1, &fbo);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);

  /* The room. Panels: BoxGeometry(1) scaled, positioned, mesh.lookAt(0,0,0). */
  static const double PANELS[5][9] = {
      {-6.5, 5.5, 5.0, 7.5, 6.0, 0.1, 30.0, 27.5, 24.0},   /* soft lamp */
      {7.5, 1.5, 2.0, 1.1, 8.0, 0.1, 13.0, 15.0, 18.0},    /* strip */
      {0, 10, 0, 9, 9, 0.1, 0.9, 0.9, 0.95},               /* ceiling */
      {2.0, 2.5, -8.5, 7, 4, 0.1, 0.7, 0.8, 1.0},          /* back wall wash */
      {0, -9, 0, 14, 14, 0.1, 0.1, 0.085, 0.07},           /* floor */
  };
  float rot[5][9], pos[5][3], half[5][3], col[5][3];
  for (int i = 0; i < 5; i++) {
    const double *P = PANELS[i];
    float origin[3] = {0, 0, 0}, at[3] = {(float)P[0], (float)P[1], (float)P[2]}, up[3] = {0, 1, 0};
    S3Mat m = s3_look_world(origin, at, up);   /* Object3D.lookAt for a mesh: +Z toward the target */
    for (int c = 0; c < 3; c++)
      for (int r = 0; r < 3; r++) rot[i][c * 3 + r] = m.m[c * 4 + r];
    for (int k = 0; k < 3; k++) {
      pos[i][k] = (float)P[k];
      half[i][k] = (float)(P[3 + k] / 2);
      col[i][k] = (float)P[6 + k];
    }
  }
  GLuint room = cube_program(ROOM_FRAGMENT);
  glUseProgram(room);
  glUniformMatrix3fv(glGetUniformLocation(room, "uRot"), 5, GL_FALSE, &rot[0][0]);
  glUniform3fv(glGetUniformLocation(room, "uPos"), 5, &pos[0][0]);
  glUniform3fv(glGetUniformLocation(room, "uHalf"), 5, &half[0][0]);
  glUniform3fv(glGetUniformLocation(room, "uCol"), 5, &col[0][0]);
  glUniform3f(glGetUniformLocation(room, "uWall"), 0.035f, 0.032f, 0.03f);
  render_cube(fbo, room, source, size, 0, 0);
  glDeleteProgram(room);

  /* _blur(): two passes of a spherical gaussian, source → pmrem → source. */
  GLuint blur = cube_program(BLUR_FRAGMENT);
  glUseProgram(blur);
  glUniform1f(glGetUniformLocation(blur, "sigma"), (float)(fmin(0.035, M_PI) / sqrt(2.0)));
  render_cube(fbo, blur, pmrem, size, 0, source);
  render_cube(fbo, blur, source, size, 0, pmrem);
  glDeleteProgram(blur);
  glBindTexture(GL_TEXTURE_CUBE_MAP, source);
  glGenerateMipmap(GL_TEXTURE_CUBE_MAP);

  /* _applyPMREM(): GGX VNDF for the sharp levels, a full integration for the last three. */
  GLuint ggx = cube_program(GGX_FRAGMENT), integ = cube_program(INTEGRATION_FRAGMENT);
  for (int lod = 0; lod <= maxLod; lod++) {
    double roughness = maxLod > 0 ? 1 - sqrt(1 - (double)lod / maxLod) : 0;
    if (lod > maxLod - 3) {
      glUseProgram(integ);
      glUniform1f(glGetUniformLocation(integ, "roughness"), (float)roughness);
      glUniform1f(glGetUniformLocation(integ, "sourceLod"), (float)(log2s - 4));   /* log2(size / 16) */
      glUniform1i(glGetUniformLocation(integ, "sourceSize"), 16);
      render_cube(fbo, integ, pmrem, size, lod, source);
    } else {
      double lodBias =
          roughness > 0 ? log2s + 0.5 * log2(6.0 / (256.0 * pow(roughness, 4))) + 0.5 : 0;
      glUseProgram(ggx);
      glUniform1f(glGetUniformLocation(ggx, "roughness"), (float)roughness);
      glUniform1f(glGetUniformLocation(ggx, "lodBias"), (float)lodBias);
      render_cube(fbo, ggx, pmrem, size, lod, source);
    }
  }
  glDeleteProgram(ggx);
  glDeleteProgram(integ);
  glDeleteFramebuffers(1, &fbo);
  glDeleteTextures(1, &source);
  glDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  if (s->env) glDeleteTextures(1, &s->env);
  s->env = pmrem;
}

/* ─────────────────────────────── shadow ─────────────────────────────── */

static void build_shadow(State *s) {
  int size = s->quality == Q_LOW ? 1024 : 2048;
  if (s->shadow_tex && s->shadow_size == size) return;
  if (s->shadow_tex) glDeleteTextures(1, &s->shadow_tex);
  if (s->shadow_fbo) glDeleteFramebuffers(1, &s->shadow_fbo);
  s->shadow_size = size;
  glGenTextures(1, &s->shadow_tex);
  glBindTexture(GL_TEXTURE_2D, s->shadow_tex);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_DEPTH_COMPONENT24, size, size, 0, GL_DEPTH_COMPONENT, GL_UNSIGNED_INT, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_MODE, GL_COMPARE_REF_TO_TEXTURE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_COMPARE_FUNC, GL_LEQUAL);
  glGenFramebuffers(1, &s->shadow_fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, s->shadow_fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_TEXTURE_2D, s->shadow_tex, 0);
  glDrawBuffer(GL_NONE);
  glReadBuffer(GL_NONE);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

/* ─────────────────────────────── look ───────────────────────────────── */

typedef struct {
  float ground[3], pigment[3], tint[3], inside[3];
} Look;

static void look_colours(const State *s, Look *L) {
  const Params *p = &s->ctx->params;
  static const char *NAMES[3] = {"cobalt", "celadon", "ink"};
  for (int g = 0; g < 3; g++)
    if (P_is(p, "glaze", NAMES[g])) {
      s3_hex_linear(GLAZES[g][0], L->ground);
      s3_hex_linear(GLAZES[g][1], L->pigment);
      s3_hex_linear(GLAZES[g][2], L->tint);
      s3_hex_linear(GLAZES[g][3], L->inside);
      return;
    }
  const Species *sp = s->ind.species;
  sh_srgb(sp->ground, L->ground);
  sh_srgb(sp->pigment, L->pigment);
  sh_srgb(sp->tint, L->tint);
  sh_srgb(sp->inside, L->inside);
}

/* ─────────────────────────────── lifecycle ──────────────────────────── */

static void apply_quality(State *s) {
  int q = s->quality;
  int rows = q == Q_HIGH ? 768 : q == Q_MEDIUM ? 576 : 384;
  int cols = q == Q_HIGH ? 128 : q == Q_MEDIUM ? 96 : 72;
  if (!s->vao || rows != s->meshRows || cols != s->meshCols) {
    s->meshRows = rows;
    s->meshCols = cols;
    build_geometry(s);
  }
  build_shadow(s);
  int env = q == Q_LOW ? 128 : 256;
  if (!s->env || s->env_size != env) build_environment(s);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  memset(s, 0, sizeof *s);
  s->ctx = ctx;
  s->w = ctx->w;
  s->h = ctx->h;
  s->quality = ctx->quality;
  const Params *p = &ctx->params;

  Settings *st = &s->settings;
  st->species = -1;
  for (int i = 0; i < 5; i++)
    if (P_is(p, "species", SPECIES[i].id)) st->species = i;
  st->custom = P_is(p, "shape", "raup");
  st->form.w = P_num(p, "w");
  st->form.d = P_num(p, "d");
  st->form.t = P_num(p, "t");
  st->form.s = P_num(p, "s");
  st->noise = P_num(p, "noise");
  st->pace = P_num(p, "pace");
  st->cells = P_num(p, "cells");
  s->grow_frames = (long)fmax(1, floor(P_num(p, "grow") / ctx->timestep + 0.5));
  s->rest_frames = (long)fmax(2, floor(P_num(p, "rest") / ctx->timestep + 0.5));

  s->pixels = malloc((size_t)RECORD_WIDTH * RECORD_ROWS * 4);
  s->record = ss_texture(RECORD_WIDTH, RECORD_ROWS, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE,
                         NULL);
  s->dfg = ss_texture(16, 16, GL_RG16F, GL_RG, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, DFG_LUT);

  s->shell_prog = s3_program(SHELL_VERTEX, SHELL_FRAGMENT, 0);
  s->depth_prog = ss_program(DEPTH_VERTEX, DEPTH_FRAGMENT);
  s->finish_prog = s3_pass_program(FINISH_FRAGMENT);
  s3_target_init(&s->scene, s->w, s->h, 1, 4);

  s->builtFor = s->uploadedFor = -1;
  s->lipRow = -1;
  apply_quality(s);

  s->step = 0;
  advance(s, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  s->step++;
  advance(s, s->step);
}

static void set_shell_uniforms(State *s, GLuint pr, int inside, const Look *L) {
  const Individual *ind = &s->ind;
  double gloss = P_num(&s->ctx->params, "gloss");
  double v = (specimen_row_at(&s->spec, s->theta) + 0.5) / RECORD_ROWS;
  glUniform1f(glGetUniformLocation(pr, "uFlip"), inside ? -1.0f : 1.0f);
  glUniform1f(glGetUniformLocation(pr, "roughness"), inside ? 0.3f : (float)(0.7 - 0.2 * gloss));
  glUniform1f(glGetUniformLocation(pr, "clearcoat"), inside ? 1.0f : (float)(0.3 + 0.7 * gloss));
  glUniform1f(glGetUniformLocation(pr, "clearcoatRoughness"), inside ? 0.08f : (float)(0.3 - 0.3 * gloss));
  glUniform1f(glGetUniformLocation(pr, "ior"), 1.6f);
  glUniform3fv(glGetUniformLocation(pr, "uGroundC"), 1, inside ? L->inside : L->ground);
  if (inside) {
    glUniform3f(glGetUniformLocation(pr, "uPigmentC"), 0, 0, 0);
    glUniform3f(glGetUniformLocation(pr, "uTintC"), 1, 1, 1);
  } else {
    glUniform3fv(glGetUniformLocation(pr, "uPigmentC"), 1, L->pigment);
    glUniform3fv(glGetUniformLocation(pr, "uTintC"), 1, L->tint);
  }
  glUniform4f(glGetUniformLocation(pr, "uLook"), 0.02f, 0.42f, 0.7f, (float)(inside ? 0.28 * RELIEF : RELIEF));
  glUniform4f(glGetUniformLocation(pr, "uGrow"), (float)v, (float)(1 / log(ind->form.w)), inside ? 1.0f : 0.0f, 0);
  glUniform3f(glGetUniformLocation(pr, "uSize"), (float)ind->startSize,
              (float)(((1 - ind->startSize) * RECORD_ROWS) / (s->spec.rowsTotal - 1)),
              (float)((0.3 * specimen_rows_per_cell(&s->spec)) / RECORD_ROWS));
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  int w = c->w, h = c->h;
  if (!s->have) return;
  sync(s);
  double t = f->time + f->alpha * f->dt;
  const Individual *ind = &s->ind;

  /* The shell on its stand. */
  double shown = pow(s->size, -FOLLOW) / ind->bounds.radius;
  double period = P_num(p, "turn");
  double turned = period > 0 ? TAU * fmod((t + 0.31 * period) / period, 1) : 0;
  S3Mat model = s3_mul(s3_rot_y(turned),
                       s3_mul(s3_rot_z(ind->species->lean),
                              s3_mul(s3_translate(0, -ind->bounds.centre * s->size * shown, 0),
                                     s3_scale(shown, shown, shown))));

  /* The camera. */
  double sway = 0.07;
  double az = 0 + sway * sin(TAU * fmod(t / SWAY_AZ, 1));
  double el = fmax(-1.45, fmin(1.45, 0.2 + 0.5 * sway * sin(TAU * fmod(t / SWAY_EL, 1))));
  double aspect = (double)w / h;
  double halfV = FOV * M_PI / 360, halfH = atan(tan(halfV) * aspect);
  double d = (1.0 / FILL) / sin(fmin(halfV, halfH));
  S3Camera cam;
  s3_camera_init(&cam, FOV, aspect, 0.1, 100);
  float eye[3], target[3] = {0, 0, 0}, up[3] = {0, 1, 0};
  s3_orbit_yup(az, el, d, eye);
  s3_camera_look(&cam, eye, target, up);

  /* The key light's shadow camera: OrthographicCamera(±1.15, near 1, far 12) at the light, looking at its target. */
  float key_pos[3] = {-2.6f, 3.4f, 3.0f}, rim_pos[3] = {3.2f, 1.2f, -3.4f};
  S3Mat sview = s3_rigid_inverse(s3_look_world(key_pos, target, up));
  S3Mat sproj = s3_identity();
  {
    double l = -1.15, r = 1.15, tp = 1.15, b = -1.15, n = 1, fr = 12;
    sproj.m[0] = (float)(2 / (r - l));
    sproj.m[5] = (float)(2 / (tp - b));
    sproj.m[10] = (float)(-2 / (fr - n));
    sproj.m[12] = (float)(-(r + l) / (r - l));
    sproj.m[13] = (float)(-(tp + b) / (tp - b));
    sproj.m[14] = (float)(-(fr + n) / (fr - n));
  }
  S3Mat svp = s3_mul(sproj, sview);
  S3Mat bias = s3_identity();
  bias.m[0] = bias.m[5] = bias.m[10] = 0.5f;
  bias.m[12] = bias.m[13] = bias.m[14] = 0.5f;
  S3Mat smat = s3_mul(bias, svp);

  glBindVertexArray(s->vao);

  /* Shadow pass: the outer mesh casts with its back faces, the inner with its front ones — all faces. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->shadow_fbo);
  glViewport(0, 0, s->shadow_size, s->shadow_size);
  glDisable(GL_BLEND);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glDepthMask(GL_TRUE);
  glDisable(GL_CULL_FACE);
  glClearDepth(1.0);
  glClear(GL_DEPTH_BUFFER_BIT);
  glUseProgram(s->depth_prog);
  glUniformMatrix4fv(glGetUniformLocation(s->depth_prog, "uShadowViewProj"), 1, GL_FALSE, svp.m);
  glUniformMatrix4fv(glGetUniformLocation(s->depth_prog, "modelMatrix"), 1, GL_FALSE, model.m);
  if (s->drawCount > 0) glDrawElements(GL_TRIANGLES, s->drawCount, GL_UNSIGNED_INT, 0);

  /* Scene pass. */
  static const float BLACK[3] = {0, 0, 0};
  s3_target_begin(&s->scene, BLACK);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glEnable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
  GLuint pr = s->shell_prog;
  glUseProgram(pr);
  s3_set_matrices(pr, &cam, model);
  glUniformMatrix4fv(glGetUniformLocation(pr, "directionalShadowMatrix"), 1, GL_FALSE, smat.m);
  glUniform1f(glGetUniformLocation(pr, "shadowNormalBias"), 0.012f);
  glUniform1f(glGetUniformLocation(pr, "shadowBias"), -0.0006f);
  glUniform1f(glGetUniformLocation(pr, "shadowRadius"), 5.0f);
  glUniform2f(glGetUniformLocation(pr, "shadowMapSize"), (float)s->shadow_size, (float)s->shadow_size);
  glUniform1f(glGetUniformLocation(pr, "envMapMaxLod"), (float)s->env_max_lod);
  /* Directional lights: view-space direction toward the light, colour × intensity. */
  float kd[3], rd[3];
  for (int k = 0; k < 3; k++) {
    kd[k] = cam.view.m[k] * key_pos[0] + cam.view.m[4 + k] * key_pos[1] + cam.view.m[8 + k] * key_pos[2];
    rd[k] = cam.view.m[k] * rim_pos[0] + cam.view.m[4 + k] * rim_pos[1] + cam.view.m[8 + k] * rim_pos[2];
  }
  s3_v3_norm(kd);
  s3_v3_norm(rd);
  glUniform3fv(glGetUniformLocation(pr, "uKeyDir"), 1, kd);
  glUniform3fv(glGetUniformLocation(pr, "uRimDir"), 1, rd);
  glUniform3f(glGetUniformLocation(pr, "uKeyColor"), 1.0f * 1.3f, 0.93f * 1.3f, 0.84f * 1.3f);
  glUniform3f(glGetUniformLocation(pr, "uRimColor"), 0.72f * 0.6f, 0.82f * 0.6f, 1.0f * 0.6f);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->record);
  glUniform1i(glGetUniformLocation(pr, "map"), 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->dfg);
  glUniform1i(glGetUniformLocation(pr, "dfgLUT"), 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_CUBE_MAP, s->env);
  glUniform1i(glGetUniformLocation(pr, "envMap"), 2);
  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, s->shadow_tex);
  glUniform1i(glGetUniformLocation(pr, "directionalShadowMap"), 3);

  Look L;
  look_colours(s, &L);
  if (s->drawCount > 0) {
    /* outer: FrontSide */
    set_shell_uniforms(s, pr, 0, &L);
    glFrontFace(GL_CCW);
    glDrawElements(GL_TRIANGLES, s->drawCount, GL_UNSIGNED_INT, 0);
    /* inner: BackSide (three flips the front face rather than the culled face) */
    set_shell_uniforms(s, pr, 1, &L);
    glFrontFace(GL_CW);
    glDrawElements(GL_TRIANGLES, s->drawCount, GL_UNSIGNED_INT, 0);
    glFrontFace(GL_CCW);
  }
  glDisable(GL_CULL_FACE);
  glDisable(GL_TEXTURE_CUBE_MAP_SEAMLESS);
  glBindVertexArray(0);
  for (int u = 3; u >= 0; u--) {
    glActiveTexture(GL_TEXTURE0 + u);
    glBindTexture(GL_TEXTURE_2D, 0);
    glBindTexture(GL_TEXTURE_CUBE_MAP, 0);
  }
  s3_target_end(&s->scene);

  /* Finish. */
  GLuint fin = s->finish_prog;
  glUseProgram(fin);
  glUniform3fv(glGetUniformLocation(fin, "uGround"), 1, GROUND);
  glUniform1f(glGetUniformLocation(fin, "uAspect"), (float)aspect);
  glUniform1f(glGetUniformLocation(fin, "uPresence"), (float)s->moment.presence);
  glUniform1f(glGetUniformLocation(fin, "uExposure"), 0.86f);
  glUniform1f(glGetUniformLocation(fin, "uFrame"), (float)f->frame);
  s3_pass(fin, glGetUniformLocation(fin, "tDiffuse"), s->scene.tex, ss_screen_fbo, w, h);
  glDepthMask(GL_TRUE);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  if (ctx->w != s->w || ctx->h != s->h) {
    s->w = ctx->w;
    s->h = ctx->h;
    s3_target_init(&s->scene, s->w, s->h, 1, 4);
  }
  if (ctx->quality != s->quality) {
    s->quality = ctx->quality;
    apply_quality(s);
  }
}

static void destroy(void *vs) {
  State *s = vs;
  if (s->have) specimen_free(&s->spec);
  free_geometry(s);
  free(s->pixels);
  glDeleteProgram(s->shell_prog);
  glDeleteProgram(s->depth_prog);
  glDeleteProgram(s->finish_prog);
  glDeleteTextures(1, &s->record);
  glDeleteTextures(1, &s->dfg);
  glDeleteTextures(1, &s->env);
  glDeleteTextures(1, &s->shadow_tex);
  glDeleteFramebuffers(1, &s->shadow_fbo);
  s3_target_free(&s->scene);
}

const ArtDesc ART = {
    .id = "042",
    .slug = "the-shell",
    .title = "The Shell",
    .title_ko = "조개",
    .statement =
        "A snail cannot repaint its shell. The shell is made only at its lip, by a narrow band of tissue that "
        "lays down a little more each day and colours it as it goes; what was laid down yesterday is finished, "
        "and is carried round the coil out of the animal\xe2\x80\x99s reach. So the pattern on a shell is not a "
        "picture. It is a record in time of what a single line of cells was doing, written one row after "
        "another, and the shell is the paper turning under the pen. Two short rules are at work here and "
        "neither knows of the other. One says how the paper turns: by the same angle and the same enlargement, "
        "always. The other says what a cell does, given what it and its neighbours did a moment ago. Tents, "
        "bands, flames and arches are what such a line writes when it is left alone for a few thousand "
        "moments. The animal that carries them very probably never sees them.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
