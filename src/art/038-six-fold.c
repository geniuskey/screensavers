/*
 * 038 Six-Fold — port of gallery/src/artworks/038-six-fold.
 * Gravner–Griffeath snow crystal lattice map on the CPU (one twelfth of the
 * torus, unfolded for drawing); a single fragment shader presents it.
 */
#include "../core/ss.h"
#include "gen/038-six-fold.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <stdlib.h>
#include <string.h>

#define BUDGET 16
#define LEAVE 7.0
#define FIT 0.86
#define FILL 0.62
#define HEAD_START 0.12
#define THICK 4.0

#define STATEMENT \
    "In January 1885 Wilson Bentley put a snow crystal under a microscope with a camera " \
    "behind it and, for the first time, kept one. He went on to keep more than five " \
    "thousand, each shown against black and each different. What he photographed is a " \
    "record. A crystal starts as a hexagonal speck and falls for some minutes through air " \
    "whose temperature and humidity keep changing; at every moment its six corners meet " \
    "the same air, so they do the same thing, and the next moment they do something else. " \
    "Here one such record is written while you watch. Nothing draws the six arms: there is " \
    "a rule for how vapour moves and when a cell of ice may join its neighbours, and the " \
    "arms are what the rule leaves. When the air changes the crystal changes its mind, and " \
    "the place where it did so stays in it."

/* ─────────────────────────────── lattice ──────────────────────────────── */

static const int DIRS[6][2] = {{1, 0}, {0, 1}, {-1, 1}, {-1, 0}, {0, -1}, {1, -1}};

static void fold(int *pq, int *pr, int size) {
  int q = *pq, r = *pr;
  for (int guard = 0; guard < 100000; guard++) {
    if (r < 0) {
      q += r;
      r = -r;
    } else if (r > q) {
      int t = q;
      q = r;
      r = t;
    } else if (2 * q + r > size) {
      q = size - q - r;
    } else {
      break;
    }
  }
  *pq = q;
  *pr = r;
}

typedef struct {
  int size, count;
  int *neighbours; /* count × 6 */
  float *radius;
} Lattice;

static int *row_starts(int size) {
  int rows = size / 3;
  int *start = calloc((size_t)rows + 2, sizeof(int));
  for (int r = 0; r <= rows; r++) start[r + 1] = start[r] + (size - r) / 2 - r + 1;
  return start;
}

static void wedge(Lattice *L, int size) {
  int rows = size / 3;
  int *start = row_starts(size);
  L->size = size;
  L->count = start[rows + 1];
  L->neighbours = malloc(sizeof(int) * 6 * (size_t)L->count);
  L->radius = malloc(sizeof(float) * (size_t)L->count);
  for (int r = 0; r <= rows; r++) {
    for (int a = r; 2 * a + r <= size; a++) {
      int i = start[r] + (a - r);
      L->radius[i] = (float)sqrt((double)(a * a + a * r + r * r));
      for (int k = 0; k < 6; k++) {
        int fq = a + DIRS[k][0], fr = r + DIRS[k][1];
        fold(&fq, &fr, size);
        L->neighbours[i * 6 + k] = start[fr] + (fq - fr);
      }
    }
  }
  free(start);
}

static int *unfolding(int size) {
  int *start = row_starts(size);
  int *map = malloc(sizeof(int) * (size_t)size * (size_t)size);
  for (int b = 0; b < size; b++)
    for (int a = 0; a < size; a++) {
      int fq = a, fr = b;
      fold(&fq, &fr, size);
      map[b * size + a] = start[fr] + (fq - fr);
    }
  free(start);
  return map;
}

/* ─────────────────────────────── crystal ──────────────────────────────── */

typedef struct { double beta, alpha, theta, kappa, mu, gamma; } Rule;
typedef struct { double rho, beta, alpha, theta, kappa, mu, gamma; } Conditions;

typedef struct {
  const Lattice *L;
  uint8_t *a, *n, *listed;
  double *b, *c, *d, *next;
  float *span;
  int *boundary, boundary_count;
  int *joining;
  long steps;
  double reach;
} Crystal;

static void crystal_absorb(Crystal *C, int site) {
  const int *nb = C->L->neighbours;
  for (int k = 0; k < 6; k++) {
    int y = nb[site * 6 + k];
    if (C->a[y]) continue;
    int count = 0;
    for (int j = 0; j < 6; j++) count += C->a[nb[y * 6 + j]];
    C->n[y] = (uint8_t)count;
    if (!C->listed[y]) {
      C->listed[y] = 1;
      C->boundary[C->boundary_count++] = y;
    }
  }
}

static void crystal_alloc(Crystal *C, const Lattice *L) {
  size_t n = (size_t)L->count;
  C->L = L;
  C->a = malloc(n);
  C->n = malloc(n);
  C->listed = malloc(n);
  C->b = malloc(n * sizeof(double));
  C->c = malloc(n * sizeof(double));
  C->d = malloc(n * sizeof(double));
  C->next = malloc(n * sizeof(double));
  C->span = malloc(n * sizeof(float));
  C->boundary = malloc(n * sizeof(int));
  C->joining = malloc(n * sizeof(int));
}

static void crystal_free(Crystal *C) {
  free(C->a); free(C->n); free(C->listed);
  free(C->b); free(C->c); free(C->d); free(C->next);
  free(C->span); free(C->boundary); free(C->joining);
  memset(C, 0, sizeof(*C));
}

static void crystal_reset(Crystal *C, double rho) {
  size_t n = (size_t)C->L->count;
  memset(C->a, 0, n);
  memset(C->n, 0, n);
  memset(C->listed, 0, n);
  for (size_t i = 0; i < n; i++) {
    C->b[i] = 0;
    C->c[i] = 0;
    C->d[i] = rho;
    C->next[i] = 0;
    C->span[i] = 0;
  }
  C->boundary_count = 0;
  C->steps = 0;
  C->reach = 0;
  C->a[0] = 1;
  C->c[0] = 1;
  C->d[0] = 0;
  crystal_absorb(C, 0);
}

#define MAX3(s0, s1, s2) ((s0) > (s1) ? ((s0) > (s2) ? (s0) : (s2)) : ((s1) > (s2) ? (s1) : (s2)))

static void crystal_step(Crystal *C, const Rule *rule, double gain) {
  const int *nb = C->L->neighbours;
  int count = C->L->count;
  uint8_t *a = C->a, *n = C->n;
  double *b = C->b, *c = C->c, *d = C->d, *next = C->next;
  double beta = rule->beta, alpha = rule->alpha, theta = rule->theta;
  double kappa = rule->kappa, mu = rule->mu, gamma = rule->gamma;

  /* i. Diffusion. */
  for (int x = 0, e = 0; x < count; x++, e += 6) {
    if (a[x]) {
      next[x] = 0;
      continue;
    }
    double own = d[x], p0, p1, p2;
    if (n[x] == 0) {
      p0 = d[nb[e]] + d[nb[e + 3]];
      p1 = d[nb[e + 1]] + d[nb[e + 4]];
      p2 = d[nb[e + 2]] + d[nb[e + 5]];
    } else {
      int y0 = nb[e], y1 = nb[e + 1], y2 = nb[e + 2], y3 = nb[e + 3], y4 = nb[e + 4], y5 = nb[e + 5];
      p0 = (a[y0] ? own : d[y0]) + (a[y3] ? own : d[y3]);
      p1 = (a[y1] ? own : d[y1]) + (a[y4] ? own : d[y4]);
      p2 = (a[y2] ? own : d[y2]) + (a[y5] ? own : d[y5]);
    }
    double s0 = p0 + p1 + p2;
    double s1 = p0 + p2 + p1;
    double s2 = p1 + p2 + p0;
    double s = MAX3(s0, s1, s2);
    next[x] = ((own + s) / 7) * gain;
  }
  C->d = next;
  C->next = d;
  double *v = next;

  /* ii. Freezing. */
  int *boundary = C->boundary;
  int size = C->boundary_count;
  for (int i = 0; i < size; i++) {
    int x = boundary[i];
    double arriving = v[x];
    b[x] += (1 - kappa) * arriving;
    c[x] += kappa * arriving;
    v[x] = 0;
  }

  /* iii. Attachment. */
  int joined = 0;
  for (int i = 0; i < size; i++) {
    int x = boundary[i];
    int m = n[x];
    int join = 0;
    if (m >= 4) {
      join = 1;
    } else if (m == 3) {
      if (b[x] >= 1) {
        join = 1;
      } else if (b[x] >= alpha) {
        int e = x * 6;
        double p0 = v[nb[e]] + v[nb[e + 3]];
        double p1 = v[nb[e + 1]] + v[nb[e + 4]];
        double p2 = v[nb[e + 2]] + v[nb[e + 5]];
        double s0 = p0 + p1 + p2;
        double s1 = p0 + p2 + p1;
        double s2 = p1 + p2 + p0;
        double s = MAX3(s0, s1, s2);
        join = v[x] + s < theta;
      }
    } else if (b[x] >= beta) {
      join = 1;
    }
    if (join) C->joining[joined++] = x;
  }

  /* iv. Melting. */
  if (joined == 0) {
    for (int i = 0; i < size; i++) {
      int x = boundary[i];
      double melted = mu * b[x], sublimed = gamma * c[x];
      b[x] -= melted;
      c[x] -= sublimed;
      v[x] += melted + sublimed;
    }
  } else {
    int *joining = C->joining;
    for (int i = 0; i < joined; i++) a[joining[i]] = 1;
    int kept = 0;
    for (int i = 0; i < size; i++) {
      int x = boundary[i];
      if (a[x]) continue;
      double melted = mu * b[x], sublimed = gamma * c[x];
      b[x] -= melted;
      c[x] -= sublimed;
      v[x] += melted + sublimed;
      boundary[kept++] = x;
    }
    C->boundary_count = kept;
    const float *radius = C->L->radius;
    double reach = C->reach;
    for (int i = 0; i < joined; i++) {
      int x = joining[i];
      c[x] += b[x];
      b[x] = 0;
      n[x] = 0;
      C->listed[x] = 0;
      C->span[x] = (float)reach;
      if (radius[x] > C->reach) C->reach = radius[x];
    }
    for (int i = 0; i < joined; i++) crystal_absorb(C, joining[i]);
  }
  C->steps++;
}

static void crystal_scale_vapour(Crystal *C, double f) {
  for (int x = 0; x < C->L->count; x++) C->d[x] *= f;
}

/* ───────────────────────────── conditions ─────────────────────────────── */

enum { FERN, DENDRITE, STAR, BRANCHED, STELLAR, BROAD, SECTORED, PLATE, ENDS, RIBBED, NHABITS, CUSTOM };
static const char *HABIT_IDS[NHABITS] = {"fern",     "dendrite", "star",  "branched", "stellar",
                                         "broad",    "sectored", "plate", "ends",     "ribbed"};
static const Conditions HABITS[NHABITS] = {
    {0.635, 1.6, 0.4, 0.025, 0.005, 0.015, 0.0005},
    {0.64, 1.6, 0.21, 0.0205, 0.07, 0.015, 0.00005},
    {0.65, 1.75, 0.2, 0.026, 0.15, 0.015, 0.00001},
    {0.5, 1.3, 0.08, 0.025, 0.003, 0.07, 0.00005},
    {0.45, 1.3, 0.08, 0.025, 0.003, 0.07, 0.00005},
    {0.5, 1.4, 0.1, 0.005, 0.001, 0.07, 0.001},
    {0.8, 2.4, 0.004, 0.001, 0.05, 0.015, 0.0001},
    {0.8, 2.8, 0.004, 0.001, 0.05, 0.015, 0.0001},
    {0.38, 1.06, 0.35, 0.112, 0.001, 0.14, 0.0006},
    {0.37, 1.09, 0.02, 0.09, 0.003, 0.12, 0.000001},
};

enum { STEADY, FALLING, RISING, EBBING, DRAWN };
static const char *WEATHER_IDS[4] = {"steady", "falling", "rising", "ebbing"};
/* What each habit may meet when the weather is drawn, in the original order. */
static const int MEETS_N[NHABITS] = {3, 3, 2, 3, 3, 2, 3, 3, 1, 1};
static const int MEETS_L[NHABITS][3] = {
    {STEADY, FALLING, FALLING}, {STEADY, FALLING, FALLING}, {STEADY, FALLING, 0},
    {STEADY, EBBING, RISING},   {STEADY, RISING, EBBING},   {STEADY, RISING, 0},
    {STEADY, RISING, RISING},   {RISING, RISING, STEADY},   {STEADY, 0, 0},
    {STEADY, 0, 0},
};

static uint32_t mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static double draw(uint32_t seed, int index, int slot) {
  uint32_t h = mix32(mix32(mix32(seed ^ 0x9e3779b9u) + (uint32_t)index * 0x632be5abu) ^
                     ((uint32_t)(slot + 1) * 0x27d4eb2fu));
  return h / 4294967296.0;
}

static int previous_pick(uint32_t seed, int index) {
  int k = (int)floor(draw(seed, 0, 0) * NHABITS);
  for (int i = 1; i <= index; i++) {
    int nx = (int)floor(draw(seed, i, 0) * NHABITS);
    if (nx == k) nx = (nx + 1) % NHABITS;
    k = nx;
  }
  return k;
}

typedef struct { double at, vapour; int has_kappa; double kappa; } Turn;

typedef struct {
  int habit, weather;
  Conditions start;
  double gain, gain_from;
  Turn turns[2];
  int nturns;
} History;

typedef struct {
  int habit;   /* index, or -1 = any, CUSTOM */
  int weather; /* index, or DRAWN */
  Conditions custom;
} HistoryOptions;

static History history_of(uint32_t seed, int index, const HistoryOptions *o) {
  History h;
  memset(&h, 0, sizeof(h));
#define U(slot) draw(seed, index, slot)
  if (o->habit == CUSTOM) {
    h.habit = CUSTOM;
    h.start = o->custom;
  } else if (o->habit < 0) {
    int k = (int)floor(draw(seed, index, 0) * NHABITS);
    if (index > 0 && k == previous_pick(seed, index - 1)) k = (k + 1) % NHABITS;
    h.habit = k;
    h.start = HABITS[k];
    h.start.rho = HABITS[k].rho * (1 + 0.04 * (U(1) - 0.5));
    h.start.beta = fmax(1.02, HABITS[k].beta * (1 + 0.04 * (U(2) - 0.5)));
  } else {
    h.habit = o->habit;
    h.start = HABITS[o->habit];
  }

  if (o->weather == DRAWN) {
    if (h.habit == CUSTOM) {
      static const int CUSTOM_MEETS[3] = {STEADY, FALLING, RISING};
      h.weather = CUSTOM_MEETS[(int)floor(U(3) * 3)];
    } else {
      h.weather = MEETS_L[h.habit][(int)floor(U(3) * MEETS_N[h.habit])];
    }
  } else {
    h.weather = o->weather;
  }

  h.gain = 1;
  h.gain_from = 0;
  if (h.weather == FALLING) {
    double at = 0.3 + 0.25 * U(4);
    Turn first = {at, 0.6 + 0.1 * U(5), 0, 0};
    if (h.habit == STAR) {
      first.has_kappa = 1;
      first.kappa = 0.01;
    }
    h.turns[h.nturns++] = first;
    if (U(6) < 0.4) {
      Turn second = {at + 0.25, 0.75 + 0.1 * U(7), 0, 0};
      h.turns[h.nturns++] = second;
    }
  } else if (h.weather == RISING) {
    h.gain = 1 + 0.00002 + 0.00004 * U(4);
    h.gain_from = U(5) < 0.5 ? 0 : 0.2 + 0.25 * U(6);
  } else if (h.weather == EBBING) {
    h.gain = 1 - 0.00001;
  }
#undef U
  return h;
}

typedef struct {
  Crystal crystal;
  History history;
  double target;
  Rule rule;
  int taken;
} Growth;

static void growth_begin(Growth *g, const Lattice *L, const History *h) {
  g->history = *h;
  g->target = (FILL * L->size) / 2;
  crystal_reset(&g->crystal, h->start.rho);
  Rule r = {h->start.beta, h->start.alpha, h->start.theta, h->start.kappa, h->start.mu, h->start.gamma};
  g->rule = r;
  g->taken = 0;
}

static int growth_done(const Growth *g) { return g->crystal.reach >= g->target; }
static double growth_progress(const Growth *g) { return fmin(1, g->crystal.reach / g->target); }

static int growth_advance(Growth *g, double share, int budget) {
  Crystal *C = &g->crystal;
  const History *h = &g->history;
  double goal = fmin(1, share) * g->target;
  int used = 0;
  while (used < budget && C->reach < goal) {
    while (g->taken < h->nturns && C->reach >= h->turns[g->taken].at * g->target) {
      const Turn *t = &h->turns[g->taken++];
      crystal_scale_vapour(C, t->vapour);
      if (t->has_kappa) g->rule.kappa = t->kappa;
    }
    crystal_step(C, &g->rule, C->reach >= h->gain_from * g->target ? h->gain : 1);
    used++;
  }
  return used;
}

static double planned(double u) {
  double t = fmin(1, fmax(0, u));
  return 0.35 * t + 0.65 * t * t * (3 - 2 * t);
}

static void paint(uint8_t *packed, const Crystal *C, double target, double vapour) {
  int count = C->L->count;
  double per_mass = 255 / THICK, per_span = 255 / target, per_vapour = 255 / vapour;
  for (int x = 0, o = 0; x < count; x++, o += 4) {
    if (C->a[x]) {
      double t = C->c[x] * per_mass;
      double s = C->span[x] * per_span;
      packed[o] = t > 255 ? 255 : (uint8_t)(t + 0.5);
      packed[o + 1] = s > 255 ? 255 : (uint8_t)(s + 0.5);
      packed[o + 2] = 255;
      packed[o + 3] = 0;
    } else {
      double v = C->d[x] * per_vapour;
      packed[o] = 0;
      packed[o + 1] = 0;
      packed[o + 2] = 0;
      packed[o + 3] = v > 255 ? 255 : (uint8_t)(v + 0.5);
    }
  }
}

/* ──────────────────────────────── piece ───────────────────────────────── */

typedef struct { double view, base; } Pose;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut, now_tex, was_tex;
  Lattice lattice;
  int *map;
  uint8_t *packed;
  uint32_t *pixels;
  HistoryOptions options;
  Growth growth;
  int grow, rest, cycle;
  int budget, index, tick;
  long since_turn;
  Pose now, was;
  int has_was;
  long settled;
  long stamp, shown;
  float background[3];
  GLint u_now, u_was, u_lut, u_res, u_size, u_unit, u_nowview, u_wasview, u_wasshift, u_light, u_bg,
      u_growing, u_arrival, u_mist, u_relief, u_frame, u_fine;
} State;

static GLuint make_texture(int size) {
  uint8_t *zero = calloc((size_t)size * (size_t)size, 4);
  GLuint t = ss_texture(size, size, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_REPEAT, zero);
  free(zero);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  return t;
}

static double desired_view(const State *s) {
  return (0.12 * s->growth.target + 0.88 * s->growth.crystal.reach) / FIT;
}

static void begin(State *s, int index) {
  s->index = index;
  s->tick = 0;
  s->settled = 0;
  History h = history_of(s->ctx->seed, index, &s->options);
  growth_begin(&s->growth, &s->lattice, &h);
  s->now.view = desired_view(s);
  s->now.base = draw(s->ctx->seed, index, 20) * SS_TAU;
  s->stamp++;
}

static int lookup(const char *v, const char *const *ids, int n, int fallback) {
  for (int i = 0; i < n; i++)
    if (strcmp(v, ids[i]) == 0) return i;
  return fallback;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_now, "uNow"); U(u_was, "uWas"); U(u_lut, "uLut"); U(u_res, "uResolution"); U(u_size, "uSize");
  U(u_unit, "uUnit"); U(u_nowview, "uNowView"); U(u_wasview, "uWasView"); U(u_wasshift, "uWasShift");
  U(u_light, "uLight"); U(u_bg, "uBackground"); U(u_growing, "uGrowing"); U(u_arrival, "uArrival");
  U(u_mist, "uMist"); U(u_relief, "uRelief"); U(u_frame, "uFrame"); U(u_fine, "uFine");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);

  int size = (int)floor(P_num(p, "cells") + 0.5);
  if (size < 6) size = 6;
  wedge(&s->lattice, size);
  s->map = unfolding(size);
  s->packed = malloc((size_t)s->lattice.count * 4);
  s->pixels = malloc(sizeof(uint32_t) * (size_t)size * (size_t)size);
  s->now_tex = make_texture(size);
  s->was_tex = make_texture(size);
  crystal_alloc(&s->growth.crystal, &s->lattice);

  double ratio = 600.0 / size;
  s->budget = (int)floor(BUDGET * ratio * ratio + 0.5);
  if (s->budget < 4) s->budget = 4;

  const char *habit = P_str(p, "habit");
  s->options.habit = strcmp(habit, "any") == 0      ? -1
                     : strcmp(habit, "custom") == 0 ? CUSTOM
                                                    : lookup(habit, HABIT_IDS, NHABITS, -1);
  s->options.weather = lookup(P_str(p, "weather"), WEATHER_IDS, 4, DRAWN);
  Conditions custom = {P_num(p, "rho"),   P_num(p, "beta"), P_num(p, "alpha"),
                       P_num(p, "theta"), P_num(p, "kappa"), P_num(p, "mu"),
                       HABITS[DENDRITE].gamma};
  s->options.custom = custom;

  double dt = ctx->timestep;
  s->grow = (int)floor(P_num(p, "grow") / dt + 0.5);
  if (s->grow < 60) s->grow = 60;
  s->rest = (int)floor(P_num(p, "rest") / dt + 0.5);
  if (s->rest < 60) s->rest = 60;
  s->cycle = s->grow + s->rest;

  s->has_was = 0;
  s->since_turn = 0;
  s->shown = -1;
  s->stamp = 0;
  begin(s, 0);
  /* The piece opens a little way into its first crystal. */
  s->tick = (int)floor(HEAD_START * s->grow + 0.5);
  growth_advance(&s->growth, planned(HEAD_START), 4000);
  s->now.view = desired_view(s);
}

static void present(State *s) {
  if (s->shown == s->stamp) return;
  Growth *g = &s->growth;
  paint(s->packed, &g->crystal, g->target, g->history.start.rho * 1.25);
  const uint32_t *packed = (const uint32_t *)s->packed;
  int size = s->lattice.size;
  for (int i = 0; i < size * size; i++) s->pixels[i] = packed[s->map[i]];
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->now_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, size, size, GL_RGBA, GL_UNSIGNED_BYTE, s->pixels);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->shown = s->stamp;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->tick++;
  s->since_turn++;
  if (s->tick >= s->cycle) {
    /* The finished crystal is kept as it is and a new one is seeded. */
    present(s);
    GLuint t = s->was_tex;
    s->was_tex = s->now_tex;
    s->now_tex = t;
    s->was = s->now;
    s->has_was = 1;
    s->since_turn = 0;
    s->shown = -1;
    begin(s, s->index + 1);
  }
  if (s->tick <= s->grow && !growth_done(&s->growth)) {
    int used = growth_advance(&s->growth, planned((double)s->tick / s->grow), s->budget);
    if (used > 0) s->stamp++;
  } else {
    s->settled++;
  }
  s->now.view += (desired_view(s) - s->now.view) * 0.035;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  present(s);
  int w = c->w, h = c->h;
  double dt = c->timestep;
  double time = f->time + f->alpha * f->dt;
  double turn = ((P_num(p, "turn") * M_PI) / 180) * time;
  double lamp = (time * SS_TAU) / 47;
  double unit = 0.5 * (w < h ? w : h);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->now_tex);
  glUniform1i(s->u_now, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->was_tex);
  glUniform1i(s->u_was, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->u_lut, 2);
  glUniform2f(s->u_res, (float)w, (float)h);
  glUniform1f(s->u_size, (float)s->lattice.size);
  glUniform1f(s->u_unit, (float)unit);
  double a = fmod(s->now.base + turn, SS_TAU);
  glUniform4f(s->u_nowview, (float)s->now.view, (float)cos(a), (float)sin(a),
              (float)growth_progress(&s->growth));
  double since = (s->since_turn + f->alpha) * dt;
  double leaving = fmin(1, since / LEAVE);
  double presence = s->has_was ? (1 - leaving) * (1 - leaving) * (1 + 2 * leaving) : 0;
  double b = fmod(s->was.base + turn, SS_TAU);
  glUniform4f(s->u_wasview, (float)(s->was.view * (1 + 0.25 * leaving)), (float)cos(b), (float)sin(b),
              (float)presence);
  glUniform2f(s->u_wasshift, (float)(0.12 * leaving), (float)(-1.5 * leaving * leaving));
  glUniform2f(s->u_light, (float)cos(fmod(lamp, SS_TAU)), (float)sin(fmod(lamp, SS_TAU)));
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1f(s->u_growing, (float)fmax(0, 1 - (s->settled * dt) / 3));
  double arrived = s->index == 0 ? 1 : fmin(1, ((s->tick + f->alpha) * dt) / 2.5);
  glUniform1f(s->u_arrival, (float)(arrived * arrived * (3 - 2 * arrived)));
  double leaving_soon = fmin(1, fmax(0, (s->cycle - s->tick - f->alpha) * dt) / 2.5);
  glUniform1f(s->u_mist, (float)(P_num(p, "mist") * arrived * leaving_soon));
  glUniform1f(s->u_relief, 1.0f);
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->lut);
  glDeleteTextures(1, &s->now_tex);
  glDeleteTextures(1, &s->was_tex);
  crystal_free(&s->growth.crystal);
  free(s->lattice.neighbours);
  free(s->lattice.radius);
  free(s->map);
  free(s->packed);
  free(s->pixels);
}

const ArtDesc ART = {
    .id = "038",
    .slug = "six-fold",
    .title = "Six-Fold",
    .title_ko = "여섯 갈래",
    .statement = STATEMENT,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the lattice does not depend on the window; the shader reads ctx->w/h */
    .destroy = destroy,
};
