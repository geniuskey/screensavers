/*
 * 006 Drawing with Frequencies — port of gallery/src/artworks/006-drawing-with-frequencies (v1.0.0).
 * Renderer: Canvas 2D (core/c2d). The mathematics (fourier.ts) is 64-bit as in
 * the original; the image is a function of (seed, params, sheet, clock) and is
 * redrawn from nothing every frame.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* The gallery's arithmetic is IEEE double without fused multiply-adds. */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#define TAU_ 6.283185307179586
#define SAMPLES 1024
#define MAX_CIRCLES 240
#define SUPPORT_THRESHOLD 1e-9
#define MAX_ROUNDS 16
#define DENSE 4096
#define ASSESS_POINTS 256

#define CHANGE 0.5
#define GROW 0.2
#define WITHDRAW 3.5
#define REMNANT 0.16
#define BUCKETS 10
#define HEAVY 1.7
#define LIGHT 0.55
#define LIMB_FROM 34.0
#define SEAL_AT (WITHDRAW + 0.6)
#define SEAL_SIDE 0.17
#define SEAL_ROUND 2
#define GRAIN_SIZE 192
#define LINE_CAP 1240 /* ceil(SAMPLES * (1 + GROW)) + 8 */

static const ParamDef PARAMS[] = {
    {"figure", P_STR, 0, "anthology"}, {"circles", P_NUM, 64},  {"order", P_STR, 0, "amplitude"},
    {"passes", P_NUM, 6},              {"period", P_NUM, 12},   {"linger", P_NUM, 12},
    {"mechanism", P_NUM, 0.7},         {"ghosts", P_NUM, 0.6},  {"sketch", P_NUM, 0.4},
    {"seal", P_BOOL, 1},               {"weight", P_NUM, 1},    {"contrast", P_NUM, 0.7},
    {"palette", P_STR, 0, "vermilion"}, {"scale", P_NUM, 0.84},
};

static const RefDef REFS[] = {
    {314159, ""},
    {11, "figure=hand palette=ink"},
    {5, "figure=star order=frequency circles=30 palette=cyanotype"},
    {111111, "figure=rosette palette=gilt"},
    {7, "figure=knot circles=9 passes=9 ghosts=1 palette=silver"},
    {7, "figure=hand circles=240 passes=9 palette=ember"},
};

/* ─────────────────────────────── fourier.ts ───────────────────────────── */
typedef struct { double x[SAMPLES], y[SAMPLES]; } Curve;

typedef struct {
  int count, support;
  double cx, cy;
  int freq[MAX_CIRCLES];
  double re[MAX_CIRCLES], im[MAX_CIRCLES], amp[MAX_CIRCLES], phase[MAX_CIRCLES];
  double energy;
  double residual[MAX_CIRCLES + 1];
} Spectrum;

enum { FAM_KNOT = 0, FAM_ROSETTE, FAM_STAR, FAM_HAND };

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

static int pick_int(Rng *r, const int *items, int n) { return items[(int)floor(rng_next(r) * n)]; }

static void fft(double *re, double *im, int n, int inverse) {
  if (n < 2) return;
  for (int i = 1, j = 0; i < n; i++) {
    int bit = n >> 1;
    for (; j & bit; bit >>= 1) j ^= bit;
    j ^= bit;
    if (i < j) {
      double tr = re[i]; re[i] = re[j]; re[j] = tr;
      double ti = im[i]; im[i] = im[j]; im[j] = ti;
    }
  }
  double sign = inverse ? 1 : -1;
  for (int size = 2; size <= n; size <<= 1) {
    int half = size >> 1;
    double step = (sign * TAU_) / size;
    for (int k = 0; k < half; k++) {
      double wr = cos(step * k), wi = sin(step * k);
      for (int start = 0; start < n; start += size) {
        int a = start + k, b = a + half;
        double xr = re[b] * wr - im[b] * wi;
        double xi = re[b] * wi + im[b] * wr;
        re[b] = re[a] - xr;
        im[b] = im[a] - xi;
        re[a] += xr;
        im[a] += xi;
      }
    }
  }
}

static int signed_frequency(int k, int m) { return k < m / 2 ? k : k - m; }

/* sort context for analyse() */
static const double *sort_re, *sort_im;
static int sort_by_freq;
static double power_of(int k) { return sort_re[k] * sort_re[k] + sort_im[k] * sort_im[k]; }
static int by_frequency(int a, int b) {
  int fa = signed_frequency(a, SAMPLES), fb = signed_frequency(b, SAMPLES);
  int d = abs(fa) - abs(fb);
  if (d) return d;
  return fb - fa;
}
static int bin_cmp(const void *pa, const void *pb) {
  int a = *(const int *)pa, b = *(const int *)pb;
  if (!sort_by_freq) {
    double d = power_of(b) - power_of(a);
    if (d > 0) return 1;
    if (d < 0) return -1;
  }
  return by_frequency(a, b);
}

static void analyse(const Curve *curve, int by_freq, int max_terms, Spectrum *sp) {
  static double re[SAMPLES], im[SAMPLES];
  const int m = SAMPLES;
  memcpy(re, curve->x, sizeof re);
  memcpy(im, curve->y, sizeof im);
  fft(re, im, m, 0);
  for (int k = 0; k < m; k++) {
    re[k] /= m;
    im[k] /= m;
  }
  double peak = 0, energy = 0;
  for (int k = 1; k < m; k++) {
    double p = re[k] * re[k] + im[k] * im[k];
    energy += p;
    if (p > peak) peak = p;
  }
  double floor_ = peak * SUPPORT_THRESHOLD * SUPPORT_THRESHOLD;
  static int bins[SAMPLES];
  int nb = 0;
  for (int k = 1; k < m; k++) {
    double p = re[k] * re[k] + im[k] * im[k];
    if (p > floor_ && p > 0) bins[nb++] = k;
  }
  sort_re = re;
  sort_im = im;
  sort_by_freq = by_freq;
  qsort(bins, (size_t)nb, sizeof(int), bin_cmp);

  int count = max_terms < nb ? max_terms : nb;
  sp->count = count;
  sp->support = nb;
  sp->cx = re[0];
  sp->cy = im[0];
  sp->energy = energy;
  for (int i = 0; i < count; i++) {
    int k = bins[i];
    sp->freq[i] = signed_frequency(k, m);
    sp->re[i] = re[k];
    sp->im[i] = im[k];
    sp->amp[i] = hypot(re[k], im[k]);
    sp->phase[i] = atan2(im[k], re[k]);
  }
  double tail = 0;
  for (int i = nb - 1; i >= count; i--) tail += power_of(bins[i]);
  sp->residual[count] = sqrt(tail);
  for (int i = count - 1; i >= 0; i--) {
    tail += sp->amp[i] * sp->amp[i];
    sp->residual[i] = sqrt(tail);
  }
}

static int chain(const Spectrum *sp, int n, double t, double *jx, double *jy, int grow_from, double grow) {
  double turn = t - floor(t);
  int count = n < sp->count ? n : sp->count;
  double x = sp->cx, y = sp->cy;
  jx[0] = x;
  jy[0] = y;
  for (int i = 0; i < count; i++) {
    double a = TAU_ * fmod(sp->freq[i] * turn, 1) + sp->phase[i];
    double r = i >= grow_from ? sp->amp[i] * grow : sp->amp[i];
    x += r * cos(a);
    y += r * sin(a);
    jx[i + 1] = x;
    jy[i + 1] = y;
  }
  return count;
}

static void partial_curves(const Spectrum *sp, const int *levels, int nlevels, double (*ox)[SAMPLES],
                           double (*oy)[SAMPLES]) {
  static double cs[SAMPLES], sn[SAMPLES], x[SAMPLES], y[SAMPLES];
  const int samples = SAMPLES;
  for (int j = 0; j < samples; j++) {
    cs[j] = cos((TAU_ * j) / samples);
    sn[j] = sin((TAU_ * j) / samples);
  }
  for (int j = 0; j < samples; j++) {
    x[j] = sp->cx;
    y[j] = sp->cy;
  }
  int done = 0;
  for (int l = 0; l < nlevels; l++) {
    int up_to = levels[l] < sp->count ? levels[l] : sp->count;
    for (int i = done; i < up_to; i++) {
      int f = ((sp->freq[i] % samples) + samples) % samples;
      double re = sp->re[i], im = sp->im[i];
      int k = 0;
      for (int j = 0; j < samples; j++) {
        x[j] += re * cs[k] - im * sn[k];
        y[j] += re * sn[k] + im * cs[k];
        k += f;
        if (k >= samples) k -= samples;
      }
    }
    if (up_to > done) done = up_to;
    memcpy(ox[l], x, sizeof x);
    memcpy(oy[l], y, sizeof y);
  }
}

static int pass_levels(int support, double circles, double passes, int *levels) {
  int top = (int)fmax(1, fmin(jround(circles), support));
  int count = (int)fmax(1, jround(passes));
  if (count > MAX_ROUNDS) count = MAX_ROUNDS;
  if (count == 1 || top == 1) {
    levels[0] = top;
    return 1;
  }
  int n_ = 0;
  for (int i = 0; i < count; i++) {
    int n = (int)jround(pow(top, (double)i / (count - 1)));
    int next = n_ ? (n > levels[n_ - 1] + 1 ? n : levels[n_ - 1] + 1) : (n > 1 ? n : 1);
    if (next > top) break;
    levels[n_++] = next;
  }
  levels[n_ - 1] = top;
  return n_;
}

static int family_of(uint32_t seed, int sheet, const char *figure) {
  if (strcmp(figure, "knot") == 0) return FAM_KNOT;
  if (strcmp(figure, "rosette") == 0) return FAM_ROSETTE;
  if (strcmp(figure, "star") == 0) return FAM_STAR;
  if (strcmp(figure, "hand") == 0) return FAM_HAND;
  Rng base;
  rng_init(&base, seed);
  Rng rng = rng_fork_str(&base, "anthology");
  int order[4] = {FAM_KNOT, FAM_ROSETTE, FAM_HAND, FAM_STAR};
  for (int i = 3; i > 0; i--) {
    int j = rng_int(&rng, 0, i);
    int t = order[i]; order[i] = order[j]; order[j] = t;
  }
  return order[((sheet % 4) + 4) % 4];
}

static void normalise(double *x, double *y, int m) {
  double mx = 0, my = 0;
  for (int j = 0; j < m; j++) {
    mx += x[j];
    my += y[j];
  }
  mx /= m;
  my /= m;
  double far = 0;
  for (int j = 0; j < m; j++) far = fmax(far, hypot(x[j] - mx, y[j] - my));
  double k = far > 0 ? 1 / far : 1;
  for (int j = 0; j < m; j++) {
    x[j] = (x[j] - mx) * k;
    y[j] = (y[j] - my) * k;
  }
}

/* retime(dense, SAMPLES, 1/3, 2.5) */
static void retime(const double *dx_, const double *dy_, int n, Curve *out) {
  static double seg[DENSE], dir[DENSE], kappa[DENSE], smooth[DENSE], time_[DENSE + 1];
  const double law = 1.0 / 3, kappa0 = 2.5;
  double length = 0;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    double dx = dx_[j] - dx_[i], dy = dy_[j] - dy_[i];
    seg[i] = hypot(dx, dy);
    dir[i] = atan2(dy, dx);
    length += seg[i];
  }
  double far = 0;
  for (int i = 0; i < n; i++) far = fmax(far, hypot(dx_[i], dy_[i]));
  double size = far ? far : 1;
  for (int i = 0; i < n; i++) {
    int p = (i + n - 1) % n;
    double turn = dir[i] - dir[p];
    turn -= TAU_ * jround(turn / TAU_);
    double ds = 0.5 * (seg[i] + seg[p]);
    kappa[i] = ds > 1e-12 ? (fabs(turn) / ds) * size : 0;
  }
  int window = (int)fmax(1, jround(n / 256.0));
  for (int i = 0; i < n; i++) {
    double s = 0;
    for (int d = -window; d <= window; d++) s += kappa[(i + d + n) % n];
    smooth[i] = s / (2 * window + 1);
  }
  time_[0] = 0;
  for (int i = 0; i < n; i++) {
    double k = 0.5 * (smooth[i] + smooth[(i + 1) % n]);
    double speed = pow(fmin(k, 60) + kappa0, -law);
    time_[i + 1] = time_[i] + seg[i] / speed;
  }
  double total = time_[n];
  memset(out, 0, sizeof *out);
  if (!(total > 0) || !(length > 0)) return;
  int i = 0;
  for (int j = 0; j < SAMPLES; j++) {
    double target = (total * j) / SAMPLES;
    while (i < n - 1 && time_[i + 1] <= target) i++;
    double span = time_[i + 1] - time_[i];
    double f = span > 0 ? (target - time_[i]) / span : 0;
    int k = (i + 1) % n;
    out->x[j] = dx_[i] + (dx_[k] - dx_[i]) * f;
    out->y[j] = dy_[i] + (dy_[k] - dy_[i]) * f;
  }
}

typedef struct { double crossings, shallow, crowding, kink, aspect, cover; } Assessment;

static Assessment assess(const Curve *curve) {
  const int m = SAMPLES, n = ASSESS_POINTS;
  double x[ASSESS_POINTS], y[ASSESS_POINTS], dx[ASSESS_POINTS], dy[ASSESS_POINTS];
  for (int i = 0; i < n; i++) {
    int j = (int)floor((double)i * m / n);
    x[i] = curve->x[j];
    y[i] = curve->y[j];
  }
  double minX = INFINITY, maxX = -INFINITY, minY = INFINITY, maxY = -INFINITY;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    dx[i] = x[j] - x[i];
    dy[i] = y[j] - y[i];

    minX = fmin(minX, x[i]);
    maxX = fmax(maxX, x[i]);
    minY = fmin(minY, y[i]);
    maxY = fmax(maxY, y[i]);
  }
  double width = fmax(1e-9, maxX - minX), height = fmax(1e-9, maxY - minY);
  double size = fmax(width, height);

  int crossings = 0, shallow = 0;
  for (int i = 0; i < n; i++) {
    for (int j = i + 2; j < n; j++) {
      if (i == 0 && j == n - 1) continue;
      double d = dx[i] * dy[j] - dy[i] * dx[j];
      if (fabs(d) < 1e-18) continue;
      double ex = x[j] - x[i], ey = y[j] - y[i];
      double s = (ex * dy[j] - ey * dx[j]) / d;
      double u = (ex * dy[i] - ey * dx[i]) / d;
      if (s >= 0 && s < 1 && u >= 0 && u < 1) {
        crossings++;
        double den = hypot(dx[i], dy[i]) * hypot(dx[j], dy[j]);
        double sine = fabs(d) / (den ? den : 1);
        if (sine < 0.5) shallow++;
      }
    }
  }

  double near_ = 0.035 * size;
  int apart = (int)jround(n * 0.06);
  int crowded = 0;
  for (int i = 0; i < n; i++) {
    int hit = 0;
    for (int j = 0; j < n && !hit; j++) {
      int gap = abs(i - j);
      if ((gap < n - gap ? gap : n - gap) < apart) continue;
      double ex = x[j] - x[i], ey = y[j] - y[i];
      if (ex * ex + ey * ey > near_ * near_) continue;
      double den = hypot(dx[i], dy[i]) * hypot(dx[j], dy[j]);
      double sine = fabs(dx[i] * dy[j] - dy[i] * dx[j]) / (den ? den : 1);
      if (sine < 0.5) hit = 1;
    }
    if (hit) crowded++;
  }

  double kink = 0;
  for (int i = 0; i < n; i++) {
    int p = (i + n - 1) % n;
    double turn = atan2(dy[i], dx[i]) - atan2(dy[p], dx[p]);
    turn -= TAU_ * jround(turn / TAU_);
    kink = fmax(kink, fabs(turn));
  }

  uint8_t cells[64] = {0};
  for (int i = 0; i < n; i++) {
    int cx = (int)fmin(7, floor(((x[i] - minX) / width) * 8));
    int cy = (int)fmin(7, floor(((y[i] - minY) / height) * 8));
    cells[cy * 8 + cx] = 1;
  }
  int cover = 0;
  for (int i = 0; i < 64; i++) cover += cells[i];

  Assessment a = {crossings, shallow, (double)crowded / n, kink, width / height, cover / 64.0};
  return a;
}

/* Integrate the heading theta[i] = θ((i + 0.5) / DENSE) into a dense closed line. */
static int from_heading(const double *theta, double tolerance, double *cx, double *cy) {
  double x = 0, y = 0;
  for (int i = 0; i < DENSE; i++) {
    double a = theta[i];
    cx[i] = x;
    cy[i] = y;
    x += cos(a) / DENSE;
    y += sin(a) / DENSE;
  }
  if (hypot(x, y) > tolerance) return 0;
  for (int i = 0; i < DENSE; i++) {
    double s = (double)i / DENSE;
    cx[i] -= x * s;
    cy[i] -= y * s;
  }
  return 1;
}

static double theta_buf[DENSE], dense_x[DENSE], dense_y[DENSE];

static int knot_candidate(Rng *rng, Curve *out) {
  static const int WIND[] = {1, 1, 1, 2, 2, 3}, L2[] = {3, 5, 7}, L3[] = {2, 4, 5, 7};
  int winding = pick_int(rng, WIND, 6);
  int loops = winding == 1 ? rng_int(rng, 2, 7) : winding == 2 ? pick_int(rng, L2, 3) : pick_int(rng, L3, 4);
  double hand = rng_next(rng) < 0.5 ? 1 : -1;
  double swing = rng_range(rng, 1.2, 3.1);
  double second = rng_range(rng, 0, 0.7);
  double beta = rng_range(rng, 0, TAU_);
  double start = rng_range(rng, 0, TAU_);
  int k1 = rng_int(rng, 1, 3);
  int k2 = rng_int(rng, 1, 4);
  double rough1 = rng_range(rng, 0, 0.3);
  double rough2 = rng_range(rng, 0, 0.25);
  double p1 = rng_range(rng, 0, TAU_);
  double p2 = rng_range(rng, 0, TAU_);
  for (int i = 0; i < DENSE; i++) {
    double s = (i + 0.5) / DENSE;
    theta_buf[i] = start + hand * (TAU_ * winding * s + swing * sin(TAU_ * loops * s) +
                                   second * sin(2 * TAU_ * loops * s + beta) + rough1 * sin(TAU_ * k1 * s + p1) +
                                   rough2 * sin(TAU_ * k2 * s + p2));
  }
  if (!from_heading(theta_buf, 0.12, dense_x, dense_y)) return 0;
  double stretch = rng_range(rng, 1, 1.35);
  double shear = rng_range(rng, -0.3, 0.3);
  for (int i = 0; i < DENSE; i++) dense_x[i] = (dense_x[i] + shear * dense_y[i]) * stretch;
  normalise(dense_x, dense_y, DENSE);
  retime(dense_x, dense_y, DENSE, out);
  normalise(out->x, out->y, SAMPLES);
  return 1;
}

static int hand_candidate(Rng *rng, Curve *out) {
  static const int WIND[] = {1, 1, 1, 0, 2};
  int w = pick_int(rng, WIND, 5);
  double winding = w * (rng_next(rng) < 0.5 ? 1 : -1);
  double strength = rng_range(rng, 1.6, 3.4);
  int terms = rng_int(rng, 3, 6);
  double amp[6], phase[6];
  for (int k = 1; k <= terms; k++) {
    amp[k - 1] = (strength * rng_range(rng, 0.35, 1)) / pow(k, 0.7);
    phase[k - 1] = rng_range(rng, 0, TAU_);
  }
  for (int i = 0; i < DENSE; i++) {
    double s = (i + 0.5) / DENSE;
    double theta = TAU_ * winding * s;
    for (int k = 0; k < terms; k++) theta += amp[k] * sin(TAU_ * (k + 1) * s + phase[k]);
    theta_buf[i] = theta;
  }
  if (!from_heading(theta_buf, 0.22, dense_x, dense_y)) return 0;
  normalise(dense_x, dense_y, DENSE);
  retime(dense_x, dense_y, DENSE, out);
  normalise(out->x, out->y, SAMPLES);
  return 1;
}

static int gcd_(int a, int b) {
  a = abs(a);
  b = abs(b);
  while (b) {
    int t = a % b;
    a = b;
    b = t;
  }
  return a;
}

static int rosette_candidate(Rng *rng, Curve *out) {
  static const int BASES[] = {1, 1, 2, 3, 4}, TERMS[] = {3, 3, 4};
  int fold = rng_int(rng, 3, 11);
  int base = pick_int(rng, BASES, 5);
  while (gcd_(base, fold) != 1) base = base == 1 ? 1 : base - 1;
  int terms = pick_int(rng, TERMS, 3);
  int freqs[4] = {base, base - fold, base + fold, base - 2 * fold};
  double amps[4];
  amps[0] = 1;
  amps[1] = rng_range(rng, 0.28, 0.95);
  amps[2] = rng_range(rng, 0.08, 0.4);
  amps[3] = rng_range(rng, 0.05, 0.25);
  double turn = rng_range(rng, 0, TAU_);
  for (int j = 0; j < SAMPLES; j++) {
    double x = 0, y = 0;
    for (int k = 0; k < terms; k++) {
      double sign = k > 1 && ((fold + k) & 1) == 1 ? -1 : 1;
      int f = (((freqs[k] * j) % SAMPLES) + SAMPLES) % SAMPLES;
      double a = (TAU_ * f) / SAMPLES;
      x += sign * amps[k] * cos(a);
      y += sign * amps[k] * sin(a);
    }
    out->x[j] = x * cos(turn) - y * sin(turn);
    out->y[j] = x * sin(turn) + y * cos(turn);
  }
  normalise(out->x, out->y, SAMPLES);
  return 1;
}

static void polygon_(const double *vx, const double *vy, int n, Curve *out) {
  double edge[32], length = 0;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    edge[i] = hypot(vx[j] - vx[i], vy[j] - vy[i]);
    length += edge[i];
  }
  int i = 0;
  double before = 0;
  for (int j = 0; j < SAMPLES; j++) {
    double target = (length * j) / SAMPLES;
    while (i < n - 1 && before + edge[i] <= target) {
      before += edge[i];
      i++;
    }
    double f = edge[i] > 0 ? (target - before) / edge[i] : 0;
    int k = (i + 1) % n;
    out->x[j] = vx[i] + (vx[k] - vx[i]) * f;
    out->y[j] = vy[i] + (vy[k] - vy[i]) * f;
  }
}

static int star_candidate(Rng *rng, Curve *out) {
  /* 0 star, 1 outline, 2 polygon, 3 burst */
  static const int KINDS[] = {0, 0, 1, 1, 2, 3};
  static const int PQ[7][2] = {{5, 2}, {7, 2}, {7, 3}, {8, 3}, {9, 2}, {9, 4}, {11, 4}};
  int kind = pick_int(rng, KINDS, 6);
  double vx[32], vy[32];
  int nv = 0;
  double tilt = -M_PI / 2 + (rng_next(rng) < 0.3 ? rng_range(rng, -0.3, 0.3) : 0);
  if (kind == 0) {
    int which = (int)floor(rng_next(rng) * 7);
    int p = PQ[which][0], q = PQ[which][1];
    for (int i = 0; i < p; i++) {
      double a = tilt + (TAU_ * q * i) / p;
      vx[nv] = cos(a);
      vy[nv++] = sin(a);
    }
  } else if (kind == 2) {
    int p = rng_int(rng, 3, 6);
    for (int i = 0; i < p; i++) {
      double a = tilt + (TAU_ * i) / p;
      vx[nv] = cos(a);
      vy[nv++] = sin(a);
    }
  } else {
    int p = rng_int(rng, 4, 9);
    double inner = rng_range(rng, 0.3, 0.6);
    double ragged = kind == 3 ? 0.3 : 0;
    for (int i = 0; i < 2 * p; i++) {
      double a = tilt + (TAU_ * i) / (2 * p);
      double r = i % 2 == 0 ? 1 - ragged * rng_next(rng) : inner * (1 + ragged * rng_range(rng, -1, 1));
      vx[nv] = r * cos(a);
      vy[nv++] = r * sin(a);
    }
  }
  polygon_(vx, vy, nv, out);
  normalise(out->x, out->y, SAMPLES);
  return 1;
}

static double outside(double v, double lo, double hi) { return v < lo ? lo - v : v > hi ? v - hi : 0; }

static double badness(int family, Assessment a) {
  double score = 0;
  if (family == FAM_KNOT) {
    score += 4 * outside(a.crossings, 2, 14);
    score += 3 * a.shallow + 60 * a.crowding;
    score += 6 * outside(a.aspect, 0.6, 1.9);
    score += 12 * outside(a.kink, 0, 0.5);
    score += 10 * outside(a.cover, 0.5, 1);
  } else if (family == FAM_HAND) {
    score += 5 * outside(a.crossings, 2, 7);
    score += 4 * a.shallow + 80 * a.crowding;
    score += 6 * outside(a.aspect, 0.5, 2.2);
    score += 12 * outside(a.kink, 0, 0.45);
    score += 14 * outside(a.cover, 0.42, 1);
  } else if (family == FAM_ROSETTE) {
    score += 0.5 * outside(a.crossings, 0, 40);
    score += 1.5 * a.shallow + 50 * a.crowding;
  }
  return score;
}

static const char *FAMILY_KEY[] = {"knot", "rosette", "star", "hand"};

static void generate_curve(uint32_t seed, int sheet, int family, Curve *best) {
  static const int CANDIDATES[] = {20, 10, 1, 28}; /* knot, rosette, star, hand */
  static Curve candidate;
  char label[64];
  snprintf(label, sizeof label, "sheet:%d:%s", sheet, FAMILY_KEY[family]);
  Rng base;
  rng_init(&base, seed);
  Rng rng = rng_fork_str(&base, label);
  int have = 0;
  double best_score = INFINITY;
  int tries = CANDIDATES[family];
  for (int i = 0; i < tries || (!have && i < tries * 8); i++) {
    int ok = family == FAM_KNOT  ? knot_candidate(&rng, &candidate)
             : family == FAM_HAND ? hand_candidate(&rng, &candidate)
             : family == FAM_ROSETTE ? rosette_candidate(&rng, &candidate)
                                     : star_candidate(&rng, &candidate);
    if (!ok) continue;
    double score = tries > 1 ? badness(family, assess(&candidate)) : 0;
    if (score < best_score) {
      *best = candidate;
      have = 1;
      best_score = score;
    }
    if (best_score == 0) break;
  }
  if (!have) {
    for (int j = 0; j < SAMPLES; j++) {
      best->x[j] = cos((TAU_ * j) / SAMPLES);
      best->y[j] = sin((TAU_ * j) / SAMPLES);
    }
  }
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
typedef struct {
  int index, family;
  Curve target;
  Spectrum spectrum;
  int nlevels;
  int levels[MAX_ROUNDS];
  double px[MAX_ROUNDS][SAMPLES], py[MAX_ROUNDS][SAMPLES];
  uint8_t pressure[MAX_ROUNDS][SAMPLES];
  double minX, maxX, minY, maxY;
} Sheet;

typedef struct {
  double cx, cy, scale, mx, my;
  int turned;
} Fit;

typedef struct { float r, g, b; } RGB;

typedef struct {
  const ArtCtx *ctx;
  Sheet sheets[2];
  Sheet *sheet, *previous;
  double clock;
  const Palette *pal;
  RGB ground, wet[BUCKETS], ghost, metal, pencil, cinnabar;
  C2D *g, *grain_tile;
  C2DPaint grain;
  int have_grain;
  float lineX[LINE_CAP], lineY[LINE_CAP];
  uint8_t lineB[LINE_CAP];
  double jointX[MAX_CIRCLES + 1], jointY[MAX_CIRCLES + 1];
} State;

static RGB rgb3(const float *c) { RGB o = {c[0], c[1], c[2]}; return o; }
static RGB mix(RGB a, RGB b, double t) {
  RGB o = {(float)(a.r + (b.r - a.r) * t), (float)(a.g + (b.g - a.g) * t), (float)(a.b + (b.b - a.b) * t)};
  return o;
}
static int to8(double c) {
  double v = jround(c * 255);
  return v < 0 ? 0 : v > 255 ? 255 : (int)v;
}
static C2DColor css(RGB c, double alpha) { return c2d_rgba8(to8(c.r), to8(c.g), to8(c.b), alpha); }
static double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static double smooth(double x) {
  double t = clamp01(x);
  return t * t * (3 - 2 * t);
}

static void pressure_of(const double *px, const double *py, uint8_t *out) {
  const int m = SAMPLES;
  static double speed[SAMPLES];
  double mean = 0;
  for (int j = 0; j < m; j++) {
    int k = (j + 1) % m;
    speed[j] = hypot(px[k] - px[j], py[k] - py[j]);
    mean += speed[j];
  }
  mean = mean / m;
  if (!mean) mean = 1;
  const int reach = 12;
  for (int j = 0; j < m; j++) {
    double s = 0;
    for (int d = -reach; d <= reach; d++) s += speed[(j + d + m) % m];
    s /= 2 * reach + 1;
    double weight = fmin(HEAVY, fmax(LIGHT, pow(mean / fmax(s, mean * 0.05), 0.75)));
    out[j] = (uint8_t)jround(((weight - LIGHT) / (HEAVY - LIGHT)) * (BUCKETS - 1));
  }
}

static double round_start(int i) { return CHANGE + i * (1 + GROW); }
static double drawing_end(const Sheet *sh) { return round_start(sh->nlevels - 1) + 1; }
static double duration(const State *s, const Sheet *sh) {
  const Params *p = &s->ctx->params;
  return drawing_end(sh) + P_num(p, "linger") / P_num(p, "period");
}

static void include_(Sheet *sh, double x, double y, double r) {
  if (x - r < sh->minX) sh->minX = x - r;
  if (x + r > sh->maxX) sh->maxX = x + r;
  if (y - r < sh->minY) sh->minY = y - r;
  if (y + r > sh->maxY) sh->maxY = y + r;
}

static void build_sheet(State *s, Sheet *sh, int index) {
  const Params *p = &s->ctx->params;
  sh->index = index;
  sh->family = family_of(s->ctx->seed, index, P_str(p, "figure"));
  generate_curve(s->ctx->seed, index, sh->family, &sh->target);
  analyse(&sh->target, P_is(p, "order", "frequency"), MAX_CIRCLES, &sh->spectrum);
  sh->nlevels = pass_levels(sh->spectrum.count, P_num(p, "circles"), P_num(p, "passes"), sh->levels);
  partial_curves(&sh->spectrum, sh->levels, sh->nlevels, sh->px, sh->py);
  for (int l = 0; l < sh->nlevels; l++) pressure_of(sh->px[l], sh->py[l], sh->pressure[l]);
  sh->minX = INFINITY;
  sh->maxX = -INFINITY;
  sh->minY = INFINITY;
  sh->maxY = -INFINITY;
  for (int j = 0; j < SAMPLES; j += 2) {
    include_(sh, sh->target.x[j], sh->target.y[j], 0);
    for (int l = 0; l < sh->nlevels; l++) include_(sh, sh->px[l][j], sh->py[l][j], 0);
  }
  const int steps = 96;
  for (int l = 0; l < sh->nlevels; l++) {
    for (int st = 0; st < steps; st++) {
      int n = chain(&sh->spectrum, sh->levels[l], (double)st / steps, s->jointX, s->jointY, sh->levels[l], 1);
      for (int i = 0; i < n; i++) include_(sh, s->jointX[i], s->jointY[i], sh->spectrum.amp[i]);
    }
  }
}

static Fit fit_of(const State *s, const Sheet *sh) {
  const ArtCtx *ctx = s->ctx;
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  double room = P_num(&ctx->params, "scale");
  double bw = fmax(1e-6, sh->maxX - sh->minX), bh = fmax(1e-6, sh->maxY - sh->minY);
  double upright = fmin((width * room) / bw, (height * room) / bh);
  double lying = fmin((width * room) / bh, (height * room) / bw);
  Fit f;
  f.turned = lying > upright * 1.12;
  f.cx = width / 2;
  f.cy = height / 2;
  f.scale = f.turned ? lying : upright;
  f.mx = 0.5 * (sh->minX + sh->maxX);
  f.my = 0.5 * (sh->minY + sh->maxY);
  return f;
}

static double sx(const Fit *f, double x, double y) { return f->cx + f->scale * (f->turned ? -(y - f->my) : x - f->mx); }
static double sy(const Fit *f, double x, double y) { return f->cy + f->scale * (f->turned ? x - f->mx : y - f->my); }

static int trace(State *s, const Sheet *sh, const Fit *fit, int i, double from, double to) {
  const double *pxr = sh->px[i], *pyr = sh->py[i];
  const double *bxr = i > 0 ? sh->px[i - 1] : pxr, *byr = i > 0 ? sh->py[i - 1] : pyr;
  const uint8_t *pressure = sh->pressure[i];
  double grown = round_start(i);
  int count = 0;
#define PUT(U_)                                                                       \
  do {                                                                                \
    double u_ = (U_);                                                                 \
    double position = (u_ - CHANGE) * SAMPLES;                                        \
    double k_ = floor(position);                                                      \
    double f_ = position - k_;                                                        \
    long kk = (long)k_;                                                               \
    int a_ = (int)(((kk % SAMPLES) + SAMPLES) % SAMPLES);                             \
    int b_ = (a_ + 1) % SAMPLES;                                                      \
    double x_ = pxr[a_] + (pxr[b_] - pxr[a_]) * f_;                                   \
    double y_ = pyr[a_] + (pyr[b_] - pyr[a_]) * f_;                                   \
    if (u_ < grown) {                                                                 \
      double g_ = smooth((u_ - (grown - GROW)) / GROW);                               \
      double ox = bxr[a_] + (bxr[b_] - bxr[a_]) * f_;                                 \
      double oy = byr[a_] + (byr[b_] - byr[a_]) * f_;                                 \
      x_ = ox + (x_ - ox) * g_;                                                       \
      y_ = oy + (y_ - oy) * g_;                                                       \
    }                                                                                 \
    if (count < LINE_CAP) {                                                           \
      s->lineX[count] = (float)sx(fit, x_, y_);                                       \
      s->lineY[count] = (float)sy(fit, x_, y_);                                       \
      s->lineB[count] = pressure[a_];                                                 \
      count++;                                                                        \
    }                                                                                 \
  } while (0)
  PUT(from);
  long first = (long)floor((from - CHANGE) * SAMPLES + 1e-9) + 1;
  long last = (long)ceil((to - CHANGE) * SAMPLES - 1e-9) - 1;
  for (long k = first; k <= last; k++) PUT(CHANGE + (double)k / SAMPLES);
  PUT(to);
#undef PUT
  return count;
}

static void draw_sheet(State *s, const Sheet *sh, double u, double presence) {
  C2D *g = s->g;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  Fit fit = fit_of(s, sh);
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  double unit = fmin(width, height);
  double base = P_num(p, "weight") * fmax(0.9, unit * 0.0034);
  double contrast = P_num(p, "contrast");
  double ghosts = P_num(p, "ghosts");
  int rounds = sh->nlevels;

  double sketch = P_num(p, "sketch") * presence;
  if (sketch > 0.004) {
    c2d_begin_path(g);
    for (int j = 0; j <= SAMPLES; j += 2) {
      int k = j % SAMPLES;
      double x = sx(&fit, sh->target.x[k], sh->target.y[k]);
      double y = sy(&fit, sh->target.x[k], sh->target.y[k]);
      if (j == 0) c2d_move_to(g, x, y);
      else c2d_line_to(g, x, y);
    }
    c2d_stroke_color(g, css(mix(s->ground, s->pencil, 0.5 * sketch), 1));
    c2d_line_width(g, fmax(0.6, base * 0.32));
    c2d_stroke(g);
  }

  for (int i = 0; i < rounds; i++) {
    double from = i == 0 ? round_start(0) : round_start(i - 1) + 1;
    if (u <= from) break;
    double to = fmin(u, round_start(i) + 1);
    double superseded = round_start(i) + 1;
    double dry = i == rounds - 1 ? 0 : smooth((u - superseded) / (GROW + 0.3));
    double age = fmax(0, (u - superseded) / (1 + GROW));
    double remain = ghosts * (0.55 + 0.45 * exp(-0.5 * age));
    if (dry >= 1 && remain < 0.01) continue;
    RGB dried = mix(s->ground, s->ghost, remain);

    int count = trace(s, sh, &fit, i, from, to);
    for (int b = 0; b < BUCKETS; b++) {
      int open = 0, last = -2;
      for (int j = 0; j < count - 1; j++) {
        if (s->lineB[j] != b) continue;
        if (!open) {
          c2d_begin_path(g);
          open = 1;
        }
        if (last != j - 1) c2d_move_to(g, s->lineX[j], s->lineY[j]);
        c2d_line_to(g, s->lineX[j + 1], s->lineY[j + 1]);
        last = j;
      }
      if (!open) continue;
      double q = (double)b / (BUCKETS - 1);
      double heavy = 1 + contrast * (LIGHT + (HEAVY - LIGHT) * q - 1);
      RGB colour = mix(mix(s->wet[b], dried, dry), s->ground, 1 - presence);
      c2d_stroke_color(g, css(colour, 1));
      c2d_line_width(g, base * (heavy + (0.62 - heavy) * dry));
      c2d_stroke(g);
    }
  }
}

static void draw_mechanism(State *s, const Sheet *sh, double u, double presence) {
  C2D *g = s->g;
  const ArtCtx *ctx = s->ctx;
  Fit fit = fit_of(s, sh);
  const Spectrum *sp = &sh->spectrum;
  int rounds = sh->nlevels;
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  double unit = fmin(width, height);
  double hair = fmax(0.55, unit / 1300);

  int n = sh->levels[0], grow_from = 0;
  double grow = smooth(u / CHANGE);
  for (int i = 0; i < rounds; i++) {
    double start = round_start(i);
    if (u >= start) {
      n = sh->levels[i];
      grow_from = n;
      grow = 1;
      if (i + 1 < rounds && u > start + 1) {
        n = sh->levels[i + 1];
        grow_from = sh->levels[i];
        grow = smooth((u - start - 1) / GROW);
      }
    }
  }
  int count = chain(sp, n, u - CHANGE, s->jointX, s->jointY, grow_from, grow);
  double first = fmax(1e-9, sp->amp[0] * fit.scale);

  C2DColor line = css(s->metal, 1);
  c2d_stroke_color(g, line);
  c2d_fill_color(g, line);

  for (int i = 0; i < count; i++) {
    double x = sx(&fit, s->jointX[i], s->jointY[i]);
    double y = sy(&fit, s->jointX[i], s->jointY[i]);
    double r = sp->amp[i] * fit.scale * (i >= grow_from ? grow : 1);
    if (r < 0.7) continue;
    double rank = sqrt(fmin(1, r / first));
    c2d_global_alpha(g, presence * (0.26 + 0.5 * rank));
    c2d_line_width(g, hair);
    c2d_begin_path(g);
    c2d_arc(g, x, y, r, 0, TAU_, 0);
    c2d_stroke(g);
    if (r >= LIMB_FROM && ctx->quality != Q_LOW) {
      double depth = fmin(9, fmax(3.5, r * 0.06));
      double nx = sx(&fit, s->jointX[i + 1], s->jointY[i + 1]);
      double ny = sy(&fit, s->jointX[i + 1], s->jointY[i + 1]);
      double angle = atan2(ny - y, nx - x);
      int ticks = (int)fmax(24, 12 * jround((TAU_ * r) / (12 * 6.5)));
      c2d_global_alpha(g, presence * (0.14 + 0.24 * rank));
      c2d_begin_path(g);
      c2d_arc(g, x, y, r - depth, 0, TAU_, 0);
      for (int k = 0; k < ticks; k++) {
        double a = angle + (TAU_ * k) / ticks;
        double c = cos(a), sn = sin(a);
        double inner = r - (k % 6 == 0 ? depth * 1.7 : depth);
        c2d_move_to(g, x + c * inner, y + sn * inner);
        c2d_line_to(g, x + c * r, y + sn * r);
      }
      c2d_line_width(g, hair * 0.7);
      c2d_stroke(g);
    }
  }

  c2d_global_alpha(g, presence * 0.72);
  c2d_line_width(g, hair * 1.25);
  c2d_begin_path(g);
  for (int i = 0; i <= count; i++) {
    double x = sx(&fit, s->jointX[i], s->jointY[i]);
    double y = sy(&fit, s->jointX[i], s->jointY[i]);
    if (i == 0) c2d_move_to(g, x, y);
    else c2d_line_to(g, x, y);
  }
  c2d_stroke(g);

  c2d_global_alpha(g, presence * 0.8);
  for (int i = 0; i < count; i++) {
    double r = sp->amp[i] * fit.scale * (i >= grow_from ? grow : 1);
    double dot = fmin(hair * 2.6, fmax(hair * 0.9, r * 0.05));
    if (r < 2.5) continue;
    c2d_begin_path(g);
    c2d_arc(g, sx(&fit, s->jointX[i], s->jointY[i]), sy(&fit, s->jointX[i], s->jointY[i]), dot, 0, TAU_, 0);
    c2d_fill(g);
  }

  double px = sx(&fit, s->jointX[count], s->jointY[count]);
  double py = sy(&fit, s->jointX[count], s->jointY[count]);
  c2d_global_alpha(g, presence);
  c2d_line_width(g, hair);
  c2d_begin_path(g);
  c2d_arc(g, px, py, hair * 4.2, 0, TAU_, 0);
  c2d_stroke(g);
  c2d_fill_color(g, css(s->wet[BUCKETS - 1], 1));
  c2d_begin_path(g);
  c2d_arc(g, px, py, hair * 1.9, 0, TAU_, 0);
  c2d_fill(g);
  c2d_global_alpha(g, 1);
}

static void draw_seal(State *s, const Sheet *sh, double presence, double pressed) {
  C2D *g = s->g;
  Fit fit = fit_of(s, sh);
  double side = fmax(20, SEAL_SIDE * fit.scale);
  double half = side / 2;
  int ri = SEAL_ROUND < sh->nlevels - 1 ? SEAL_ROUND : sh->nlevels - 1;
  const double *pathx = sh->px[ri], *pathy = sh->py[ri];
  const double *lastx = sh->px[sh->nlevels - 1], *lasty = sh->py[sh->nlevels - 1];

  double ax = sx(&fit, sh->minX, sh->minY), ay = sy(&fit, sh->minX, sh->minY);
  double bx = sx(&fit, sh->maxX, sh->maxY), by = sy(&fit, sh->maxX, sh->maxY);
  double left = fmin(ax, bx) + half, right = fmax(ax, bx) - half;
  double top = fmin(ay, by) + half, bottom = fmax(ay, by) - half;
  double cx = right, cy = bottom, best = -1;
  const double corners[4][3] = {{right, bottom, 1.25}, {left, bottom, 1.1}, {right, top, 1}, {left, top, 1}};
  for (int c = 0; c < 4; c++) {
    double x = corners[c][0], y = corners[c][1], favour = corners[c][2];
    double nearest = INFINITY;
    for (int j = 0; j < SAMPLES; j += 4) {
      double d = hypot(sx(&fit, lastx[j], lasty[j]) - x, sy(&fit, lastx[j], lasty[j]) - y);
      if (d < nearest) nearest = d;
    }
    double room = fmin(nearest, side * 2.5) * favour;
    if (room > best) {
      best = room;
      cx = x;
      cy = y;
    }
  }

  double tilt = ((ss_hash32(s->ctx->seed ^ ((uint32_t)(sh->index + 1) * 0x9e3779b1u)) / 4294967296.0) * 2 - 1) * 0.07;
  double grow = 1 + 0.08 * (1 - smooth(pressed));
  c2d_save(g);
  c2d_translate(g, cx, cy);
  c2d_rotate(g, tilt);
  c2d_scale(g, grow, grow);
  c2d_global_alpha(g, smooth(pressed) * presence);
  c2d_fill_color(g, css(s->cinnabar, 1));
  double r = side * 0.09;
  c2d_begin_path(g);
  c2d_move_to(g, -half + r, -half);
  c2d_arc_to(g, half, -half, half, half, r);
  c2d_arc_to(g, half, half, -half, half, r);
  c2d_arc_to(g, -half, half, -half, -half, r);
  c2d_arc_to(g, -half, -half, half, -half, r);
  c2d_close_path(g);
  c2d_fill(g);

  c2d_stroke_color(g, css(s->ground, 1));
  c2d_line_width(g, fmax(0.8, side * 0.03));
  double inset = half - side * 0.1;
  c2d_stroke_rect(g, -inset, -inset, 2 * inset, 2 * inset);
  double minX = INFINITY, maxX = -INFINITY, minY = INFINITY, maxY = -INFINITY;
  for (int j = 0; j < SAMPLES; j += 4) {
    double x = sx(&fit, pathx[j], pathy[j]), y = sy(&fit, pathx[j], pathy[j]);
    if (x < minX) minX = x;
    if (x > maxX) maxX = x;
    if (y < minY) minY = y;
    if (y > maxY) maxY = y;
  }
  double k = (side * 0.58) / fmax(1e-6, fmax(maxX - minX, maxY - minY));
  double ox = 0.5 * (minX + maxX), oy = 0.5 * (minY + maxY);
  c2d_begin_path(g);
  for (int j = 0; j <= SAMPLES; j += 4) {
    int i = j % SAMPLES;
    double x = (sx(&fit, pathx[i], pathy[i]) - ox) * k;
    double y = (sy(&fit, pathx[i], pathy[i]) - oy) * k;
    if (j == 0) c2d_move_to(g, x, y);
    else c2d_line_to(g, x, y);
  }
  c2d_line_width(g, fmax(0.9, side * 0.042));
  c2d_stroke(g);
  c2d_restore(g);
}

static void draw_shade(State *s, double width, double height) {
  C2D *g = s->g;
  RGB edge;
  if (s->pal->dark) {
    edge.r = edge.g = edge.b = 0.62f;
  } else {
    float c[3];
    ss_hex(s->pal->stops[0], c);
    edge.r = (float)fmin(1, 1 - 0.2 * (1 - c[0] / s->ground.r));
    edge.g = (float)fmin(1, 1 - 0.2 * (1 - c[1] / s->ground.g));
    edge.b = (float)fmin(1, 1 - 0.2 * (1 - c[2] / s->ground.b));
  }
  double r = 0.5 * hypot(width, height);
  C2DPaint gradient = c2d_radial_gradient(width / 2, height / 2, r * 0.35, width / 2, height / 2, r);
  c2d_add_stop(&gradient, 0, c2d_rgba8(255, 255, 255, 1));
  c2d_add_stop(&gradient, 1, css(edge, 1));
  c2d_composite(g, C2D_MULTIPLY);
  c2d_fill_paint(g, &gradient);
  c2d_fill_rect(g, 0, 0, width, height);
  c2d_composite(g, C2D_SOURCE_OVER);
}

static void draw_grain(State *s) {
  if (!s->have_grain || s->ctx->quality == Q_LOW) return;
  C2D *g = s->g;
  c2d_save(g);
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_fill_paint(g, &s->grain);
  c2d_fill_rect(g, 0, 0, s->ctx->w, s->ctx->h);
  c2d_restore(g);
}

static void apply_palette(State *s) {
  const Params *p = &s->ctx->params;
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->pal = pal;
  float c[3];
  ss_hex(pal->background, c);
  s->ground = rgb3(c);
  double lo = 0.4, hi = 0.9;
  static const struct { const char *id; double lo, hi; } INK[] = {
      {"vermilion", 0.36, 0.7}, {"ink", 0.62, 1},    {"cyanotype", 0.62, 1}, {"silver", 0.55, 1},
      {"gilt", 0.45, 0.92},     {"ember", 0.4, 0.86}, {"glacier", 0.42, 0.95},
  };
  for (int i = 0; i < SS_COUNT(INK); i++)
    if (strcmp(INK[i].id, pal->id) == 0) {
      lo = INK[i].lo;
      hi = INK[i].hi;
    }
  for (int b = 0; b < BUCKETS; b++) {
    ss_sample_ramp(pal->stops, pal->nstops, lo + ((hi - lo) * b) / (BUCKETS - 1), c);
    s->wet[b] = rgb3(c);
  }
  ss_sample_ramp(pal->stops, pal->nstops, pal->dark ? 0.2 : 0.22, c);
  s->ghost = rgb3(c);
  ss_hex(pal->stops[pal->nstops - 1], c);
  RGB extreme = rgb3(c), grey = {0.5f, 0.5f, 0.5f};
  s->metal = mix(s->ground, extreme, pal->dark ? 0.8 : 0.88);
  s->pencil = mix(extreme, grey, 0.45);
  if (pal->dark) {
    s->cinnabar = s->wet[BUCKETS / 2];
  } else {
    ss_hex(ss_palette("vermilion")->stops[1], c);
    s->cinnabar = rgb3(c);
  }
}

static void build_grain(State *s) {
  static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
  uint32_t strength = s->pal->dark ? 5 : 9;
  uint32_t h = 0x9e3779b9u;
  for (int i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12)) * 0x297a2d39u;
    h ^= h >> 15;
    uint8_t v = (h & 1) ? 255 : 0;
    data[i * 4] = v;
    data[i * 4 + 1] = v;
    data[i * 4 + 2] = v;
    data[i * 4 + 3] = (uint8_t)((h >> 8) % strength);
    h = h + 0x9e3779b9u;
  }
  if (!s->grain_tile) s->grain_tile = c2d_new(GRAIN_SIZE, GRAIN_SIZE);
  c2d_put_image_data(s->grain_tile, data, GRAIN_SIZE, GRAIN_SIZE, 0, 0);
  s->grain = c2d_pattern(s->grain_tile);
  s->have_grain = 1;
}

/* ─────────────────────────────── lifecycle ────────────────────────────── */
static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  apply_palette(s);
  build_grain(s);
  /* reset() */
  s->previous = NULL;
  s->sheet = &s->sheets[0];
  build_sheet(s, s->sheet, 0);
  s->clock = round_start(s->sheet->nlevels / 2);
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  s->clock += f->dt / P_num(&s->ctx->params, "period");
  double total = duration(s, s->sheet);
  if (s->clock >= total) {
    s->clock -= total;
    Sheet *next = s->sheet == &s->sheets[0] ? &s->sheets[1] : &s->sheets[0];
    s->previous = s->sheet;
    build_sheet(s, next, s->sheet->index + 1);
    s->sheet = next;
  }
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  C2D *g = s->g;
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  double period = P_num(p, "period");
  double u = s->clock + (f->alpha * f->dt) / period;
  const Sheet *sheet = s->sheet;
  int seal = P_bool(p, "seal");

  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_fill_css(g, s->pal->background);
  c2d_fill_rect(g, 0, 0, width, height);

  c2d_line_cap(g, C2D_ROUND);
  c2d_line_join(g, C2D_ROUND_JOIN);

  if (s->previous) {
    double keep = u < CHANGE ? 1 - (1 - REMNANT) * smooth(u / CHANGE) : REMNANT * (1 - smooth((u - CHANGE) / 1));
    if (keep > 0.004) {
      draw_sheet(s, s->previous, duration(s, s->previous), keep);
      double stamp = (keep - REMNANT) / (1 - REMNANT);
      if (stamp > 0.004 && seal) draw_seal(s, s->previous, stamp, 1);
    }
  }

  draw_sheet(s, sheet, u, smooth(u / (CHANGE * 0.6)));

  double end = drawing_end(sheet);
  double presence = smooth(u / CHANGE) * (1 - smooth(((u - end) * period) / WITHDRAW)) * P_num(p, "mechanism");
  if (presence > 0.004) draw_mechanism(s, sheet, u, presence);
  double pressed = ((u - end) * period - SEAL_AT) / 0.3;
  if (pressed > 0 && seal) draw_seal(s, sheet, 1, clamp01(pressed));

  c2d_global_alpha(g, 1);
  draw_shade(s, width, height);
  draw_grain(s);
  c2d_present(g);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
}

static void destroy(void *sp) {
  State *s = sp;
  c2d_free(s->grain_tile);
  c2d_free(s->g);
}

const ArtDesc ART = {
    .id = "006",
    .slug = "drawing-with-frequencies",
    .title = "Drawing with Frequencies",
    .title_ko = "진동수로 그리기",
    .statement =
        "Give a draughtsman one circle and he can draw one thing. Let a second circle ride on the rim of the "
        "first, turning at its own rate, and a third on the second, and there is no closed line that the last of "
        "them cannot be made to follow: a knot, a star, the wandering of a hand. Astronomers knew a version of "
        "this for two thousand years without knowing why it worked; Fourier supplied the reason. This work is a "
        "machine built on that reason. It is shown a line, works out which circles the line is made of, and then "
        "draws it — badly at first, with a single circle, then again over its own mistake with a few more, and "
        "again, never lifting the pen. What dries on the paper is not only the line but every approximation on "
        "the way to it. A smooth line is found almost at once. A corner is never quite found: the machine can "
        "only round it and ring around it, with more circles and less error, for as long as you let it try.",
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
