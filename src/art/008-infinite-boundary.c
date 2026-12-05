/*
 * 008 Infinite Boundary — port of gallery/src/artworks/008-infinite-boundary (v1.0.0).
 * Renderer: single fragment shader (perturbation against reference orbits in a
 * float texture). The journey (fractal.ts + journey.ts) runs on the CPU in doubles.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ─────────────────────────────── fractal.ts ─────────────────────────────── */

#define BAILOUT2 65536.0

typedef struct {
  int escaped;
  int n;
  double mu;
  double distance;
} EscapeResult;

static void finish(EscapeResult *out, int escaped, int n, double r2, double d2) {
  out->escaped = escaped;
  out->n = n;
  if (escaped) {
    double logR2 = log(r2);
    out->mu = n - log2(logR2 / log(BAILOUT2));
    out->distance = d2 > 0 ? (sqrt(r2) * 0.5 * logR2) / sqrt(d2) : 0;
  } else {
    out->mu = INFINITY;
    out->distance = 0;
  }
}

static void escape_direct(double cr, double ci, int max_iter, EscapeResult *out) {
  double zr = 0, zi = 0, dr = 0, di = 0;
  for (int n = 1; n <= max_iter; n++) {
    double ndr = 2 * (zr * dr - zi * di) + 1;
    di = 2 * (zr * di + zi * dr);
    dr = ndr;
    double nzr = zr * zr - zi * zi + cr;
    zi = 2 * zr * zi + ci;
    zr = nzr;
    double r2 = zr * zr + zi * zi;
    if (r2 > BAILOUT2) { finish(out, 1, n, r2, dr * dr + di * di); return; }
  }
  finish(out, 0, max_iter, 0, 0);
}

/* orbit: 2 * (length + 1) doubles */
static void reference_orbit(double cr, double ci, int length, double *orbit) {
  double zr = 0, zi = 0;
  orbit[0] = 0;
  orbit[1] = 0;
  for (int k = 1; k <= length; k++) {
    double nzr = zr * zr - zi * zi + cr;
    zi = 2 * zr * zi + ci;
    zr = nzr;
    orbit[2 * k] = zr;
    orbit[2 * k + 1] = zi;
  }
}

static void escape_perturbed(const double *orbit, int len, double dcr, double dci, int max_iter,
                             EscapeResult *out, int julia) {
  int m = julia ? 1 : 0;
  double dr = julia ? dcr : 0, di = julia ? dci : 0;
  double ar = julia ? 0 : dcr, ai = julia ? 0 : dci;
  double zr = orbit[2 * m] + dr, zi = orbit[2 * m + 1] + di;
  double wr = julia ? 1 : 0, wi = 0;
  double add = julia ? 0 : 1;
  if (m == len || zr * zr + zi * zi < dr * dr + di * di) {
    dr = zr;
    di = zi;
    m = 0;
  }
  for (int n = 1; n <= max_iter; n++) {
    double nwr = 2 * (zr * wr - zi * wi) + add;
    wi = 2 * (zr * wi + zi * wr);
    wr = nwr;
    double tr = 2 * orbit[2 * m] + dr;
    double ti = 2 * orbit[2 * m + 1] + di;
    double ndr = tr * dr - ti * di + ar;
    di = tr * di + ti * dr + ai;
    dr = ndr;
    m++;
    zr = orbit[2 * m] + dr;
    zi = orbit[2 * m + 1] + di;
    double r2 = zr * zr + zi * zi;
    if (r2 > BAILOUT2) { finish(out, 1, n, r2, wr * wr + wi * wi); return; }
    if (m == len || r2 < dr * dr + di * di) {
      dr = zr;
      di = zi;
      m = 0;
    }
  }
  finish(out, 0, max_iter, 0, 0);
}

static int surrounds_origin(const double *x, const double *y) {
  int crossings = 0;
  for (int i = 0; i < 4; i++) {
    int j = (i + 1) & 3;
    if ((y[i] < 0) != (y[j] < 0)) {
      double t = y[i] / (y[i] - y[j]);
      if (x[i] + t * (x[j] - x[i]) > 0) crossings++;
    }
  }
  return (crossings & 1) == 1;
}

static int box_period(double cr, double ci, double radius, int max_period) {
  double bx[4], by[4], cx[4], cy[4];
  for (int i = 0; i < 4; i++) {
    cx[i] = cr + (i == 0 || i == 3 ? -radius : radius);
    cy[i] = ci + (i < 2 ? -radius : radius);
    bx[i] = 0;
    by[i] = 0;
  }
  for (int p = 1; p <= max_period; p++) {
    for (int i = 0; i < 4; i++) {
      double x = bx[i] * bx[i] - by[i] * by[i] + cx[i];
      by[i] = 2 * bx[i] * by[i] + cy[i];
      bx[i] = x;
      if (!(x * x + by[i] * by[i] < 1e12)) return 0;
    }
    if (surrounds_origin(bx, by)) return p;
  }
  return 0;
}

typedef struct {
  double re, im;
  int period;
  double sizeRe, sizeIm, size;
  int island;
} Nucleus;

static int newton_nucleus(double cr, double ci, int period, double out[2]) {
  double last = INFINITY;
  for (int s = 0; s < 48; s++) {
    double zr = 0, zi = 0, dr = 0, di = 0;
    for (int k = 0; k < period; k++) {
      double ndr = 2 * (zr * dr - zi * di) + 1;
      di = 2 * (zr * di + zi * dr);
      dr = ndr;
      double nzr = zr * zr - zi * zi + cr;
      zi = 2 * zr * zi + ci;
      zr = nzr;
    }
    double d2 = dr * dr + di * di;
    if (!(d2 > 0) || !isfinite(d2)) return 0;
    double sr = (zr * dr + zi * di) / d2;
    double si = (zi * dr - zr * di) / d2;
    cr -= sr;
    ci -= si;
    if (!isfinite(cr) || !isfinite(ci)) return 0;
    last = sr * sr + si * si;
    if (last <= 1e-31 * (cr * cr + ci * ci + 1)) { out[0] = cr; out[1] = ci; return 1; }
  }
  if (last <= 1e-26 * (cr * cr + ci * ci + 1)) { out[0] = cr; out[1] = ci; return 1; }
  return 0;
}

static void nucleus_size(double cr, double ci, int period, double *ore, double *oim) {
  double zr = 0, zi = 0, lr = 1, li = 0, br = 1, bi = 0;
  for (int k = 1; k < period; k++) {
    double nzr = zr * zr - zi * zi + cr;
    zi = 2 * zr * zi + ci;
    zr = nzr;
    double nlr = 2 * (zr * lr - zi * li);
    li = 2 * (zr * li + zi * lr);
    lr = nlr;
    double l2 = lr * lr + li * li;
    br += lr / l2;
    bi -= li / l2;
  }
  double qr = lr * lr - li * li, qi = 2 * lr * li;
  double pr = br * qr - bi * qi, pi = br * qi + bi * qr;
  double p2 = pr * pr + pi * pi;
  *ore = pr / p2;
  *oim = -pi / p2;
}

static void cdiv(double ar, double ai, double br, double bi, double *rr, double *ri) {
  double b2 = br * br + bi * bi;
  *rr = (ar * br + ai * bi) / b2;
  *ri = (ai * br - ar * bi) / b2;
}

static int is_island(double cr, double ci, int period) {
  double zr = cr, zi = ci, dcr = 1, dci = 0, dzr = 1, dzi = 0, ccr = 0, cci = 0, czr = 0, czi = 0;
  for (int k = 1; k < period; k++) {
    double n1r = 2 * (zr * ccr - zi * cci + dcr * dcr - dci * dci);
    double n1i = 2 * (zr * cci + zi * ccr + 2 * dcr * dci);
    double n2r = 2 * (zr * czr - zi * czi + dcr * dzr - dci * dzi);
    double n2i = 2 * (zr * czi + zi * czr + dcr * dzi + dci * dzr);
    ccr = n1r;
    cci = n1i;
    czr = n2r;
    czi = n2i;
    double ndcr = 2 * (zr * dcr - zi * dci) + 1;
    dci = 2 * (zr * dci + zi * dcr);
    dcr = ndcr;
    double ndzr = 2 * (zr * dzr - zi * dzi);
    dzi = 2 * (zr * dzi + zi * dzr);
    dzr = ndzr;
    double nzr = zr * zr - zi * zi + cr;
    zi = 2 * zr * zi + ci;
    zr = nzr;
  }
  double ar, ai, br, bi, sr, si;
  cdiv(ccr, cci, 2 * dcr, 2 * dci, &ar, &ai);
  cdiv(czr, czi, dzr, dzi, &br, &bi);
  cdiv(-(ar + br), -(ai + bi), dcr * dzr - dci * dzi, dcr * dzi + dci * dzr, &sr, &si);
  if (!isfinite(sr) || !isfinite(si)) return 0;
  return sr * sr + si * si < (sr - 1) * (sr - 1) + si * si;
}

static int true_period(double cr, double ci, int period) {
  double zr = 0, zi = 0;
  for (int k = 1; k < period; k++) {
    double nzr = zr * zr - zi * zi + cr;
    zi = 2 * zr * zi + ci;
    zr = nzr;
    if (period % k == 0 && zr * zr + zi * zi < 1e-18) return k;
  }
  return period;
}

static int find_nucleus(double cr, double ci, double radius, int max_period, Nucleus *out) {
  int p = box_period(cr, ci, radius, max_period);
  if (p == 0) return 0;
  double root[2];
  if (!newton_nucleus(cr, ci, p, root)) return 0;
  double re = root[0], im = root[1];
  if (fabs(re - cr) > 2 * radius || fabs(im - ci) > 2 * radius) return 0;
  int period = true_period(re, im, p);
  double sre, sim;
  nucleus_size(re, im, period, &sre, &sim);
  double size = hypot(sre, sim);
  if (!(size > 0) || !isfinite(size)) return 0;
  out->re = re;
  out->im = im;
  out->period = period;
  out->sizeRe = sre;
  out->sizeIm = sim;
  out->size = size;
  out->island = is_island(re, im, period);
  return 1;
}

/* ─────────────────────────────── journey.ts ─────────────────────────────── */

#define WHOLE_RADIUS 1.5
#define WHOLE_CENTRE (-0.6)
#define LEAD_OCTAVES 0.25
#define FADE_OCTAVES 1.25
#define START_OCTAVE 4.0
#define MAX_PERIOD 1023
#define MAX_ITERATIONS 8000
#define ORBIT_WIDTH (MAX_PERIOD + 1)
#define MAX_OCTAVES 64
#define MAX_CHAIN 5

typedef struct {
  double depth, maxPeriod;
} Settings;

typedef struct {
  int index;
  Nucleus nucleus;
  Nucleus chain[MAX_CHAIN];
  int nchain;
  double length;
  double orbit[2 * (MAX_PERIOD + 1)];
  int octaves;
  float ink[MAX_OCTAVES];
  float counts[MAX_OCTAVES];
  float countsJulia[MAX_OCTAVES];
  double driftA, driftB;
} Chapter;

static const Nucleus MAIN_NUCLEUS = {0, 0, 1, 1, 0, 1, 1};

static int dominant_near(double cr, double ci, Nucleus *out) {
  EscapeResult e;
  escape_direct(cr, ci, 3000, &e);
  if (!e.escaped) return 0;
  double d = e.distance;
  static const int K[3] = {3, 8, 20};
  for (int i = 0; i < 3; i++)
    if (find_nucleus(cr, ci, K[i] * d, 600, out)) return 1;
  return 0;
}

static double smooth(double a, double b, double x) {
  double t = fmin(1, fmax(0, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}

static double sample_table(const float *table, int n, double z) {
  int last = n - 1;
  double x = fmin(last, fmax(0, z));
  int i = (int)fmin(last - 1, floor(x));
  return table[i] + ((double)table[i + 1] - table[i]) * (x - i);
}

static void approach(double re, double im, double z, int julia, double *ore, double *oim) {
  double e = 1 / (1 + pow(4, z - 0.5));
  *ore = ((julia ? 0 : WHOLE_CENTRE) - re) * e;
  *oim = -im * e;
}

static double halo_tone(double d, double reach) {
  const double near = 0.0015;
  double t = fmin(1, fmax(0, 1 - log(fmax(d, 1e-12) / near) / log(reach / near)));
  return t * t;
}

#define PROBES 32
#define PROBE_LIMIT 1000
#define GOOD_ENOUGH 0.15
#define SPARSE 0.09
#define MAX_INSIDE 0.34

static int cmp_double(const void *a, const void *b) {
  double x = *(const double *)a, y = *(const double *)b;
  return x < y ? -1 : x > y ? 1 : 0;
}
static int cmp_float(const void *a, const void *b) {
  float x = *(const float *)a, y = *(const float *)b;
  return x < y ? -1 : x > y ? 1 : 0;
}

typedef struct {
  float ink[MAX_OCTAVES];
  float counts[MAX_OCTAVES];
  int octaves;
  double inside, quietest;
} Survey;

static void survey(const Nucleus *nucleus, const double *orbit, int julia, Survey *out) {
  int octaves = (int)ceil(log2(1 / nucleus->size)) + 1;
  if (octaves > MAX_OCTAVES) octaves = MAX_OCTAVES;
  out->octaves = octaves;
  int len = nucleus->period;
  double inside = 0, running = 0;
  double probe_counts[PROBES];
  EscapeResult e;
  for (int k = 0; k < octaves; k++) {
    double radius = WHOLE_RADIUS * pow(2, -k);
    double offRe, offIm;
    approach(nucleus->re, nucleus->im, k, julia, &offRe, &offIm);
    double sum = 0;
    int interior = 0, escaped = 0;
    for (int i = 0; i < PROBES; i++) {
      double x = fmod((i + 0.5) * 0.7548776662466927, 1) * 2 - 1;
      double y = fmod((i + 0.5) * 0.5698402909980532, 1) * 2 - 1;
      escape_perturbed(orbit, len, offRe + 1.6 * radius * x, offIm + radius * y, PROBE_LIMIT, &e, julia);
      if (e.escaped) {
        sum += halo_tone(e.distance / radius, 0.6);
        probe_counts[escaped++] = e.n;
      } else {
        interior++;
        sum += 0.25;
      }
    }
    out->ink[k] = (float)(sum / PROBES);
    if (k >= 1 && k < octaves - 5) inside = fmax(inside, (double)interior / PROBES);
    qsort(probe_counts, escaped, sizeof(double), cmp_double);
    int idx = (int)floor(escaped * 0.9);
    if (idx > escaped - 1) idx = escaped - 1;
    running = fmax(running, escaped ? probe_counts[idx] : 0);
    escape_perturbed(orbit, len, 0.0025 * radius, 0.001 * radius, PROBE_LIMIT, &e, julia);
    if (e.escaped) running = fmax(running, e.n);
    out->counts[k] = (float)running;
  }
  int lo = 2, hi = octaves - 2 > 3 ? octaves - 2 : 3;
  if (hi > octaves) hi = octaves;
  float lowest[MAX_OCTAVES];
  int nl = 0;
  for (int i = lo; i < hi; i++) lowest[nl++] = out->ink[i];
  qsort(lowest, nl, sizeof(float), cmp_float);
  if (nl > 5) nl = 5;
  double q = 0;
  for (int i = 0; i < nl; i++) q += lowest[i];
  out->inside = inside;
  out->quietest = nl ? q / nl : NAN;
}

static void build_chapter(Chapter *ch, int index, const Nucleus *nucleus, const Nucleus *chain, int nchain,
                          Rng *rng, const Survey *surveyed /* may be NULL */) {
  ch->index = index;
  ch->nucleus = *nucleus;
  ch->nchain = nchain;
  for (int i = 0; i < nchain; i++) ch->chain[i] = chain[i];
  ch->length = log2(1 / nucleus->size);
  memset(ch->orbit, 0, sizeof(ch->orbit));
  reference_orbit(nucleus->re, nucleus->im, nucleus->period, ch->orbit);
  Survey sv, sj;
  if (!surveyed) {
    survey(nucleus, ch->orbit, 0, &sv);
    surveyed = &sv;
  }
  ch->octaves = surveyed->octaves;
  memcpy(ch->ink, surveyed->ink, sizeof(ch->ink));
  memcpy(ch->counts, surveyed->counts, sizeof(ch->counts));
  survey(nucleus, ch->orbit, 1, &sj);
  memcpy(ch->countsJulia, sj.counts, sizeof(ch->countsJulia));
  ch->driftA = rng_range(rng, 0, SS_TAU);
  ch->driftB = rng_range(rng, 0, SS_TAU);
}

static int same_nucleus(const Nucleus *a, const Nucleus *b) { return a->re == b->re && a->im == b->im; }

static void plan_chapter(Chapter *out, uint32_t seed, int index, const Settings *settings) {
  Rng base;
  rng_init(&base, seed);
  Rng rng = rng_fork_num(&base, (uint32_t)index);
  double sMin = pow(10, -settings->depth);
  double sMax = sMin * 300;
  double maxPeriod = fmin(MAX_PERIOD, settings->maxPeriod);

  int have_fallback = 0, have_best = 0;
  Nucleus fb_nucleus, fb_chain[MAX_CHAIN];
  int fb_nchain = 0;
  double fb_score = 0;
  Nucleus best_nucleus, best_chain[MAX_CHAIN];
  int best_nchain = 0;
  static double orbit_tmp[2 * (MAX_PERIOD + 1)];
  Survey best_survey, sv;
  double bestScore = -1;
  int candidates = 0;
  double visited[18 * MAX_CHAIN + 4];
  int nvisited = 0;

  for (int attempt = 0; attempt < 18 && bestScore < GOOD_ENOUGH &&
                        (candidates < 10 || (bestScore < SPARSE && candidates < 18));
       attempt++) {
    Nucleus current = MAIN_NUCLEUS;
    Nucleus chain[MAX_CHAIN];
    int nchain = 0;
    for (int hop = 0; hop < 5; hop++) {
      Nucleus finals[48], stones[48];
      int nf = 0, ns = 0;
      int tries = hop == 0 ? 48 : 28;
      for (int k = 0; k < tries; k++) {
        double rho = hop == 0 ? rng_range(&rng, 0.25, 2.05) : rng_range(&rng, 0.6, 3);
        double theta = rng_range(&rng, 0, SS_TAU);
        double ur = rho * cos(theta), ui = rho * sin(theta);
        double cr = current.re + current.sizeRe * ur - current.sizeIm * ui;
        double ci = current.im + current.sizeRe * ui + current.sizeIm * ur;
        Nucleus found;
        if (!dominant_near(cr, ci, &found)) continue;
        if (found.size > 0.5 * current.size || found.period > maxPeriod) continue;
        if (found.island && found.size >= sMin && found.size <= sMax) {
          int dup = 0;
          for (int i = 0; i < nf; i++) dup |= same_nucleus(&finals[i], &found);
          if (!dup) finals[nf++] = found;
        } else if (found.size > sMax) {
          int dup = 0;
          for (int i = 0; i < ns; i++) dup |= same_nucleus(&stones[i], &found);
          if (!dup) stones[ns++] = found;
        }
        if (found.island && found.size >= sMin) {
          double score = fabs(log10(found.size / sqrt(sMin * sMax)));
          if (!have_fallback || score < fb_score) {
            have_fallback = 1;
            fb_nucleus = found;
            fb_nchain = nchain;
            for (int i = 0; i < nchain; i++) fb_chain[i] = chain[i];
            fb_score = score;
          }
        }
      }
      for (int f = 0; f < nf && f < 2; f++) {
        const Nucleus *nucleus = &finals[f];
        reference_orbit(nucleus->re, nucleus->im, nucleus->period, orbit_tmp);
        survey(nucleus, orbit_tmp, 0, &sv);
        if (sv.inside > MAX_INSIDE) continue;
        candidates++;
        if (sv.quietest > bestScore) {
          bestScore = sv.quietest;
          have_best = 1;
          best_nucleus = *nucleus;
          best_nchain = nchain;
          for (int i = 0; i < nchain; i++) best_chain[i] = chain[i];
          best_survey = sv;
        }
      }
      if (nf) break;
      Nucleus fresh[48], islands[48];
      int nfr = 0, nis = 0;
      for (int i = 0; i < ns; i++) {
        double key = stones[i].re + stones[i].im * 7.1;
        int seen = 0;
        for (int v = 0; v < nvisited; v++) seen |= visited[v] == key;
        if (!seen) fresh[nfr++] = stones[i];
      }
      for (int i = 0; i < nfr; i++)
        if (fresh[i].island && fresh[i].size < 0.02) islands[nis++] = fresh[i];
      const Nucleus *pool = nis ? islands : nfr ? fresh : stones;
      int np = nis ? nis : nfr ? nfr : ns;
      if (!np) break;
      current = pool[(int)floor(rng_next(&rng) * np)];
      if (nvisited < SS_COUNT(visited)) visited[nvisited++] = current.re + current.im * 7.1;
      chain[nchain++] = current;
    }
  }
  if (have_best) {
    build_chapter(out, index, &best_nucleus, best_chain, best_nchain, &rng, &best_survey);
    return;
  }
  if (have_fallback) {
    build_chapter(out, index, &fb_nucleus, fb_chain, fb_nchain, &rng, NULL);
    return;
  }
  Nucleus antenna;
  find_nucleus(-1.7549, 0, 0.01, 8, &antenna);
  build_chapter(out, index, &antenna, NULL, 0, &rng, NULL);
}

static double iteration_limit(const Chapter *ch, double z, double budget, int julia) {
  double base = sample_table(julia ? ch->countsJulia : ch->counts, ch->octaves, z);
  double margin = 160 * smooth(2, 6, z);
  double arrival = 20 * ch->nucleus.period * smooth(ch->length - 8, ch->length - 2.5, z);
  return floor(fmin(MAX_ITERATIONS, budget * (80 + 1.5 * base + margin + arrival)) + 0.5);
}

static double pace(const Chapter *ch, double z) {
  double within = smooth(1.5, 3.5, z) * (1 - smooth(ch->length - 6, ch->length - 3, z));
  return 1 + 0.7 * within * (1 - smooth(0.05, 0.2, sample_table(ch->ink, ch->octaves, z)));
}

typedef struct {
  double offRe, offIm, radius, angle;
} View;

static void view_at(const Chapter *ch, const Chapter *next, double z, double angle, int julia, View *out) {
  const Nucleus *n = &ch->nucleus;
  double length = ch->length;
  double radius = WHOLE_RADIUS * pow(2, -z);
  double offRe, offIm;
  approach(n->re, n->im, z, julia, &offRe, &offIm);

  double k = smooth(1, 5, z) * (1 - smooth(length - 9, length - 4, z));
  if (k > 0) {
    double qx = 0.17 * sin(ch->driftA + 0.23 * z);
    double qy = 0.11 * sin(ch->driftB + 0.31 * z);
    double ca = cos(angle), sa = sin(angle);
    offRe += radius * k * (ca * qx - sa * qy);
    offIm += radius * k * (sa * qx + ca * qy);
  }
  if (next && !julia) {
    double w = smooth(length - 12, length - 8, z);
    if (w > 0) {
      double ar, ai;
      approach(next->nucleus.re, next->nucleus.im, z - length, 0, &ar, &ai);
      double cr = next->nucleus.re + ar, ci = next->nucleus.im + ai;
      offRe += w * (n->sizeRe * cr - n->sizeIm * ci);
      offIm += w * (n->sizeRe * ci + n->sizeIm * cr);
    }
  }
  out->offRe = offRe;
  out->offIm = offIm;
  out->radius = radius;
  out->angle = angle;
}

typedef struct {
  uint32_t seed;
  Settings settings;
  Chapter *current, *next;
  double z, angle;
  int descents;
} Journey;

static void start_journey(Journey *j, uint32_t seed, const Settings *settings) {
  j->seed = seed;
  j->settings = *settings;
  plan_chapter(j->current, seed, 0, settings);
  plan_chapter(j->next, seed, 1, settings);
  j->z = fmax(-LEAD_OCTAVES, fmin(START_OCTAVE, j->current->length - 12));
  Rng r;
  rng_init(&r, seed);
  Rng fr = rng_fork_str(&r, "frame");
  j->angle = rng_range(&fr, 0, SS_TAU);
  j->descents = 0;
}

static double handover(const Chapter *ch, int julia) {
  return julia ? 0 : atan2(ch->nucleus.sizeIm, ch->nucleus.sizeRe);
}

static int advance_journey(Journey *j, double octaves, double turn_per_octave, int julia) {
  double step = octaves * pace(j->current, j->z);
  j->z += step;
  j->angle += turn_per_octave * step;
  int changed = 0;
  while (j->z >= j->current->length - LEAD_OCTAVES) {
    j->z -= j->current->length;
    j->angle -= handover(j->current, julia);
    Chapter *old = j->current;
    j->current = j->next;
    j->next = old; /* reuse the storage */
    plan_chapter(j->next, j->seed, j->current->index + 1, &j->settings);
    j->descents++;
    changed = 1;
  }
  j->angle = fmod(fmod(j->angle, SS_TAU) + SS_TAU, SS_TAU);
  return changed;
}

static double dissolve(const Chapter *ch, double z) {
  double end = ch->length - LEAD_OCTAVES;
  return smooth(end - FADE_OCTAVES, end, z);
}

/* ─────────────────────────────── artwork.ts ─────────────────────────────── */

static const char *FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform vec2 uResolution;\n"
    "uniform sampler2D uOrbit;   // reference orbits, one per row\n"
    "uniform sampler2D uLut;     // ground → palette ramp\n"
    "uniform vec2 uOffset[2];    // centre of the frame − reference point\n"
    "uniform vec2 uAxis[2];      // half the short side of the frame, as a complex number (radius · e^{iφ})\n"
    "uniform int uLength[2];     // period of the reference orbit\n"
    "uniform int uCap[2];        // iteration limit\n"
    "uniform float uMix;         // dissolve from layer 0 to layer 1\n"
    "uniform int uJulia;\n"
    "uniform int uSamples;\n"
    "uniform int uStyle;\n"
    "uniform float uBands;\n"
    "uniform float uWeight;\n"
    "uniform float uHalo;\n"
    "uniform float uInterior;\n"
    "uniform float uDark;\n"
    "uniform float uFrame;\n"
    "out vec4 o;\n"
    "\n"
    "const float BAILOUT2 = 65536.0;\n"
    "const float LOG_BAILOUT2 = 11.09035489;\n"
    "vec2 cmul(vec2 a, vec2 b) {\n"
    "  return vec2(a.x * b.x - a.y * b.y, a.x * b.y + a.y * b.x);\n"
    "}\n"
    "\n"
    "vec2 orbit(int layer, vec2 p, float px) {\n"
    "  vec2 axis = uAxis[layer];\n"
    "  vec2 dc = uOffset[layer] + cmul(axis, p);\n"
    "  float s = length(axis) * px;   // one pixel, in the units of the plane\n"
    "  int len = uLength[layer];\n"
    "  int cap = uCap[layer];\n"
    "  vec2 d = vec2(0.0);   // difference from the reference orbit\n"
    "  vec2 a = dc;          // what is added at every step\n"
    "  vec2 z = vec2(0.0);   // the orbit itself\n"
    "  vec2 w = vec2(0.0);   // its derivative, times the size of a pixel\n"
    "  vec4 Z = vec4(0.0);   // reference: rounded value in xy, what the rounding lost in zw\n"
    "  float grow = s;\n"
    "  int m = 0;\n"
    "  if (uJulia == 1) {\n"
    "    d = dc;\n"
    "    a = vec2(0.0);\n"
    "    w = vec2(s, 0.0);\n"
    "    grow = 0.0;\n"
    "    m = 1;\n"
    "    Z = texelFetch(uOrbit, ivec2(1, layer), 0);\n"
    "    z = (Z.xy + d) + Z.zw;\n"
    "    if (m == len || dot(z, z) < dot(d, d)) {\n"
    "      d = z;\n"
    "      m = 0;\n"
    "      Z = vec4(0.0);\n"
    "    }\n"
    "  }\n"
    "  for (int n = 1; n <= cap; n++) {\n"
    "    w = clamp(2.0 * cmul(z, w) + vec2(grow, 0.0), -1e18, 1e18);\n"
    "    d = cmul(2.0 * Z.xy + d, d) + a;\n"
    "    m++;\n"
    "    Z = texelFetch(uOrbit, ivec2(m, layer), 0);\n"
    "    z = (Z.xy + d) + Z.zw;\n"
    "    float r2 = dot(z, z);\n"
    "    if (r2 > BAILOUT2) {\n"
    "      float l = log(r2);\n"
    "      return vec2(float(n) - log2(l / LOG_BAILOUT2), sqrt(r2) * 0.5 * l / max(length(w), 1e-30));\n"
    "    }\n"
    "    if (m == len || r2 < dot(d, d)) {\n"
    "      d = z;\n"
    "      m = 0;\n"
    "      Z = vec4(0.0);\n"
    "    }\n"
    "  }\n"
    "  return vec2(-1.0, 1.4 / max(length(w), 1e-30));\n"
    "}\n"
    "\n"
    "vec3 shade(vec2 r, float px) {\n"
    "  float de = r.y;\n"
    "  float t = uInterior;\n"
    "  if (r.x >= 0.0) {\n"
    "    float halo = clamp(1.0 - log(max(de * px, 1e-12) / 0.0015) / log(uHalo / 0.0015), 0.0, 1.0);\n"
    "    halo *= halo;\n"
    "    if (uStyle == 0) {\n"
    "      float spacing = 0.6931 * de / uBands;\n"
    "      float level = abs(fract(r.x * uBands + 0.5) - 0.5) * spacing;\n"
    "      float contour = (1.0 - smoothstep(0.4, 1.4, level)) * smoothstep(2.5, 8.0, spacing);\n"
    "      t = 0.72 * halo + 0.14 * contour * (0.35 + 0.65 * halo);\n"
    "    } else if (uStyle == 1) {\n"
    "      float wave = 0.5 - 0.5 * cos(6.2831853 * r.x * uBands);\n"
    "      wave = mix(0.5, wave, smoothstep(0.6, 2.4, 0.6931 * de / uBands));\n"
    "      t = mix(0.08 + 0.5 * wave, 0.75, halo);\n"
    "    } else {\n"
    "      t = 0.0;\n"
    "    }\n"
    "  }\n"
    "  t = mix(t, 1.0, 1.0 - smoothstep(uWeight - 0.6, uWeight + 0.6, de));\n"
    "  return texture(uLut, vec2(mix(0.002, 0.998, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "\n"
    "const vec2 PAIR[2] = vec2[2](vec2(0.25, 0.25), vec2(-0.25, -0.25));\n"
    "const vec2 ROOK[4] = vec2[4](vec2(0.125, 0.375), vec2(-0.375, 0.125), vec2(0.375, -0.125), vec2(-0.125, -0.375));\n"
    "\n"
    "void main() {\n"
    "  float px = 2.0 / min(uResolution.x, uResolution.y);\n"
    "  vec3 c = vec3(0.0);\n"
    "  for (int i = 0; i < uSamples; i++) {\n"
    "    vec2 jitter = uSamples == 1 ? vec2(0.0) : (uSamples == 2 ? PAIR[i] : ROOK[i]);\n"
    "    vec2 p = (gl_FragCoord.xy + jitter - 0.5 * uResolution) * px;\n"
    "    vec3 a = shade(orbit(0, p, px), px);\n"
    "    if (uMix > 0.0) a = mix(a, shade(orbit(1, p, px), px), uMix);\n"
    "    c += a;\n"
    "  }\n"
    "  c /= float(uSamples);\n"
    "\n"
    "  vec2 q = gl_FragCoord.xy / uResolution - 0.5;\n"
    "  c *= 1.0 - mix(0.06, 0.32, uDark) * smoothstep(0.15, 1.0, dot(q, q) * 2.0);\n"
    "  uvec2 g = uvec2(gl_FragCoord.xy);\n"
    "  uint h = pcg(g.x + pcg(g.y + pcg(uint(uFrame))));\n"
    "  c += (float(h) / 4294967295.0 - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"plane", P_STR, 0, "mandelbrot"}, {"depth", P_NUM, 10.5},
    {"period", P_NUM, 60},             {"speed", P_NUM, 9},
    {"turn", P_NUM, 4},                {"render", P_STR, 0, "chart"},
    {"bands", P_NUM, 1},               {"lace", P_NUM, 1},
    {"halo", P_NUM, 0.6},              {"interior", P_NUM, 0.2},
    {"iterations", P_NUM, 1},          {"palette", P_STR, 0, "cyanotype"},
};

static const RefDef REFS[] = {
    {198003, ""},
    {17, ""},
    {13, "render=lace palette=ink"},
    {20, "render=bands bands=0.5"},
    {18, "plane=julia palette=silver"},
    {23, "palette=vermilion"},
};

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut, orbit_tex;
  Journey journey;
  Chapter chapters[2];
  int orbit_dirty, dark, julia, style;
  float row[ORBIT_WIDTH * 4];
  GLint u_res, u_orbit, u_lut, u_offset, u_axis, u_length, u_cap, u_mix, u_julia, u_samples, u_style,
      u_bands, u_weight, u_halo, u_interior, u_dark, u_frame;
} State;

static double octaves_per_second(const State *s) { return P_num(&s->ctx->params, "speed") / 60; }
static double radians_per_octave(const State *s) { return P_num(&s->ctx->params, "turn") * M_PI / 180; }

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_orbit, "uOrbit"); U(u_lut, "uLut"); U(u_offset, "uOffset[0]");
  U(u_axis, "uAxis[0]"); U(u_length, "uLength[0]"); U(u_cap, "uCap[0]"); U(u_mix, "uMix");
  U(u_julia, "uJulia"); U(u_samples, "uSamples"); U(u_style, "uStyle"); U(u_bands, "uBands");
  U(u_weight, "uWeight"); U(u_halo, "uHalo"); U(u_interior, "uInterior"); U(u_dark, "uDark");
  U(u_frame, "uFrame");
#undef U

  /* rampTexture([palette.background, ...palette.stops]) */
  const Palette *pal = ss_palette(P_str(p, "palette"));
  const char *stops[9];
  stops[0] = pal->background;
  for (int i = 0; i < pal->nstops; i++) stops[i + 1] = pal->stops[i];
  s->lut = ss_ramp_lut(stops, pal->nstops + 1);
  s->dark = pal->dark;

  s->orbit_tex = ss_texture(ORBIT_WIDTH, 2, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);

  s->julia = P_is(p, "plane", "julia");
  static const char *STYLES[] = {"chart", "bands", "lace"};
  s->style = 0;
  for (int i = 0; i < 3; i++)
    if (P_is(p, "render", STYLES[i])) s->style = i;

  Settings settings = {P_num(p, "depth"), P_num(p, "period")};
  s->journey.current = &s->chapters[0];
  s->journey.next = &s->chapters[1];
  start_journey(&s->journey, ctx->seed, &settings);
  s->orbit_dirty = 1;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  if (advance_journey(&s->journey, octaves_per_second(s) * f->dt, radians_per_octave(s), s->julia))
    s->orbit_dirty = 1;
}

static void upload_orbits(State *s) {
  glBindTexture(GL_TEXTURE_2D, s->orbit_tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  const Chapter *chapters[2] = {s->journey.current, s->journey.next};
  for (int layer = 0; layer < 2; layer++) {
    const Chapter *ch = chapters[layer];
    memset(s->row, 0, sizeof(s->row));
    for (int k = 0; k <= ch->nucleus.period; k++) {
      double re = ch->orbit[2 * k], im = ch->orbit[2 * k + 1];
      float hr = (float)re, hi = (float)im;
      s->row[4 * k] = hr;
      s->row[4 * k + 1] = hi;
      s->row[4 * k + 2] = (float)(re - hr);
      s->row[4 * k + 3] = (float)(im - hi);
    }
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, layer, ORBIT_WIDTH, 1, GL_RGBA, GL_FLOAT, s->row);
  }
  s->orbit_dirty = 0;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->orbit_dirty) upload_orbits(s);

  const Journey *j = &s->journey;
  const Chapter *current = j->current, *next = j->next;
  double ahead = octaves_per_second(s) * f->dt * f->alpha * pace(current, j->z);
  double z = j->z + ahead;
  double angle = j->angle + radians_per_octave(s) * ahead;
  double budget = P_num(p, "iterations");

  View views[2];
  view_at(current, next, z, angle, s->julia, &views[0]);
  view_at(next, NULL, z - current->length, angle - handover(current, s->julia), s->julia, &views[1]);
  float offsets[4], axes[4];
  for (int layer = 0; layer < 2; layer++) {
    offsets[2 * layer] = (float)views[layer].offRe;
    offsets[2 * layer + 1] = (float)views[layer].offIm;
    axes[2 * layer] = (float)(views[layer].radius * cos(views[layer].angle));
    axes[2 * layer + 1] = (float)(views[layer].radius * sin(views[layer].angle));
  }
  int lengths[2] = {current->nucleus.period, next->nucleus.period};
  double mix = dissolve(current, z);
  int caps[2] = {
      (int)floor(iteration_limit(current, z, budget, s->julia) * (1 - 0.6 * mix * mix) + 0.5),
      (int)iteration_limit(next, z - current->length, budget, s->julia),
  };
  static const double SAMPLES[3] = {1, 2, 4};
  double wanted = SAMPLES[c->quality] / (c->dpr * c->dpr);
  int samples = wanted > 2.5 ? 4 : wanted > 1.2 ? 2 : 1;

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->orbit_tex);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1i(s->u_orbit, 1);
  glUniform1i(s->u_lut, 0);
  glUniform2fv(s->u_offset, 2, offsets);
  glUniform2fv(s->u_axis, 2, axes);
  glUniform1iv(s->u_length, 2, lengths);
  glUniform1iv(s->u_cap, 2, caps);
  glUniform1f(s->u_mix, (float)mix);
  glUniform1i(s->u_julia, s->julia);
  glUniform1i(s->u_samples, samples);
  glUniform1i(s->u_style, s->style);
  glUniform1f(s->u_bands, (float)P_num(p, "bands"));
  glUniform1f(s->u_weight, (float)fmax(0.45, P_num(p, "lace") * 0.55 * (fmin(c->w, c->h) / 1000.0)));
  glUniform1f(s->u_halo, (float)P_num(p, "halo"));
  glUniform1f(s->u_interior, (float)P_num(p, "interior"));
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_frame, (float)(f->frame % 4096));
  ss_fullscreen();
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->lut);
  glDeleteTextures(1, &s->orbit_tex);
}

const ArtDesc ART = {
    .id = "008",
    .slug = "infinite-boundary",
    .title = "Infinite Boundary",
    .title_ko = "무한한 경계",
    .statement =
        "In 1967 Benoît Mandelbrot asked how long the coast of Britain is, and answered that it "
        "depends on the ruler: the closer one measures, the more coast there is. The boundary of the set "
        "that bears his name is the limiting case — a curve so folded that it is as large, in "
        "dimension, as the plane it lies in — and it comes from one line of arithmetic, z² + c, "
        "repeated. This work does not show the set so much as fall into its edge. Each descent follows the "
        "filaments down through nine or ten orders of magnitude until, at the bottom, a small copy of the "
        "whole set appears where there seemed to be only a point. The copy fills the frame, the frost around "
        "it melts, and the fall begins again from what looks like the place it started.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* shader reads ctx->w/h every frame; nothing to rebuild */
    .destroy = destroy,
};
