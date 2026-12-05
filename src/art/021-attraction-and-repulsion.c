/*
 * 021 Attraction and Repulsion — port of gallery/src/artworks/021-attraction-and-repulsion (v1.0.0).
 * Renderer: Lennard-Jones molecular dynamics on the CPU (md.ts, bit-for-bit where IEEE allows);
 * a low-resolution additive stain, a paper ground, and instanced atoms printed over it.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* md.ts relies on separately rounded IEEE operations: no fused multiply-add. */
#if defined(__clang__)
#pragma STDC FP_CONTRACT OFF
#elif defined(__GNUC__)
#pragma GCC optimize("fp-contract=off")
#endif

/* ─────────────────────────────── md.ts ─────────────────────────────── */
#define CUTOFF 2.5
#define RC2 (CUTOFF * CUTOFF)
#define CORE_R2 0.5
#define BOX_WIDTH 192
#define BOX_HEIGHT 108
#define DT 0.01
#define SKIN 0.4
#define SHELL 1.5
#define SPEED_LIMIT 12.0
#define ORDER_MEMORY 0.3
#define FLOW_MEMORY 0.5
#define LIST_RANGE (CUTOFF + SKIN)
#define LIST_RANGE2 (LIST_RANGE * LIST_RANGE)
#define SHELL2 (SHELL * SHELL)
#define SQRT3 1.7320508075688772
#define TWO_31 2147483648.0
#define PHASE_ONE (1 << 30)
#define T_FLOOR 0.05
#define COMPOSED_SPACING 1.125
#define GRAIN_SPACING 17
#define OPENING_VAPOUR 0.022
#define SETTLE_STEPS 160
#define SETTLE_COUPLING 2.0
#define GAS_CLEARANCE 1.02

static double SHIFT_A, SHIFT_C;

static void shift_init(void) {
  double rc_inv2 = 1.0 / RC2;
  double rc_inv6 = rc_inv2 * rc_inv2 * rc_inv2;
  SHIFT_A = 6 * rc_inv6 * rc_inv6 * rc_inv2 - 3 * rc_inv6 * rc_inv2;
  SHIFT_C = -7 * rc_inv6 * rc_inv6 + 4 * rc_inv6;
}

static uint32_t mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

typedef struct { uint32_t key, n; } Counter;
static Counter counter_make(uint32_t seed, uint32_t stream) {
  Counter c = {mix32(seed ^ mix32(stream + 0x9e3779b9u)), 0};
  return c;
}
static double counter_next(Counter *c) {
  ++c->n;
  return mix32(c->key + c->n * 0x9e3779b1u) / 4294967296.0;
}

static const double JOURNEY_KEYS[9][2] = {
    {0.0, -0.045}, {0.12, -0.02}, {0.34, 0.03}, {0.46, 0.07}, {0.53, 0.26},
    {0.6, 0.26},   {0.67, -0.13}, {0.8, -0.1},  {1.0, -0.045},
};

static double journey_deviation(double u) {
  double p = u - floor(u);
  for (int k = 1; k < 9; k++) {
    if (p <= JOURNEY_KEYS[k][0]) {
      double u0 = JOURNEY_KEYS[k - 1][0], d0 = JOURNEY_KEYS[k - 1][1];
      double u1 = JOURNEY_KEYS[k][0], d1 = JOURNEY_KEYS[k][1];
      double s = (p - u0) / (u1 - u0);
      return d0 + (d1 - d0) * s * s * (3 - 2 * s);
    }
  }
  return JOURNEY_KEYS[8][1];
}

typedef struct { double temperature, journey, cycle, coupling; } BathOptions;

typedef struct {
  double width, height;
  int count;
  uint32_t seed;
  double *x, *y, *vx, *vy, *fx, *fy, *x0, *y0;
  double potential;
  long steps;
  int phase;
  double bath;
  float *orderRe, *orderIm, *bonds, *flowX, *flowY, *sumRe, *sumIm;
  uint8_t *sumN;
  int observed;
  int ncx, ncy;
  int *head, *next, *start, *list;
  int list_len;
  int listed;
  BathOptions options;
  int phaseStep;
  uint32_t salt;
} Matter;

static void matter_init(Matter *m, double width, double height, int count, uint32_t seed) {
  memset(m, 0, sizeof *m);
  m->ncx = (int)floor(width / LIST_RANGE);
  m->ncy = (int)floor(height / LIST_RANGE);
  m->width = width;
  m->height = height;
  m->count = count;
  m->seed = seed;
  m->phase = (int)floor(0.1 * PHASE_ONE + 0.5); /* PHASE_START */
  size_t n = (size_t)count;
  double **d[] = {&m->x, &m->y, &m->vx, &m->vy, &m->fx, &m->fy, &m->x0, &m->y0};
  for (int i = 0; i < 8; i++) *d[i] = calloc(n, sizeof(double));
  float **f[] = {&m->orderRe, &m->orderIm, &m->bonds, &m->flowX, &m->flowY, &m->sumRe, &m->sumIm};
  for (int i = 0; i < 7; i++) *f[i] = calloc(n, sizeof(float));
  m->sumN = calloc(n, 1);
  m->head = calloc((size_t)(m->ncx * m->ncy), sizeof(int));
  m->next = calloc(n, sizeof(int));
  m->start = calloc(n + 1, sizeof(int));
  m->list_len = count * 16 > 64 ? count * 16 : 64;
  m->list = calloc((size_t)m->list_len, sizeof(int));
  m->options.temperature = 0.4;
  m->options.cycle = 1;
}

static void matter_free(Matter *m) {
  void *p[] = {m->x, m->y, m->vx, m->vy, m->fx, m->fy, m->x0, m->y0, m->orderRe, m->orderIm,
               m->bonds, m->flowX, m->flowY, m->sumRe, m->sumIm, m->sumN, m->head, m->next,
               m->start, m->list};
  for (size_t i = 0; i < sizeof p / sizeof p[0]; i++) free(p[i]);
  memset(m, 0, sizeof *m);
}

static void matter_configure(Matter *m, BathOptions o) {
  m->options = o;
  m->phaseStep = o.cycle > 0 ? (int)floor(PHASE_ONE / o.cycle + 0.5) : 0;
}

static double matter_target(const Matter *m) {
  const BathOptions *o = &m->options;
  double t = o->temperature + o->journey * journey_deviation((double)m->phase / PHASE_ONE);
  return t > T_FLOOR ? t : T_FLOOR;
}

static void build_list(Matter *m) {
  int n = m->count, ncx = m->ncx, ncy = m->ncy;
  double w = m->width, h = m->height, hw = 0.5 * w, hh = 0.5 * h;
  double *x = m->x, *y = m->y;
  int *head = m->head, *next = m->next, *start = m->start;
  for (int c = 0; c < ncx * ncy; c++) head[c] = -1;
  for (int i = n - 1; i >= 0; i--) {
    double xi = x[i], yi = y[i];
    xi -= w * floor(xi / w);
    yi -= h * floor(yi / h);
    if (!(xi >= 0 && xi < w)) xi = 0;
    if (!(yi >= 0 && yi < h)) yi = 0;
    x[i] = xi;
    y[i] = yi;
    m->x0[i] = xi;
    m->y0[i] = yi;
    int cx = (int)floor((xi / w) * ncx), cy = (int)floor((yi / h) * ncy);
    if (cx >= ncx) cx = ncx - 1;
    if (cy >= ncy) cy = ncy - 1;
    int c = cy * ncx + cx;
    next[i] = head[c];
    head[c] = i;
  }
  int mm = 0;
  for (int i = 0; i < n; i++) {
    start[i] = mm;
    if (mm + 256 > m->list_len) {
      m->list_len *= 2;
      m->list = realloc(m->list, (size_t)m->list_len * sizeof(int));
    }
    int *list = m->list;
    double xi = x[i], yi = y[i];
    int cx = (int)floor((xi / w) * ncx), cy = (int)floor((yi / h) * ncy);
    if (cx >= ncx) cx = ncx - 1;
    if (cy >= ncy) cy = ncy - 1;
    for (int s = 0; s < 5; s++) {
      int j;
      if (s == 0) {
        j = next[i];
      } else {
        int ox = cx + (s == 2 ? -1 : s == 3 ? 0 : 1);
        int oy = cy + (s == 1 ? 0 : 1);
        if (ox < 0) ox += ncx;
        else if (ox >= ncx) ox -= ncx;
        if (oy >= ncy) oy -= ncy;
        j = head[oy * ncx + ox];
      }
      while (j >= 0) {
        double dx = xi - x[j], dy = yi - y[j];
        if (dx > hw) dx -= w;
        else if (dx < -hw) dx += w;
        if (dy > hh) dy -= h;
        else if (dy < -hh) dy += h;
        if (dx * dx + dy * dy < LIST_RANGE2 && mm < m->list_len) list[mm++] = j;
        j = next[j];
      }
    }
  }
  start[n] = mm;
  m->listed = 1;
}

static int stale(const Matter *m) {
  double limit = 0.25 * SKIN * SKIN;
  for (int i = 0; i < m->count; i++) {
    double dx = m->x[i] - m->x0[i], dy = m->y[i] - m->y0[i];
    if (!(dx * dx + dy * dy <= limit)) return 1;
  }
  return 0;
}

static void forces(Matter *m) {
  if (!m->listed || stale(m)) build_list(m);
  int n = m->count;
  double w = m->width, h = m->height, hw = 0.5 * w, hh = 0.5 * h;
  const double *x = m->x, *y = m->y;
  double *fx = m->fx, *fy = m->fy;
  const int *start = m->start, *list = m->list;
  double a8 = 8 * SHIFT_A;
  memset(fx, 0, sizeof(double) * (size_t)n);
  memset(fy, 0, sizeof(double) * (size_t)n);
  double energy = 0;
  for (int i = 0; i < n; i++) {
    double xi = x[i], yi = y[i], fxi = 0, fyi = 0;
    int end = start[i + 1];
    for (int k = start[i]; k < end; k++) {
      int j = list[k];
      double dx = xi - x[j], dy = yi - y[j];
      if (dx > hw) dx -= w;
      else if (dx < -hw) dx += w;
      if (dy > hh) dy -= h;
      else if (dy < -hh) dy += h;
      double r2 = dx * dx + dy * dy;
      if (r2 < RC2) {
        if (r2 < CORE_R2) r2 = CORE_R2;
        double i2 = 1 / r2;
        double i6 = i2 * i2 * i2;
        double f = 24 * i2 * i6 * (2 * i6 - 1) - a8;
        energy += i6 * (i6 - 1) + SHIFT_A * r2 + SHIFT_C;
        double gx = f * dx, gy = f * dy;
        fxi += gx;
        fyi += gy;
        fx[j] -= gx;
        fy[j] -= gy;
      }
    }
    fx[i] += fxi;
    fy[i] += fyi;
  }
  m->potential = 4 * energy;
}

static void matter_refresh(Matter *m) {
  m->listed = 0;
  forces(m);
}

static void matter_step(Matter *m) {
  int n = m->count;
  double *x = m->x, *y = m->y, *vx = m->vx, *vy = m->vy, *fx = m->fx, *fy = m->fy;
  double half = 0.5 * DT;
  for (int i = 0; i < n; i++) {
    double ux = vx[i] + half * fx[i], uy = vy[i] + half * fy[i];
    vx[i] = ux;
    vy[i] = uy;
    x[i] += DT * ux;
    y[i] += DT * uy;
  }
  forces(m);
  double T = matter_target(m);
  m->bath = T;
  double g = m->options.coupling * DT;
  double limit = SPEED_LIMIT * SPEED_LIMIT;
  if (g > 0) {
    double c = (1 - 0.5 * g) / (1 + 0.5 * g);
    double s = sqrt((1 - c * c) * T) * SQRT3;
    uint32_t key = mix32(m->seed ^ m->salt ^ mix32((uint32_t)m->steps + 0x632be5abu));
    for (int i = 0; i < n; i++) {
      uint32_t a = mix32(key + (uint32_t)i * 0x9e3779b1u);
      uint32_t b = mix32(a ^ 0x68e31da4u);
      double ux = c * (vx[i] + half * fx[i]) + s * (a / TWO_31 - 1);
      double uy = c * (vy[i] + half * fy[i]) + s * (b / TWO_31 - 1);
      if (!(ux * ux + uy * uy < limit)) ux = uy = 0;
      vx[i] = ux;
      vy[i] = uy;
    }
  } else {
    for (int i = 0; i < n; i++) {
      double ux = vx[i] + half * fx[i], uy = vy[i] + half * fy[i];
      if (!(ux * ux + uy * uy < limit)) ux = uy = 0;
      vx[i] = ux;
      vy[i] = uy;
    }
  }
  m->steps++;
  m->phase += m->phaseStep;
  if (m->phase >= PHASE_ONE) m->phase -= PHASE_ONE;
}

static void measure(Matter *m, float *re, float *im, uint8_t *nb) {
  if (!m->listed) build_list(m);
  int n = m->count;
  double w = m->width, h = m->height, hw = 0.5 * w, hh = 0.5 * h;
  const double *x = m->x, *y = m->y;
  memset(re, 0, sizeof(float) * (size_t)n);
  memset(im, 0, sizeof(float) * (size_t)n);
  memset(nb, 0, (size_t)n);
  for (int i = 0; i < n; i++) {
    double xi = x[i], yi = y[i];
    int end = m->start[i + 1];
    for (int k = m->start[i]; k < end; k++) {
      int j = m->list[k];
      double dx = xi - x[j], dy = yi - y[j];
      if (dx > hw) dx -= w;
      else if (dx < -hw) dx += w;
      if (dy > hh) dy -= h;
      else if (dy < -hh) dy += h;
      double r2 = dx * dx + dy * dy;
      if (r2 < SHELL2 && r2 > 0) {
        double ar = dx * dx - dy * dy, ai = 2 * dx * dy;
        double br = ar * dx - ai * dy, bi = ar * dy + ai * dx;
        double s = 1 / (r2 * r2 * r2);
        double cr = (br * br - bi * bi) * s, ci = 2 * br * bi * s;
        re[i] = (float)(re[i] + cr);
        im[i] = (float)(im[i] + ci);
        re[j] = (float)(re[j] + cr);
        im[j] = (float)(im[j] + ci);
        nb[i]++;
        nb[j]++;
      }
    }
  }
}

static void matter_observe(Matter *m, double elapsed) {
  measure(m, m->sumRe, m->sumIm, m->sumN);
  double k = m->observed ? elapsed / (elapsed + ORDER_MEMORY) : 1;
  double q = m->observed ? elapsed / (elapsed + FLOW_MEMORY) : 1;
  for (int i = 0; i < m->count; i++) {
    m->orderRe[i] = (float)(m->orderRe[i] + k * (m->sumRe[i] / 6.0 - m->orderRe[i]));
    m->orderIm[i] = (float)(m->orderIm[i] + k * (m->sumIm[i] / 6.0 - m->orderIm[i]));
    m->bonds[i] = (float)(m->bonds[i] + k * (m->sumN[i] - m->bonds[i]));
    m->flowX[i] = (float)(m->flowX[i] + q * (m->vx[i] - m->flowX[i]));
    m->flowY[i] = (float)(m->flowY[i] + q * (m->vy[i] - m->flowY[i]));
  }
  m->observed = 1;
}

static void matter_settle(Matter *m, double T, int steps) {
  BathOptions options = m->options;
  int phaseStep = m->phaseStep, phase = m->phase;
  long clock = m->steps;
  m->options.temperature = T;
  m->options.journey = 0;
  m->options.cycle = 0;
  m->options.coupling = SETTLE_COUPLING;
  m->phaseStep = 0;
  m->salt = 0x7f4a7c15u;
  for (int k = 0; k < steps; k++) {
    matter_step(m);
    if (steps - k <= 96 && (steps - k) % 3 == 1) matter_observe(m, 3 * DT);
  }
  m->salt = 0;
  m->options = options;
  m->phaseStep = phaseStep;
  m->phase = phase;
  m->steps = clock;
}

static void matter_thermalise(Matter *m, double T, uint32_t stream) {
  int n = m->count;
  Counter rand = counter_make(m->seed, stream);
  double s = sqrt(T) * SQRT3, px = 0, py = 0;
  for (int i = 0; i < n; i++) {
    m->vx[i] = s * (2 * counter_next(&rand) - 1);
    m->vy[i] = s * (2 * counter_next(&rand) - 1);
    px += m->vx[i];
    py += m->vy[i];
  }
  px /= n;
  py /= n;
  for (int i = 0; i < n; i++) {
    m->vx[i] -= px;
    m->vy[i] -= py;
  }
}

/* ─────────────────────────── opening states ─────────────────────────── */
static double compose_noise(uint32_t seed, int gx, int gy, double u, double v) {
  double px = u * gx, py = v * gy;
  double ix = floor(px), iy = floor(py);
  double tx = px - ix, ty = py - iy;
  double sx = tx * tx * tx * (tx * (tx * 6 - 15) + 10);
  double sy = ty * ty * ty * (ty * (ty * 6 - 15) + 10);
#define AT(I, J)                                                                                  \
  (mix32(seed ^ mix32((uint32_t)((((int)(I) % gx) + gx) % gx * 7919 +                             \
                                 (((int)(J) % gy) + gy) % gy * 104729 + 17))) /                    \
   4294967296.0)
  double a00 = AT(ix, iy), a10 = AT(ix + 1, iy), a01 = AT(ix, iy + 1), a11 = AT(ix + 1, iy + 1);
#undef AT
  double top = a00 + (a10 - a00) * sx;
  double bottom = a01 + (a11 - a01) * sx;
  return top + (bottom - top) * sy;
}

static double wrapd(double d, double period) {
  /* JS Math.round: floor(x + 0.5) */
  return d - period * floor(d / period + 0.5);
}

static const double *g_weight;
static int by_weight(const void *pa, const void *pb) {
  int p = *(const int *)pa, q = *(const int *)pb;
  double d = g_weight[q] - g_weight[p];
  if (d > 0) return 1;
  if (d < 0) return -1;
  return p - q;
}

typedef struct {
  Matter *m;
  int *bucketHead, *bucketNext;
  int bx, by;
  int placed;
} Placer;

static int crowded(const Placer *pl, double px, double py, double clearance) {
  const double cell = 1.0;
  const Matter *m = pl->m;
  int bx = pl->bx, by = pl->by;
  int cx = (int)floor(px / cell), cy = (int)floor(py / cell);
  int r = (int)ceil(clearance / cell);
  for (int oy = -r; oy <= r; oy++) {
    for (int ox = -r; ox <= r; ox++) {
      int c = (((cy + oy) % by) + by) % by * bx + ((((cx + ox) % bx) + bx) % bx);
      for (int j = pl->bucketHead[c]; j >= 0; j = pl->bucketNext[j]) {
        double dx = wrapd(px - m->x[j], m->width), dy = wrapd(py - m->y[j], m->height);
        if (dx * dx + dy * dy < clearance * clearance) return 1;
      }
    }
  }
  return 0;
}

static void place(Placer *pl, double px, double py) {
  int cyy = (int)floor(py), cxx = (int)floor(px);
  if (cyy > pl->by - 1) cyy = pl->by - 1;
  if (cxx > pl->bx - 1) cxx = pl->bx - 1;
  int c = cyy * pl->bx + cxx;
  pl->m->x[pl->placed] = px;
  pl->m->y[pl->placed] = py;
  pl->bucketNext[pl->placed] = pl->bucketHead[c];
  pl->bucketHead[c] = pl->placed;
  pl->placed++;
}

static void compose(Matter *m, double T, int gas) {
  double w = m->width, h = m->height;
  int n = m->count;
  Counter rand = counter_make(m->seed, 1);
  const double a = COMPOSED_SPACING;

  int gx = (int)floor(w / GRAIN_SPACING + 0.5), gy = (int)floor(h / GRAIN_SPACING + 0.5);
  if (gx < 2) gx = 2;
  if (gy < 2) gy = 2;
  int grains = gx * gy;
  double *sx = malloc(sizeof(double) * (size_t)grains), *sy = malloc(sizeof(double) * (size_t)grains);
  double *ux = malloc(sizeof(double) * (size_t)grains), *uy = malloc(sizeof(double) * (size_t)grains);
  for (int g = 0; g < grains; g++) {
    sx[g] = (((g % gx) + 0.1 + 0.8 * counter_next(&rand)) * w) / gx;
    sy[g] = (((g / gx) + 0.1 + 0.8 * counter_next(&rand)) * h) / gy;
    double px, py, d;
    do {
      px = 2 * counter_next(&rand) - 1;
      py = 2 * counter_next(&rand) - 1;
      d = px * px + py * py;
    } while (d > 1 || d < 0.01);
    double s = 1 / sqrt(d);
    ux[g] = px * s;
    uy[g] = py * s;
  }

  int nsites = 0, cap = 0;
  double *sitesX = NULL, *sitesY = NULL, *weight = NULL;
  if (!gas) { /* sites are never used by the gas opening and draw no random numbers */
    double reach = 1.8 * fmax(w / gx, h / gy);
    int span = (int)ceil(reach / (a * 0.5 * SQRT3)) + 1;
    uint32_t noiseSeed = mix32(m->seed ^ 0x51ed270bu);
    int cellsX = (int)floor(w / 38 + 0.5), cellsY = (int)floor(h / 38 + 0.5);
    if (cellsX < 2) cellsX = 2;
    if (cellsY < 2) cellsY = 2;
    for (int g = 0; g < grains; g++) {
      double e1x = a * ux[g], e1y = a * uy[g];
      double e2x = a * (0.5 * ux[g] - 0.5 * SQRT3 * uy[g]);
      double e2y = a * (0.5 * uy[g] + 0.5 * SQRT3 * ux[g]);
      for (int i = -span; i <= span; i++) {
        for (int j = -span; j <= span; j++) {
          double ox = i * e1x + j * e2x, oy = i * e1y + j * e2y;
          double own = ox * ox + oy * oy;
          if (own > reach * reach) continue;
          double px = sx[g] + ox, py = sy[g] + oy;
          int mine = 1;
          for (int k = 0; k < grains && mine; k++) {
            if (k == g) continue;
            double dx = wrapd(px - sx[k], w), dy = wrapd(py - sy[k], h);
            if (dx * dx + dy * dy < own) mine = 0;
          }
          if (!mine) continue;
          double qx = px - w * floor(px / w), qy = py - h * floor(py / h);
          double u = qx / w, v = qy / h;
          if (nsites == cap) {
            cap = cap ? cap * 2 : 32768;
            sitesX = realloc(sitesX, sizeof(double) * (size_t)cap);
            sitesY = realloc(sitesY, sizeof(double) * (size_t)cap);
            weight = realloc(weight, sizeof(double) * (size_t)cap);
          }
          sitesX[nsites] = qx;
          sitesY[nsites] = qy;
          weight[nsites] = compose_noise(noiseSeed, cellsX, cellsY, u, v) +
                           0.5 * compose_noise(noiseSeed + 1, cellsX * 2, cellsY * 2, u, v) +
                           0.22 * compose_noise(noiseSeed + 2, cellsX * 4, cellsY * 4, u, v);
          nsites++;
        }
      }
    }
  }
  int *order = malloc(sizeof(int) * (size_t)(nsites ? nsites : 1));
  for (int i = 0; i < nsites; i++) order[i] = i;
  g_weight = weight;
  if (nsites) qsort(order, (size_t)nsites, sizeof(int), by_weight);

  Placer pl;
  pl.m = m;
  pl.bx = (int)ceil(w);
  pl.by = (int)ceil(h);
  pl.bucketHead = malloc(sizeof(int) * (size_t)(pl.bx * pl.by));
  pl.bucketNext = malloc(sizeof(int) * (size_t)n);
  for (int i = 0; i < pl.bx * pl.by; i++) pl.bucketHead[i] = -1;
  for (int i = 0; i < n; i++) pl.bucketNext[i] = -1;
  pl.placed = 0;

  int vapour = gas ? n : (int)floor(OPENING_VAPOUR * n + 0.5);
  int body = n - vapour;
  for (int k = 0; k < nsites && pl.placed < body; k++) {
    int s = order[k];
    if (!crowded(&pl, sitesX[s], sitesY[s], 0.97)) place(&pl, sitesX[s], sitesY[s]);
  }
  double clearance = gas ? GAS_CLEARANCE : 1.6;
  long tries = 0;
  while (pl.placed < n) {
    double px = counter_next(&rand) * w;
    double py = counter_next(&rand) * h;
    if (!crowded(&pl, px, py, clearance)) place(&pl, px, py);
    else if (++tries % 4000 == 0 && clearance > 0.98) clearance -= 0.05;
  }

  free(sx); free(sy); free(ux); free(uy);
  free(sitesX); free(sitesY); free(weight); free(order);
  free(pl.bucketHead); free(pl.bucketNext);

  matter_thermalise(m, T, 7);
  matter_refresh(m);
  matter_settle(m, T, SETTLE_STEPS);
}

/* ───────────────────────────── artwork.ts ───────────────────────────── */
#define DRIFT_SPEED 0.22
#define DOT_RADIUS 0.43
#define STREAK_TIME 0.7
#define WASH_SIGMA 1.15
#define FLOATS_PER_ATOM 10

#define VIEW_GLSL \
    "uniform vec2 uBox;\n" \
    "uniform vec2 uCentre;\n" \
    "uniform vec2 uSpan;\n" \
    "uniform vec2 uRes;\n" \
    "uniform float uLead;\n" \
    "\n" \
    "// Where an atom is on the canvas, in pixels: its nearest image to the centre of the view.\n" \
    "vec2 toPixels(vec2 p) {\n" \
    "  vec2 d = p - uCentre;\n" \
    "  d -= uBox * floor(d / uBox + 0.5);\n" \
    "  return (d / uSpan + 0.5) * uRes;\n" \
    "}\n" \
    "\n" \


static const char *WASH_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec2 aPos;\n"
    "layout(location = 1) in vec2 aVel;\n"
    "uniform float uReach; // half size of the quad, pixels of the wash buffer\n"
    "out vec2 vOffset;\n"
    VIEW_GLSL
    "void main() {\n"
    "  vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)) * 2.0 - 1.0;\n"
    "  vOffset = corner * 3.0;\n"
    "  vec2 pixel = toPixels(aPos + aVel * uLead) + corner * uReach;\n"
    "  gl_Position = vec4(pixel / uRes * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *WASH_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vOffset;\n"
    "uniform float uDeposit;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float g = exp(-0.5 * dot(vOffset, vOffset)) - 0.0111;\n"
    "  o = vec4(max(g, 0.0) * uDeposit);\n"
    "}\n";

static const char *GROUND_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uWash;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uRes;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uGain;\n"
    "uniform float uStain;\n"
    "uniform float uDpr;\n"
    "uniform uint uFrame;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "float hash(uvec2 p, uint s) {\n"
    "  uint n = p.x * 1973u + p.y * 9277u + s * 26699u;\n"
    "  n = (n ^ 61u) ^ (n >> 16u); n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;\n"
    "  return float(n >> 8u) / 16777216.0;\n"
    "}\n"
    "\n"
    "float valueNoise(vec2 p, uint s) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  uvec2 q = uvec2(ivec2(i) + 32768);\n"
    "  float a = hash(q, s);\n"
    "  float b = hash(q + uvec2(1u, 0u), s);\n"
    "  float c = hash(q + uvec2(0u, 1u), s);\n"
    "  float d = hash(q + uvec2(1u, 1u), s);\n"
    "  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
    "}\n"
    "\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 px = gl_FragCoord.xy / uDpr;\n"
    "  float body = texture(uWash, vUv).r * uGain;\n"
    "  // Sheet: long fibres, a finer tooth, a slow unevenness.\n"
    "  float fibre = valueNoise(px * vec2(0.045, 0.6), 1u) + valueNoise(px.yx * vec2(0.05, 0.7) + 91.0, 2u) - 1.0;\n"
    "  float tooth = valueNoise(px * 0.85, 3u) - 0.5;\n"
    "  float cloud = valueNoise(px * 0.006, 4u) - 0.5;\n"
    "\n"
    "  vec3 c = uBackground;\n"
    "  float soak = 1.0 - exp(-1.6 * body);\n"
    "  if (uDark > 0.5) {\n"
    "    c *= 1.0 + 0.5 * cloud + 0.25 * tooth;\n"
    "    c += ramp(0.12) * (0.16 * soak + 0.1 * soak * soak) * uStain;\n"
    "    c += ramp(0.5) * 0.035 * smoothstep(0.02, 0.5, body) * (1.0 - soak) * uStain;\n"
    "  } else {\n"
    "    c *= 1.0 + 0.015 * fibre + 0.02 * tooth + 0.035 * cloud;\n"
    "    // The stain soaks a little further than the ink, and is darkest where the body is densest.\n"
    "    vec3 stain = ramp(0.0);\n"
    "    float take = (0.45 * soak + 0.3 * soak * soak) * uStain;\n"
    "    c = mix(c, c * stain / max(uBackground, vec3(0.05)), min(1.0, take * (1.0 + 0.5 * tooth)));\n"
    "  }\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.18, 1.0, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.085, 0.34, uDark) * vignette;\n"
    "  c += (hash(uvec2(gl_FragCoord.xy), uFrame + 7u) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const char *ATOM_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec2 aPos;\n"
    "layout(location = 1) in vec2 aVel;\n"
    "layout(location = 2) in vec2 aFlow;\n"
    "layout(location = 3) in vec2 aOrder;\n"
    "layout(location = 4) in float aBonds;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uRadius;   // sigma\n"
    "uniform float uStreak;   // tau\n"
    "uniform float uTurn;     // where on the tone scale 0 deg falls, in turns\n"
    "uniform int uReading;\n"
    "uniform float uDpr;\n"
    "flat out vec2 vHead;\n"
    "flat out vec2 vTail;\n"
    "flat out vec2 vShape;    // radius (px), weight\n"
    "flat out vec3 vInk;\n"
    VIEW_GLSL
    "float hash(uint n) {\n"
    "  n = (n ^ 61u) ^ (n >> 16u); n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;\n"
    "  return float(n >> 8u) / 16777216.0;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  uint id = uint(gl_InstanceID);\n"
    "  float h0 = hash(id * 747796405u + 2891336453u);\n"
    "  float h1 = hash(id * 2654435761u + 97u);\n"
    "\n"
    "  float scale = uRes.y / uSpan.y;             // pixels per sigma\n"
    "  vec2 head = toPixels(aPos + aVel * uLead);\n"
    "  // Atoms held in place by their neighbours leave no tail; atoms in flight do.\n"
    "  float unbound = 1.0 - smoothstep(0.4, 2.6, aBonds);\n"
    "  vec2 reach = aFlow * uStreak * unbound * scale;\n"
    "  float len = length(reach);\n"
    "  float most = 2.6 * uRadius * scale;\n"
    "  if (len > most) reach *= most / len;\n"
    "  vHead = head;\n"
    "  vTail = head - reach;\n"
    "\n"
    "  float mag = length(aOrder);\n"
    "  float condensed = smoothstep(0.4, 3.2, aBonds);\n"
    "  float crystal = smoothstep(0.42, 0.74, mag) * smoothstep(3.6, 5.0, aBonds);\n"
    "  // The orientation of the lattice around this atom (arg psi6, one turn per 60 deg) as a tone:\n"
    "  // a triangle wave, so that every tone is as likely as any other and the scale has no seam.\n"
    "  float grain = abs(fract(atan(aOrder.y, aOrder.x) / 6.2831853 + uTurn) * 2.0 - 1.0);\n"
    "  float loose = mix(0.1 + 0.3 * uDark, 0.34 + 0.06 * uDark, condensed);\n"
    "  float t;\n"
    "  if (uReading == 0) t = mix(loose, mix(0.14, 1.0, grain), crystal);\n"
    "  else if (uReading == 1) t = mix(loose, 0.86, crystal);\n"
    "  else t = 0.62;\n"
    "  t += 0.05 * (h0 - 0.5);\n"
    "\n"
    "  vec3 ink = texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "  float weight = uReading == 2 ? 0.92 : mix(0.62 + 0.3 * uDark, 1.0, condensed);\n"
    "  float radius = uRadius * scale * mix(0.93, 1.05, h1) * mix(0.9, 1.0, condensed);\n"
    "  float least = 0.6 * uDpr;\n"
    "  vShape = vec2(max(radius, least), weight * min(1.0, (radius * radius) / (least * least)));\n"
    "\n"
    "  if (uDark > 0.5) {\n"
    "    vec2 v = head / uRes - 0.5;\n"
    "    float vignette = smoothstep(0.18, 1.0, dot(v, v) * 2.0);\n"
    "    vInk = ink * (1.0 - 0.34 * vignette);\n"
    "  } else {\n"
    "    // Printed by multiplication: the ink, relative to the sheet it lies on.\n"
    "    vInk = min(vec3(1.0), ink / max(uBackground, vec3(0.05)));\n"
    "  }\n"
    "\n"
    "  vec2 lo = min(vHead, vTail);\n"
    "  vec2 hi = max(vHead, vTail);\n"
    "  float pad = vShape.x + 1.5;\n"
    "  vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));\n"
    "  vec2 pixel = mix(lo - pad, hi + pad, corner);\n"
    "  gl_Position = vec4(pixel / uRes * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *ATOM_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "flat in vec2 vHead;\n"
    "flat in vec2 vTail;\n"
    "flat in vec2 vShape;\n"
    "flat in vec3 vInk;\n"
    "uniform float uDark;\n"
    "uniform float uDpr;\n"
    "out vec4 o;\n"
    "\n"
    "float hash(uvec2 p) {\n"
    "  uint n = p.x * 1973u + p.y * 9277u + 3u * 26699u;\n"
    "  n = (n ^ 61u) ^ (n >> 16u); n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;\n"
    "  return float(n >> 8u) / 16777216.0;\n"
    "}\n"
    "\n"
    "// The tooth of the sheet (the same noise the ground uses).\n"
    "float tooth(vec2 p) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  uvec2 q = uvec2(ivec2(i) + 32768);\n"
    "  return mix(mix(hash(q), hash(q + uvec2(1u, 0u)), f.x), mix(hash(q + uvec2(0u, 1u)), hash(q + uvec2(1u, 1u)), f.x), f.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = gl_FragCoord.xy;\n"
    "  vec2 pa = p - vHead;\n"
    "  vec2 ba = vTail - vHead;\n"
    "  float along = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);\n"
    "  // The tail thins and pales away from the atom.\n"
    "  float r = vShape.x * (1.0 - 0.62 * along);\n"
    "  float d = length(pa - ba * along);\n"
    "  float cover = clamp(r - d + 0.5, 0.0, 1.0) * vShape.y * (1.0 - 0.7 * along);\n"
    "  float q = d / max(r, 1e-3);\n"
    "  if (uDark > 0.5) {\n"
    "    // Light: a soft core.\n"
    "    o = vec4(vInk * cover * (1.0 - 0.35 * smoothstep(0.0, 1.0, q)), 1.0);\n"
    "  } else {\n"
    "    // A printed dot: ink gathers at the rim and misses the hollows of the sheet.\n"
    "    float rim = mix(0.84, 1.0, smoothstep(0.3, 1.0, q));\n"
    "    float miss = tooth(p / uDpr * 0.85);\n"
    "    float take = cover * rim * (1.0 - 0.3 * miss * miss);\n"
    "    o = vec4(mix(vec3(1.0), vInk, take), 1.0);\n"
    "  }\n"
    "}\n";
#define STATEMENT \
    "What is drawn here is dots, and the dots do nothing but move. The thing that moves them is " \
    "not drawn: a single curve, of the kind John Lennard-Jones introduced in 1924 to account " \
    "for the behaviour of argon, which says how hard two atoms push or pull at each distance. " \
    "Too close, a wall; a little further, a shallow well; far away, nothing. From that one " \
    "sentence, repeated between every pair, come the three states of matter and the passages " \
    "between them: vapour that finds itself and becomes a drop, a drop that locks into rows, " \
    "rows that meet at the wrong angle and leave a seam. The dark and the light patches are not " \
    "different substances. They are the same crystal, turned."

static const ParamDef PARAMS[] = {
    {"temperature", P_NUM, 0.36}, {"journey", P_NUM, 1},
    {"period", P_NUM, 300},       {"tempo", P_NUM, 3},
    {"coupling", P_NUM, 0.5},     {"density", P_NUM, 0.4},
    {"opening", P_STR, 0, "crystal"}, {"reading", P_STR, 0, "grain"},
    {"palette", P_STR, 0, "vermilion"}, {"scale", P_NUM, 1},
    {"drift", P_NUM, 1},          {"dot", P_NUM, 1},
    {"streak", P_NUM, 1},         {"stain", P_NUM, 1},
};

static const RefDef REFS[] = {
    {192410, ""},
    {192410, "opening=gas"},
    {196407, "opening=gas temperature=0.3"},
    {192410, "temperature=0.4"},
    {271828, "palette=ink"},
    {314159, "palette=ember"},
};

typedef struct {
  const ArtCtx *ctx;
  GLuint wash_prog, ground_prog, atom_prog;
  GLuint atom_vao, instance_buf, lut;
  GLuint wash_tex, wash_fbo;
  int wash_w, wash_h;
  Matter matter;
  float *instances;
  double drift_angle, turn;
  float background[3];
  int dark;
} State;

static const int WASH_DIVISOR[3] = {6, 4, 3}; /* low, medium, high */

static void release_wash(State *s) {
  if (s->wash_fbo) glDeleteFramebuffers(1, &s->wash_fbo);
  if (s->wash_tex) glDeleteTextures(1, &s->wash_tex);
  s->wash_fbo = s->wash_tex = 0;
}

static void allocate_wash(State *s) {
  release_wash(s);
  int d = WASH_DIVISOR[s->ctx->quality];
  s->wash_w = (s->ctx->w + d - 1) / d;
  s->wash_h = (s->ctx->h + d - 1) / d;
  if (s->wash_w < 2) s->wash_w = 2;
  if (s->wash_h < 2) s->wash_h = 2;
  s->wash_tex = ss_texture(s->wash_w, s->wash_h, GL_R16F, GL_RED, GL_HALF_FLOAT, GL_LINEAR,
                           GL_CLAMP_TO_EDGE, NULL);
  s->wash_fbo = ss_fbo(s->wash_tex);
}

static BathOptions bath_options(const Params *p, double timestep) {
  BathOptions o;
  o.temperature = P_num(p, "temperature");
  o.journey = P_num(p, "journey");
  o.cycle = P_num(p, "period") * P_num(p, "tempo") / timestep;
  o.coupling = P_num(p, "coupling");
  return o;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  shift_init();

  s->wash_prog = ss_program(WASH_VERTEX, WASH_FRAGMENT);
  s->ground_prog = ss_program(SS_FULLSCREEN_VERTEX, GROUND_FRAGMENT);
  s->atom_prog = ss_program(ATOM_VERTEX, ATOM_FRAGMENT);

  glGenVertexArrays(1, &s->atom_vao);
  glGenBuffers(1, &s->instance_buf);
  glBindVertexArray(s->atom_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->instance_buf);
  const GLsizei stride = FLOATS_PER_ATOM * 4;
  for (int i = 0; i < 4; i++) {
    glEnableVertexAttribArray((GLuint)i);
    glVertexAttribPointer((GLuint)i, 2, GL_FLOAT, GL_FALSE, stride, (const void *)(size_t)(i * 8));
    glVertexAttribDivisor((GLuint)i, 1);
  }
  glEnableVertexAttribArray(4);
  glVertexAttribPointer(4, 1, GL_FLOAT, GL_FALSE, stride, (const void *)(size_t)32);
  glVertexAttribDivisor(4, 1);
  glBindVertexArray(0);

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  allocate_wash(s);

  /* reset() */
  Rng r;
  rng_init(&r, ctx->seed);
  s->drift_angle = rng_range(&r, 0, M_PI * 2);
  s->turn = rng_next(&r);
  int count = (int)floor(P_num(p, "density") * BOX_WIDTH * BOX_HEIGHT + 0.5);
  matter_init(&s->matter, BOX_WIDTH, BOX_HEIGHT, count, ctx->seed);
  matter_configure(&s->matter, bath_options(p, ctx->timestep));
  compose(&s->matter, matter_target(&s->matter), P_is(p, "opening", "gas"));
  s->instances = calloc((size_t)count * FLOATS_PER_ATOM, sizeof(float));
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)((size_t)count * FLOATS_PER_ATOM * sizeof(float)), NULL,
               GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  int steps = (int)floor(P_num(&s->ctx->params, "tempo") + 0.5);
  for (int k = 0; k < steps; k++) matter_step(&s->matter);
  matter_observe(&s->matter, steps * DT);
}

static void upload(State *s) {
  const Matter *m = &s->matter;
  float *out = s->instances;
  for (int i = 0, o = 0; i < m->count; i++, o += FLOATS_PER_ATOM) {
    out[o] = (float)m->x[i];
    out[o + 1] = (float)m->y[i];
    out[o + 2] = (float)m->vx[i];
    out[o + 3] = (float)m->vy[i];
    out[o + 4] = m->flowX[i];
    out[o + 5] = m->flowY[i];
    out[o + 6] = m->orderRe[i];
    out[o + 7] = m->orderIm[i];
    out[o + 8] = m->bonds[i];
  }
  glBindBuffer(GL_ARRAY_BUFFER, s->instance_buf);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)((size_t)m->count * FLOATS_PER_ATOM * sizeof(float)),
                  out);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void span_of(const State *s, double out[2]) {
  double aspect = (double)s->ctx->w / s->ctx->h;
  double portrait = sqrt(fmax(1, 0.75 / aspect));
  double rows = fmin(fmin((BOX_HEIGHT / P_num(&s->ctx->params, "scale")) * portrait, BOX_HEIGHT - 3),
                     (BOX_WIDTH - 3) / aspect);
  out[0] = rows * aspect;
  out[1] = rows;
}

static double modd(double x, double n) { return fmod(fmod(x, n) + n, n); }

static void apply_view(GLuint prog, const double centre[2], const double span[2], double w, double h,
                       double lead) {
  glUniform2f(glGetUniformLocation(prog, "uBox"), BOX_WIDTH, BOX_HEIGHT);
  glUniform2f(glGetUniformLocation(prog, "uCentre"), (float)centre[0], (float)centre[1]);
  glUniform2f(glGetUniformLocation(prog, "uSpan"), (float)span[0], (float)span[1]);
  glUniform2f(glGetUniformLocation(prog, "uRes"), (float)w, (float)h);
  glUniform1f(glGetUniformLocation(prog, "uLead"), (float)lead);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  upload(s);
  int n = s->matter.count;
  double seconds = f->time + f->alpha * f->dt;
  double distance = seconds * DRIFT_SPEED * P_num(p, "drift");
  double centre[2] = {modd(BOX_WIDTH / 2.0 + distance * cos(s->drift_angle), BOX_WIDTH),
                      modd(BOX_HEIGHT / 2.0 + distance * sin(s->drift_angle), BOX_HEIGHT)};
  double span[2];
  span_of(s, span);
  double lead = f->alpha * floor(P_num(p, "tempo") + 0.5) * DT;
  double stain = P_num(p, "stain");
  GLint u;
#define UL(prog, name) glGetUniformLocation(prog, name)

  /* 1 — the stain, at low resolution. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->wash_fbo);
  glViewport(0, 0, s->wash_w, s->wash_h);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glBindVertexArray(s->atom_vao);
  if (stain > 0) {
    glEnable(GL_BLEND);
    glBlendEquation(GL_FUNC_ADD);
    glBlendFunc(GL_ONE, GL_ONE);
    glUseProgram(s->wash_prog);
    apply_view(s->wash_prog, centre, span, s->wash_w, s->wash_h, lead);
    glUniform1f(UL(s->wash_prog, "uReach"), (float)((3 * WASH_SIGMA * s->wash_h) / span[1]));
    glUniform1f(UL(s->wash_prog, "uDeposit"), (float)(1.0 / (2 * M_PI * WASH_SIGMA * WASH_SIGMA * 0.9)));
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n);
  }

  /* 2 — the ground. */
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  GLuint g = s->ground_prog;
  glUseProgram(g);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->wash_tex);
  glUniform1i(UL(g, "uWash"), 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(UL(g, "uLut"), 1);
  glUniform2f(UL(g, "uRes"), (float)c->w, (float)c->h);
  glUniform3fv(UL(g, "uBackground"), 1, s->background);
  glUniform1f(UL(g, "uDark"), s->dark ? 1.0f : 0.0f);
  glUniform1f(UL(g, "uGain"), 1.0f);
  glUniform1f(UL(g, "uStain"), (float)stain);
  glUniform1f(UL(g, "uDpr"), (float)c->dpr);
  glUniform1ui(UL(g, "uFrame"), (GLuint)(f->frame % 61));
  ss_fullscreen();

  /* 3 — the atoms: printed (multiplied) on paper, added as light on a dark ground. */
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  if (s->dark) glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_COLOR);
  else glBlendFunc(GL_DST_COLOR, GL_ZERO);
  GLuint a = s->atom_prog;
  glUseProgram(a);
  apply_view(a, centre, span, c->w, c->h, lead);
  glUniform1i(UL(a, "uLut"), 1);
  glUniform3fv(UL(a, "uBackground"), 1, s->background);
  glUniform1f(UL(a, "uDark"), s->dark ? 1.0f : 0.0f);
  glUniform1f(UL(a, "uRadius"), (float)(DOT_RADIUS * P_num(p, "dot")));
  glUniform1f(UL(a, "uStreak"), (float)(STREAK_TIME * P_num(p, "streak")));
  glUniform1f(UL(a, "uTurn"), (float)s->turn);
  u = 0;
  if (P_is(p, "reading", "order")) u = 1;
  else if (P_is(p, "reading", "plain")) u = 2;
  glUniform1i(UL(a, "uReading"), u);
  glUniform1f(UL(a, "uDpr"), (float)c->dpr);
  glBindVertexArray(s->atom_vao);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, n);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
#undef UL
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_wash(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release_wash(s);
  glDeleteProgram(s->wash_prog);
  glDeleteProgram(s->ground_prog);
  glDeleteProgram(s->atom_prog);
  glDeleteVertexArrays(1, &s->atom_vao);
  glDeleteBuffers(1, &s->instance_buf);
  glDeleteTextures(1, &s->lut);
  matter_free(&s->matter);
  free(s->instances);
}

const ArtDesc ART = {
    .id = "021",
    .slug = "attraction-and-repulsion",
    .title = "Attraction and Repulsion",
    .title_ko = "끌림과 밀침",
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
