/*
 * 027 The Round Trip — port of gallery/src/artworks/027-the-round-trip.
 * Renderer: Canvas 2D (core/c2d). The drawings (stipple.ts) and the search
 * (tour.ts) are ported line for line in 64-bit floats, so a seed and the
 * window's proportions give the same cities and the same line; this file
 * keeps the clock, hands the search its budget, remembers what it gave up
 * and draws, as artwork.ts does.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdlib.h>
#include <string.h>

/* The gallery's arithmetic is IEEE double without fused multiply-adds: the
 * search compares lengths to the last bit, so contractions would change it. */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#define TAU_ 6.283185307179586

static double jround(double x) { return floor(x + 0.5); } /* Math.round */
static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static double smooth(double v) {
  double t = clamp01(v);
  return t * t * (3 - 2 * t);
}
static double smoother(double v) {
  double t = clamp01(v);
  return t * t * t * (t * (t * 6 - 15) + 10);
}
static double frac(double v) { return v - floor(v); }

/* ─────────────────────────────── stipple.ts ───────────────────────────── */
enum { SUB_BLOOM = 0, SUB_SHELL, SUB_ORB, SUB_DUNES, SUB_RIPPLES, NSUBJECTS };
static const char *const SUBJECTS[NSUBJECTS] = {"bloom", "shell", "orb", "dunes", "ripples"};

#define MAX_ASPECT 3.2
#define MIN_ASPECT 0.45
#define HALO 0.2
#define HALO_REACH 0.05
#define HALO_FLOOR 0.012

static void sheet_size(double aspect, double *width, double *height) {
  double a = fmin(MAX_ASPECT, fmax(MIN_ASPECT, isfinite(aspect) && aspect > 0 ? aspect : 1));
  *width = sqrt(a);
  *height = 1 / sqrt(a);
}

static void shuffled(uint32_t seed, int round, int order[NSUBJECTS]) {
  Rng rng;
  rng_init(&rng, ss_hash32(seed ^ ((uint32_t)(round + 1) * 0x9e3779b1u)));
  for (int i = 0; i < NSUBJECTS; i++) order[i] = i;
  for (int i = NSUBJECTS - 1; i > 0; i--) {
    int j = (int)floor(rng_next(&rng) * (i + 1));
    int t = order[i];
    order[i] = order[j];
    order[j] = t;
  }
}

static int subject_of(const char *choice, uint32_t seed, int cycle) {
  for (int s = 0; s < NSUBJECTS; s++)
    if (strcmp(choice, SUBJECTS[s]) == 0) return s;
  int round = cycle / NSUBJECTS;
  int order[NSUBJECTS], before[NSUBJECTS];
  shuffled(seed, round, order);
  if (round > 0) {
    shuffled(seed, round - 1, before);
    if (order[0] == before[NSUBJECTS - 1]) {
      int t = order[0];
      order[0] = order[1];
      order[1] = t;
    }
  }
  return order[cycle % NSUBJECTS];
}

/* Smooth value noise in [−1, 1] on the integer lattice, keyed by `salt`. */
static double noise_at(double gx, double gy, uint32_t salt) {
  uint32_t ix = (uint32_t)(int32_t)gx, iy = (uint32_t)(int32_t)gy;
  return ss_hash32((ix * 0x27d4eb2du) ^ (iy * 0x165667b1u) ^ salt) / 2147483648.0 - 1;
}
static double value_noise(double x, double y, uint32_t salt) {
  double ix = floor(x), iy = floor(y);
  double fx = x - ix, fy = y - iy;
  double u = fx * fx * fx * (fx * (fx * 6 - 15) + 10);
  double v = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
  double a = noise_at(ix, iy, salt);
  double b = noise_at(ix + 1, iy, salt);
  double c = noise_at(ix, iy + 1, salt);
  double d = noise_at(ix + 1, iy + 1, salt);
  return a + (b - a) * u + (c - a) * v + (a - b - c + d) * u * v;
}

#define MAX_LAYERS 5
typedef struct {
  double x, y, r;
  /* bloom */
  int layers, petals;
  double turn, twist, depth, swirl, rim[MAX_LAYERS];
  /* orb */
  double lx, ly, lz, ct, st, phase;
  int bands;
  uint32_t salt;
} Figure;

typedef struct {
  double x, y, k, phase, reach;
} Drop;

typedef struct {
  int subject;
  double width, height, shortSide, margin;
  /* bloom, orb */
  int nfig;
  Figure fig[3];
  /* ripples */
  int ndrops;
  Drop drops[4];
  /* shell */
  double cx, cy, growth, hand, turn, core;
  int arms;
  /* dunes */
  double ca, sa, wavelength, ox, oy;
  uint32_t salt;
} Scene;

static const double GOLDEN_ANGLE = M_PI * (3 - 2.23606797749979);

static int layout_discs(double width, double height, Rng *rng, Figure *out) {
  double lng = fmax(width, height), shrt = fmin(width, height);
  double ratio = lng / shrt;
  double sizes[3];
  int count;
  if (ratio < 1.45) {
    sizes[0] = 0.4;
    count = 1;
  } else if (ratio < 2.3) {
    sizes[0] = 0.4;
    sizes[1] = 0.28;
    count = 2;
  } else {
    sizes[0] = 0.4;
    sizes[1] = 0.26;
    sizes[2] = 0.33;
    count = 3;
  }
  if (rng_next(rng) < 0.5) {
    for (int i = 0; i < count / 2; i++) {
      double t = sizes[i];
      sizes[i] = sizes[count - 1 - i];
      sizes[count - 1 - i] = t;
    }
  }
  double gap = 0.07 * shrt, margin = 0.05 * shrt;
  double radii[3];
  for (int i = 0; i < count; i++) radii[i] = sizes[i] * shrt;
  double need = 0;
  for (int i = 0; i < count; i++) need = need + 2 * radii[i];
  need += gap * (count - 1);
  double room = lng - 2 * margin;
  if (need > room)
    for (int i = 0; i < count; i++) radii[i] = (radii[i] * room) / need;
  double sum = 0;
  for (int i = 0; i < count; i++) sum = sum + 2 * radii[i];
  double slack = (lng - sum) / (count + 1);
  double at = -lng / 2 + slack;
  for (int i = 0; i < count; i++) {
    double r = radii[i];
    double along = at + r;
    double across = (shrt / 2 - r - margin) * (count > 1 ? rng_next(rng) * 2 - 1 : 0) * 0.8;
    memset(&out[i], 0, sizeof out[i]);
    if (width >= height) {
      out[i].x = along;
      out[i].y = across;
    } else {
      out[i].x = across;
      out[i].y = along;
    }
    out[i].r = r;
    at += 2 * r + slack;
  }
  return count;
}

static void make_bloom(Figure *f, Rng *rng) {
  f->layers = 4 + (int)floor(rng_next(rng) * 2);
  f->petals = 5 + (int)floor(rng_next(rng) * 2);
  f->turn = rng_next(rng) * TAU_;
  f->twist = GOLDEN_ANGLE * (rng_next(rng) < 0.5 ? 1 : -1);
  f->depth = 0.2 + 0.08 * rng_next(rng);
  f->swirl = (rng_next(rng) * 2 - 1) * 0.5;
  for (int k = 0; k < f->layers; k++) f->rim[k] = 0.16 + 0.84 * pow((double)(k + 1) / f->layers, 0.9);
}

static double bloom_tone(const Figure *f, double u, double v) {
  double r = sqrt(u * u + v * v);
  double theta = atan2(v, u) + f->swirl * r;
  double inner = 0;
  for (int k = 0; k < f->layers; k++) {
    double lobe = fabs(cos((f->petals * (theta - f->turn - k * f->twist)) / 2));
    double edge = f->rim[k] * (1 - f->depth * (1 - pow(lobe, 0.55)));
    if (r <= edge) {
      double t = clamp01((r - inner) / fmax(1e-6, edge - inner));
      return k == 0 ? 0.5 + 0.5 * t : 0.045 + 0.955 * pow(t, 2.1);
    }
    inner = fmax(inner, edge);
  }
  return inner - r;
}

static void make_orb(Figure *f, Rng *rng) {
  double azimuth = rng_next(rng) * TAU_;
  double lean = 0.95 + 0.35 * rng_next(rng);
  f->lx = cos(azimuth) * sin(lean);
  f->ly = sin(azimuth) * sin(lean);
  f->lz = cos(lean);
  double tilt = (rng_next(rng) * 2 - 1) * 0.6;
  f->ct = cos(tilt);
  f->st = sin(tilt);
  f->bands = 5 + (int)floor(rng_next(rng) * 4);
  f->phase = rng_next(rng) * TAU_;
  f->salt = (uint32_t)floor(rng_next(rng) * 4294967295.0);
}

static double orb_tone(const Figure *f, double u, double v) {
  double rr = u * u + v * v;
  if (rr >= 1) return 1 - sqrt(rr);
  double z = sqrt(1 - rr);
  double lit = fmax(0, u * f->lx + v * f->ly + z * f->lz);
  double lat = asin(clamp01((-u * f->st + v * f->ct + 1) / 2) * 2 - 1);
  double wobble = 0.35 * value_noise(u * 2.2 + 7, v * 2.2 - 3, f->salt);
  double albedo = 0.66 + 0.34 * sin(f->bands * lat + f->phase + wobble);
  double limb = 0.1 * pow(1 - z, 3);
  return clamp01(0.05 + limb + 0.95 * pow(lit, 0.85) * albedo);
}

static void make_ripples(Scene *sc, Rng *rng) {
  double width = sc->width, height = sc->height;
  double shrt = fmin(width, height), lng = fmax(width, height);
  int count = lng / shrt < 1.6 ? 3 : 4;
  sc->ndrops = count;
  for (int i = 0; i < count; i++) {
    double along = ((i + 0.5 + (rng_next(rng) - 0.5) * 0.7) / count - 0.5) * lng * 0.86;
    double across = (rng_next(rng) - 0.5) * shrt * 0.6;
    Drop *d = &sc->drops[i];
    d->x = width >= height ? along : across;
    d->y = width >= height ? across : along;
    d->k = TAU_ / (shrt * (0.085 + 0.045 * rng_next(rng)));
    d->phase = rng_next(rng) * TAU_;
    d->reach = shrt * (0.2 + 0.3 * rng_next(rng));
  }
}

static double ripples_tone(const Scene *sc, double x, double y) {
  double tone = 0;
  for (int i = 0; i < sc->ndrops; i++) {
    const Drop *d = &sc->drops[i];
    double r = sqrt((x - d->x) * (x - d->x) + (y - d->y) * (y - d->y));
    double crest = 0.5 + 0.5 * cos(d->k * r - d->phase);
    double t = crest * crest * crest * exp(-(r * r) / (d->reach * d->reach));
    if (t > tone) tone = t;
  }
  return 0.03 + 0.97 * tone;
}

static void make_shell(Scene *sc, Rng *rng) {
  double width = sc->width, height = sc->height;
  double shrt = fmin(width, height);
  sc->cx = (rng_next(rng) - 0.5) * width * 0.24;
  sc->cy = (rng_next(rng) - 0.5) * height * 0.24;
  sc->arms = 1 + (int)floor(rng_next(rng) * 3);
  sc->growth = (0.15 + 0.09 * rng_next(rng)) * (sc->arms == 1 ? 1 : 1.5);
  sc->hand = rng_next(rng) < 0.5 ? 1 : -1;
  sc->turn = rng_next(rng) * TAU_;
  sc->core = 0.035 * shrt;
}

static double shell_tone(const Scene *sc, double x, double y) {
  double dx = x - sc->cx, dy = y - sc->cy;
  double r = sqrt(dx * dx + dy * dy);
  double theta = sc->hand * atan2(dy, dx) + sc->turn;
  double s = frac((sc->arms * (theta - log(fmax(r, 1e-6) / sc->shortSide) / sc->growth)) / TAU_);
  double tone = s < 0.86 ? pow(s / 0.86, 1.5) : 1 - smooth((s - 0.86) / 0.14);
  double heart = 1 - exp(-(r * r) / (sc->core * sc->core));
  return 0.04 + 0.96 * tone * heart + 0.5 * (1 - heart);
}

static void make_dunes(Scene *sc, Rng *rng) {
  double shrt = fmin(sc->width, sc->height);
  double angle = rng_next(rng) * M_PI;
  sc->ca = cos(angle);
  sc->sa = sin(angle);
  sc->wavelength = shrt * (0.15 + 0.06 * rng_next(rng));
  sc->salt = (uint32_t)floor(rng_next(rng) * 4294967295.0);
  sc->ox = rng_next(rng) * 64;
  sc->oy = rng_next(rng) * 64;
}

static double dunes_tone(const Scene *sc, double x, double y) {
  double warp = 1.25 * value_noise(x * 1.5 + sc->ox, y * 1.5 + sc->oy, sc->salt) +
                0.45 * value_noise(x * 3.7 - sc->oy, y * 3.7 + sc->ox, sc->salt ^ 0x5bd1e995u);
  double s = frac((x * sc->ca + y * sc->sa) / sc->wavelength + warp);
  double tone = s < 0.8 ? pow(s / 0.8, 1.6) : 1 - smooth((s - 0.8) / 0.2);
  return 0.05 + 0.95 * tone;
}

static void make_scene(Scene *sc, int subject, uint32_t seed, double aspect) {
  memset(sc, 0, sizeof *sc);
  sheet_size(aspect, &sc->width, &sc->height);
  sc->subject = subject;
  Rng rng;
  rng_init(&rng, seed);
  sc->shortSide = fmin(sc->width, sc->height);
  sc->margin = 0.2 * sc->shortSide;
  if (subject == SUB_BLOOM || subject == SUB_ORB) {
    sc->nfig = layout_discs(sc->width, sc->height, &rng, sc->fig);
    for (int i = 0; i < sc->nfig; i++) {
      if (subject == SUB_BLOOM) make_bloom(&sc->fig[i], &rng);
      else make_orb(&sc->fig[i], &rng);
    }
  } else if (subject == SUB_RIPPLES) {
    make_ripples(sc, &rng);
  } else if (subject == SUB_SHELL) {
    make_shell(sc, &rng);
  } else {
    make_dunes(sc, &rng);
  }
}

static double scene_fade(const Scene *sc, double x, double y) {
  double ex = fmax(0, 1 - (sc->width / 2 - fabs(x)) / sc->margin);
  double ey = fmax(0, 1 - (sc->height / 2 - fabs(y)) / sc->margin);
  double out = sqrt(ex * ex + ey * ey);
  double f = smooth(1 - out);
  return f * f;
}

static double density(const Scene *sc, double x, double y) {
  if (sc->subject == SUB_BLOOM || sc->subject == SUB_ORB) {
    double outside = -INFINITY;
    for (int i = 0; i < sc->nfig; i++) {
      const Figure *f = &sc->fig[i];
      double u = (x - f->x) / f->r, v = (y - f->y) / f->r;
      double t = sc->subject == SUB_BLOOM ? bloom_tone(f, u, v) : orb_tone(f, u, v);
      if (t >= 0) return fmax(HALO_FLOOR, t);
      outside = fmax(outside, (t * f->r) / sc->shortSide);
    }
    double halo = HALO * exp(outside / HALO_REACH);
    return halo < HALO_FLOOR ? 0 : halo * scene_fade(sc, x, y);
  }
  double field = sc->subject == SUB_RIPPLES ? ripples_tone(sc, x, y)
                 : sc->subject == SUB_SHELL ? shell_tone(sc, x, y)
                                            : dunes_tone(sc, x, y);
  return clamp01(field) * (0.02 + 0.98 * scene_fade(sc, x, y));
}

/* ── stippling ── */
#define CANDIDATES 4
#define RINGS 3
#define RELAXATIONS 7
#define CELLS_PER_CITY 22
#define RASTER_SLICE 60000
#define PLACE_SLICE 2500

typedef struct {
  double *x, *y;
  const Scene *scene;
  double contrast;
  Rng *rng;
  int n;
  int cols, rows;
  float *tone;
  double *cumulative;
  int stage, at, rounds;
  double h;
  int bc, br;
  int *head, *next;
  double *sumW, *sumX, *sumY;
} Stippler;

static void stippler_init(Stippler *s, const Scene *scene, double count, double contrast, Rng *rng) {
  memset(s, 0, sizeof *s);
  int n = (int)fmax(0, floor(count));
  s->scene = scene;
  s->contrast = contrast;
  s->rng = rng;
  s->n = n;
  s->x = calloc((size_t)(n > 0 ? n : 1), sizeof(double));
  s->y = calloc((size_t)(n > 0 ? n : 1), sizeof(double));
  s->rounds = RELAXATIONS;
  double width = scene->width, height = scene->height;
  double cell = sqrt((width * height) / (fmax(1, n) * CELLS_PER_CITY));
  s->cols = (int)fmax(1, jround(width / cell));
  s->rows = (int)fmax(1, jround(height / cell));
  s->tone = calloc((size_t)s->cols * s->rows, sizeof(float));
  s->cumulative = calloc((size_t)s->cols * s->rows, sizeof(double));
  s->h = sqrt((width * height) / fmax(1, n));
  s->bc = (int)fmax(1, ceil(width / s->h));
  s->br = (int)fmax(1, ceil(height / s->h));
  s->head = malloc(sizeof(int) * (size_t)s->bc * s->br);
  for (int i = 0; i < s->bc * s->br; i++) s->head[i] = -1;
  s->next = calloc((size_t)(n > 0 ? n : 1), sizeof(int));
  s->sumW = calloc((size_t)(n > 0 ? n : 1), sizeof(double));
  s->sumX = calloc((size_t)(n > 0 ? n : 1), sizeof(double));
  s->sumY = calloc((size_t)(n > 0 ? n : 1), sizeof(double));
  if (n == 0) s->stage = 3;
}

/* Frees the working memory; x and y stay unless `all`. */
static void stippler_free(Stippler *s, int all) {
  free(s->tone);
  free(s->cumulative);
  free(s->head);
  free(s->next);
  free(s->sumW);
  free(s->sumX);
  free(s->sumY);
  s->tone = NULL;
  s->cumulative = NULL;
  s->head = s->next = NULL;
  s->sumW = s->sumX = s->sumY = NULL;
  if (all) {
    free(s->x);
    free(s->y);
    s->x = s->y = NULL;
  }
}

static void st_read(Stippler *s) {
  int cols = s->cols, rows = s->rows;
  double width = s->scene->width, height = s->scene->height;
  int until = (int)fmin(rows, s->at + fmax(1, ceil((double)RASTER_SLICE / cols)));
  for (int gy = s->at; gy < until; gy++) {
    double py = ((gy + 0.5) / rows - 0.5) * height;
    for (int gx = 0; gx < cols; gx++)
      s->tone[gy * cols + gx] =
          (float)pow(clamp01(density(s->scene, ((gx + 0.5) / cols - 0.5) * width, py)), s->contrast);
  }
  s->at = until;
  if (until < rows) return;
  double sum = 0;
  for (int c = 0; c < cols * rows; c++) {
    sum += s->tone[c];
    s->cumulative[c] = sum;
  }
  s->stage = 1;
  s->at = 0;
}

static int st_bucket_of(const Stippler *s, double px, double py) {
  double width = s->scene->width, height = s->scene->height;
  int cx = (int)fmin(s->bc - 1, fmax(0, floor((px + width / 2) / s->h)));
  int cy = (int)fmin(s->br - 1, fmax(0, floor((py + height / 2) / s->h)));
  return cy * s->bc + cx;
}

static void st_place(Stippler *s) {
  double *x = s->x, *y = s->y;
  int n = s->n, cols = s->cols, rows = s->rows, bc = s->bc, br = s->br;
  const float *tone = s->tone;
  const double *cumulative = s->cumulative;
  double h = s->h;
  int *head = s->head, *next = s->next;
  double width = s->scene->width, height = s->scene->height;
  int cells = cols * rows;
  double total = cumulative[cells - 1];
  double cap = RINGS * h;
  int until = n < s->at + PLACE_SLICE ? n : s->at + PLACE_SLICE;
  for (int i = s->at; i < until; i++) {
    double bestScore = -1, bx = 0, by = 0;
    for (int c = 0; c < CANDIDATES; c++) {
      int cell;
      if (total > 0) {
        double target = rng_next(s->rng) * total;
        int lo = 0, hi = cells - 1;
        while (lo < hi) {
          int m = (lo + hi) >> 1;
          if (cumulative[m] > target) hi = m;
          else lo = m + 1;
        }
        cell = lo;
      } else {
        cell = (int)fmin(cells - 1, floor(rng_next(s->rng) * cells));
      }
      double px = (((cell % cols) + rng_next(s->rng)) / cols - 0.5) * width;
      double py = ((floor((double)cell / cols) + rng_next(s->rng)) / rows - 0.5) * height;
      int gx = (int)fmin(bc - 1, floor((px + width / 2) / h));
      int gy = (int)fmin(br - 1, floor((py + height / 2) / h));
      double nearest = cap * cap;
      int y0 = gy - RINGS > 0 ? gy - RINGS : 0, y1 = gy + RINGS < br - 1 ? gy + RINGS : br - 1;
      int x0 = gx - RINGS > 0 ? gx - RINGS : 0, x1 = gx + RINGS < bc - 1 ? gx + RINGS : bc - 1;
      for (int yy = y0; yy <= y1; yy++) {
        for (int xx = x0; xx <= x1; xx++) {
          for (int j = head[yy * bc + xx]; j >= 0; j = next[j]) {
            double dx = x[j] - px, dy = y[j] - py;
            double d = dx * dx + dy * dy;
            if (d < nearest) nearest = d;
          }
        }
      }
      double score = nearest * fmax(tone[cell], 1e-4);
      if (score > bestScore) {
        bestScore = score;
        bx = px;
        by = py;
      }
    }
    x[i] = bx;
    y[i] = by;
    int b = st_bucket_of(s, bx, by);
    next[i] = head[b];
    head[b] = i;
  }
  s->at = until;
  if (until < n) return;
  s->at = 0;
  s->stage = s->rounds > 0 ? 2 : 3;
}

static void st_relax(Stippler *s) {
  double *x = s->x, *y = s->y;
  int n = s->n, cols = s->cols, rows = s->rows, bc = s->bc, br = s->br;
  const float *tone = s->tone;
  double h = s->h;
  int *head = s->head, *next = s->next;
  double *sumW = s->sumW, *sumX = s->sumX, *sumY = s->sumY;
  double width = s->scene->width, height = s->scene->height;
  if (s->at == 0) {
    for (int i = 0; i < bc * br; i++) head[i] = -1;
    for (int i = 0; i < n; i++) {
      int b = st_bucket_of(s, x[i], y[i]);
      next[i] = head[b];
      head[b] = i;
    }
    memset(sumW, 0, sizeof(double) * (size_t)n);
    memset(sumX, 0, sizeof(double) * (size_t)n);
    memset(sumY, 0, sizeof(double) * (size_t)n);
  }
  int reach = bc > br ? bc : br;
  int until = (int)fmin(rows, s->at + fmax(1, ceil((double)RASTER_SLICE / cols)));
  for (int gy = s->at; gy < until; gy++) {
    double py = ((gy + 0.5) / rows - 0.5) * height;
    int cy = (int)fmin(br - 1, floor((py + height / 2) / h));
    for (int gx = 0; gx < cols; gx++) {
      double w = tone[gy * cols + gx];
      if (w < 1e-4) continue;
      double px = ((gx + 0.5) / cols - 0.5) * width;
      int cx = (int)fmin(bc - 1, floor((px + width / 2) / h));
      int best = -1;
      double bestD = INFINITY;
      for (int r = 0; r <= reach; r++) {
        int ya = cy - r, yb = cy + r, xa = cx - r, xb = cx + r;
        int ylo = ya > 0 ? ya : 0, yhi = yb < br - 1 ? yb : br - 1;
        for (int yy = ylo; yy <= yhi; yy++) {
          int stepX = yy == ya || yy == yb ? 1 : (xb - xa > 1 ? xb - xa : 1);
          for (int xx = xa; xx <= xb; xx += stepX) {
            if (xx < 0 || xx >= bc) continue;
            for (int j = head[yy * bc + xx]; j >= 0; j = next[j]) {
              double dx = x[j] - px, dy = y[j] - py;
              double d = dx * dx + dy * dy;
              if (d < bestD || (d == bestD && j < best)) {
                bestD = d;
                best = j;
              }
            }
          }
        }
        if (best >= 0 && bestD <= r * h * (r * h)) break;
      }
      sumW[best] += w;
      sumX[best] += w * px;
      sumY[best] += w * py;
    }
  }
  s->at = until;
  if (until < rows) return;
  for (int i = 0; i < n; i++) {
    if (sumW[i] > 0) {
      x[i] = sumX[i] / sumW[i];
      y[i] = sumY[i] / sumW[i];
    }
  }
  s->at = 0;
  if (--s->rounds == 0) s->stage = 3;
}

static int stippler_step(Stippler *s) {
  if (s->stage == 0) st_read(s);
  else if (s->stage == 1) st_place(s);
  else if (s->stage == 2) st_relax(s);
  return s->stage == 3;
}

/* ──────────────────────────────── tour.ts ─────────────────────────────── */
#define TWO_OPT 1
#define OR_OPT 2
#define OR_MAX 3
#define OR_MIN_CITIES 8
#define EPS 1e-12

static double tour_length(const double *x, const double *y, const int *order, int n) {
  double sum = 0;
  for (int i = 0; i < n; i++) {
    int a = order[i], b = order[i + 1 == n ? 0 : i + 1];
    double dx = x[a] - x[b], dy = y[a] - y[b];
    sum += sqrt(dx * dx + dy * dy);
  }
  return sum;
}

static double orient(double ax, double ay, double bx, double by, double cx, double cy) {
  return (bx - ax) * (cy - ay) - (by - ay) * (cx - ax);
}

static int segments_cross(double ax, double ay, double bx, double by, double cx, double cy, double dx, double dy) {
  double o1 = orient(ax, ay, bx, by, cx, cy);
  double o2 = orient(ax, ay, bx, by, dx, dy);
  if (!((o1 > 0 && o2 < 0) || (o1 < 0 && o2 > 0))) return 0;
  double o3 = orient(cx, cy, dx, dy, ax, ay);
  double o4 = orient(cx, cy, dx, dy, bx, by);
  return (o3 > 0 && o4 < 0) || (o3 < 0 && o4 > 0);
}

typedef struct {
  double x0, y0, h;
  int cols, rows;
  int *start, *items;
} Grid;

static void build_grid(const double *x, const double *y, int n, double perCell, Grid *g) {
  double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
  for (int i = 0; i < n; i++) {
    if (x[i] < x0) x0 = x[i];
    if (x[i] > x1) x1 = x[i];
    if (y[i] < y0) y0 = y[i];
    if (y[i] > y1) y1 = y[i];
  }
  double w = fmax(x1 - x0, 1e-9), hgt = fmax(y1 - y0, 1e-9);
  double h = fmax(sqrt((w * hgt * perCell) / fmax(1, n)), fmax(w, hgt) / 2048);
  int cols = (int)fmax(1, fmin(4096, floor(w / h) + 1));
  int rows = (int)fmax(1, fmin(4096, floor(hgt / h) + 1));
  int *start = calloc((size_t)cols * rows + 1, sizeof(int));
  int *cell = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
  for (int i = 0; i < n; i++) {
    int cx = (int)fmin(cols - 1, floor((x[i] - x0) / h));
    int cy = (int)fmin(rows - 1, floor((y[i] - y0) / h));
    cell[i] = cy * cols + cx;
    start[cell[i] + 1]++;
  }
  for (int c = 0; c < cols * rows; c++) start[c + 1] += start[c];
  int *fill = malloc(sizeof(int) * (size_t)cols * rows);
  memcpy(fill, start, sizeof(int) * (size_t)cols * rows);
  int *items = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
  for (int i = 0; i < n; i++) items[fill[cell[i]]++] = i;
  free(fill);
  free(cell);
  g->x0 = x0;
  g->y0 = y0;
  g->h = h;
  g->cols = cols;
  g->rows = rows;
  g->start = start;
  g->items = items;
}

static void grid_free(Grid *g) {
  free(g->start);
  free(g->items);
}

typedef struct {
  int k;
  int *index;
  double *dist;
} Neighbours;

static void nearest_neighbours(const double *x, const double *y, int n, int k, Neighbours *out) {
  int kk = k < n - 1 ? k : n - 1;
  if (kk < 0) kk = 0;
  out->k = kk;
  out->index = calloc((size_t)n * kk + 1, sizeof(int));
  out->dist = calloc((size_t)n * kk + 1, sizeof(double));
  if (kk == 0) return;
  Grid g;
  build_grid(x, y, n, 2, &g);
  double x0 = g.x0, y0 = g.y0, h = g.h;
  int cols = g.cols, rows = g.rows;
  const int *start = g.start, *items = g.items;
  double bestD[16];
  int bestI[16];
  for (int i = 0; i < n; i++) {
    double px = x[i], py = y[i];
    int cx = (int)fmin(cols - 1, floor((px - x0) / h));
    int cy = (int)fmin(rows - 1, floor((py - y0) / h));
    int found = 0;
    int reach = cols > rows ? cols : rows;
    for (int r = 0; r <= reach; r++) {
      int ya = cy - r, yb = cy + r, xa = cx - r, xb = cx + r;
      int ylo = ya > 0 ? ya : 0, yhi = yb < rows - 1 ? yb : rows - 1;
      for (int gy = ylo; gy <= yhi; gy++) {
        int edgeRow = gy == ya || gy == yb;
        int stepX = edgeRow ? 1 : (xb - xa > 1 ? xb - xa : 1);
        for (int gx = xa; gx <= xb; gx += stepX) {
          if (gx < 0 || gx >= cols) continue;
          int c = gy * cols + gx;
          for (int s = start[c]; s < start[c + 1]; s++) {
            int j = items[s];
            if (j == i) continue;
            double dx = x[j] - px, dy = y[j] - py;
            double d = dx * dx + dy * dy;
            if (found == kk && (d > bestD[kk - 1] || (d == bestD[kk - 1] && j > bestI[kk - 1]))) continue;
            int at = found < kk ? found++ : kk - 1;
            while (at > 0 && (bestD[at - 1] > d || (bestD[at - 1] == d && bestI[at - 1] > j))) {
              bestD[at] = bestD[at - 1];
              bestI[at] = bestI[at - 1];
              at--;
            }
            bestD[at] = d;
            bestI[at] = j;
          }
        }
      }
      if (found == kk && bestD[kk - 1] <= r * h * (r * h)) break;
    }
    for (int j = 0; j < kk; j++) {
      out->index[i * kk + j] = bestI[j];
      out->dist[i * kk + j] = sqrt(bestD[j]);
    }
  }
  grid_free(&g);
}

enum { START_RANDOM = 0, START_NEAREST, START_CURVE };

static double hilbert_index(int order, int cx, int cy) {
  double d = 0;
  int x = cx, y = cy;
  for (int s = 1 << (order - 1); s > 0; s >>= 1) {
    int rx = (x & s) > 0 ? 1 : 0;
    int ry = (y & s) > 0 ? 1 : 0;
    d += (double)s * s * ((3 * rx) ^ ry);
    if (ry == 0) {
      if (rx == 1) {
        x = s - 1 - x;
        y = s - 1 - y;
      }
      int t = x;
      x = y;
      y = t;
    }
  }
  return d;
}

typedef struct {
  double key;
  int i;
} CurveKey;

static int curve_cmp(const void *pa, const void *pb) {
  const CurveKey *a = pa, *b = pb;
  if (a->key < b->key) return -1;
  if (a->key > b->key) return 1;
  return a->i - b->i;
}

static int *starting_tour(int kind, const double *x, const double *y, int n, Rng *rng) {
  int *order = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
  for (int i = 0; i < n; i++) order[i] = i;
  if (n < 3) return order;

  if (kind == START_RANDOM) {
    for (int i = n - 1; i > 0; i--) {
      int j = (int)floor(rng_next(rng) * (i + 1));
      int t = order[i];
      order[i] = order[j];
      order[j] = t;
    }
    return order;
  }

  if (kind == START_CURVE) {
    Grid g;
    build_grid(x, y, n, 1, &g);
    double span = (g.cols > g.rows ? g.cols : g.rows) * g.h;
    const int ORDER = 12;
    const int cells = 1 << ORDER;
    CurveKey *keys = malloc(sizeof(CurveKey) * (size_t)n);
    for (int i = 0; i < n; i++) {
      int cx = (int)fmin(cells - 1, floor(((x[i] - g.x0) / span) * cells));
      int cy = (int)fmin(cells - 1, floor(((y[i] - g.y0) / span) * cells));
      keys[i].key = hilbert_index(ORDER, cx, cy);
      keys[i].i = i;
    }
    qsort(keys, (size_t)n, sizeof(CurveKey), curve_cmp);
    for (int i = 0; i < n; i++) order[i] = keys[i].i;
    free(keys);
    grid_free(&g);
    return order;
  }

  /* Nearest neighbour, on a grid from which visited cities are removed. */
  Grid g;
  build_grid(x, y, n, 2, &g);
  double x0 = g.x0, y0 = g.y0, h = g.h;
  int cols = g.cols, rows = g.rows;
  int *start = g.start, *items = g.items;
  int *count = malloc(sizeof(int) * (size_t)cols * rows);
  for (int c = 0; c < cols * rows; c++) count[c] = start[c + 1] - start[c];
  int *slot = malloc(sizeof(int) * (size_t)n);
  for (int s = 0; s < n; s++) slot[items[s]] = s;
#define CELL_OF(i) \
  ((int)fmin(rows - 1, floor((y[i] - y0) / h)) * cols + (int)fmin(cols - 1, floor((x[i] - x0) / h)))
#define REMOVE(i)                          \
  do {                                     \
    int rc = CELL_OF(i);                   \
    int last = start[rc] + --count[rc];    \
    int moved = items[last];               \
    items[slot[i]] = moved;                \
    slot[moved] = slot[i];                 \
    items[last] = (i);                     \
    slot[i] = last;                        \
  } while (0)
  int current = (int)floor(rng_next(rng) * n);
  REMOVE(current);
  order[0] = current;
  int reach = cols > rows ? cols : rows;
  for (int step = 1; step < n; step++) {
    double px = x[current], py = y[current];
    int cx = (int)fmin(cols - 1, floor((px - x0) / h));
    int cy = (int)fmin(rows - 1, floor((py - y0) / h));
    int best = -1;
    double bestD = INFINITY;
    for (int r = 0; r <= reach; r++) {
      int ya = cy - r, yb = cy + r, xa = cx - r, xb = cx + r;
      int ylo = ya > 0 ? ya : 0, yhi = yb < rows - 1 ? yb : rows - 1;
      for (int gy = ylo; gy <= yhi; gy++) {
        int edgeRow = gy == ya || gy == yb;
        int stepX = edgeRow ? 1 : (xb - xa > 1 ? xb - xa : 1);
        for (int gx = xa; gx <= xb; gx += stepX) {
          if (gx < 0 || gx >= cols) continue;
          int c = gy * cols + gx;
          for (int s = start[c]; s < start[c] + count[c]; s++) {
            int j = items[s];
            double dx = x[j] - px, dy = y[j] - py;
            double d = dx * dx + dy * dy;
            if (d < bestD || (d == bestD && j < best)) {
              bestD = d;
              best = j;
            }
          }
        }
      }
      if (best >= 0 && bestD <= r * h * (r * h)) break;
    }
    current = best;
    REMOVE(current);
    order[step] = current;
  }
#undef REMOVE
#undef CELL_OF
  free(count);
  free(slot);
  grid_free(&g);
  return order;
}

struct State;
static void remember(struct State *s, int a, int b);

typedef struct {
  int n;
  double *x, *y;
  int *order, *pos;
  Neighbours near;
  double length;
  struct State *owner; /* onRemove → remember(owner, a, b) */
  int orZ, orOuterA, orOuterZ, orE;
  double orDelta;
  int touched[8];
  int touchedCount;
} Tour;

/* Takes ownership of x, y and order. */
static Tour *tour_new(double *x, double *y, int *order, int n, int neighbours) {
  Tour *t = calloc(1, sizeof(Tour));
  t->n = n;
  t->x = x;
  t->y = y;
  t->order = order;
  t->pos = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
  for (int i = 0; i < n; i++) t->pos[order[i]] = i;
  nearest_neighbours(x, y, n, neighbours, &t->near);
  t->length = tour_length(x, y, order, n);
  return t;
}

static void tour_free(Tour *t) {
  if (!t) return;
  free(t->x);
  free(t->y);
  free(t->order);
  free(t->pos);
  free(t->near.index);
  free(t->near.dist);
  free(t);
}

static inline int t_next(const Tour *t, int c) {
  int p = t->pos[c] + 1;
  return t->order[p == t->n ? 0 : p];
}
static inline int t_prev(const Tour *t, int c) {
  int p = t->pos[c];
  return t->order[p == 0 ? t->n - 1 : p - 1];
}
static inline double t_dist(const Tour *t, int a, int b) {
  double dx = t->x[a] - t->x[b], dy = t->y[a] - t->y[b];
  return sqrt(dx * dx + dy * dy);
}

static void t_reverse(Tour *t, int i, int j) {
  int n = t->n;
  int *order = t->order, *pos = t->pos;
  int len = j - i;
  if (len < 0) len += n;
  len += 1;
  if (2 * len > n) {
    int k = i;
    i = j + 1 == n ? 0 : j + 1;
    j = k == 0 ? n - 1 : k - 1;
    len = n - len;
  }
  for (int s = len >> 1; s > 0; s--) {
    int a = order[i], b = order[j];
    order[i] = b;
    pos[b] = i;
    order[j] = a;
    pos[a] = j;
    if (++i == n) i = 0;
    if (--j < 0) j = n - 1;
  }
}

static void t_exchange(Tour *t, int b, int c) { t_reverse(t, t->pos[b], t->pos[c]); }

static double two_opt_delta(const Tour *t, int a, int c, int forward) {
  int b = forward ? t_next(t, a) : t_prev(t, a);
  int d = forward ? t_next(t, c) : t_prev(t, c);
  if (c == a || c == b || d == a) return NAN;
  return t_dist(t, a, c) + t_dist(t, b, d) - t_dist(t, a, b) - t_dist(t, c, d);
}

static void apply_two_opt(Tour *t, int a, int c, int forward, double delta) {
  int b = forward ? t_next(t, a) : t_prev(t, a);
  int d = forward ? t_next(t, c) : t_prev(t, c);
  if (t->owner) {
    remember(t->owner, a, b);
    remember(t->owner, c, d);
  }
  if (forward) t_exchange(t, b, c);
  else t_exchange(t, a, d);
  t->length += delta;
}

static int or_move(Tour *t, int a, int len, int runForward, int c, int gapForward) {
  if (t->n < OR_MIN_CITIES || len < 1 || len > OR_MAX) return 0;
  int z = a, mid = a;
  if (len > 1) {
    mid = runForward ? t_next(t, a) : t_prev(t, a);
    z = len == 2 ? mid : runForward ? t_next(t, mid) : t_prev(t, mid);
  }
  int outerA = runForward ? t_prev(t, a) : t_next(t, a);
  int outerZ = runForward ? t_next(t, z) : t_prev(t, z);
  int e = gapForward ? t_next(t, c) : t_prev(t, c);
  if (c == a || c == mid || c == z || e == a || e == mid || e == z) return 0;
  t->orZ = z;
  t->orOuterA = outerA;
  t->orOuterZ = outerZ;
  t->orE = e;
  t->orDelta = t_dist(t, outerA, outerZ) + t_dist(t, a, c) + t_dist(t, z, e) - t_dist(t, outerA, a) -
               t_dist(t, z, outerZ) - t_dist(t, c, e);
  return 1;
}

static void apply_or(Tour *t, int a, int runForward, int c, int gapForward) {
  int z = t->orZ, e = t->orE;
  if (t->owner) {
    remember(t->owner, t->orOuterA, a);
    remember(t->owner, z, t->orOuterZ);
    remember(t->owner, c, e);
  }
  int s1 = runForward ? a : z;
  int s2 = runForward ? z : a;
  int p = t_prev(t, s1);
  int nn = t_next(t, s2);
  int cc = gapForward ? c : e;
  int dd = gapForward ? e : c;
  int keep = runForward == gapForward;
  if (dd == p) {
    t_exchange(t, p, s2);
  } else {
    t_exchange(t, s1, cc);
    if (nn != cc) {
      if (t_next(t, p) == cc) t_reverse(t, t->pos[cc], t->pos[nn]);
      else t_reverse(t, t->pos[nn], t->pos[cc]);
    }
  }
  if (keep && s1 != s2) {
    if (t_next(t, cc) == s2) t_reverse(t, t->pos[s2], t->pos[s1]);
    else t_reverse(t, t->pos[s1], t->pos[s2]);
  }
  t->length += t->orDelta;
}

static int tour_anneal(Tour *t, long long trials, double temperature, Rng *rng, int moves) {
  int n = t->n, k = t->near.k;
  if (n < 4 || k == 0) return 0;
  int orAllowed = (moves & OR_OPT) != 0 && n >= OR_MIN_CITIES;
  int twoAllowed = (moves & TWO_OPT) != 0 || !orAllowed;
  int accepted = 0;
  for (long long tr = 0; tr < trials; tr++) {
    int a = (int)floor(rng_next(rng) * n);
    uint32_t bits = (uint32_t)floor(rng_next(rng) * 16777216.0);
    int c = t->near.index[a * k + (int)((bits >> 8) % (uint32_t)k)];
    int first = (bits & 1) != 0;
    int useOr = orAllowed && (!twoAllowed || (bits & 2) != 0);
    double delta;
    int len = 0;
    int second = (bits & 4) != 0;
    if (useOr) {
      len = 1 + (int)(((bits >> 3) & 15) % OR_MAX);
      if (!or_move(t, a, len, first, c, second)) continue;
      delta = t->orDelta;
    } else {
      delta = two_opt_delta(t, a, c, first);
      if (delta != delta) continue;
    }
    if (delta >= 0) {
      if (!(temperature > 0)) continue;
      if (rng_next(rng) >= exp(-delta / temperature)) continue;
    }
    if (useOr) apply_or(t, a, first, c, second);
    else apply_two_opt(t, a, c, first, delta);
    accepted++;
  }
  return accepted;
}

static int tour_improve(Tour *t, int a, int moves) {
  int n = t->n, k = t->near.k;
  if (n < 4) return 0;
  int orAllowed = (moves & OR_OPT) != 0 && n >= OR_MIN_CITIES;
  int twoAllowed = (moves & TWO_OPT) != 0 || !orAllowed;
  double best = -EPS;
  int kind = 0, bestC = -1, bestSide = 0, bestLen = 0, bestGap = 0;
  for (int side = 0; side < 2; side++) {
    int forward = side == 0;
    int b = forward ? t_next(t, a) : t_prev(t, a);
    double dab = t_dist(t, a, b);
    for (int j = 0; j < k; j++) {
      double dac = t->near.dist[a * k + j];
      if (dac >= dab) break;
      int c = t->near.index[a * k + j];
      if (twoAllowed) {
        double delta = two_opt_delta(t, a, c, forward);
        if (delta < best) {
          best = delta;
          kind = TWO_OPT;
          bestC = c;
          bestSide = forward;
        }
      }
      if (orAllowed) {
        for (int len = 1; len <= OR_MAX; len++) {
          for (int g = 0; g < 2; g++) {
            if (!or_move(t, a, len, !forward, c, g == 0)) continue;
            if (t->orDelta < best) {
              best = t->orDelta;
              kind = OR_OPT;
              bestC = c;
              bestSide = !forward;
              bestLen = len;
              bestGap = g == 0;
            }
          }
        }
      }
    }
  }
  if (kind == 0) return 0;
  int *touched = t->touched;
  if (kind == TWO_OPT) {
    touched[0] = a;
    touched[1] = bestSide ? t_next(t, a) : t_prev(t, a);
    touched[2] = bestC;
    touched[3] = bestSide ? t_next(t, bestC) : t_prev(t, bestC);
    t->touchedCount = 4;
    apply_two_opt(t, a, bestC, bestSide, best);
  } else {
    or_move(t, a, bestLen, bestSide, bestC, bestGap);
    touched[0] = a;
    touched[1] = t->orZ;
    touched[2] = t->orOuterA;
    touched[3] = t->orOuterZ;
    touched[4] = bestC;
    touched[5] = t->orE;
    t->touchedCount = 6;
    apply_or(t, a, bestSide, bestC, bestGap);
  }
  return 1;
}

typedef struct {
  int *v;
  int len, cap;
} IntList;

static void il_push2(IntList *l, int a, int b) {
  if (l->len + 2 > l->cap) {
    l->cap = l->cap ? l->cap * 2 : 256;
    l->v = realloc(l->v, sizeof(int) * (size_t)l->cap);
  }
  l->v[l->len++] = a;
  l->v[l->len++] = b;
}

static int tour_crossings(const Tour *t, IntList *out) {
  int n = t->n;
  const double *x = t->x, *y = t->y;
  const int *order = t->order;
  if (n < 4) return 0;
  double x0 = INFINITY, y0 = INFINITY, x1 = -INFINITY, y1 = -INFINITY;
  for (int i = 0; i < n; i++) {
    if (x[i] < x0) x0 = x[i];
    if (x[i] > x1) x1 = x[i];
    if (y[i] < y0) y0 = y[i];
    if (y[i] > y1) y1 = y[i];
  }
  double span = fmax(fmax(x1 - x0, y1 - y0), 1e-9);
  double h = fmax((2 * tour_length(x, y, order, n)) / n, span / 1024);
  int cols = (int)floor((x1 - x0) / h) + 1;
  int rows = (int)floor((y1 - y0) / h) + 1;
#define CELLX(v) ((int)fmin(cols - 1, floor(((v) - x0) / h)))
#define CELLY(v) ((int)fmin(rows - 1, floor(((v) - y0) / h)))
  int *ex0 = malloc(sizeof(int) * (size_t)n), *ex1 = malloc(sizeof(int) * (size_t)n);
  int *ey0 = malloc(sizeof(int) * (size_t)n), *ey1 = malloc(sizeof(int) * (size_t)n);
  int *start = calloc((size_t)cols * rows + 1, sizeof(int));
  for (int i = 0; i < n; i++) {
    int a = order[i], b = order[i + 1 == n ? 0 : i + 1];
    ex0[i] = CELLX(fmin(x[a], x[b]));
    ex1[i] = CELLX(fmax(x[a], x[b]));
    ey0[i] = CELLY(fmin(y[a], y[b]));
    ey1[i] = CELLY(fmax(y[a], y[b]));
    for (int gy = ey0[i]; gy <= ey1[i]; gy++)
      for (int gx = ex0[i]; gx <= ex1[i]; gx++) start[gy * cols + gx + 1]++;
  }
#undef CELLX
#undef CELLY
  for (int c = 0; c < cols * rows; c++) start[c + 1] += start[c];
  int *fill = malloc(sizeof(int) * (size_t)cols * rows);
  memcpy(fill, start, sizeof(int) * (size_t)cols * rows);
  int *items = malloc(sizeof(int) * (size_t)(start[cols * rows] > 0 ? start[cols * rows] : 1));
  for (int i = 0; i < n; i++)
    for (int gy = ey0[i]; gy <= ey1[i]; gy++)
      for (int gx = ex0[i]; gx <= ex1[i]; gx++) items[fill[gy * cols + gx]++] = i;
  int count = 0;
  for (int gy = 0; gy < rows; gy++) {
    for (int gx = 0; gx < cols; gx++) {
      int c = gy * cols + gx;
      for (int s = start[c]; s < start[c + 1]; s++) {
        int i = items[s];
        int a = order[i], b = order[i + 1 == n ? 0 : i + 1];
        for (int u = s + 1; u < start[c + 1]; u++) {
          int j = items[u];
          if ((ex0[i] > ex0[j] ? ex0[i] : ex0[j]) != gx || (ey0[i] > ey0[j] ? ey0[i] : ey0[j]) != gy) continue;
          int cc = order[j], dd = order[j + 1 == n ? 0 : j + 1];
          if (cc == a || cc == b || dd == a || dd == b) continue;
          if (!segments_cross(x[a], y[a], x[b], y[b], x[cc], y[cc], x[dd], y[dd])) continue;
          count++;
          if (out) il_push2(out, a, cc);
        }
      }
    }
  }
  free(ex0);
  free(ex1);
  free(ey0);
  free(ey1);
  free(start);
  free(fill);
  free(items);
  return count;
}

static int tour_uncross(Tour *t, int a, int c) {
  const double *x = t->x, *y = t->y;
  int b = t_next(t, a), d = t_next(t, c);
  if (a == c || b == c || d == a) return 0;
  if (!segments_cross(x[a], y[a], x[b], y[b], x[c], y[c], x[d], y[d])) return 0;
  double delta = t_dist(t, a, c) + t_dist(t, b, d) - t_dist(t, a, b) - t_dist(t, c, d);
  t->touched[0] = a;
  t->touched[1] = b;
  t->touched[2] = c;
  t->touched[3] = d;
  t->touchedCount = 4;
  apply_two_opt(t, a, c, 1, delta);
  return 1;
}

/* ── the search ── */
enum { PH_ANNEAL = 0, PH_DESCEND, PH_DONE };
#define COLD 0.01

typedef struct {
  Tour *tour;
  int phase;
  long long trials;
  double temperature;
  int moves; /* MoveSet */
  double temp0, sweeps;
  Rng rng;
  int *queue;
  uint8_t *queued;
  int head, size;
  IntList pairs;
  int clean;
  int crossings;
} Search;

static void s_fill_queue(Search *s) {
  int n = s->tour->n;
  for (int i = 0; i < n; i++) s->queue[i] = i;
  for (int i = n - 1; i > 0; i--) {
    int j = (int)floor(rng_next(&s->rng) * (i + 1));
    int t = s->queue[i];
    s->queue[i] = s->queue[j];
    s->queue[j] = t;
  }
  memset(s->queued, 1, (size_t)n);
  s->head = 0;
  s->size = n;
}

static Search *search_new(Tour *tour, int moves, double temperature, double sweeps, Rng rng) {
  Search *s = calloc(1, sizeof(Search));
  s->tour = tour;
  s->moves = moves;
  s->temp0 = temperature;
  s->sweeps = sweeps;
  s->rng = rng;
  s->crossings = -1;
  int n = tour->n;
  s->queue = calloc((size_t)(n > 1 ? n : 1), sizeof(int));
  s->queued = calloc((size_t)(n > 1 ? n : 1), 1);
  int anneals = temperature > 0 && sweeps > 0 && n >= 4;
  s->temperature = anneals ? temperature : 0;
  s->phase = anneals ? PH_ANNEAL : PH_DESCEND;
  if (!anneals) s_fill_queue(s);
  return s;
}

static void search_free(Search *s) {
  if (!s) return;
  free(s->queue);
  free(s->queued);
  free(s->pairs.v);
  free(s);
}

static void s_push(Search *s, int c) {
  if (s->queued[c]) return;
  s->queued[c] = 1;
  int n = s->tour->n > 1 ? s->tour->n : 1;
  int at = s->head + s->size;
  if (at >= n) at -= n;
  s->queue[at] = c;
  s->size++;
}

static void s_push_touched(Search *s) {
  for (int i = 0; i < s->tour->touchedCount; i++) s_push(s, s->tour->touched[i]);
}

static double search_step(Search *s, double budget) {
  Tour *tour = s->tour;
  double spent = 0;
  int qn = tour->n > 1 ? tour->n : 1;
  while (spent < budget && s->phase != PH_DONE) {
    if (s->phase == PH_ANNEAL) {
      long long total = (long long)ceil(tour->n * s->sweeps);
      long long block = (long long)fmax(1, ceil(tour->n / 8.0));
      long long blockStart = s->trials - (s->trials % block);
      double slice = fmax(1, fmin(fmin(budget - spent, (double)(total - s->trials)), (double)(blockStart + block - s->trials)));
      s->temperature = s->temp0 * pow(COLD, (double)blockStart / (double)total);
      tour_anneal(tour, (long long)slice, s->temperature, &s->rng, s->moves);
      s->trials += (long long)slice;
      spent += slice;
      if (s->trials >= total) {
        s->temperature = 0;
        s->phase = PH_DESCEND;
        s_fill_queue(s);
      }
      continue;
    }
    if (s->size > 0) {
      int a = s->queue[s->head];
      if (++s->head == qn) s->head = 0;
      s->size--;
      s->queued[a] = 0;
      spent += tour->near.k > 1 ? tour->near.k : 1;
      if (tour_improve(tour, a, s->moves)) {
        s->clean = 0;
        s_push_touched(s);
        s_push(s, a);
      }
      continue;
    }
    if (!s->clean) {
      s->clean = 1;
      s_fill_queue(s);
      continue;
    }
    s->pairs.len = 0;
    s->crossings = tour_crossings(tour, &s->pairs);
    spent += tour->n;
    if (s->crossings == 0) {
      s->phase = PH_DONE;
      break;
    }
    for (int i = 0; i < s->pairs.len; i += 2) {
      if (tour_uncross(tour, s->pairs.v[i], s->pairs.v[i + 1])) {
        s->clean = 0;
        s_push_touched(s);
      }
    }
  }
  return spent;
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
#define NEIGHBOURS 8
#define WORK_CAP 16000.0
#define WORK_START 0.002
#define WORK_DOUBLING 5.0
#define UNPICK_SPREAD 9.0
#define UNPICK_FLIGHT 5.0

#define GHOSTS 12000
#define GHOST_LEVELS 8
#define TONES 24
#define ALPHAS 10
#define ALPHA_MIN 0.03
#define NWIDTHS 3
static const double WIDTHS[NWIDTHS] = {1.28, 1, 0.78};
#define KEYS (TONES * ALPHAS * NWIDTHS)
#define TAUT 4.5
#define SLACK_POWER 1.25
#define INK_LENGTH 0.95
#define INK_POWER 1.6
#define LIGHTS 2
#define LAP 170.0
#define LIGHT_LENGTH 0.006
#define DYE_PERIOD 240.0
#define DRIFT_X 211.0
#define DRIFT_Y 263.0
#define FIT 0.95
#define GRAIN_SIZE 128

enum { STG_SEARCH = 0, STG_REST, STG_UNPICK };

static const ParamDef PARAMS[] = {
    {"subject", P_STR, 0, "sequence"}, {"cities", P_NUM, 10000},   {"contrast", P_NUM, 1.5},
    {"start", P_STR, 0, "random"},     {"moves", P_STR, 0, "both"}, {"temperature", P_NUM, 0.5},
    {"cooling", P_NUM, 1200},          {"tempo", P_NUM, 1},         {"rest", P_NUM, 30},
    {"memory", P_NUM, 14},             {"weight", P_NUM, 1},        {"curve", P_NUM, 0.6},
    {"color", P_STR, 0, "density"},    {"palette", P_STR, 0, "rose"},
};

static const RefDef REFS[] = {
    {271828, ""},
    {100003, ""},
    {314159, "moves=two temperature=0 subject=orb palette=silver"},
    {161803, "subject=shell palette=gilt"},
    {141421, "start=nearest subject=dunes palette=glacier"},
    {173205, "palette=ink subject=bloom curve=0 cities=8000 color=thread"},
};

typedef struct {
  int active;
  int cycle, subject;
  Scene scene;
  Rng rng;
  Stippler st;
} Pending;

typedef struct State {
  const ArtCtx *ctx;
  C2D *g, *grainTile;
  C2DPaint grain;

  /* the simulation */
  int cycle, stage;
  double clock, time, owed;
  Scene scene;
  int subject;
  Tour *tour;
  Search *search;
  Pending pending;
  float *fromX, *fromY;
  int nfrom;
  float ghostXY[GHOSTS * 4];
  double ghostTime[GHOSTS];
  int ghostHead;
  double dye;
  double lightAt[LIGHTS], lightSpeed[LIGHTS];
  double driftPhaseX, driftPhaseY;

  /* scratch for drawing */
  float *px, *py, *edgeLength;
  int *edgeNext;
  int nscratch;
  int head[KEYS];
  int ghostBucket[GHOSTS];
  int ghostCount[GHOST_LEVELS];

  /* colour */
  const Palette *pal;
  C2DColor bg, line[TONES], ghostColour, glowColour, lightColour;
} State;

static C2DColor css3(const float c[3]) {
  return c2d_rgba8((int)jround(c[0] * 255), (int)jround(c[1] * 255), (int)jround(c[2] * 255), 1);
}
static void mix3(const float a[3], const float b[3], double t, float out[3]) {
  for (int i = 0; i < 3; i++) out[i] = (float)(a[i] + (b[i] - a[i]) * t);
}

static void remember(State *s, int a, int b) {
  const double *x = s->tour->x, *y = s->tour->y;
  int at = s->ghostHead * 4;
  s->ghostXY[at] = (float)x[a];
  s->ghostXY[at + 1] = (float)y[a];
  s->ghostXY[at + 2] = (float)x[b];
  s->ghostXY[at + 3] = (float)y[b];
  s->ghostTime[s->ghostHead] = s->time;
  s->ghostHead = s->ghostHead + 1 == GHOSTS ? 0 : s->ghostHead + 1;
}

static double aspect_of(const ArtCtx *ctx) { return (double)ctx->w / ctx->h; }

/* Begin the `cycle`-th drawing: its subject, its sheet, and the cities set down but not yet evened out. */
static void prepare(State *s, int cycle, Pending *p) {
  const Params *pr = &s->ctx->params;
  uint32_t seed = ss_hash32(s->ctx->seed ^ ((uint32_t)(cycle + 1) * 0x85ebca6bu));
  p->active = 1;
  p->cycle = cycle;
  p->subject = subject_of(P_str(pr, "subject"), s->ctx->seed, cycle);
  make_scene(&p->scene, p->subject, seed, aspect_of(s->ctx));
  rng_init(&p->rng, ss_hash32(seed ^ 0x51ed270bu));
  stippler_init(&p->st, &p->scene, jround(P_num(pr, "cities")), P_num(pr, "contrast"), &p->rng);
}

static void pending_drop(Pending *p) {
  if (!p->active) return;
  stippler_free(&p->st, 1);
  p->active = 0;
}

/* Finish a prepared drawing and make it the current one: the starting tour and the search. */
static void begin(State *s, Pending *p) {
  const Params *pr = &s->ctx->params;
  while (!stippler_step(&p->st)) {
  }
  /* The stippler's rng and scene live in the Pending; copy what outlives it. */
  s->scene = p->scene;
  p->st.scene = &s->scene;
  int n = p->st.n;
  double *x = p->st.x, *y = p->st.y;
  int kind = P_is(pr, "start", "nearest") ? START_NEAREST : P_is(pr, "start", "curve") ? START_CURVE : START_RANDOM;
  int *order = starting_tour(kind, x, y, n, &p->rng);
  stippler_free(&p->st, 0);
  p->st.x = p->st.y = NULL;
  Tour *tour = tour_new(x, y, order, n, NEIGHBOURS);
  tour->owner = s;
  int set = P_is(pr, "moves", "two") ? TWO_OPT : P_is(pr, "moves", "or") ? OR_OPT : (TWO_OPT | OR_OPT);
  double spacing = sqrt((s->scene.width * s->scene.height) / fmax(1, tour->n));
  s->cycle = p->cycle;
  s->subject = p->subject;
  search_free(s->search);
  tour_free(s->tour);
  s->tour = tour;
  Rng fork = rng_fork_str(&p->rng, "search");
  s->search = search_new(tour, set, P_num(pr, "temperature") * spacing, P_num(pr, "cooling"), fork);
  p->active = 0;
}

static void reset(State *s) {
  Rng rng;
  rng_init(&rng, s->ctx->seed);
  s->dye = rng_next(&rng);
  for (int l = 0; l < LIGHTS; l++) {
    s->lightAt[l] = rng_next(&rng);
    double sp = rng_range(&rng, 0.7, 1.4);
    s->lightSpeed[l] = sp * (rng_next(&rng) < 0.34 ? -1 : 1);
  }
  s->driftPhaseX = rng_range(&rng, 0, TAU_);
  s->driftPhaseY = rng_range(&rng, 0, TAU_);
  s->cycle = 0;
  s->stage = STG_SEARCH;
  s->clock = 0;
  s->time = 0;
  s->owed = 0;
  for (int i = 0; i < GHOSTS; i++) s->ghostTime[i] = -1e9;
  s->ghostHead = 0;
  pending_drop(&s->pending);
  Pending first;
  memset(&first, 0, sizeof first);
  prepare(s, 0, &first);
  begin(s, &first);
  free(s->fromX);
  free(s->fromY);
  s->nfrom = s->tour->n;
  s->fromX = calloc((size_t)(s->nfrom > 0 ? s->nfrom : 1), sizeof(float));
  s->fromY = calloc((size_t)(s->nfrom > 0 ? s->nfrom : 1), sizeof(float));
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  const Params *p = &s->ctx->params;
  double dt = f->dt;
  double tempo = P_num(p, "tempo");
  s->time += dt;
  s->dye = frac(s->dye + dt / DYE_PERIOD);
  for (int l = 0; l < LIGHTS; l++) s->lightAt[l] = frac(s->lightAt[l] + (s->lightSpeed[l] * dt) / LAP);

  if (s->stage == STG_SEARCH) {
    s->clock += dt * tempo;
    double rate = fmin(WORK_CAP, WORK_START * s->tour->n * pow(2, s->clock / WORK_DOUBLING));
    s->owed += rate * dt * 60;
    double whole = floor(s->owed);
    if (whole > 0) s->owed -= search_step(s->search, whole);
    if (s->search->phase == PH_DONE) {
      s->stage = STG_REST;
      s->clock = 0;
      s->owed = 0;
    }
  } else if (s->stage == STG_REST) {
    s->clock += dt;
    /* The next drawing is made ready a little at a time while this one rests. */
    if (!s->pending.active) prepare(s, s->cycle + 1, &s->pending);
    else if (s->pending.st.stage != 3) stippler_step(&s->pending.st);
    if (s->clock >= P_num(p, "rest")) {
      /* The line as it lies now is where every stitch sets out from. */
      const Tour *old = s->tour;
      int n = old->n < s->nfrom ? old->n : s->nfrom;
      for (int i = 0; i < n; i++) {
        s->fromX[i] = (float)old->x[old->order[i]];
        s->fromY[i] = (float)old->y[old->order[i]];
      }
      begin(s, &s->pending);
      s->stage = STG_UNPICK;
      s->clock = 0;
    }
  } else {
    s->clock += dt * tempo;
    if (s->clock >= UNPICK_SPREAD + UNPICK_FLIGHT) {
      s->stage = STG_SEARCH;
      s->clock = 0;
      s->owed = 0;
    }
  }
}

/* ─────────────────────────────── drawing ──────────────────────────────── */

/*
 * Add the edges of one bucket (a list in rising order) to the current path.
 * `tol` > 0 (device pixels) flattens the spans here, more coarsely than c2d's
 * own 0.2 px: used for the faint taut thread of a tangle, ten thousand long
 * curves at a few percent opacity, where it halves the cost of a frame and
 * the difference cannot be seen.
 */
static void trace(State *s, int first, int n, double tension, double tol) {
  C2D *g = s->g;
  const float *px = s->px, *py = s->py, *edgeLength = s->edgeLength;
  const int *edgeNext = s->edgeNext;
  double dpr = s->ctx->dpr;
  int previous = -2;
  for (int i = first; i >= 0; i = edgeNext[i]) {
    int j = i + 1 == n ? 0 : i + 1;
    if (i != previous + 1) c2d_move_to(g, px[i], py[i]);
    previous = i;
    if (tension <= 0) {
      c2d_line_to(g, px[j], py[j]);
      continue;
    }
    /* A Catmull–Rom span, its handles never longer than a third of the edge. */
    int h = i == 0 ? n - 1 : i - 1;
    int k = j + 1 == n ? 0 : j + 1;
    double len = edgeLength[i];
    double a = (tension * len) / (3 * (edgeLength[h] + len) + 1e-6);
    double b = (tension * len) / (3 * (len + edgeLength[j]) + 1e-6);
    double x0 = px[i], y0 = py[i], x3 = px[j], y3 = py[j];
    double x1 = px[i] + ((double)px[j] - px[h]) * a, y1 = py[i] + ((double)py[j] - py[h]) * a;
    double x2 = px[j] - ((double)px[k] - px[i]) * b, y2 = py[j] - ((double)py[k] - py[i]) * b;
    if (tol <= 0) {
      c2d_bezier_curve_to(g, x1, y1, x2, y2, x3, y3);
      continue;
    }
    double ax = x0 - 2 * x1 + x2, ay = y0 - 2 * y1 + y2;
    double bx = x1 - 2 * x2 + x3, by = y1 - 2 * y2 + y3;
    double L = fmax(sqrt(ax * ax + ay * ay), sqrt(bx * bx + by * by)) * dpr;
    int m = (int)ceil(sqrt(0.75 * L / tol));
    if (m < 1) m = 1;
    if (m > 256) m = 256;
    for (int q = 1; q <= m; q++) {
      double t = (double)q / m, u = 1 - t;
      double w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
      c2d_line_to(g, w0 * x0 + w1 * x1 + w2 * x2 + w3 * x3, w0 * y0 + w1 * y1 + w2 * y2 + w3 * y3);
    }
  }
}

/* Flattening tolerance for a bucket of the given opacity level (0: c2d's own). */
static double level_tolerance(int level) { return level < 2 ? 0 : fmin(1.0, 0.2 * (1 + 0.5 * level)); }

/* Edges the search took out, fading with age and as newer ones crowd them out of the ring. */
static void draw_ghosts(State *s, double now, double ox, double oy, double scale, double spacing, double lineWidth) {
  double memory = P_num(&s->ctx->params, "memory");
  if (memory <= 0) return;
  C2D *g = s->g;
  const float *ghostXY = s->ghostXY;
  int *ghostBucket = s->ghostBucket, *ghostCount = s->ghostCount;
  memset(ghostCount, 0, sizeof(int) * GHOST_LEVELS);
  int any = 0;
  for (int rank = 0; rank < GHOSTS; rank++) {
    int gi = s->ghostHead - 1 - rank;
    if (gi < 0) gi += GHOSTS;
    double age = now - s->ghostTime[gi];
    if (age >= memory) {
      /* The ring is in order of time: everything behind this one is older still. */
      for (int r = rank; r < GHOSTS; r++) {
        int o = s->ghostHead - 1 - r;
        if (o < 0) o += GHOSTS;
        ghostBucket[o] = -1;
      }
      break;
    }
    int at = gi * 4;
    double dx = (double)ghostXY[at + 2] - ghostXY[at];
    double dy = (double)ghostXY[at + 3] - ghostXY[at + 1];
    double q = (scale * sqrt(dx * dx + dy * dy)) / spacing;
    double young = 1 - age / memory;
    double room = 1 - (double)rank / GHOSTS;
    double a = young * sqrt(young) * room * room;
    if (q > TAUT) a *= pow(TAUT / q, SLACK_POWER);
    int level = (int)fmin(GHOST_LEVELS - 1, floor(a * GHOST_LEVELS));
    if (a < 0.02) {
      ghostBucket[gi] = -1;
      continue;
    }
    ghostBucket[gi] = level;
    ghostCount[level]++;
    any = 1;
  }
  if (!any) return;
  c2d_stroke_color(g, s->ghostColour);
  c2d_line_width(g, lineWidth);
  c2d_line_cap(g, C2D_BUTT);
  for (int level = 0; level < GHOST_LEVELS; level++) {
    if (ghostCount[level] == 0) continue;
    c2d_global_alpha(g, (0.62 * (level + 0.5)) / GHOST_LEVELS);
    c2d_begin_path(g);
    for (int gi = 0; gi < GHOSTS; gi++) {
      if (ghostBucket[gi] != level) continue;
      int at = gi * 4;
      c2d_move_to(g, ox + scale * ghostXY[at], oy + scale * ghostXY[at + 1]);
      c2d_line_to(g, ox + scale * ghostXY[at + 2], oy + scale * ghostXY[at + 3]);
    }
    c2d_stroke(g);
  }
  c2d_global_alpha(g, 1);
}

static void draw_lights(State *s, double sub, int n, double spacing, double lineWidth, double tension) {
  C2D *g = s->g;
  const float *px = s->px, *py = s->py, *edgeLength = s->edgeLength;
  int dark = s->pal->dark;
  c2d_composite(g, dark ? C2D_LIGHTER : C2D_SOURCE_OVER);
  c2d_stroke_color(g, s->lightColour);
  c2d_line_cap(g, C2D_ROUND);
  double taut = TAUT * spacing;
  for (int l = 0; l < LIGHTS; l++) {
    int forward = s->lightSpeed[l] >= 0;
    double at = frac(s->lightAt[l] + (s->lightSpeed[l] * sub) / LAP);
    for (int layer = 0; layer < 3; layer++) {
      int length = (int)fmax(2, jround(LIGHT_LENGTH * n * (1 - layer * 0.3)));
      int i = (int)floor(at * n) % n;
      c2d_global_alpha(g, dark ? 0.16 + 0.1 * layer : 0.3);
      c2d_line_width(g, lineWidth * (dark ? 2.2 - 0.45 * layer : 1.5 + 0.3 * layer));
      c2d_begin_path(g);
      int pen = 0;
      for (int st = 0; st < length; st++) {
        /* Walk back from the head of the light along the line. */
        int e = forward ? (i == 0 ? n - 1 : i - 1) : i;
        int j = e + 1 == n ? 0 : e + 1;
        if (edgeLength[e] > taut) {
          pen = 0;
        } else {
          int from = forward ? j : e;
          int to = forward ? e : j;
          if (!pen) c2d_move_to(g, px[from], py[from]);
          pen = 1;
          if (tension <= 0) {
            c2d_line_to(g, px[to], py[to]);
          } else {
            int h = e == 0 ? n - 1 : e - 1;
            int k = j + 1 == n ? 0 : j + 1;
            double len = edgeLength[e];
            double a = (tension * len) / (3 * (edgeLength[h] + len) + 1e-6);
            double b = (tension * len) / (3 * (len + edgeLength[j]) + 1e-6);
            double c1x = px[e] + ((double)px[j] - px[h]) * a;
            double c1y = py[e] + ((double)py[j] - py[h]) * a;
            double c2x = px[j] - ((double)px[k] - px[e]) * b;
            double c2y = py[j] - ((double)py[k] - py[e]) * b;
            if (forward) c2d_bezier_curve_to(g, c2x, c2y, c1x, c1y, px[to], py[to]);
            else c2d_bezier_curve_to(g, c1x, c1y, c2x, c2y, px[to], py[to]);
          }
        }
        i = forward ? (i == 0 ? n - 1 : i - 1) : i + 1 == n ? 0 : i + 1;
      }
      c2d_stroke(g);
    }
  }
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_global_alpha(g, 1);
}

static void draw_grain(State *s) {
  if (s->ctx->quality == Q_LOW) return;
  C2D *g = s->g;
  c2d_save(g);
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_fill_paint(g, &s->grain);
  c2d_fill_rect(g, 0, 0, s->ctx->w, s->ctx->h);
  c2d_restore(g);
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  C2D *g = s->g;
  const Tour *tour = s->tour;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int n = tour->n;
  double sub = f->alpha * f->dt;
  double now = s->time + sub;
  int dark = s->pal->dark;

  /* ground */
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_line_dash(g, NULL, 0);
  c2d_fill_color(g, s->bg);
  c2d_fill_rect(g, 0, 0, width, height);
  if (n < 3) {
    c2d_present(g);
    return;
  }

  /* sheet → screen */
  double scale = FIT * fmin(width / s->scene.width, height / s->scene.height);
  double reach = 0.006 * fmin(width, height);
  double ox = width / 2 + reach * sin((TAU_ * now) / DRIFT_X + s->driftPhaseX);
  double oy = height / 2 + reach * sin((TAU_ * now) / DRIFT_Y + s->driftPhaseY);
  double spacing = scale * sqrt((s->scene.width * s->scene.height) / n);
  double lineWidth = P_num(p, "weight") * fmin(3, fmax(0.7, 0.125 * spacing));

  if (s->nscratch != n) {
    free(s->px);
    free(s->py);
    free(s->edgeLength);
    free(s->edgeNext);
    s->px = malloc(sizeof(float) * (size_t)n);
    s->py = malloc(sizeof(float) * (size_t)n);
    s->edgeLength = malloc(sizeof(float) * (size_t)n);
    s->edgeNext = malloc(sizeof(int) * (size_t)n);
    s->nscratch = n;
  }
  float *px = s->px, *py = s->py, *edgeLength = s->edgeLength;
  int *edgeNext = s->edgeNext, *head = s->head;
  const double *x = tour->x, *y = tour->y;
  const int *order = tour->order;
  if (s->stage == STG_UNPICK) {
    double t = s->clock + sub * P_num(p, "tempo");
    double half = n / 2.0;
    for (int i = 0; i < n; i++) {
      int c = order[i];
      double delay = (UNPICK_SPREAD * (i < n - i ? i : n - i)) / half;
      double fl = smoother((t - delay) / UNPICK_FLIGHT);
      double fx = i < s->nfrom ? s->fromX[i] : 0, fy = i < s->nfrom ? s->fromY[i] : 0;
      px[i] = (float)(ox + scale * (fx + (x[c] - fx) * fl));
      py[i] = (float)(oy + scale * (fy + (y[c] - fy) * fl));
    }
  } else {
    for (int i = 0; i < n; i++) {
      int c = order[i];
      px[i] = (float)(ox + scale * x[c]);
      py[i] = (float)(oy + scale * y[c]);
    }
  }

  /* what was given up */
  draw_ghosts(s, now, ox, oy, scale, spacing, lineWidth);

  /* the line: every edge into a bucket of tone and opacity */
  int byThread = P_is(p, "color", "thread");
  double dye = frac(s->dye + sub / DYE_PERIOD);
  double logMin = log(ALPHA_MIN);
  double drawn = 0;
  for (int i = 0; i < n; i++) {
    int j = i + 1 == n ? 0 : i + 1;
    double dx = (double)px[j] - px[i], dy = (double)py[j] - py[i];
    edgeLength[i] = (float)sqrt(dx * dx + dy * dy);
    drawn += edgeLength[i];
  }
  /* While the whole line is many times longer than a tour, its long edges are
   * drawn thin as stretched thread; as it shortens, they come up to full ink. */
  double ink = pow(fmin(1, (INK_LENGTH * n * spacing) / drawn), INK_POWER);
  int inkLevel = ink >= 1 ? 0 : (int)fmin(ALPHAS - 1, jround(((ALPHAS - 1) * log(ink)) / logMin));
  for (int i = n - 1; i >= 0; i--) {
    double q = edgeLength[i] / spacing;
    int level = 0;
    if (q > TAUT && inkLevel > 0) {
      level = (int)jround(((ALPHAS - 1) * (SLACK_POWER * log(TAUT / q))) / logMin);
      if (level > inkLevel) level = inkLevel;
    }
    double tone;
    if (byThread) {
      double wave = 1 - fabs(2 * frac((2.0 * i) / n + dye) - 1);
      tone = 0.12 + 0.88 * wave;
    } else {
      /* Close-set cities are the lights of the drawing. */
      tone = 1 - clamp01((q - 0.5) / 1.7);
    }
    int pressure = q < 0.72 ? 0 : q < 1.5 ? 1 : 2;
    int key = (pressure * ALPHAS + level) * TONES + (int)jround(clamp01(tone) * (TONES - 1));
    edgeNext[i] = head[key];
    head[key] = i;
  }

  double tension = P_num(p, "curve");
  c2d_line_join(g, C2D_ROUND_JOIN);
  c2d_line_cap(g, lineWidth * dpr < 2.5 ? C2D_BUTT : C2D_ROUND);

  /* a soft light around the settled line (dark grounds) */
  if (dark && ctx->quality != Q_LOW) {
    c2d_composite(g, C2D_LIGHTER);
    c2d_stroke_color(g, s->glowColour);
    c2d_global_alpha(g, 0.1);
    c2d_line_width(g, lineWidth * 3.8);
    c2d_begin_path(g);
    for (int pressure = 0; pressure < NWIDTHS; pressure++)
      for (int tone = 0; tone < TONES; tone++) trace(s, head[pressure * ALPHAS * TONES + tone], n, tension, 0);
    c2d_stroke(g);
    c2d_composite(g, C2D_SOURCE_OVER);
  }

  for (int level = ALPHAS - 1; level >= 0; level--) {
    c2d_global_alpha(g, pow(ALPHA_MIN, (double)level / (ALPHAS - 1)));
    for (int pressure = NWIDTHS - 1; pressure >= 0; pressure--) {
      c2d_line_width(g, lineWidth * WIDTHS[pressure]);
      for (int tone = 0; tone < TONES; tone++) {
        int key = (pressure * ALPHAS + level) * TONES + tone;
        if (head[key] < 0) continue;
        c2d_stroke_color(g, s->line[tone]);
        c2d_begin_path(g);
        trace(s, head[key], n, tension, level_tolerance(level));
        c2d_stroke(g);
        head[key] = -1;
      }
    }
  }
  c2d_global_alpha(g, 1);

  /* lights that run the whole line, to show that it is one */
  draw_lights(s, sub, n, spacing, lineWidth, tension);

  draw_grain(s);
  c2d_present(g);
}

/* ────────────────────────────── resources ─────────────────────────────── */
static void apply_palette(State *s) {
  const Palette *pal = ss_palette(P_str(&s->ctx->params, "palette"));
  s->pal = pal;
  const char *const *stops = pal->stops;
  int ns = pal->nstops;
  float ground[3], white[3] = {1, 1, 1}, tmp[3], quiet[3];
  ss_hex(pal->background, ground);
  s->bg = css3(ground);
  for (int tone = 0; tone < TONES; tone++) {
    double t = (double)tone / (TONES - 1);
    /* On a dark ground the line never sinks to the darkest tone; on paper it never pales away. */
    ss_sample_ramp(stops, ns, pal->dark ? 0.3 + 0.58 * t : 0.3 + 0.7 * t, tmp);
    s->line[tone] = css3(tmp);
  }
  ss_sample_ramp(stops, ns, pal->dark ? 0.1 : 0.0, quiet);
  mix3(quiet, ground, pal->dark ? 0.1 : 0.35, tmp);
  s->ghostColour = css3(tmp);
  ss_sample_ramp(stops, ns, 0.45, tmp);
  s->glowColour = css3(tmp);
  if (pal->dark) {
    float c[3];
    ss_sample_ramp(stops, ns, 0.8, c);
    mix3(c, white, 0.2, tmp);
  } else {
    ss_hex(stops[ns - 1], tmp);
  }
  s->lightColour = css3(tmp);
}

static void build_grain(State *s) {
  static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
  /* A fixed pattern, not the seed's: it lies below the visible threshold. */
  uint32_t h = 0x9e3779b9u;
  for (int i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12)) * 0x297a2d39u;
    h ^= h >> 15;
    uint8_t v = (h & 1) ? 255 : 0;
    data[i * 4] = v;
    data[i * 4 + 1] = v;
    data[i * 4 + 2] = v;
    data[i * 4 + 3] = 3;
    h = h + 0x9e3779b9u;
  }
  s->grainTile = c2d_new(GRAIN_SIZE, GRAIN_SIZE);
  c2d_put_image_data(s->grainTile, data, GRAIN_SIZE, GRAIN_SIZE, 0, 0);
  s->grain = c2d_pattern(s->grainTile);
}

static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  for (int k = 0; k < KEYS; k++) s->head[k] = -1;
  apply_palette(s);
  build_grain(s);
  reset(s);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
}

static void destroy(void *sp) {
  State *s = sp;
  c2d_free(s->grainTile);
  c2d_free(s->g);
  search_free(s->search);
  tour_free(s->tour);
  pending_drop(&s->pending);
  free(s->fromX);
  free(s->fromY);
  free(s->px);
  free(s->py);
  free(s->edgeLength);
  free(s->edgeNext);
}

const ArtDesc ART = {
    .id = "027",
    .slug = "the-round-trip",
    .title = "The Round Trip",
    .title_ko = "한 바퀴",
    .statement =
        "A traveller has a list of towns and wants to visit each once and come home by the shortest way. Nobody "
        "knows a method that is sure to find that way without, in effect, trying a number of routes that grows "
        "faster than any power of the number of towns; for the ten thousand points here there are more round "
        "trips than could ever be written down. So the line does not look for the answer. It looks at two of its "
        "own strands and asks whether it would be shorter if they were joined the other way, and it asks this "
        "twelve million times. Wherever two strands cross, the answer is always yes — which is why a line "
        "improved in this way ends up crossing itself nowhere, a single closed curve with an inside and an "
        "outside. The picture was never drawn. The points were put where a rose, a shell, a lit globe are light, "
        "and a short line through crowded points has to be a dense one. What the hand gave up stays for a while "
        "as a darker mark beside the line; and when the curve has rested it is unpicked from one point, stitch "
        "by stitch, into the tangle the next drawing starts from.",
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
