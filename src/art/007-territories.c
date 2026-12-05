/*
 * 007 Territories — port of gallery/src/artworks/007-territories.
 * Renderer: exact power diagram on the torus (double-precision CPU, polygon
 * clipping), uploaded as float data textures; glass shader + halation pass.
 */
#include "../core/ss.h"
#include "gen/007-territories.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────────── framing ──────────────────────────────── */
#define VIEW_AREA 0.25
#define VIEW_LIMIT 0.96

/* ────────────────────────────────── glass ───────────────────────────────── */
#define LEAD_WIDTH 0.1
#define LEAD_MIN_PIXELS 1.4
#define STREAK_SIZE 0.0024

static const int LIGHT_MODES[4][2] = {{1, 2}, {2, -1}, {-2, -2}, {3, 1}};
static const int COLOUR_MODES[4][2] = {{1, 1}, {-1, 2}, {2, 1}, {1, -3}};
static const int DENSITY_MODES[3][2] = {{2, 1}, {-1, 2}, {1, -3}};
static const int FLOW_MODES[5][2] = {{1, 1}, {1, -2}, {2, 1}, {-2, 2}, {0, 3}};

/* ─────────────────────────────── data textures ──────────────────────────── */
#define SITE_WIDTH 256
#define LIST_WIDTH 1024
#define MAX_SITES 4096
#define EDGE_ROWS 32
#define CAND_ROWS 64
#define GRID_SIZE 128

/* ───────────────────────────── diagram constants ────────────────────────── */
#define ADULT 0
#define DYING 1
#define GROWING 2
#define FADE_TIME 8.0
#define FADE_REACH 1.5
#define COOLDOWN 12.0
#define NUDGE 0.12
#define BIRTH_MARGIN 0.02
#define FLOW_SPEED 0.0045
#define PRERELAX 40
#define BOX 0.49
#define GRID_DENSITY 1.6
#define LOOKUP_PAD 1e-5
#define MAX_VERTICES 96
#define MAX_MODES 5

static const double TAU = 6.283185307179586;

/* ─────────────────────────────── deterministic maths ────────────────────── */

static double js_round(double v) { return floor(v + 0.5); }
static double wrapd(double v) { return v - js_round(v); }

static double sin_turns(double t) {
  double f = t - floor(t);
  if (f > 0.75) f -= 1;
  else if (f > 0.25) f = 0.5 - f;
  double x = f * TAU;
  double x2 = x * x;
  return x * (1 + x2 * (-1.0 / 6 + x2 * (1.0 / 120 + x2 * (-1.0 / 5040 + x2 * (1.0 / 362880 +
              x2 * (-1.0 / 39916800 + x2 * (1.0 / 6227020800.0 + x2 * (-1.0 / 1307674368000.0))))))));
}
static double cos_turns(double t) { return sin_turns(t + 0.25); }

static double next_random(uint32_t *state) {
  uint32_t s = *state;
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  *state = s;
  return (double)(s >> 8) / 16777216.0;
}

static uint32_t mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}
static double unit32(uint32_t x) { return (double)(x >> 8) / 16777216.0; }

/* ───────────────────────────────── fields ───────────────────────────────── */

typedef struct {
  int n;
  double kx[MAX_MODES], ky[MAX_MODES], inv[MAX_MODES], amp[MAX_MODES], phase[MAX_MODES], rate[MAX_MODES];
} WaveField;

static void create_field(WaveField *f, Rng *rng, const int (*modes)[2], int n, double minP, double maxP) {
  double sum = 0;
  f->n = n;
  for (int m = 0; m < n; m++) {
    f->kx[m] = modes[m][0];
    f->ky[m] = modes[m][1];
    f->inv[m] = 1 / sqrt((double)(modes[m][0] * modes[m][0] + modes[m][1] * modes[m][1]));
    f->amp[m] = 0.6 + 0.4 * rng_next(rng);
    sum += f->amp[m];
    f->phase[m] = rng_next(rng);
    double period = minP + (maxP - minP) * rng_next(rng);
    f->rate[m] = (rng_next(rng) < 0.5 ? -1 : 1) / period;
  }
  for (int m = 0; m < n; m++) f->amp[m] /= sum;
}

static void advance_field(WaveField *f, double dt) {
  for (int m = 0; m < f->n; m++) {
    double p = f->phase[m] + f->rate[m] * dt;
    f->phase[m] = p - floor(p);
  }
}

static double field_value(const WaveField *f, double x, double y) {
  double v = 0;
  for (int m = 0; m < f->n; m++) v += f->amp[m] * sin_turns(f->kx[m] * x + f->ky[m] * y + f->phase[m]);
  return v;
}

static void flow_at(const WaveField *f, double x, double y, double out[2]) {
  double u = 0, v = 0;
  for (int m = 0; m < f->n; m++) {
    double c = f->amp[m] * f->inv[m] * cos_turns(f->kx[m] * x + f->ky[m] * y + f->phase[m]);
    u += f->ky[m] * c;
    v -= f->kx[m] * c;
  }
  out[0] = u;
  out[1] = v;
}

static double density_at(const WaveField *f, double contrast, double x, double y) {
  double s = 1 + contrast * field_value(f, x, y);
  return s * s * s * s;
}

/* ──────────────────────────────── the state ─────────────────────────────── */

typedef struct {
  int count;
  double spacing, time;
  uint32_t steps;
  double *x, *y, *depth, *life, *cool;
  uint8_t *phase;
  uint32_t *mark;
  uint32_t rng;
  WaveField density, flow;

  int buckets;
  int *bucketStart, *bucketItems;
  int *polyStart;
  double *polyX, *polyY;
  int *polyN;
  int polyCap;
  double *area, *mass, *cx, *cy;

  int grid;
  int *gridStart, *gridItems;
  int gridCap, gridUsed;
  int *pairSquare, *pairSite;
  int pairCap;
  int *cursor;
  int births, deaths, repaired;

  /* clipping scratch */
  double PX[2][MAX_VERTICES], PY[2][MAX_VERTICES], PF[MAX_VERTICES];
  int PL[2][MAX_VERTICES];
  int cur, pn;
  double reach2;
} Diagram;

static void *grow(void *p, int *cap, int need, size_t elem) {
  if (*cap >= need) return p;
  int n = need > *cap * 2 ? need : *cap * 2;
  void *q = realloc(p, (size_t)n * elem);
  if (!q) abort();
  *cap = n;
  return q;
}

/* ──────────────────────────────── clipping ──────────────────────────────── */

static void begin_box(Diagram *d) {
  d->cur = 0;
  d->pn = 4;
  double *x = d->PX[0], *y = d->PY[0];
  int *l = d->PL[0];
  x[0] = -BOX; y[0] = -BOX;
  x[1] = BOX;  y[1] = -BOX;
  x[2] = BOX;  y[2] = BOX;
  x[3] = -BOX; y[3] = BOX;
  l[0] = l[1] = l[2] = l[3] = -1;
  d->reach2 = 2 * BOX * BOX;
}

static void clip(Diagram *d, double nx, double ny, double h, int label) {
  if (h > 0 && h * h >= d->reach2) return;
  const double *ax = d->PX[d->cur], *ay = d->PY[d->cur];
  const int *al = d->PL[d->cur];
  int n = d->pn;
  int out = 0, inside = 0;
  for (int k = 0; k < n; k++) {
    double f = ax[k] * nx + ay[k] * ny - h;
    d->PF[k] = f;
    if (f > 0) out = 1;
    else inside = 1;
  }
  if (!out) return;
  if (!inside) {
    d->pn = 0;
    d->reach2 = 0;
    return;
  }
  if (n + 2 > MAX_VERTICES) return;
  double *bx = d->PX[1 - d->cur], *by = d->PY[1 - d->cur];
  int *bl = d->PL[1 - d->cur];
  int m = 0;
  double r2 = 0;
  for (int k = 0; k < n; k++) {
    int k1 = k + 1 == n ? 0 : k + 1;
    double fa = d->PF[k], fb = d->PF[k1];
    if (fa <= 0) {
      bx[m] = ax[k];
      by[m] = ay[k];
      bl[m] = al[k];
      double d2 = ax[k] * ax[k] + ay[k] * ay[k];
      if (d2 > r2) r2 = d2;
      m++;
      if (fb > 0) {
        double t = fa / (fa - fb);
        double ix = ax[k] + t * (ax[k1] - ax[k]);
        double iy = ay[k] + t * (ay[k1] - ay[k]);
        bx[m] = ix;
        by[m] = iy;
        bl[m] = label;
        double e2 = ix * ix + iy * iy;
        if (e2 > r2) r2 = e2;
        m++;
      }
    } else if (fb <= 0) {
      double t = fa / (fa - fb);
      double ix = ax[k] + t * (ax[k1] - ax[k]);
      double iy = ay[k] + t * (ay[k1] - ay[k]);
      bx[m] = ix;
      by[m] = iy;
      bl[m] = al[k];
      double e2 = ix * ix + iy * iy;
      if (e2 > r2) r2 = e2;
      m++;
    }
  }
  d->cur = 1 - d->cur;
  d->pn = m < 3 ? 0 : m;
  d->reach2 = d->pn == 0 ? 0 : r2;
}

static void clip_bucket(Diagram *d, int i, int bucket) {
  double xi = d->x[i], yi = d->y[i];
  double di2 = d->depth[i] * d->depth[i];
  int end = d->bucketStart[bucket + 1];
  for (int s = d->bucketStart[bucket]; s < end && d->pn > 0; s++) {
    int j = d->bucketItems[s];
    if (j == i) continue;
    double ex = d->x[j] - xi, ey = d->y[j] - yi;
    ex -= js_round(ex);
    ey -= js_round(ey);
    double e2 = ex * ex + ey * ey;
    double dj2 = d->depth[j] * d->depth[j];
    if (e2 < 1e-24) {
      if (dj2 < di2 || (dj2 == di2 && j < i)) {
        d->pn = 0;
        d->reach2 = 0;
      }
      continue;
    }
    double twice = e2 - di2 + dj2;
    if (twice > 0 && twice * twice >= 4 * e2 * d->reach2) continue;
    double len = sqrt(e2);
    clip(d, ex / len, ey / len, twice / (2 * len), j);
  }
}

static int finite_site(const Diagram *d, int i) {
  return d->x[i] >= 0 && d->x[i] <= 1 && d->y[i] >= 0 && d->y[i] <= 1 && d->depth[i] >= 0 && d->depth[i] < 4;
}

static int imod(int a, int m) { return ((a % m) + m) % m; }

static void cell_of(Diagram *d, int i) {
  int M = d->buckets;
  double side = 1.0 / M;
  int maxRing = (M - 1) >> 1;
  double di2 = d->depth[i] * d->depth[i];
  int bx = (int)fmin(M - 1, floor(d->x[i] * M));
  int by = (int)fmin(M - 1, floor(d->y[i] * M));
  begin_box(d);
  for (int k = 0; k <= maxRing && d->pn > 0; k++) {
    if (k == 0) {
      clip_bucket(d, i, bx + M * by);
    } else {
      int y0 = imod(by - k, M), y1 = imod(by + k, M);
      for (int dx = -k; dx <= k && d->pn > 0; dx++) {
        int cx = imod(bx + dx, M);
        clip_bucket(d, i, cx + M * y0);
        clip_bucket(d, i, cx + M * y1);
      }
      int x0 = imod(bx - k, M), x1 = imod(bx + k, M);
      for (int dy = -k + 1; dy <= k - 1 && d->pn > 0; dy++) {
        int cy = imod(by + dy, M);
        clip_bucket(d, i, x0 + M * cy);
        clip_bucket(d, i, x1 + M * cy);
      }
    }
    double reach = sqrt(d->reach2);
    if (k * side >= reach + sqrt(d->reach2 + di2)) break;
  }
}

/* ────────────────────────────── tessellation ────────────────────────────── */

#define RULE_A1 0.10810301816807
#define RULE_B1 0.445948490915965
#define RULE_W1 0.223381589678011
#define RULE_A2 0.816847572980459
#define RULE_B2 0.091576213509771
#define RULE_W2 0.109951743655322
static const double RULE[24] = {
    RULE_A1, RULE_B1, RULE_B1, RULE_W1, RULE_B1, RULE_A1, RULE_B1, RULE_W1,
    RULE_B1, RULE_B1, RULE_A1, RULE_W1, RULE_A2, RULE_B2, RULE_B2, RULE_W2,
    RULE_B2, RULE_A2, RULE_B2, RULE_W2, RULE_B2, RULE_B2, RULE_A2, RULE_W2,
};

static void grow_poly(Diagram *d, int need) {
  if (d->polyCap >= need) return;
  int cap = d->polyCap;
  d->polyX = grow(d->polyX, &cap, need, sizeof(double));
  cap = d->polyCap;
  d->polyY = grow(d->polyY, &cap, need, sizeof(double));
  cap = d->polyCap;
  d->polyN = grow(d->polyN, &cap, need, sizeof(int));
  d->polyCap = cap;
}

static void tessellate(Diagram *d, double contrast) {
  int n = d->count;
  const double *x = d->x, *y = d->y;

  /* 1 — sort the sites into buckets. */
  int M = d->buckets;
  int *bs = d->bucketStart;
  memset(bs, 0, sizeof(int) * (size_t)(M * M + 1));
  for (int i = 0; i < n; i++) {
    int b = (int)fmin(M - 1, floor(x[i] * M)) + M * (int)fmin(M - 1, floor(y[i] * M));
    bs[b + 1]++;
  }
  for (int b = 0; b < M * M; b++) bs[b + 1] += bs[b];
  for (int b = 0; b < M * M; b++) d->cursor[b] = bs[b];
  for (int i = 0; i < n; i++) {
    int b = (int)fmin(M - 1, floor(x[i] * M)) + M * (int)fmin(M - 1, floor(y[i] * M));
    d->bucketItems[d->cursor[b]++] = i;
  }

  /* 2 — one cell per site. */
  int G = d->grid;
  int used = 0, pairs = 0;
  grow_poly(d, n * 8 + MAX_VERTICES);

  for (int i = 0; i < n; i++) {
    d->polyStart[i] = used;
    d->area[i] = 0;
    d->mass[i] = 0;
    d->cx[i] = 0;
    d->cy[i] = 0;
    double xi = x[i], yi = y[i];
    if (!finite_site(d, i)) continue;
    cell_of(d, i);
    if (d->pn < 3) continue;

    const double *vx = d->PX[d->cur], *vy = d->PY[d->cur];
    const int *vl = d->PL[d->cur];
    int count = d->pn;
    if (used + count > d->polyCap) grow_poly(d, used + count + n);
    double minX = vx[0], maxX = vx[0], minY = vy[0], maxY = vy[0];
    for (int k = 0; k < count; k++) {
      d->polyX[used + k] = vx[k];
      d->polyY[used + k] = vy[k];
      d->polyN[used + k] = vl[k];
      if (vx[k] < minX) minX = vx[k];
      if (vx[k] > maxX) maxX = vx[k];
      if (vy[k] < minY) minY = vy[k];
      if (vy[k] > maxY) maxY = vy[k];
    }
    used += count;

    double ox = vx[0], oy = vy[0];
    double area = 0, mass = 0, mx = 0, my = 0;
    for (int k = 1; k + 1 < count; k++) {
      double ax = vx[k], ay = vy[k], bx2 = vx[k + 1], by2 = vy[k + 1];
      double a = 0.5 * ((ax - ox) * (by2 - oy) - (ay - oy) * (bx2 - ox));
      area += a;
      if (contrast > 0) {
        for (int g = 0; g < 6; g++) {
          double l0 = RULE[g * 4], l1 = RULE[g * 4 + 1], l2 = RULE[g * 4 + 2];
          double qx = l0 * ox + l1 * ax + l2 * bx2;
          double qy = l0 * oy + l1 * ay + l2 * by2;
          double w = a * RULE[g * 4 + 3] * density_at(&d->density, contrast, xi + qx, yi + qy);
          mass += w;
          mx += w * qx;
          my += w * qy;
        }
      } else {
        mass += a;
        mx += (a * (ox + ax + bx2)) / 3;
        my += (a * (oy + ay + by2)) / 3;
      }
    }
    if (!(area > 0) || !(mass > 0)) {
      used -= count;
      continue;
    }
    d->area[i] = area;
    d->mass[i] = mass;
    d->cx[i] = mx / mass;
    d->cy[i] = my / mass;

    int ix0 = (int)floor((xi + minX - LOOKUP_PAD) * G);
    int ix1 = (int)fmin(ix0 + G - 1, floor((xi + maxX + LOOKUP_PAD) * G));
    int iy0 = (int)floor((yi + minY - LOOKUP_PAD) * G);
    int iy1 = (int)fmin(iy0 + G - 1, floor((yi + maxY + LOOKUP_PAD) * G));
    int need = pairs + (ix1 - ix0 + 1) * (iy1 - iy0 + 1);
    if (need > d->pairCap) {
      int cap = d->pairCap;
      d->pairSquare = grow(d->pairSquare, &cap, need, sizeof(int));
      cap = d->pairCap;
      d->pairSite = grow(d->pairSite, &cap, need, sizeof(int));
      d->pairCap = cap;
    }
    for (int iy = iy0; iy <= iy1; iy++) {
      double sy0 = (double)iy / G - yi, sy1 = (double)(iy + 1) / G - yi;
      int wy = imod(iy, G);
      for (int ix = ix0; ix <= ix1; ix++) {
        double sx0 = (double)ix / G - xi, sx1 = (double)(ix + 1) / G - xi;
        int apart = 0;
        for (int k = 0; k < count; k++) {
          int k1 = k + 1 == count ? 0 : k + 1;
          double nx = vy[k1] - vy[k];
          double ny = vx[k] - vx[k1];
          double s = ((nx >= 0 ? sx0 : sx1) - vx[k]) * nx + ((ny >= 0 ? sy0 : sy1) - vy[k]) * ny;
          if (s > 0 && s * s > LOOKUP_PAD * LOOKUP_PAD * (nx * nx + ny * ny)) {
            apart = 1;
            break;
          }
        }
        if (apart) continue;
        d->pairSquare[pairs] = imod(ix, G) + G * wy;
        d->pairSite[pairs] = i;
        pairs++;
      }
    }
  }
  d->polyStart[n] = used;

  /* 3 — counting sort of the (square, cell) pairs. */
  int *gs = d->gridStart;
  memset(gs, 0, sizeof(int) * (size_t)(G * G + 1));
  for (int p = 0; p < pairs; p++) gs[d->pairSquare[p] + 1]++;
  for (int s = 0; s < G * G; s++) gs[s + 1] += gs[s];
  for (int s = 0; s < G * G; s++) d->cursor[s] = gs[s];
  d->gridItems = grow(d->gridItems, &d->gridCap, pairs, sizeof(int));
  for (int p = 0; p < pairs; p++) d->gridItems[d->cursor[d->pairSquare[p]]++] = d->pairSite[p];
  d->gridUsed = pairs;
}

/* ─────────────────────────────── construction ───────────────────────────── */

static void free_diagram(Diagram *d) {
  free(d->x); free(d->y); free(d->depth); free(d->life); free(d->cool);
  free(d->phase); free(d->mark);
  free(d->bucketStart); free(d->bucketItems); free(d->polyStart);
  free(d->polyX); free(d->polyY); free(d->polyN);
  free(d->area); free(d->mass); free(d->cx); free(d->cy);
  free(d->gridStart); free(d->gridItems); free(d->pairSquare); free(d->pairSite); free(d->cursor);
  memset(d, 0, sizeof(*d));
}

static void allocate_diagram(Diagram *d, int count) {
  memset(d, 0, sizeof(*d));
  int buckets = (int)fmax(4, fmin(160, floor(sqrt((double)count))));
  int grid = (int)fmax(8, fmin(128, ceil(GRID_DENSITY * sqrt((double)count))));
  size_t n = (size_t)count;
  d->count = count;
  d->spacing = 1 / sqrt((double)count);
  d->x = calloc(n, sizeof(double));
  d->y = calloc(n, sizeof(double));
  d->depth = calloc(n, sizeof(double));
  d->life = calloc(n, sizeof(double));
  for (int i = 0; i < count; i++) d->life[i] = 1;
  d->cool = calloc(n, sizeof(double));
  d->phase = calloc(n, 1);
  d->mark = calloc(n, sizeof(uint32_t));
  d->rng = 0x9e3779b9u;
  d->buckets = buckets;
  d->bucketStart = calloc((size_t)(buckets * buckets + 1), sizeof(int));
  d->bucketItems = calloc(n, sizeof(int));
  d->polyStart = calloc(n + 1, sizeof(int));
  d->polyCap = count * 8 + MAX_VERTICES;
  d->polyX = calloc((size_t)d->polyCap, sizeof(double));
  d->polyY = calloc((size_t)d->polyCap, sizeof(double));
  d->polyN = calloc((size_t)d->polyCap, sizeof(int));
  d->area = calloc(n, sizeof(double));
  d->mass = calloc(n, sizeof(double));
  d->cx = calloc(n, sizeof(double));
  d->cy = calloc(n, sizeof(double));
  d->grid = grid;
  d->gridStart = calloc((size_t)(grid * grid + 1), sizeof(int));
  d->gridCap = count * 6;
  d->gridItems = calloc((size_t)d->gridCap, sizeof(int));
  d->pairCap = 4096;
  d->pairSquare = calloc((size_t)d->pairCap, sizeof(int));
  d->pairSite = calloc((size_t)d->pairCap, sizeof(int));
  int cur = buckets * buckets > grid * grid ? buckets * buckets : grid * grid;
  d->cursor = calloc((size_t)cur, sizeof(int));
}

static void lloyd_iteration(Diagram *d, double contrast, double factor) {
  for (int i = 0; i < d->count; i++) {
    if (!(d->area[i] > 0)) continue;
    double nx = d->x[i] + factor * d->cx[i];
    double ny = d->y[i] + factor * d->cy[i];
    d->x[i] = nx - floor(nx);
    d->y[i] = ny - floor(ny);
  }
  tessellate(d, contrast);
}

typedef struct { double relax, contrast, drift, turnover; } DiagramParams;

static void create_diagram(Diagram *d, int count, Rng *rng, const DiagramParams *p) {
  allocate_diagram(d, count);
  for (int i = 0; i < count; i++) {
    d->x[i] = rng_next(rng);
    d->y[i] = rng_next(rng);
  }
  create_field(&d->density, rng, DENSITY_MODES, 3, 110, 260);
  create_field(&d->flow, rng, FLOW_MODES, 5, 70, 190);
  d->rng = ((uint32_t)floor(rng_next(rng) * 4294967296.0)) | 1u;
  for (int i = 0; i < count; i++) {
    d->mark[i] = mix32((uint32_t)(i + 1) ^ d->rng);
    d->life[i] = 0.05 + 1.45 * next_random(&d->rng);
  }
  tessellate(d, p->contrast);
  double factor = fmin(1, p->relax / 0.5);
  if (factor > 0)
    for (int it = 0; it < PRERELAX; it++) lloyd_iteration(d, p->contrast, factor);
}

/* ───────────────────────────────── stepping ─────────────────────────────── */

static int heaviest(const Diagram *d) {
  int best = -1;
  double most = 0;
  for (int i = 0; i < d->count; i++) {
    if (d->phase[i] != ADULT || d->cool[i] > 0) continue;
    if (d->mass[i] > most) {
      most = d->mass[i];
      best = i;
    }
  }
  return best;
}

static double emergence(Diagram *d, int i) {
  double lo = 0, hi = d->spacing;
  for (int k = 0; k < 8; k++) {
    d->depth[i] = hi;
    cell_of(d, i);
    if (d->pn == 0) break;
    lo = hi;
    hi *= 2;
  }
  for (int k = 0; k < 30; k++) {
    double mid = 0.5 * (lo + hi);
    d->depth[i] = mid;
    cell_of(d, i);
    if (d->pn == 0) hi = mid;
    else lo = mid;
  }
  return hi;
}

static int rebirth(Diagram *d, int i) {
  int parent = heaviest(d);
  if (parent < 0) return 0;
  int start = d->polyStart[parent], end = d->polyStart[parent + 1];
  int corner = start;
  double farthest = -1;
  for (int k = start; k < end; k++) {
    double r2 = d->polyX[k] * d->polyX[k] + d->polyY[k] * d->polyY[k];
    if (r2 > farthest) {
      farthest = r2;
      corner = k;
    }
  }
  double qx = d->polyX[corner] * (1 - NUDGE);
  double qy = d->polyY[corner] * (1 - NUDGE);
  double nx = d->x[parent] + qx, ny = d->y[parent] + qy;
  d->x[i] = nx - floor(nx);
  d->y[i] = ny - floor(ny);
  d->depth[i] = emergence(d, i) + BIRTH_MARGIN * d->spacing;
  d->phase[i] = GROWING;
  d->life[i] = 0.5 + next_random(&d->rng);
  d->mark[i] = mix32(d->mark[i] + 0x9e3779b9u + d->steps);
  d->cool[i] = COOLDOWN;
  d->cool[parent] = COOLDOWN;
  int before = corner == start ? end - 1 : corner - 1;
  if (d->polyN[corner] >= 0) d->cool[d->polyN[corner]] = COOLDOWN;
  if (d->polyN[before] >= 0) d->cool[d->polyN[before]] = COOLDOWN;
  d->births++;
  return 1;
}

static void step_diagram(Diagram *d, const DiagramParams *p, double dt) {
  int n = d->count;
  double fade = (FADE_REACH * d->spacing * dt) / FADE_TIME;
  double ageing = (p->turnover * dt) / 60;

  for (int i = 0; i < n; i++) {
    if (d->cool[i] > 0) d->cool[i] -= dt;
    if (!finite_site(d, i)) {
      d->x[i] = next_random(&d->rng);
      d->y[i] = next_random(&d->rng);
      d->depth[i] = 2 * d->spacing;
      d->phase[i] = GROWING;
      d->repaired++;
      continue;
    }
    int phase = d->phase[i];
    if (phase == ADULT) {
      if (ageing > 0) {
        d->life[i] -= ageing;
        if (d->life[i] <= 0) {
          d->phase[i] = DYING;
          d->deaths++;
        }
      }
    } else if (phase == DYING) {
      if (d->area[i] > 0) d->depth[i] += fade;
      else rebirth(d, i);
    } else {
      d->depth[i] -= fade;
      if (d->depth[i] <= 0) {
        d->depth[i] = 0;
        d->phase[i] = ADULT;
      }
    }
  }

  double speed = FLOW_SPEED * p->drift;
  double pull = fmin(1, p->relax * dt);
  double fl[2];
  for (int i = 0; i < n; i++) {
    double nx = d->x[i], ny = d->y[i];
    if (d->area[i] > 0) {
      nx += pull * d->cx[i];
      ny += pull * d->cy[i];
    }
    if (speed > 0) {
      flow_at(&d->flow, d->x[i], d->y[i], fl);
      nx += speed * dt * fl[0];
      ny += speed * dt * fl[1];
    }
    d->x[i] = nx - floor(nx);
    d->y[i] = ny - floor(ny);
  }

  advance_field(&d->density, dt);
  advance_field(&d->flow, dt);
  d->time += dt;
  d->steps++;
  tessellate(d, p->contrast);
}

static void border_of(const Diagram *d, int i, int e, float *out) {
  int j = d->polyN[e];
  if (j < 0) {
    out[0] = 0;
    out[1] = 0;
    out[2] = 1;
    out[3] = -1;
    return;
  }
  double ex = wrapd(d->x[j] - d->x[i]);
  double ey = wrapd(d->y[j] - d->y[i]);
  double e2 = ex * ex + ey * ey;
  double len = sqrt(e2);
  out[0] = (float)(ex / len);
  out[1] = (float)(ey / len);
  out[2] = (float)((e2 - d->depth[i] * d->depth[i] + d->depth[j] * d->depth[j]) / (2 * len));
  out[3] = (float)j;
}

/* ──────────────────────────────── the artwork ───────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  GLuint glassProg, presentProg;
  GLuint siteTex, edgeTex, gridTex, candTex, lutTex;
  GLuint sceneTex, sceneFbo;
  Diagram diagram;
  DiagramParams dp;
  WaveField light, colour;
  int dirty, glass;
  float leadColour[3], sheen[3];
  float siteData[SITE_WIDTH * (MAX_SITES / SITE_WIDTH) * 2 * 4];
  float edgeData[LIST_WIDTH * EDGE_ROWS * 4];
  float gridData[GRID_SIZE * GRID_SIZE * 2];
  float candData[LIST_WIDTH * CAND_ROWS];
} State;

static int halation_on(const State *s) {
  return s->ctx->quality != Q_LOW && P_num(&s->ctx->params, "glow") > 0;
}

static void release_scene(State *s) {
  if (s->sceneFbo) glDeleteFramebuffers(1, &s->sceneFbo);
  if (s->sceneTex) glDeleteTextures(1, &s->sceneTex);
  s->sceneFbo = 0;
  s->sceneTex = 0;
}

static void allocate_scene(State *s) {
  release_scene(s);
  if (!halation_on(s)) return;
  s->sceneTex = ss_texture(s->ctx->w, s->ctx->h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR,
                           GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  s->sceneFbo = ss_fbo(s->sceneTex);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->glassProg = ss_program(SS_FULLSCREEN_VERTEX, GLASS_FRAGMENT);
  s->presentProg = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
  s->siteTex = ss_texture(SITE_WIDTH, (MAX_SITES / SITE_WIDTH) * 2, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST,
                          GL_CLAMP_TO_EDGE, NULL);
  s->edgeTex = ss_texture(LIST_WIDTH, EDGE_ROWS, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
  s->gridTex = ss_texture(GRID_SIZE, GRID_SIZE, GL_RG32F, GL_RG, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
  s->candTex = ss_texture(LIST_WIDTH, CAND_ROWS, GL_R32F, GL_RED, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);

  /* applyPalette */
  const Palette *pal = ss_palette(P_str(p, "palette"));
  float ground[3], top[3];
  ss_hex(pal->background, ground);
  ss_hex(pal->stops[pal->nstops - 1], top);
  for (int c = 0; c < 3; c++) {
    double g = ss_srgb_to_linear(ground[c]), t = ss_srgb_to_linear(top[c]);
    s->leadColour[c] = (float)(g * 0.9 + 0.001);
    s->sheen[c] = (float)(0.02 + 0.03 * t);
  }
  s->lutTex = ss_ramp_lut(pal->stops, pal->nstops);

  s->glass = P_is(p, "glass", "opal") ? 1 : P_is(p, "glass", "cathedral") ? 2 : 0;
  allocate_scene(s);

  /* reset */
  Rng rng;
  rng_init(&rng, ctx->seed);
  s->dp.relax = P_num(p, "relax");
  s->dp.contrast = P_num(p, "contrast");
  s->dp.drift = P_num(p, "drift");
  s->dp.turnover = P_num(p, "turnover");
  int count = (int)js_round(P_num(p, "count"));
  if (count > MAX_SITES) count = MAX_SITES;
  Rng sites = rng_fork_str(&rng, "sites");
  create_diagram(&s->diagram, count, &sites, &s->dp);
  Rng look = rng_fork_str(&rng, "light");
  create_field(&s->light, &look, LIGHT_MODES, 4, 80, 210);
  create_field(&s->colour, &look, COLOUR_MODES, 4, 140, 330);
  s->dirty = 1;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  double dt = f->dt * P_num(&s->ctx->params, "speed");
  step_diagram(&s->diagram, &s->dp, dt);
  advance_field(&s->light, dt);
  advance_field(&s->colour, dt);
  s->dirty = 1;
}

static double tint(const State *s, int i) {
  const Diagram *d = &s->diagram;
  double harmony = P_num(&s->ctx->params, "harmony");
  double flat = 0.5 + 0.5 * fmax(-1, fmin(1, 1.7 * field_value(&s->colour, d->x[i], d->y[i])));
  double field = flat * flat;
  double own = unit32(mix32(d->mark[i] ^ 0x5bd1e995u));
  double t = harmony * (field + 0.22 * (own - 0.5)) + (1 - harmony) * own;
  if (unit32(mix32(d->mark[i] ^ 0x2545f491u)) < 0.07 * harmony) t += 0.5;
  if (t > 1) t -= 1;
  return fmax(0, fmin(1, t));
}

static int ceil_div(int a, int b) { return (a + b - 1) / b; }

static void upload(State *s) {
  const Diagram *d = &s->diagram;
  int n = d->count;
  int rows = ceil_div(n, SITE_WIDTH);
  float *sites = s->siteData;
  int second = rows * SITE_WIDTH * 4;
  for (int i = 0; i < n; i++) {
    int o = i * 4;
    sites[o] = (float)d->x[i];
    sites[o + 1] = (float)d->y[i];
    sites[o + 2] = (float)(d->depth[i] * d->depth[i]);
    sites[o + 3] = (float)tint(s, i);
    sites[second + o] = (float)d->polyStart[i];
    sites[second + o + 1] = (float)(d->polyStart[i + 1] - d->polyStart[i]);
    sites[second + o + 2] = (float)unit32(d->mark[i]);
    sites[second + o + 3] = 0;
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->siteTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SITE_WIDTH, rows * 2, GL_RGBA, GL_FLOAT, sites);

  int edges = d->polyStart[n] < LIST_WIDTH * EDGE_ROWS ? d->polyStart[n] : LIST_WIDTH * EDGE_ROWS;
  for (int i = 0; i < n; i++) {
    int end = d->polyStart[i + 1] < edges ? d->polyStart[i + 1] : edges;
    for (int e = d->polyStart[i]; e < end; e++) border_of(d, i, e, s->edgeData + e * 4);
  }
  int erows = ceil_div(edges, LIST_WIDTH);
  glBindTexture(GL_TEXTURE_2D, s->edgeTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, LIST_WIDTH, erows > 1 ? erows : 1, GL_RGBA, GL_FLOAT, s->edgeData);

  int G = d->grid;
  int limit = LIST_WIDTH * CAND_ROWS;
  for (int q = 0; q < G * G; q++) {
    int start = d->gridStart[q] < limit ? d->gridStart[q] : limit;
    int stop = d->gridStart[q + 1] < limit ? d->gridStart[q + 1] : limit;
    s->gridData[q * 2] = (float)start;
    s->gridData[q * 2 + 1] = (float)(stop - start);
  }
  glBindTexture(GL_TEXTURE_2D, s->gridTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, G, G, GL_RG, GL_FLOAT, s->gridData);

  int usedc = d->gridUsed < limit ? d->gridUsed : limit;
  for (int k = 0; k < usedc; k++) s->candData[k] = (float)d->gridItems[k];
  int crows = ceil_div(usedc, LIST_WIDTH);
  glBindTexture(GL_TEXTURE_2D, s->candTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, LIST_WIDTH, crows > 1 ? crows : 1, GL_RED, GL_FLOAT, s->candData);
  s->dirty = 0;
}

static void set_finish(GLuint prog, const Frame *f) {
  glUniform1f(glGetUniformLocation(prog, "uExposure"), 1.5f);
  glUniform1f(glGetUniformLocation(prog, "uVignette"), 0.42f);
  glUniform1ui(glGetUniformLocation(prog, "uFrame"), (GLuint)(f->frame % 61));
}

static void bind_tex(GLuint prog, int unit, GLuint tex, const char *name) {
  glActiveTexture(GL_TEXTURE0 + unit);
  glBindTexture(GL_TEXTURE_2D, tex);
  glUniform1i(glGetUniformLocation(prog, name), unit);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->dirty) upload(s);
  int pw = c->w, ph = c->h;
  const Diagram *d = &s->diagram;

  double aspect = (double)pw / ph;
  double spanX = sqrt(VIEW_AREA * aspect), spanY = sqrt(VIEW_AREA / aspect);
  double over = fmax(spanX, spanY) / VIEW_LIMIT;
  if (over > 1) {
    spanX /= over;
    spanY /= over;
  }
  double pixel = spanX / pw;
  int halation = halation_on(s) && s->sceneFbo;

  glBindFramebuffer(GL_FRAMEBUFFER, halation ? s->sceneFbo : ss_screen_fbo);
  glViewport(0, 0, pw, ph);
  glDisable(GL_BLEND);
  GLuint g = s->glassProg;
  glUseProgram(g);
  bind_tex(g, 0, s->siteTex, "uSites");
  bind_tex(g, 1, s->edgeTex, "uEdges");
  bind_tex(g, 2, s->gridTex, "uGridTex");
  bind_tex(g, 3, s->candTex, "uCand");
  bind_tex(g, 4, s->lutTex, "uLut");
#define L(name) glGetUniformLocation(g, name)
  glUniform1i(L("uRows"), ceil_div(d->count, SITE_WIDTH));
  glUniform1i(L("uGrid"), d->grid);
  glUniform2f(L("uResolution"), (float)pw, (float)ph);
  glUniform2f(L("uCentre"), 0.5f, 0.5f);
  glUniform2f(L("uSpan"), (float)spanX, (float)spanY);
  glUniform1f(L("uPixel"), (float)pixel);
  glUniform1f(L("uLead"), (float)fmax(0.5 * LEAD_WIDTH * d->spacing * P_num(p, "lead"),
                                      0.5 * LEAD_MIN_PIXELS * c->dpr * pixel));
  glUniform1f(L("uSpacing"), (float)d->spacing);
  glUniform1f(L("uStreakSize"), (float)STREAK_SIZE);
  float light[16];
  for (int m = 0; m < 4; m++) {
    light[m * 4] = (float)s->light.kx[m];
    light[m * 4 + 1] = (float)s->light.ky[m];
    light[m * 4 + 2] = (float)s->light.amp[m];
    light[m * 4 + 3] = (float)s->light.phase[m];
  }
  glUniform4fv(L("uLight[0]"), 4, light);
  glUniform1f(L("uLightAmount"), (float)P_num(p, "light"));
  double time = d->time;
  glUniform4f(L("uDapple"), (float)fmod(time * 0.021, 13), (float)fmod(time * 0.013, 13),
              (float)(29 - fmod(time * 0.034, 29)), (float)fmod(time * 0.027, 29));
  glUniform1f(L("uStreak"), (float)P_num(p, "streak"));
  glUniform1i(L("uGlass"), s->glass);
  glUniform3fv(L("uLeadColour"), 1, s->leadColour);
  glUniform3fv(L("uSheen"), 1, s->sheen);
  glUniform1i(L("uFinal"), halation ? 0 : 1);
#undef L
  set_finish(g, f);
  ss_fullscreen();

  if (halation) {
    glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
    glViewport(0, 0, pw, ph);
    GLuint q = s->presentProg;
    glUseProgram(q);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s->sceneTex);
    glGenerateMipmap(GL_TEXTURE_2D);
    glUniform1i(glGetUniformLocation(q, "uScene"), 0);
    glUniform2f(glGetUniformLocation(q, "uResolution"), (float)pw, (float)ph);
    glUniform1f(glGetUniformLocation(q, "uGlow"), (float)P_num(p, "glow"));
    double size = sqrt((double)pw * ph);
    glUniform3f(glGetUniformLocation(q, "uLod"), (float)fmax(0, log2(size * 0.004)),
                (float)fmax(0, log2(size * 0.012)), (float)fmax(0, log2(size * 0.04)));
    set_finish(q, f);
    ss_fullscreen();
  }
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_scene(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release_scene(s);
  glDeleteProgram(s->glassProg);
  glDeleteProgram(s->presentProg);
  GLuint tex[5] = {s->siteTex, s->edgeTex, s->gridTex, s->candTex, s->lutTex};
  glDeleteTextures(5, tex);
  free_diagram(&s->diagram);
}

const ArtDesc ART = {
    .id = "007",
    .slug = "territories",
    .title = "Territories",
    .title_ko = "영역",
    .statement =
        "Put some points on a plane and give every other point to whichever of them is nearest. Nothing "
        "more is needed for the plane to fall into territories with straight borders: the pattern of a "
        "giraffe\xe2\x80\x99s coat, of drying mud, of cells in a leaf, of the districts served by a town\xe2\x80\x99s "
        "post offices. Descartes drew such a figure for the heavens in 1644; Voronoi gave it its theory in "
        "1908. This work sets the points moving and glazes the result. The borders become lead, the "
        "territories coloured glass, and the light behind the window crosses them all without regard for "
        "who owns what. No pane is ever cut. Each is only the set of places that are closer to one centre "
        "than to any other, and when the centres move the window has no choice but to follow.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the diagram lives on the torus; only the halation target is resized */
    .destroy = destroy,
};
