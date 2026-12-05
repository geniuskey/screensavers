/*
 * 011 Filling the Void — port of gallery/src/artworks/011-filling-the-void.
 * Renderer: Canvas 2D (core/c2d). The geometry (hilbert.ts) is a closed-form
 * function of (seed, params, clocks); tables and samples are float32 as in
 * the original.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TAU_ 6.283185307179586
#define TONES 64
#define LIGHTS 16
#define NEUTRAL 5
#define WIDTH_STEPS 16
#define WIDTHS (7 * WIDTH_STEPS + 1)
#define KEYS (WIDTHS * LIGHTS * TONES)
#define SLOT (LIGHTS * TONES)
#define MAX_PULSES 8
#define START 3.2
#define TAPER 0.45
#define MIN_CELL 2.4
#define DYE_PERIOD 150.0
#define PULSE_PERIOD 48.0
#define PULSE_LENGTH (1.0 / 30)
#define DRIFT_X 197.0
#define DRIFT_Y 233.0
#define CORDS 4
#define GRAIN_SIZE 128
#define HOLD_TOP 0.9
#define HOLD_BOTTOM 0.25
#define MIN_LEVEL 4
#define MAX_LEVELS 16

static const ParamDef PARAMS[] = {
    {"curve", P_STR, 0, "hilbert"}, {"orderMin", P_NUM, 2},  {"orderMax", P_NUM, 7},
    {"stagger", P_NUM, 1.5},        {"pace", P_NUM, 10},     {"flow", P_NUM, 1},
    {"pulses", P_NUM, 3},           {"weight", P_NUM, 0.8},  {"color", P_STR, 0, "length"},
    {"dye", P_NUM, 2},              {"sheen", P_NUM, 0.4},   {"palette", P_STR, 0, "ember"},
    {"scale", P_NUM, 0.9},
};

static const RefDef REFS[] = {
    {189100, ""},
    {186223, "palette=gilt weight=1 dye=3"},
    {194302, "palette=cyanotype orderMax=5 dye=0.5 pulses=1"},
    {190023, "curve=moore palette=rose orderMax=6 stagger=2"},
    {110011, "palette=prism stagger=3 orderMin=1 dye=1"},
    {123581, "palette=ink color=heading orderMax=6 weight=1 pulses=0"},
};

/* ──────────────────────────────── hilbert.ts ──────────────────────────── */
static void d2xy(int order, uint32_t d, int *ox, int *oy) {
  int x = 0, y = 0;
  uint32_t s = 1;
  for (int i = 0; i < order; i++, s *= 2) {
    uint32_t q = (d / s / s) % 4;
    if (q == 0) {
      int t = x; x = y; y = t;
    } else if (q == 1) {
      y += (int)s;
    } else if (q == 2) {
      x += (int)s;
      y += (int)s;
    } else {
      int t = x;
      x = 2 * (int)s - 1 - y;
      y = (int)s - 1 - t;
    }
  }
  *ox = x;
  *oy = y;
}

enum { BL = 0, BR = 1, TL = 2, TR = 3 };
typedef struct { int col, row, entry, exit; } Tile;
typedef struct {
  Tile tiles[32];
  int ntiles, closed, cols, rows, shift, squares;
} Layout;

static void strip_layout(Layout *L, int squares) {
  L->ntiles = 0;
  for (int i = 0; i < squares; i++) L->tiles[L->ntiles++] = (Tile){i, 0, BL, BR};
  L->closed = 0;
  L->cols = squares;
  L->rows = 1;
  L->shift = 0;
  L->squares = squares;
}

static void loop_layout(Layout *L, int squares) {
  int n = 2 * squares;
  L->ntiles = 0;
  for (int i = 0; i < n; i++) {
    if (i == 0) L->tiles[L->ntiles++] = (Tile){0, 0, TR, BR};
    else if (i == n - 1) L->tiles[L->ntiles++] = (Tile){i, 0, BL, TL};
    else L->tiles[L->ntiles++] = (Tile){i, 0, BL, BR};
  }
  for (int i = n - 1; i >= 0; i--) {
    if (i == n - 1) L->tiles[L->ntiles++] = (Tile){i, 1, BL, TL};
    else if (i == 0) L->tiles[L->ntiles++] = (Tile){0, 1, TR, BR};
    else L->tiles[L->ntiles++] = (Tile){i, 1, TR, TL};
  }
  L->closed = 1;
  L->cols = n;
  L->rows = 2;
  L->shift = 1;
  L->squares = squares;
}

static void orient(const Tile *tile, int size, int x, int y, int *ox, int *oy) {
  int along = (tile->entry ^ tile->exit) == 1;
  int u = along ? x : y, v = along ? y : x;
  *ox = tile->entry & 1 ? size - 1 - u : u;
  *oy = tile->entry & 2 ? size - 1 - v : v;
}

typedef struct {
  double base, slope, lo, hi;
  int wave;
  double shift, cap;
} Fold;

static double smoothstep_(double x) { return x * x * (3 - 2 * x); }
static double frac_(double x) { return x - floor(x); }
static double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }
static double jround(double x) { return floor(x + 0.5); } /* Math.round */

static double wave_coordinate(const Fold *f, double t) {
  switch (f->wave) {
  case 0: return t;
  case 1: return 1 - t;
  case 2: return fabs(2 * frac_(t + f->shift) - 1);
  default: return 1 - fabs(2 * frac_(t + f->shift) - 1);
  }
}

static double local_order(const Fold *f, double t) {
  double raw = fmin(fmin(f->hi, f->cap), fmax(f->lo, f->base + f->slope * wave_coordinate(f, t)));
  double n = floor(raw);
  return n + smoothstep_(raw - n);
}

static double cycle_length(double lo, double hi, double stagger) {
  return 2 * (hi - lo + stagger) + HOLD_TOP + HOLD_BOTTOM;
}

static void fold_at(double q, double lo, double hi, double stagger, Fold *f) {
  double span = hi - lo + stagger;
  f->lo = lo;
  f->hi = hi;
  if (q < span) { f->base = lo + q; f->slope = -stagger; return; }
  q -= span;
  if (q < HOLD_TOP) { f->base = hi; f->slope = 0; return; }
  q -= HOLD_TOP;
  if (q < span) { f->base = hi - q; f->slope = stagger; return; }
  f->base = lo;
  f->slope = 0;
}

static void wave_for(uint32_t seed, uint32_t cycle, const Layout *L, Fold *f) {
  uint32_t h = ss_hash32(seed ^ ((cycle + 1u) * 0x9e3779b1u));
  uint32_t quarters = 4u * (uint32_t)L->ntiles;
  if (L->closed) {
    f->wave = h & 1 ? 2 : 3;
    f->shift = (double)((h >> 8) % quarters) / quarters;
  } else {
    f->wave = (int)(h & 3);
    f->shift = 0;
  }
}

typedef struct {
  Layout layout;
  int maxOrder, maxLevel, tiles;
  float *vx[MAX_LEVELS], *vy[MAX_LEVELS];
  int vlen[MAX_LEVELS];
  int capacity;
  /* sampling */
  Fold fold;
  float *ox, *oy, *ot, *oorder;
  int count;
} Thread;

static void thread_free(Thread *T) {
  for (int l = 0; l < MAX_LEVELS; l++) {
    free(T->vx[l]);
    free(T->vy[l]);
    T->vx[l] = T->vy[l] = NULL;
  }
  free(T->ox); free(T->oy); free(T->ot); free(T->oorder);
  T->ox = T->oy = T->ot = T->oorder = NULL;
}

static void thread_build(Thread *T, const Layout *L, int maxOrder) {
  thread_free(T);
  T->layout = *L;
  T->maxOrder = maxOrder;
  T->maxLevel = maxOrder - L->shift > 1 ? maxOrder - L->shift : 1;
  if (T->maxLevel > MAX_LEVELS - 1) T->maxLevel = MAX_LEVELS - 1;
  T->tiles = L->ntiles;
  double unit = 1.0 / L->rows;
  for (int level = 0; level <= T->maxLevel; level++) {
    int per = 1 << (2 * level), size = 1 << level;
    int n = T->tiles * per;
    float *x = malloc(sizeof(float) * (size_t)n), *y = malloc(sizeof(float) * (size_t)n);
    for (int d = 0; d < per; d++) {
      int bx, by;
      d2xy(level, (uint32_t)d, &bx, &by);
      for (int m = 0; m < T->tiles; m++) {
        const Tile *tile = &L->tiles[m];
        int cx, cy;
        orient(tile, size, bx, by, &cx, &cy);
        x[m * per + d] = (float)((tile->col + (cx + 0.5) / size) * unit);
        y[m * per + d] = (float)((tile->row + (cy + 0.5) / size) * unit);
      }
    }
    T->vx[level] = x;
    T->vy[level] = y;
    T->vlen[level] = n;
  }
  T->capacity = (int)ceil(5.5 * T->tiles * pow(4, T->maxLevel - 1)) + 2;
  T->ox = malloc(sizeof(float) * (size_t)T->capacity);
  T->oy = malloc(sizeof(float) * (size_t)T->capacity);
  T->ot = malloc(sizeof(float) * (size_t)T->capacity);
  T->oorder = malloc(sizeof(float) * (size_t)T->capacity);
}

static void thread_put(Thread *T, double tau, double uniform) {
  double t = tau / T->tiles;
  double order = uniform >= 0 ? uniform : local_order(&T->fold, t);
  double lambda = fmin(T->maxLevel, fmax(0, order - T->layout.shift));
  int n = (int)fmin(T->maxLevel - 1, floor(lambda));
  double f = lambda - n;
  if (T->count >= T->capacity) return;
  int k = T->count++;
  int closed = T->layout.closed;

  const float *x0 = T->vx[n], *y0 = T->vy[n];
  long len = T->vlen[n];
  double c = tau * pow(4, n) - 0.5;
  double fi = floor(c);
  double g = c - fi;
  long i = (long)fi, j = i + 1;
  if (closed) {
    i = ((i % len) + len) % len;
    j = ((j % len) + len) % len;
  } else {
    i = i < 0 ? 0 : i >= len ? len - 1 : i;
    j = j < 0 ? 0 : j >= len ? len - 1 : j;
  }
  double px = x0[i] + ((double)x0[j] - x0[i]) * g;
  double py = y0[i] + ((double)y0[j] - y0[i]) * g;

  if (f > 0) {
    const float *x1 = T->vx[n + 1], *y1 = T->vy[n + 1];
    len = T->vlen[n + 1];
    c = tau * pow(4, n + 1) - 0.5;
    fi = floor(c);
    g = c - fi;
    i = (long)fi;
    j = i + 1;
    if (closed) {
      i = ((i % len) + len) % len;
      j = ((j % len) + len) % len;
    } else {
      i = i < 0 ? 0 : i >= len ? len - 1 : i;
      j = j < 0 ? 0 : j >= len ? len - 1 : j;
    }
    px += (x1[i] + ((double)x1[j] - x1[i]) * g - px) * f;
    py += (y1[i] + ((double)y1[j] - y1[i]) * g - py) * f;
  }
  T->ox[k] = (float)px;
  T->oy[k] = (float)py;
  T->ot[k] = (float)t;
  T->oorder[k] = (float)order;
}

static void thread_emit(Thread *T, int level, double d) {
  static const int KNOTS[5] = {1, 3, 4, 5, 7};
  double scale = pow(4, level);
  int shift = T->layout.shift;
  double a = local_order(&T->fold, d / scale / T->tiles);
  double b = local_order(&T->fold, (d + 1) / scale / T->tiles);
  int need = (int)ceil(fmax(a, b) - shift - 1e-9);
  int tgt = need > MIN_LEVEL ? need : MIN_LEVEL;
  if (tgt < 1) tgt = 1;
  if (tgt > T->maxLevel) tgt = T->maxLevel;
  if (tgt > level + 1) {
    for (int c = 0; c < 4; c++) thread_emit(T, level + 1, 4 * d + c);
    return;
  }
  double uniform = a == b ? a : -1;
  if (fmod(d, 2) == 0) thread_put(T, d / scale, uniform);
  for (int k = 0; k < 5; k++) thread_put(T, (d + KNOTS[k] / 8.0) / scale, uniform);
}

static int thread_sample(Thread *T, const Fold *fold) {
  T->fold = *fold;
  T->count = 0;
  for (int m = 0; m < T->tiles; m++) thread_emit(T, 0, m);
  if (T->layout.closed && T->count > 0 && T->count < T->capacity) {
    int k = T->count++;
    T->ox[k] = T->ox[0];
    T->oy[k] = T->oy[0];
    T->ot[k] = 1;
    T->oorder[k] = T->oorder[0];
  }
  return T->count;
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
typedef struct { double r, g, b; } RGB;

typedef struct {
  const ArtCtx *ctx;
  /* clocks */
  double q;
  uint32_t cycle;
  double dye;
  double pulsePos[MAX_PULSES];
  /* seed */
  int flipX, flipY, swap;
  double pulseSpeed[MAX_PULSES];
  double driftPhaseX, driftPhaseY;
  /* geometry */
  Thread thread;
  int have_thread;
  char threadKey[64];
  float *sx, *sy;
  int *runStart, *runEnd, *runNext;
  int ncap;
  int head[KEYS], tail[KEYS], used[KEYS];
  float widths[WIDTHS];
  /* colour */
  const Palette *pal;
  C2DColor body[SLOT], mid[CORDS][SLOT], core[CORDS][SLOT];
  C2DColor shadows[CORDS], ply[CORDS];
  C2DColor panel, edge, glow;
  C2D *g, *noise, *cloth;
  C2DPaint grain, weave;
} State;

static RGB mix(RGB a, RGB b, double t) {
  RGB o = {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
  return o;
}
static RGB rgbf(const float *c) { RGB o = {c[0], c[1], c[2]}; return o; }
static int to8(double c) {
  double v = jround(c * 255);
  return v < 0 ? 0 : v > 255 ? 255 : (int)v;
}
static C2DColor css(RGB c, double alpha) { return c2d_rgba8(to8(c.r), to8(c.g), to8(c.b), alpha); }

static void apply_palette(State *s) {
  const Palette *pal = ss_palette(P_str(&s->ctx->params, "palette"));
  s->pal = pal;
  float f[3];
  ss_hex(pal->background, f);
  RGB ground = rgbf(f);
  ss_hex(pal->stops[pal->nstops - 1], f);
  RGB last = rgbf(f);
  RGB white = {1, 1, 1}, black = {0, 0, 0};
  RGB hot = pal->dark ? mix(last, white, 0.25) : last;
  static RGB colours[SLOT];
  for (int light = 0; light < LIGHTS; light++) {
    double v = (light - NEUTRAL) / 10.0;
    for (int tone = 0; tone < TONES; tone++) {
      ss_sample_ramp(pal->stops, pal->nstops, (double)tone / (TONES - 1), f);
      RGB base = rgbf(f);
      RGB colour = v >= 0 ? mix(base, hot, fmin(1, v)) : mix(base, ground, fmin(0.6, -v * 1.1));
      colours[light * TONES + tone] = colour;
      s->body[light * TONES + tone] = css(colour, 1);
    }
  }
  ss_hex(pal->stops[0], f);
  RGB first = rgbf(f);
  RGB cloth = pal->dark ? mix(ground, first, 0.13) : mix(ground, white, 0.42);
  s->panel = css(cloth, 1);
  s->edge = css(mix(ground, first, pal->dark ? 0.3 : 0.35), 1);
  for (int level = 1; level <= CORDS; level++) {
    double a = (double)level / CORDS;
    for (int i = 0; i < SLOT; i++) {
      s->mid[level - 1][i] = css(mix(colours[i], white, (pal->dark ? 0.12 : 0.2) * a), 1);
      s->core[level - 1][i] = css(mix(colours[i], white, (pal->dark ? 0.28 : 0.42) * a), 1);
    }
    s->shadows[level - 1] = css(pal->dark ? mix(cloth, black, 0.8 * a) : mix(cloth, last, 0.26 * a), 1);
    s->ply[level - 1] = pal->dark ? css(ground, 0.34 * a) : css(last, 0.2 * a);
  }
  ss_sample_ramp(pal->stops, pal->nstops, 0.8, f);
  s->glow = css(mix(rgbf(f), white, 0.25), 1);
}

static void build_patterns(State *s) {
  static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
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
  s->noise = c2d_new(GRAIN_SIZE, GRAIN_SIZE);
  c2d_put_image_data(s->noise, data, GRAIN_SIZE, GRAIN_SIZE, 0, 0);
  s->grain = c2d_pattern(s->noise);

  s->cloth = c2d_new(4, 4);
  c2d_fill_css(s->cloth, "rgb(255 255 255 / 0.035)");
  c2d_fill_rect(s->cloth, 0, 0, 2, 2);
  c2d_fill_rect(s->cloth, 2, 2, 2, 2);
  c2d_fill_css(s->cloth, "rgb(0 0 0 / 0.06)");
  c2d_fill_rect(s->cloth, 2, 0, 2, 2);
  c2d_fill_rect(s->cloth, 0, 2, 2, 2);
  s->weave = c2d_pattern(s->cloth);
}

static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  for (int k = 0; k < KEYS; k++) s->head[k] = -1;
  apply_palette(s);
  build_patterns(s);
  /* reset() */
  Rng rng;
  rng_init(&rng, ctx->seed);
  s->flipX = rng_next(&rng) < 0.5;
  s->flipY = rng_next(&rng) < 0.5;
  s->swap = rng_next(&rng) < 0.5;
  s->dye = rng_next(&rng);
  for (int p = 0; p < MAX_PULSES; p++) {
    s->pulsePos[p] = rng_next(&rng);
    double speed = rng_range(&rng, 0.65, 1.5);
    s->pulseSpeed[p] = rng_next(&rng) < 0.3 ? -speed : speed;
  }
  s->driftPhaseX = rng_range(&rng, 0, TAU_);
  s->driftPhaseY = rng_range(&rng, 0, TAU_);
  s->q = START;
  s->cycle = 0;
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  const Params *p = &s->ctx->params;
  double flow = P_num(p, "flow");
  double total = cycle_length(P_num(p, "orderMin"), P_num(p, "orderMax"), P_num(p, "stagger"));
  s->q += f->dt / P_num(p, "pace");
  while (s->q >= total) {
    s->q -= total;
    s->cycle = s->cycle + 1;
  }
  s->dye = frac_(s->dye + (flow * f->dt) / DYE_PERIOD);
  for (int k = 0; k < MAX_PULSES; k++)
    s->pulsePos[k] = frac_(s->pulsePos[k] + (s->pulseSpeed[k] * flow * f->dt) / PULSE_PERIOD);
}

/* Stroke every run of one colour-and-weight bucket as a single path. */
static void trace(State *s, int key, double dx, double dy) {
  C2D *g = s->g;
  const float *sx = s->sx, *sy = s->sy;
  c2d_begin_path(g);
  for (int r = s->head[key]; r >= 0; r = s->runNext[r]) {
    int end = s->runEnd[r];
    int i = s->runStart[r];
    double ax = sx[i], ay = sy[i];
    c2d_move_to(g, ax + dx, ay + dy);
    for (i++; i < end; i++) {
      double bx = sx[i], by = sy[i];
      double cross = (bx - ax) * ((double)sy[i + 1] - by) - (by - ay) * ((double)sx[i + 1] - bx);
      if (cross > 1e-3 || cross < -1e-3) {
        c2d_line_to(g, bx + dx, by + dy);
        ax = bx;
        ay = by;
      }
    }
    c2d_line_to(g, sx[end] + dx, sy[end] + dy);
  }
  c2d_stroke(g);
}

static int search(const float *t, int count, double value) {
  int lo = 0, hi = count;
  while (lo < hi) {
    int m = (lo + hi) >> 1;
    if (t[m] < value) lo = m + 1;
    else hi = m;
  }
  return lo;
}

static void glow_range(State *s, double from, double to, int count, double alpha, double spread) {
  if (from < 0) {
    glow_range(s, from + 1, 1, count, alpha, spread);
    glow_range(s, 0, to, count, alpha, spread);
    return;
  }
  if (to > 1) {
    glow_range(s, from, 1, count, alpha, spread);
    glow_range(s, 0, to - 1, count, alpha, spread);
    return;
  }
  C2D *g = s->g;
  const float *t = s->thread.ot, *order = s->thread.oorder;
  int a = search(t, count, from), b = search(t, count, to);
  if (a > 0) a--;
  if (b >= count) b = count - 1;
  if (b <= a) return;
  int wi = (int)jround((order[(a + b) >> 1] - 1.0) * WIDTH_STEPS);
  double w = s->widths[wi < 0 ? 0 : wi >= WIDTHS ? WIDTHS - 1 : wi];
  c2d_global_alpha(g, alpha);
  c2d_line_width(g, fmax(2, w * spread));
  c2d_begin_path(g);
  c2d_move_to(g, s->sx[a], s->sy[a]);
  for (int i = a + 1; i <= b; i++) c2d_line_to(g, s->sx[i], s->sy[i]);
  c2d_stroke(g);
}

static void draw_cloth(State *s, double x, double y, double w, double h, double unit) {
  C2D *g = s->g;
  const ArtCtx *ctx = s->ctx;
  double dpr = ctx->dpr;
  double pad = jround(unit * 0.014 * dpr) / dpr;
  c2d_fill_color(g, s->panel);
  c2d_fill_rect(g, x - pad, y - pad, w + 2 * pad, h + 2 * pad);
  if (ctx->quality != Q_LOW) {
    c2d_save(g);
    c2d_begin_path(g);
    c2d_rect(g, x - pad, y - pad, w + 2 * pad, h + 2 * pad);
    c2d_clip(g);
    c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
    c2d_fill_paint(g, &s->weave);
    c2d_fill_rect(g, 0, 0, ctx->w, ctx->h);
    c2d_restore(g);
  }
  c2d_stroke_color(g, s->edge);
  c2d_line_width(g, 1 / dpr);
  c2d_stroke_rect(g, x - pad + 0.5 / dpr, y - pad + 0.5 / dpr, w + 2 * pad - 1 / dpr, h + 2 * pad - 1 / dpr);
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

static int int_cmp(const void *a, const void *b) {
  int x = *(const int *)a, y = *(const int *)b;
  return x < y ? -1 : x > y;
}

static void place(const State *s, int squares, int portrait, double ox, double oy, double U, double px, double py,
                  double *X, double *Y) {
  double u = s->flipX ? squares - px : px;
  double v = s->flipY ? 1 - py : py;
  if (squares == 1 && s->swap) {
    double t = u; u = v; v = t;
  }
  if (portrait) {
    *X = ox + v * U;
    *Y = oy + u * U;
  } else {
    *X = ox + u * U;
    *Y = oy + v * U;
  }
}

static int cord_of(double w, double dpr) {
  double cordFrom = 4.5 / dpr, cordFull = 12 / dpr;
  return (int)jround(clamp01((w - cordFrom) / (cordFull - cordFrom)) * CORDS);
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  C2D *g = s->g;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int pixelWidth = ctx->w, pixelHeight = ctx->h;
  double sub = f->alpha * f->dt;
  double time = f->time + sub;
  double flow = P_num(p, "flow");
  int lo = (int)P_num(p, "orderMin"), hi = (int)P_num(p, "orderMax");
  double stagger = P_num(p, "stagger");

  /* composition */
  int portrait = height > width;
  double lng = portrait ? pixelHeight : pixelWidth;
  double shrt = portrait ? pixelWidth : pixelHeight;
  double ratio = lng / shrt;
  int squares = ratio < sqrt(2) ? 1 : ratio < sqrt(6) ? 2 : ratio < sqrt(12) ? 3 : 4;
  double unit = P_num(p, "scale") * fmin(shrt, lng / squares);
  static const double BUDGET[3] = {16384, 32768, 65536};
  double budget = BUDGET[ctx->quality];
  int qualityCap = (int)floor(log2(budget / squares) / 2 + 1e-9);
  int pixelCap = (int)floor(log2(fmax(2, unit / MIN_CELL)));
  int cap = hi;
  if (qualityCap < cap) cap = qualityCap;
  if (pixelCap < cap) cap = pixelCap;
  if (cap < lo) cap = lo;
  double cell = unit / pow(2, cap);
  if (cell >= 3) {
    double snapped = jround(cell);
    if (snapped * pow(2, cap) > fmin(shrt, lng / squares)) snapped = floor(cell);
    unit = snapped * pow(2, cap);
  }
  double panelLong = unit * squares;
  double marginLong = (lng - panelLong) / 2;
  double marginShort = (shrt - unit) / 2;
  double reach = fmin(0.012 * unit, 0.6 * fmin(marginLong, marginShort));
  double driftLong = jround(reach * sin((TAU_ * time) / DRIFT_X + s->driftPhaseX));
  double driftShort = jround(reach * sin((TAU_ * time) / DRIFT_Y + s->driftPhaseY));
  double originLong = jround(marginLong) + driftLong;
  double originShort = jround(marginShort) + driftShort;
  double U = unit / dpr;
  double ox = (portrait ? originShort : originLong) / dpr;
  double oy = (portrait ? originLong : originShort) / dpr;
  double panelW = portrait ? U : U * squares;
  double panelH = portrait ? U * squares : U;

  /* ground */
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_line_dash(g, NULL, 0);
  c2d_fill_css(g, s->pal->background);
  c2d_fill_rect(g, 0, 0, width, height);
  draw_cloth(s, ox, oy, panelW, panelH, U);

  /* the thread */
  int closed = P_is(p, "curve", "moore");
  char key[64];
  snprintf(key, sizeof key, "%s|%d|%d", closed ? "loop" : "strip", squares, cap);
  if (!s->have_thread || strcmp(key, s->threadKey) != 0) {
    snprintf(s->threadKey, sizeof s->threadKey, "%s", key);
    Layout L;
    if (closed) loop_layout(&L, squares);
    else strip_layout(&L, squares);
    thread_build(&s->thread, &L, cap);
    s->have_thread = 1;
    int n = s->thread.capacity;
    free(s->sx); free(s->sy); free(s->runStart); free(s->runEnd); free(s->runNext);
    s->sx = malloc(sizeof(float) * (size_t)n);
    s->sy = malloc(sizeof(float) * (size_t)n);
    s->runStart = malloc(sizeof(int) * (size_t)n);
    s->runEnd = malloc(sizeof(int) * (size_t)n);
    s->runNext = malloc(sizeof(int) * (size_t)n);
    s->ncap = n;
  }
  Thread *thread = &s->thread;

  double total = cycle_length(lo, hi, stagger);
  double q = s->q + sub / P_num(p, "pace");
  uint32_t cycle = s->cycle;
  if (q >= total) {
    q -= total;
    cycle = cycle + 1;
  }
  Fold fold;
  fold_at(q, lo, hi, stagger, &fold);
  wave_for(ctx->seed, cycle, &thread->layout, &fold);
  fold.cap = cap;
  int count = thread_sample(thread, &fold);

  double cx, cy, ax, ay, bx, by;
  place(s, squares, portrait, ox, oy, U, 0, 0, &cx, &cy);
  place(s, squares, portrait, ox, oy, U, 1, 0, &ax, &ay);
  place(s, squares, portrait, ox, oy, U, 0, 1, &bx, &by);
  float *sx = s->sx, *sy = s->sy;
  const float *px = thread->ox, *py = thread->oy, *pt = thread->ot, *po = thread->oorder;
  for (int i = 0; i < count; i++) {
    sx[i] = (float)(cx + (ax - cx) * px[i] + (bx - cx) * py[i]);
    sy[i] = (float)(cy + (ay - cy) * px[i] + (by - cy) * py[i]);
  }

  /* widths */
  double weight = P_num(p, "weight");
  double minWidth = 1 / dpr;
  for (int w = 0; w < WIDTHS; w++) {
    double order = 1 + (double)w / WIDTH_STEPS;
    double cover = fmin(0.86, weight * pow(2, -TAPER * (8 - order)));
    s->widths[w] = (float)fmax(minWidth, U * pow(2, -order) * cover);
  }

  /* colour every segment, gather into runs */
  int heading_mode = P_is(p, "color", "heading"), order_mode = P_is(p, "color", "order");
  double sheen = P_num(p, "sheen") * (heading_mode ? 0.45 : 1);
  double turns = P_num(p, "dye") * pow(squares, 0.75);
  double dyeTurns = closed ? fmax(1, jround(turns)) : turns;
  double dyePhase = frac_(s->dye + (flow * sub) / DYE_PERIOD);
  int pulses = (int)fmin(MAX_PULSES, jround(P_num(p, "pulses")));
  double pulseLength = PULSE_LENGTH / squares;
  double pulseAt[MAX_PULSES];
  for (int k = 0; k < pulses; k++)
    pulseAt[k] = frac_(s->pulsePos[k] + (s->pulseSpeed[k] * flow * sub) / PULSE_PERIOD);
  double span = fmax(1, fmin(hi, cap) - lo);

  int *head = s->head, *tail = s->tail, *used = s->used;
  int *runStart = s->runStart, *runEnd = s->runEnd, *runNext = s->runNext;
  int usedCount = 0, runCount = 0, previous = -1, current = -1;
  for (int i = 0; i < count - 1; i++) {
    double order = po[i];
    double t = 0.5 * ((double)pt[i] + pt[i + 1]);
    double dx = (double)sx[i + 1] - sx[i];
    double dy = (double)sy[i + 1] - sy[i];
    double l2 = dx * dx + dy * dy;
    double heading = l2 > 1e-9 ? (dx * dx - dy * dy) / l2 : 0;

    double wave = 1 - fabs(2 * frac_(dyeTurns * t + dyePhase) - 1);
    double tone;
    if (heading_mode) tone = 0.5 + 0.34 * heading + 0.16 * (2 * wave - 1);
    else if (order_mode) tone = 0.1 + (0.72 * (order - lo)) / span + 0.18 * (2 * wave - 1);
    else tone = wave;

    double lit = 0;
    for (int k = 0; k < pulses; k++) {
      double behind = s->pulseSpeed[k] >= 0 ? frac_(pulseAt[k] - t) : frac_(t - pulseAt[k]);
      if (behind < pulseLength) {
        double b = 1 - behind / pulseLength;
        lit += b * b;
      }
    }
    int light = (int)jround((0.45 * sheen * heading + 0.7 * fmin(1, lit)) * 10) + NEUTRAL;
    int wi = (int)jround((order - 1) * WIDTH_STEPS);
    int k = ((wi < 0 ? 0 : wi >= WIDTHS ? WIDTHS - 1 : wi) * LIGHTS +
             (light < 0 ? 0 : light >= LIGHTS ? LIGHTS - 1 : light)) *
                TONES +
            (int)jround(clamp01(tone) * (TONES - 1));

    if (k == previous) {
      runEnd[current] = i + 1;
      continue;
    }
    current = runCount++;
    runStart[current] = i;
    runEnd[current] = i + 1;
    runNext[current] = -1;
    if (head[k] < 0) {
      head[k] = current;
      used[usedCount++] = k;
    } else {
      runNext[tail[k]] = current;
    }
    tail[k] = current;
    previous = k;
  }
  qsort(used, (size_t)usedCount, sizeof(int), int_cmp);

  /* draw: shadow, body, then light along the top of a thick thread */
  c2d_line_join(g, C2D_ROUND_JOIN);
  c2d_line_cap(g, C2D_ROUND);
  for (int u = 0; u < usedCount; u++) {
    int k = used[u];
    double w = s->widths[k / SLOT];
    int cord = cord_of(w, dpr);
    if (cord < 2) continue;
    c2d_stroke_color(g, s->shadows[cord - 1]);
    c2d_line_width(g, w * 1.26);
    trace(s, k, 0.02 * w, 0.07 * w);
  }
  for (int u = 0; u < usedCount; u++) {
    int k = used[u];
    double w = s->widths[k / SLOT];
    c2d_line_cap(g, w * dpr < 4 ? C2D_SQUARE : C2D_ROUND);
    c2d_stroke_color(g, s->body[k % SLOT]);
    c2d_line_width(g, w);
    trace(s, k, 0, 0);
  }
  c2d_line_cap(g, C2D_ROUND);
  for (int u = 0; u < usedCount; u++) {
    int k = used[u];
    double w = s->widths[k / SLOT];
    int cord = cord_of(w, dpr);
    if (cord == 0) continue;
    c2d_stroke_color(g, s->mid[cord - 1][k % SLOT]);
    c2d_line_width(g, w * 0.58);
    trace(s, k, -0.07 * w, -0.09 * w);
    if (cord < 3) continue;
    c2d_stroke_color(g, s->core[cord - 1][k % SLOT]);
    c2d_line_width(g, w * 0.2);
    trace(s, k, -0.14 * w, -0.18 * w);
  }

  /* the ply */
  c2d_line_cap(g, C2D_BUTT);
  for (int i = 0; i < count - 1;) {
    int wi = (int)jround((po[i] - 1.0) * WIDTH_STEPS);
    int j = i + 1;
    while (j < count - 1 && (int)jround((po[j] - 1.0) * WIDTH_STEPS) == wi) j++;
    double w = s->widths[wi < 0 ? 0 : wi >= WIDTHS ? WIDTHS - 1 : wi];
    int cord = cord_of(w, dpr);
    if (cord > 2) {
      c2d_stroke_color(g, s->ply[cord - 1]);
      c2d_line_width(g, w * 0.92);
      double dash[2] = {w * 0.1, w * 0.46};
      c2d_line_dash(g, dash, 2);
      c2d_begin_path(g);
      double ux = sx[i], uy = sy[i];
      c2d_move_to(g, ux, uy);
      for (int n = i + 1; n <= j; n++) {
        double vx = sx[n], vy = sy[n];
        c2d_line_to(g, vx, vy);
        if (n < j) {
          double ax_ = vx - ux, ay_ = vy - uy;
          double bx_ = sx[n + 1] - vx, by_ = sy[n + 1] - vy;
          double cross = ax_ * by_ - ay_ * bx_;
          if (cross * cross > 0.0025 * (ax_ * ax_ + ay_ * ay_) * (bx_ * bx_ + by_ * by_)) c2d_move_to(g, vx, vy);
        }
        ux = vx;
        uy = vy;
      }
      c2d_stroke(g);
    }
    i = j;
  }
  c2d_line_dash(g, NULL, 0);

  for (int u = 0; u < usedCount; u++) head[used[u]] = -1;

  /* light spilled by the pulses (dark grounds only) */
  if (s->pal->dark && ctx->quality != Q_LOW && pulses > 0) {
    c2d_composite(g, C2D_LIGHTER);
    c2d_stroke_color(g, s->glow);
    c2d_line_cap(g, C2D_ROUND);
    for (int k = 0; k < pulses; k++) {
      int forward = s->pulseSpeed[k] >= 0;
      for (int layer = 0; layer < 4; layer++) {
        double reachT = pulseLength * (1 - layer * 0.25);
        double from = forward ? pulseAt[k] - reachT : pulseAt[k];
        glow_range(s, from, from + reachT, count, 0.028, 1.5 + 0.55 * layer);
      }
    }
    c2d_composite(g, C2D_SOURCE_OVER);
    c2d_global_alpha(g, 1);
  }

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
  thread_free(&s->thread);
  free(s->sx); free(s->sy); free(s->runStart); free(s->runEnd); free(s->runNext);
  c2d_free(s->noise);
  c2d_free(s->cloth);
  c2d_free(s->g);
}

const ArtDesc ART = {
    .id = "011",
    .slug = "filling-the-void",
    .title = "Filling the Void",
    .title_ko = "공백을 채우다",
    .statement =
        "In 1890 Giuseppe Peano showed that a line can pass through every point of a square, and a year later "
        "David Hilbert drew how. The drawing is a rule for folding: take the curve you have, shrink it, and lay "
        "four copies of it into the four quarters of the square so that they join end to end. Repeat. Each time "
        "the line doubles in length and reaches into corners it had left alone; in the limit it has no width, no "
        "end to its length, and no point of the square it does not touch. This work is that folding, done to a "
        "single thread, slowly, and then undone. It never arrives — a screen has no limit to show — but it gets "
        "far enough that the eye stops following a line and starts seeing a cloth. The colour is there to make "
        "one property visible: the curve keeps neighbours together. A stretch of thread dyed one colour does not "
        "scatter across the square; it stays in its own field.",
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
