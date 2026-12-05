/*
 * 034 — The Tour of the Knight (기사의 여행). Port of
 * gallery/src/artworks/034-the-tour-of-the-knight/{knight,artwork}.ts.
 *
 * A knight crosses a board by Warnsdorff's rule (go where the fewest ways lead
 * on); its walk is laid down as one thread, the newest thread taking the board
 * over square by square. The walks are integer arithmetic and 32-bit hashes;
 * the knight's position is a double advanced by one multiply and one add per
 * step, so FMA contraction is turned off to keep it bit-identical.
 */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../core/c2d.h"
#include "../core/ss.h"

/* ═══════════════════════════════ knight.ts ═══════════════════════════════ */

/** The eight moves of the knight, clockwise from "one right, two down" (y grows downward). */
static const int MOVES[8][2] = {{1, 2}, {2, 1}, {2, -1}, {1, -2}, {-1, -2}, {-2, -1}, {-2, 1}, {-1, 2}};

static uint32_t kn_hash32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

/** A hash of up to four integers. */
static uint32_t hash_of(uint32_t a, uint32_t b, uint32_t c, uint32_t d) {
  uint32_t h = kn_hash32(a ^ 0x9e3779b9u);
  h = kn_hash32(h ^ ((b + 1u) * 0x85ebca77u));
  h = kn_hash32(h ^ ((c + 1u) * 0xc2b2ae3du));
  return kn_hash32(h ^ ((d + 1u) * 0x27d4eb2fu));
}

/** An integer in 0 ‥ n − 1 from a 32-bit hash (multiply-high). */
static int pick(uint32_t hash, int n) { return (int)(((uint64_t)hash * (uint64_t)n) >> 32); }

static int popcount8(int x) {
  int n = 0;
  for (int b = x & 255; b; b &= b - 1) n++;
  return n;
}

/* ───────────────────────────────── boards ───────────────────────────────── */
enum { SH_ROUND = 0, SH_RING, SH_PANEL };

typedef struct {
  int w, h;
  uint8_t *inside; /* inside[y·w + x] */
  int *cells;      /* the squares, row by row */
  int count;
  int *adj;        /* adj[8·s + m]: square reached from s by move m, or −1 */
  int imbalance;   /* even squares minus odd squares */
} Board;

static void board_free(Board *b) {
  free(b->inside);
  free(b->cells);
  free(b->adj);
  memset(b, 0, sizeof *b);
}

static Board make_board(int w, int h, const uint8_t *mask) {
  Board b;
  int size = w * h;
  b.w = w;
  b.h = h;
  b.inside = calloc((size_t)size, 1);
  b.count = 0;
  b.imbalance = 0;
  for (int i = 0; i < size; i++) {
    if (mask && !mask[i]) continue;
    b.inside[i] = 1;
    b.count++;
    b.imbalance += (((i % w) + i / w) & 1) ? -1 : 1;
  }
  b.cells = malloc(sizeof(int) * (size_t)(b.count > 0 ? b.count : 1));
  b.adj = malloc(sizeof(int) * (size_t)size * 8);
  for (int i = 0; i < size * 8; i++) b.adj[i] = -1;
  int c = 0;
  for (int y = 0; y < h; y++) {
    for (int x = 0; x < w; x++) {
      int s = y * w + x;
      if (!b.inside[s]) continue;
      b.cells[c++] = s;
      for (int m = 0; m < 8; m++) {
        int nx = x + MOVES[m][0], ny = y + MOVES[m][1];
        if (nx >= 0 && ny >= 0 && nx < w && ny < h && b.inside[ny * w + nx]) b.adj[s * 8 + m] = ny * w + nx;
      }
    }
  }
  return b;
}

/** Inner radius of the ring, as a share of the outer. */
#define RING_HOLE 0.42

static Board round_board(int diameter, double hole) {
  int d = diameter - (diameter & 1);
  uint8_t *mask = calloc((size_t)d * (size_t)d, 1);
  double outer = (double)d * d;
  double inner = hole * hole * d * d;
  for (int y = 0; y < d; y++) {
    for (int x = 0; x < d; x++) {
      double r2 = (double)((2 * x + 1 - d) * (2 * x + 1 - d) + (2 * y + 1 - d) * (2 * y + 1 - d));
      if (r2 <= outer && r2 >= inner) mask[y * d + x] = 1;
    }
  }
  Board b = make_board(d, d, mask);
  free(mask);
  return b;
}

/** The most squares a board is given, whatever the window. */
#define MAX_SQUARES 24000

static Board board_for(int shape, int rows, double aspect, int closedOnly) {
  if (shape != SH_PANEL) return round_board(rows, shape == SH_RING ? RING_HOLE : 0);
  double a = aspect >= 1 ? aspect : 1 / aspect;
  int shortSide = rows;
  int longSide = (int)fmax(shortSide, floor(shortSide * a + 0.5));
  if (shortSide * longSide > MAX_SQUARES) {
    shortSide = (int)fmax(5, floor(sqrt(MAX_SQUARES / a)));
    longSide = (int)fmax(shortSide, floor((double)MAX_SQUARES / shortSide));
  }
  if (closedOnly && shortSide % 2 == 1 && longSide % 2 == 1) longSide++;
  return aspect >= 1 ? make_board(longSide, shortSide, NULL) : make_board(shortSide, longSide, NULL);
}

static int is_knight_move(const Board *b, int a, int c) {
  int dx = abs((a % b->w) - (c % b->w));
  int dy = abs(a / b->w - c / b->w);
  return (dx == 1 && dy == 2) || (dx == 2 && dy == 1);
}

/* ─────────────────────────────── the rule ───────────────────────────────── */
enum { TIE_ORDER = 0, TIE_FAR, TIE_NEAR, TIE_CHANCE, TIE_TURN };

/** The tie-breaks `turn` goes through; tour 0 is the lace the work opens on. */
static const int TURN[3] = {TIE_ORDER, TIE_FAR, TIE_CHANCE};

/** After this many abandoned attempts from one square the knight starts from another. */
#define ATTEMPTS_PER_START 12

/* One attempt, its walk, and the thread it is laid as (Attempt + Walk + Thread + View). */
typedef struct {
  int serial;
  /* the attempt */
  int tour, attempt, start, tie, kept;
  int order[8];
  uint32_t rseed;
  /* the walk */
  int *path;
  int n; /* path length: how far the knight got */
  int complete, closed;
  uint8_t *options, *tied, *move, *onward;
  /* the thread */
  int laid, owned;
  /* the view */
  float *ux, *uy;
  double retired;
  uint8_t *level;
} Thread;

static void thread_free(Thread *t) {
  if (!t) return;
  free(t->path);
  free(t->options);
  free(t->tied);
  free(t->move);
  free(t->onward);
  free(t->ux);
  free(t->uy);
  free(t->level);
  free(t);
}

/** Walk from `start` by Warnsdorff's rule until every square is visited or no move is left. */
static void warnsdorff(const Board *board, Thread *t) {
  const int *adj = board->adj;
  int count = board->count, w = board->w, h = board->h, size = w * h;
  t->path = malloc(sizeof(int) * (size_t)count);
  t->options = calloc((size_t)count, 1);
  t->tied = calloc((size_t)count, 1);
  t->move = malloc((size_t)count);
  memset(t->move, 255, (size_t)count);
  t->onward = calloc((size_t)count, 1);
  uint8_t *visited = calloc((size_t)size, 1);
  uint8_t *ways = calloc((size_t)size, 1);
  for (int s = 0; s < size; s++) {
    if (!board->inside[s]) continue;
    int n = 0;
    for (int m = 0; m < 8; m++)
      if (adj[s * 8 + m] >= 0) n++;
    ways[s] = (uint8_t)n;
  }
  int tie = t->tie;
  int at = t->start, length = 0;
  for (;;) {
    visited[at] = 1;
    t->path[length] = at;
    for (int m = 0; m < 8; m++) {
      int c = adj[at * 8 + m];
      if (c >= 0) ways[c]--;
    }
    int least = 9, open = 0, best = 0;
    for (int m = 0; m < 8; m++) {
      int c = adj[at * 8 + m];
      if (c < 0 || visited[c]) continue;
      open |= 1 << m;
      if (ways[c] < least) {
        least = ways[c];
        best = 1 << m;
      } else if (ways[c] == least)
        best |= 1 << m;
    }
    if (!open) break;
    int chosen = -1;
    if (tie == TIE_CHANCE) {
      int k = 0;
      for (int m = 0; m < 8; m++)
        if (best & (1 << m)) k++;
      int nth = k > 1 ? pick(hash_of(t->rseed, (uint32_t)length, 0, 0), k) : 0;
      for (int m = 0; m < 8; m++) {
        if ((best & (1 << m)) && nth-- == 0) {
          chosen = m;
          break;
        }
      }
    } else {
      int score = 0;
      for (int i = 0; i < 8; i++) {
        int m = t->order[i];
        if (!(best & (1 << m))) continue;
        if (tie == TIE_ORDER) {
          chosen = m;
          break;
        }
        int c = adj[at * 8 + m];
        /* Distance from the middle in half squares, squared. */
        int dx = 2 * (c % w) + 1 - w;
        int dy = 2 * (c / w) + 1 - h;
        int r2 = tie == TIE_FAR ? dx * dx + dy * dy : -(dx * dx + dy * dy);
        if (chosen < 0 || r2 > score) {
          chosen = m;
          score = r2;
        }
      }
    }
    t->options[length] = (uint8_t)open;
    t->tied[length] = (uint8_t)best;
    t->move[length] = (uint8_t)chosen;
    t->onward[length] = (uint8_t)least;
    length++;
    at = adj[at * 8 + chosen];
  }
  length++;
  free(visited);
  free(ways);
  t->n = length;
  t->complete = length == count;
  t->closed = t->complete && count > 2 && is_knight_move(board, t->path[count - 1], t->start);
}

static int tie_for(int mode, int tour) { return mode == TIE_TURN ? TURN[tour % 3] : mode; }

/** A permutation of the eight moves drawn from a hash (Fisher–Yates). */
static void move_order(uint32_t seed, int tour, int attempt, int order[8]) {
  for (int i = 0; i < 8; i++) order[i] = i;
  for (int i = 7; i > 0; i--) {
    int j = pick(hash_of(seed, (uint32_t)tour, (uint32_t)attempt, (uint32_t)i), i + 1);
    int t = order[i];
    order[i] = order[j];
    order[j] = t;
  }
}

/** The first square of tour number `tour` (on the commoner colour when the colours are unequal). */
static int start_of(const Board *b, uint32_t seed, int tour) {
  uint32_t h0 = hash_of(seed, (uint32_t)tour, 0x51a27u, 0);
  if (b->imbalance == 0) return b->cells[pick(h0, b->count)];
  int parity = b->imbalance > 0 ? 0 : 1;
  int n = 0;
  for (int i = 0; i < b->count; i++)
    if ((((b->cells[i] % b->w) + b->cells[i] / b->w) & 1) == parity) n++;
  int nth = pick(h0, n);
  for (int i = 0; i < b->count; i++) {
    if ((((b->cells[i] % b->w) + b->cells[i] / b->w) & 1) == parity && nth-- == 0) return b->cells[i];
  }
  return b->cells[0];
}

/** Attempt `attempt` of tour `tour`: a function of the board, the seed and the two numbers. */
static Thread *attempt_of(const Board *b, uint32_t seed, int tour, int attempt, int tie, int closedOnly) {
  Thread *t = calloc(1, sizeof *t);
  t->tour = tour;
  t->attempt = attempt;
  t->tie = tie;
  t->start = start_of(b, seed, tour);
  move_order(seed, tour, attempt, t->order);
  t->rseed = hash_of(seed, (uint32_t)tour, (uint32_t)attempt, 0x7ac3u);
  warnsdorff(b, t);
  t->kept = t->complete && (!closedOnly || t->closed);
  return t;
}

/** What follows an attempt: the next tour if it was kept or the square is given up, else the next attempt. */
static void next_of(const Thread *a, int *tour, int *attempt) {
  if (a->kept || a->attempt + 1 >= ATTEMPTS_PER_START) {
    *tour = a->tour + 1;
    *attempt = 0;
  } else {
    *tour = a->tour;
    *attempt = a->attempt + 1;
  }
}

/* ──────────────────────────────── the lace ──────────────────────────────── */
typedef struct {
  int *owner; /* serial of the latest thread laid on each square, or −1 */
  Thread **threads; /* oldest first; the last is the newest */
  int nthreads, cap;
  int next;
} Lace;

static void lace_init(Lace *l, const Board *b) {
  int size = b->w * b->h;
  l->owner = malloc(sizeof(int) * (size_t)size);
  for (int i = 0; i < size; i++) l->owner[i] = -1;
  l->threads = NULL;
  l->nthreads = l->cap = 0;
  l->next = 0;
}

static void lace_free(Lace *l) {
  for (int i = 0; i < l->nthreads; i++) thread_free(l->threads[i]);
  free(l->threads);
  free(l->owner);
  memset(l, 0, sizeof *l);
}

static void lace_begin(Lace *l, Thread *t) {
  t->serial = l->next++;
  t->laid = 0;
  t->owned = 0;
  if (l->nthreads == l->cap) {
    l->cap = l->cap ? l->cap * 2 : 16;
    l->threads = realloc(l->threads, sizeof(Thread *) * (size_t)l->cap);
  }
  l->threads[l->nthreads++] = t;
}

static Thread *lace_find(Lace *l, int serial) {
  for (int i = l->nthreads - 1; i >= 0; i--)
    if (l->threads[i]->serial == serial) return l->threads[i];
  return NULL;
}

/** Lay the newest thread up to `upto` squares of its walk. */
static void lace_lay(Lace *l, Thread *t, int upto) {
  int end = upto < t->n ? upto : t->n;
  int emptied = 0;
  for (int i = t->laid; i < end; i++) {
    int s = t->path[i];
    int before = l->owner[s];
    if (before >= 0) {
      Thread *old = lace_find(l, before);
      if (old && --old->owned == 0) emptied = 1;
    }
    l->owner[s] = t->serial;
    t->owned++;
  }
  if (end > t->laid) t->laid = end;
  if (emptied) {
    /* Threads with nothing left to show are forgotten (never the newest). */
    int n = 0, last = l->nthreads - 1;
    for (int i = 0; i <= last; i++) {
      Thread *th = l->threads[i];
      if (th->owned > 0 || i == last)
        l->threads[n++] = th;
      else
        thread_free(th);
    }
    l->nthreads = n;
  }
}

/** Moves the thread of an attempt takes to draw (one more for a kept closed tour). */
static int moves_of(const Thread *a) { return a->n - 1 + (a->kept && a->closed ? 1 : 0); }

/* ═══════════════════════════════ artwork.ts ══════════════════════════════ */

#define STUCK_SECONDS 1.6
#define LEVELS 14
#define TONE_NEW 0.62
#define TONE_OLD 0.42
#define TONE_GHOST 0.2
#define COOL 70
#define SETTLE 240
#define FADE 80
#define LIGHT_PERIOD 240
#define MARGIN 0.065
#define TAU_ 6.283185307179586
#define GRAIN_SIZE 128

static double smoothstep01(double x) {
  double t = fmin(1, fmax(0, x));
  return t * t * (3 - 2 * t);
}

static const ParamDef PARAMS[] = {
    {"tie", P_STR, 0, "turn"},      {"closed", P_BOOL, 0, NULL},  {"shape", P_STR, 0, "round"},
    {"rows", P_NUM, 60, NULL},      {"speed", P_NUM, 30, NULL},   {"rest", P_NUM, 10, NULL},
    {"smooth", P_NUM, 1, NULL},     {"weight", P_NUM, 1, NULL},   {"sheen", P_NUM, 0.7, NULL},
    {"forks", P_NUM, 0.6, NULL},    {"ghosts", P_NUM, 0.6, NULL}, {"palette", P_STR, 0, "silver"},
};

static const RefDef REFS[] = {
    {182331, ""},
    {182331, "tie=near palette=glacier"},
    {182331, "shape=panel tie=order rows=56 palette=gilt"},
    {182302, "rows=14 tie=chance closed=true speed=10 palette=rose"},
    {182331, "shape=ring tie=order rows=48"},
    {182331, "rows=36 tie=chance smooth=0 speed=20 palette=ink"},
};

typedef struct State {
  const ArtCtx *ctx;
  C2D *g, *grainTile;
  C2DPaint grain;

  Board board;
  Lace lace;
  Thread *current;
  int currentMoves;
  double p; /* moves made along the newest thread */
  int walking;
  double held; /* frames spent standing at the end of the newest thread */
  int tour, attempt, kept, abandoned;
  int *missed; /* squares the last abandoned walk never reached */
  int nmissed;
  int shape, closedOnly;

  const Palette *pal;
  C2DColor bg, colours[LEVELS], headColour;

  double cell, ox, oy; /* layout, CSS pixels */
} State;

static int shape_param(const Params *p) {
  if (P_is(p, "shape", "ring")) return SH_RING;
  if (P_is(p, "shape", "panel")) return SH_PANEL;
  return SH_ROUND;
}

static int tie_param(const Params *p) {
  if (P_is(p, "tie", "far")) return TIE_FAR;
  if (P_is(p, "tie", "order")) return TIE_ORDER;
  if (P_is(p, "tie", "chance")) return TIE_CHANCE;
  if (P_is(p, "tie", "near")) return TIE_NEAR;
  return TIE_TURN;
}

static Board board_spec(const State *s) {
  const ArtCtx *ctx = s->ctx;
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  double pad = MARGIN * fmin(width, height);
  double aspect = s->shape == SH_PANEL ? (width - 2 * pad) / (height - 2 * pad) : 1;
  return board_for(s->shape, (int)P_num(&ctx->params, "rows"), aspect, s->closedOnly);
}

static void layout(State *s) {
  const ArtCtx *ctx = s->ctx;
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  double pad = MARGIN * fmin(width, height);
  int w = s->board.w, h = s->board.h;
  s->cell = fmin((width - 2 * pad) / w, (height - 2 * pad) / h);
  s->ox = (width - s->cell * w) / 2 + s->cell / 2;
  s->oy = (height - s->cell * h) / 2 + s->cell / 2;
}

static Thread *make_attempt(State *s, int tour, int attempt) {
  int mode = tie_param(&s->ctx->params);
  return attempt_of(&s->board, s->ctx->seed, tour, attempt, tie_for(mode, tour), s->closedOnly);
}

/** The view of a thread: its unit direction at each square. */
static void view_of(State *s, Thread *t) {
  int n = t->n, w = s->board.w;
  int loop = t->kept && t->closed;
  t->ux = malloc(sizeof(float) * (size_t)n);
  t->uy = malloc(sizeof(float) * (size_t)n);
  t->level = calloc((size_t)n, 1);
  t->retired = 0;
  for (int i = 0; i < n; i++) {
    int a = t->path[i > 0 ? i - 1 : loop ? n - 1 : i];
    int b = t->path[i < n - 1 ? i + 1 : loop ? 0 : i];
    int dx = (b % w) - (a % w);
    int dy = b / w - a / w;
    double l = sqrt((double)(dx * dx + dy * dy));
    if (l == 0) l = 1;
    t->ux[i] = (float)(dx / l);
    t->uy[i] = (float)(dy / l);
  }
}

static void begin(State *s, int tour, int attempt) {
  s->tour = tour;
  s->attempt = attempt;
  Thread *a = make_attempt(s, tour, attempt);
  lace_begin(&s->lace, a);
  s->current = a;
  s->currentMoves = moves_of(a);
  view_of(s, a);
  s->p = 0;
  s->walking = 1;
  s->held = 0;
  lace_lay(&s->lace, a, 1);
}

static void reset(State *s) {
  const Params *p = &s->ctx->params;
  s->shape = shape_param(p);
  s->closedOnly = P_bool(p, "closed");
  lace_free(&s->lace);
  board_free(&s->board);
  s->board = board_spec(s);
  lace_init(&s->lace, &s->board);
  s->kept = 0;
  s->abandoned = 0;
  free(s->missed);
  s->missed = NULL;
  s->nmissed = 0;
  layout(s);

  /* The work opens on a board already worked: every attempt of tour 0, laid whole. */
  int tour = 0, attempt = 0;
  for (;;) {
    Thread *a = make_attempt(s, tour, attempt);
    lace_begin(&s->lace, a);
    lace_lay(&s->lace, a, a->n);
    view_of(s, a);
    a->retired = 1e6;
    next_of(a, &tour, &attempt);
    if (tour > 0) break;
  }
  begin(s, tour, attempt);
}

static void unreached(State *s, const Thread *a) {
  const Board *b = &s->board;
  uint8_t *seen = calloc((size_t)(b->w * b->h), 1);
  for (int i = 0; i < a->n; i++) seen[a->path[i]] = 1;
  free(s->missed);
  s->missed = malloc(sizeof(int) * 4000);
  s->nmissed = 0;
  for (int i = 0; i < b->count && s->nmissed < 4000; i++)
    if (!seen[b->cells[i]]) s->missed[s->nmissed++] = b->cells[i];
  free(seen);
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  const Params *p = &s->ctx->params;
  for (int i = 0; i < s->lace.nthreads; i++) {
    Thread *t = s->lace.threads[i];
    if (t != s->current || !s->walking) t->retired++;
  }
  if (s->walking) {
    s->p = fmin(s->currentMoves, s->p + P_num(p, "speed") * f->dt);
    lace_lay(&s->lace, s->current, (int)floor(s->p + 0.5) + 1);
    if (s->p >= s->currentMoves) {
      s->walking = 0;
      s->held = 0;
      Thread *a = s->current;
      if (a->kept)
        s->kept++;
      else {
        s->abandoned++;
        unreached(s, a);
      }
      /* A kept lace is not retired until the next thread begins. */
      a->retired = 0;
    }
    return;
  }
  s->held++;
  const Thread *a = s->current;
  double wait = (a->kept ? P_num(p, "rest") : STUCK_SECONDS) / f->dt;
  if (s->held >= wait) {
    int tour, attempt;
    next_of(a, &tour, &attempt);
    begin(s, tour, attempt);
  }
}

/* ─────────────────────────────── drawing ──────────────────────────────── */

/**
 * Add to the current path the stretch t0 ‥ t1 of a piece: a line from A
 * towards C, a rounded corner at C, a line on to B. `sm` is how much of the
 * two legs the rounding takes (1: a quadratic Bézier from A to B).
 */
static void piece(C2D *g, double ax, double ay, double cx, double cy, double bx, double by, double sm, double t0,
                  double t1) {
  if (t1 <= t0) return;
  if (sm >= 1 && t0 <= 0 && t1 >= 1) {
    c2d_move_to(g, ax, ay);
    c2d_quadratic_curve_to(g, cx, cy, bx, by);
    return;
  }
  double a = (1 - sm) / 2, b = (1 + sm) / 2;
  double qax = cx + (ax - cx) * sm, qay = cy + (ay - cy) * sm;
  double qbx = cx + (bx - cx) * sm, qby = cy + (by - cy) * sm;
  if (t0 < a) {
    double f = t0 / a;
    c2d_move_to(g, ax + (qax - ax) * f, ay + (qay - ay) * f);
  } else if (t0 < b) {
    double u = (t0 - a) / sm, v = 1 - u;
    c2d_move_to(g, v * v * qax + 2 * u * v * cx + u * u * qbx, v * v * qay + 2 * u * v * cy + u * u * qby);
  } else {
    double f = (t0 - b) / (1 - b);
    c2d_move_to(g, qbx + (bx - qbx) * f, qby + (by - qby) * f);
  }
  if (t0 < a) {
    double f = fmin(t1, a) / a;
    c2d_line_to(g, ax + (qax - ax) * f, ay + (qay - ay) * f);
  }
  if (t1 > a && t0 < b && sm > 0) {
    double u0 = fmax(0, (t0 - a) / sm), u1 = fmin(1, (t1 - a) / sm);
    double v0 = 1 - u0, v1 = 1 - u1;
    /* The stretch u0 ‥ u1 of a quadratic is a quadratic (blossoming). */
    double k0 = v0 * v1, k1 = u0 * v1 + u1 * v0, k2 = u0 * u1;
    c2d_quadratic_curve_to(g, k0 * qax + k1 * cx + k2 * qbx, k0 * qay + k1 * cy + k2 * qby,
                           v1 * v1 * qax + 2 * u1 * v1 * cx + u1 * u1 * qbx,
                           v1 * v1 * qay + 2 * u1 * v1 * cy + u1 * u1 * qby);
  }
  if (t1 > b) {
    double f = (fmin(1, t1) - b) / (1 - b);
    c2d_line_to(g, qbx + (bx - qbx) * f, qby + (by - qby) * f);
  }
}

/** The point at t on a piece (the same parametrisation as `piece`). */
static void point_on(double ax, double ay, double cx, double cy, double bx, double by, double sm, double t,
                     double *ox, double *oy) {
  double a = (1 - sm) / 2, b = (1 + sm) / 2;
  double qax = cx + (ax - cx) * sm, qay = cy + (ay - cy) * sm;
  double qbx = cx + (bx - cx) * sm, qby = cy + (by - cy) * sm;
  if (t < a) {
    *ox = ax + ((qax - ax) * t) / a;
    *oy = ay + ((qay - ay) * t) / a;
    return;
  }
  if (t <= b && sm > 0) {
    double u = (t - a) / sm, v = 1 - u;
    *ox = v * v * qax + 2 * u * v * cx + u * u * qbx;
    *oy = v * v * qay + 2 * u * v * cy + u * u * qby;
    return;
  }
  double f = (t - b) / (1 - b);
  *ox = qbx + (bx - qbx) * f;
  *oy = qby + (by - qby) * f;
}

/** The knight: a point of light, the squares within its reach, and what a dead end leaves. */
static void draw_knight(State *s, double ox, double oy, double headX, double headY, double weight, double forks) {
  C2D *g = s->g;
  double cell = s->cell;
  int w = s->board.w;
  int dark = s->pal->dark;
  const Thread *a = s->current;
  int n = a->n;

  if (s->walking) {
    /* The squares it could go to from where it last stood; the tied ones a little longer. */
    int k = (int)fmin(n - 1, floor(s->p));
    double u = s->p - k;
    if (forks > 0 && k < n - 1) {
      int sq = a->path[k];
      double x = ox + (sq % w) * cell, y = oy + (sq / w) * cell;
      for (int pass = 0; pass < 2; pass++) {
        c2d_begin_path(g);
        for (int m = 0; m < 8; m++) {
          if (!((a->options[k] >> m) & 1) || m == a->move[k]) continue;
          if ((((a->tied[k] >> m) & 1) == 1) != (pass == 1)) continue;
          c2d_move_to(g, x + MOVES[m][0] * cell * 0.1, y + MOVES[m][1] * cell * 0.1);
          c2d_line_to(g, x + MOVES[m][0] * cell * 0.92, y + MOVES[m][1] * cell * 0.92);
        }
        c2d_global_alpha(g, forks * (pass ? 0.75 : 0.32) * (1 - u) * (1 - u));
        c2d_stroke_color(g, s->colours[LEVELS - 3]);
        c2d_line_width(g, fmax(0.5, weight * 0.5));
        c2d_stroke(g);
      }
      c2d_global_alpha(g, 1);
    }
    double r = fmin(cell * 2.6, 24 + cell * 0.8);
    C2DPaint glow = c2d_radial_gradient(headX, headY, 0, headX, headY, r);
    if (dark) {
      c2d_add_stop(&glow, 0, c2d_rgba8(255, 255, 255, 0.55));
      c2d_add_stop(&glow, 0.12, c2d_rgba8(255, 255, 255, 0.22));
      c2d_add_stop(&glow, 0.45, c2d_rgba8(255, 255, 255, 0.05));
      c2d_add_stop(&glow, 1, c2d_rgba8(255, 255, 255, 0));
      c2d_composite(g, C2D_LIGHTER);
    } else {
      c2d_add_stop(&glow, 0, c2d_rgba8(0, 0, 0, 0.30));
      c2d_add_stop(&glow, 0.3, c2d_rgba8(0, 0, 0, 0.07));
      c2d_add_stop(&glow, 1, c2d_rgba8(0, 0, 0, 0));
    }
    c2d_fill_paint(g, &glow);
    c2d_fill_rect(g, headX - r, headY - r, 2 * r, 2 * r);
    c2d_composite(g, C2D_SOURCE_OVER);
    c2d_fill_color(g, s->headColour);
    c2d_begin_path(g);
    c2d_arc(g, headX, headY, fmax(1.1, weight * 1.25), 0, TAU_, 0);
    c2d_fill(g);
    return;
  }

  if (!a->kept) {
    /* A dead end: the squares never reached show for a moment, and a ring opens where the knight stands. */
    double f = fmin(1, s->held / (STUCK_SECONDS * 60));
    double fade = (1 - f) * (1 - f);
    if (fade > 0.003) {
      c2d_fill_color(g, s->colours[LEVELS - 2]);
      c2d_global_alpha(g, 0.85 * fade);
      c2d_begin_path(g);
      double r = fmax(0.7, cell * 0.11);
      for (int i = 0; i < s->nmissed; i++) {
        int sq = s->missed[i];
        double x = ox + (sq % w) * cell, y = oy + (sq / w) * cell;
        c2d_move_to(g, x + r, y);
        c2d_arc(g, x, y, r, 0, TAU_, 0);
      }
      c2d_fill(g);
      int sq = a->path[n - 1];
      c2d_stroke_color(g, s->headColour);
      c2d_line_width(g, fmax(0.6, weight * 0.8));
      c2d_begin_path(g);
      c2d_arc(g, ox + (sq % w) * cell, oy + (sq / w) * cell, cell * (0.5 + 3 * smoothstep01(f)), 0, TAU_, 0);
      c2d_stroke(g);
      c2d_global_alpha(g, 1);
    }
  }
}

static void render(void *sp, const Frame *fr) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  C2D *g = s->g;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  const Board *board = &s->board;
  double cell = s->cell;
  int w = board->w;
  int dark = s->pal->dark;
  double time = fr->time + fr->alpha * fr->dt;
  int low = ctx->quality == Q_LOW;

  /* Ground. */
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_global_alpha(g, 1);
  c2d_fill_color(g, s->bg);
  c2d_fill_rect(g, 0, 0, width, height);
  double reach = sqrt(width * width + height * height) / 2;
  /* Two fills, one colour each: stops of different colours would pass through grey. */
  C2DPaint lift = c2d_radial_gradient(width / 2, height / 2, 0, width / 2, height / 2, reach * 0.7);
  C2DPaint fall = c2d_radial_gradient(width / 2, height / 2, reach * 0.45, width / 2, height / 2, reach);
  c2d_add_stop(&lift, 0, c2d_rgba8(255, 255, 255, dark ? 0.03 : 0.12));
  c2d_add_stop(&lift, 1, c2d_rgba8(255, 255, 255, 0));
  c2d_add_stop(&fall, 0, dark ? c2d_rgba8(0, 0, 0, 0) : c2d_rgba8(70, 50, 20, 0));
  c2d_add_stop(&fall, 1, dark ? c2d_rgba8(0, 0, 0, 0.5) : c2d_rgba8(70, 50, 20, 0.14));
  c2d_fill_paint(g, &lift);
  c2d_fill_rect(g, 0, 0, width, height);
  c2d_fill_paint(g, &fall);
  c2d_fill_rect(g, 0, 0, width, height);
  c2d_global_alpha(g, dark ? 0.016 : 0.05);
  c2d_composite(g, dark ? C2D_LIGHTER : C2D_MULTIPLY);
  c2d_fill_paint(g, &s->grain);
  c2d_fill_rect(g, 0, 0, width, height);
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);

  /* A slow drift of less than a square, against burn-in. */
  double driftX = 0.45 * cell * sin((TAU_ * time) / 97);
  double driftY = 0.45 * cell * sin((TAU_ * time) / 131 + 1);
  double ox = s->ox + driftX, oy = s->oy + driftY;

  double smooth = P_num(p, "smooth");
  double weight = P_num(p, "weight") * fmax(0.5, fmin(cell * 0.09, 1 + cell * 0.04));
  double sheen = P_num(p, "sheen");
  double forks = P_num(p, "forks");
  double ghosts = P_num(p, "ghosts");
  double angle = (hash_of(ctx->seed, 0x11c, 0, 0) / 4294967296.0) * TAU_ + (TAU_ * time) / LIGHT_PERIOD;
  double lx = cos(angle), ly = sin(angle);
  double q = s->p + 0.5;
  const int *owner = s->lace.owner;

  c2d_line_cap(g, C2D_ROUND);
  c2d_line_join(g, C2D_ROUND_JOIN);

  double headX = 0, headY = 0;

  for (int ti = 0; ti < s->lace.nthreads; ti++) {
    Thread *t = s->lace.threads[ti];
    const int *path = t->path;
    const uint8_t *tied = t->tied, *move = t->move;
    int n = t->n;
    int loop = t->kept && t->closed;
    int newest = t == s->current;
    int laying = newest && s->walking;
    double reachAt = newest ? q : HUGE_VAL;
    int laid = t->laid;
    int serial = t->serial;

    /* Tone of the thread as a whole. */
    double base, alpha = 1, thick = 1;
    if (laying)
      base = TONE_NEW;
    else if (t->kept)
      base = TONE_NEW + (TONE_OLD - TONE_NEW) * (newest ? 0 : smoothstep01(t->retired / SETTLE));
    else {
      double f = smoothstep01(t->retired / FADE);
      base = TONE_NEW + (TONE_GHOST - TONE_NEW) * f;
      alpha = 1 + (ghosts - 1) * f;
      thick = 1 - 0.3 * f;
    }
    if (alpha <= 0.004) continue;
    double lit = t->kept || laying ? sheen : sheen * 0.5;

    /* Tone level of every piece that still shows. */
    uint8_t *level = t->level;
    for (int i = 0; i < laid; i++) {
      if (owner[path[i]] != serial) {
        level[i] = 255;
        continue;
      }
      double sv = fabs((double)t->ux[i] * ly - (double)t->uy[i] * lx);
      double tone = base * (1 + lit * 1.5 * (sv * sv - 0.4));
      if (laying) {
        double age = (s->p - i) / COOL;
        double fresh = 1 / (1 + age * age);
        tone += (1 - tone) * fresh;
      }
      double lv = floor(tone * (LEVELS - 1) + 0.5);
      level[i] = (uint8_t)fmax(0, fmin(LEVELS - 1, lv));
    }

    /* The ways not taken: squares tied for the fewest ways on, and passed over. */
    if (forks > 0 && !low) {
      c2d_begin_path(g);
      for (int i = 0; i < laid && i < n - 1; i++) {
        if (level[i] == 255 || popcount8(tied[i]) < 2) continue;
        if (i + 1 > reachAt) continue;
        int sq = path[i];
        double x = ox + (sq % w) * cell, y = oy + (sq / w) * cell;
        for (int m = 0; m < 8; m++) {
          if (!((tied[i] >> m) & 1) || m == move[i]) continue;
          c2d_move_to(g, x + MOVES[m][0] * cell * 0.1, y + MOVES[m][1] * cell * 0.1);
          c2d_line_to(g, x + MOVES[m][0] * cell * 0.42, y + MOVES[m][1] * cell * 0.42);
        }
      }
      c2d_global_alpha(g, alpha * forks * (dark ? 0.7 : 0.6));
      c2d_stroke_color(g, s->colours[(int)floor((LEVELS - 1) * 0.4 + 0.5)]);
      c2d_line_width(g, fmax(0.5, weight * 0.45));
      c2d_stroke(g);
    }

    for (int l = 0; l < LEVELS; l++) {
      int any = 0;
      c2d_begin_path(g);
      for (int i = 0; i < laid; i++) {
        if (level[i] != l) continue;
        any = 1;
        int prev = i > 0 ? i - 1 : loop ? n - 1 : -1;
        int next = i < n - 1 ? i + 1 : loop ? 0 : -1;
        int sq = path[i];
        double cx0 = ox + (sq % w) * cell, cy0 = oy + (sq / w) * cell;
        double ax = cx0, ay = cy0, bx = cx0, by = cy0;
        if (prev >= 0) {
          int sp2 = path[prev];
          ax = (cx0 + ox + (sp2 % w) * cell) / 2;
          ay = (cy0 + oy + (sp2 / w) * cell) / 2;
        }
        if (next >= 0) {
          int sn = path[next];
          bx = (cx0 + ox + (sn % w) * cell) / 2;
          by = (cy0 + oy + (sn / w) * cell) / 2;
        }
        double th = reachAt - i;
        if (prev < 0) {
          /* The first square of an open thread: straight from the square to the first midpoint. */
          double tt = fmin(1, 2 * th - 1);
          if (tt > 0) piece(g, ax, ay, (ax + bx) / 2, (ay + by) / 2, bx, by, 1, 0, tt);
          if (laying && th < 1) {
            headX = ax + (bx - ax) * fmax(0, tt);
            headY = ay + (by - ay) * fmax(0, tt);
          }
        } else if (next < 0) {
          /* The last square of an open thread. */
          double tt = fmin(1, 2 * th);
          piece(g, ax, ay, (ax + bx) / 2, (ay + by) / 2, bx, by, 1, 0, tt);
          if (laying) {
            headX = ax + (bx - ax) * tt;
            headY = ay + (by - ay) * tt;
          }
        } else if (loop && i == 0) {
          /* The first square of a closed tour: its second half from the start, its first half at the very end. */
          if (th > 0.5) piece(g, ax, ay, cx0, cy0, bx, by, smooth, 0.5, fmin(1, th));
          double back = reachAt - n;
          if (back > 0) piece(g, ax, ay, cx0, cy0, bx, by, smooth, 0, fmin(0.5, back));
          if (laying && (th < 1 || back > 0)) {
            double tt = back > 0 ? fmin(0.5, back) : fmax(0.5, th);
            point_on(ax, ay, cx0, cy0, bx, by, smooth, tt, &headX, &headY);
          }
        } else {
          double tt = fmin(1, th);
          piece(g, ax, ay, cx0, cy0, bx, by, smooth, 0, tt);
          if (laying && th < 1) point_on(ax, ay, cx0, cy0, bx, by, smooth, tt, &headX, &headY);
        }
      }
      if (!any) continue;
      double tone = (double)l / (LEVELS - 1);
      c2d_stroke_color(g, s->colours[l]);
      if (dark && !low && tone > 0.5) {
        /* A soft bloom under the brighter threads. */
        c2d_composite(g, C2D_LIGHTER);
        c2d_global_alpha(g, alpha * 0.045 * tone);
        c2d_line_width(g, weight * thick * 4.6);
        c2d_stroke(g);
        c2d_composite(g, C2D_SOURCE_OVER);
      }
      c2d_global_alpha(g, alpha);
      c2d_line_width(g, weight * thick * (0.7 + 0.6 * tone));
      c2d_stroke(g);
    }
    c2d_global_alpha(g, 1);
  }

  draw_knight(s, ox, oy, headX, headY, weight, forks);
  c2d_present(g);
}

/* ────────────────────────────── resources ─────────────────────────────── */
static C2DColor css_rgb(const float c[3]) {
  return c2d_rgba8((int)floor(c[0] * 255.0 + 0.5), (int)floor(c[1] * 255.0 + 0.5), (int)floor(c[2] * 255.0 + 0.5),
                   1);
}

static void make_colours(State *s) {
  const Palette *pal = ss_palette(P_str(&s->ctx->params, "palette"));
  s->pal = pal;
  float c[3];
  ss_hex(pal->background, c);
  s->bg = css_rgb(c);
  /* The ramps are top-heavy; the exponent keeps the middle tones grey, so that white is rare. */
  for (int l = 0; l < LEVELS; l++) {
    ss_sample_ramp(pal->stops, pal->nstops, pow((double)l / (LEVELS - 1), 1.7), c);
    s->colours[l] = css_rgb(c);
  }
  ss_sample_ramp(pal->stops, pal->nstops, 1, c);
  s->headColour = css_rgb(c);
}

/** A tile of fine grain (integer hash), laid over the ground against banding. */
static void make_grain(State *s) {
  static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
  for (int i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
    uint8_t v = (uint8_t)(hash_of((uint32_t)i, 0x6a09u, 0, 0) & 255);
    data[i * 4] = v;
    data[i * 4 + 1] = v;
    data[i * 4 + 2] = v;
    data[i * 4 + 3] = 255;
  }
  s->grainTile = c2d_new(GRAIN_SIZE, GRAIN_SIZE);
  c2d_put_image_data(s->grainTile, data, GRAIN_SIZE, GRAIN_SIZE, 0, 0);
  s->grain = c2d_pattern(s->grainTile);
}

static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  make_colours(s);
  make_grain(s);
  reset(s);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
  /* A panel follows the proportion of the window; a new proportion is a new board. */
  Board b = board_spec(s);
  int same = b.w == s->board.w && b.h == s->board.h;
  board_free(&b);
  if (!same)
    reset(s);
  else
    layout(s);
}

static void destroy(void *sp) {
  State *s = sp;
  lace_free(&s->lace);
  board_free(&s->board);
  free(s->missed);
  c2d_free(s->grainTile);
  c2d_free(s->g);
}

const ArtDesc ART = {
    .id = "034",
    .slug = "the-tour-of-the-knight",
    .title = "The Tour of the Knight",
    .title_ko = "기사의 여행",
    .statement =
        "The knight’s tour is one of the oldest puzzles about paths: visit every square of the board once, "
        "moving only as the knight moves. Nobody finding a tour knows, square by square, whether the move "
        "just made has already ruined it. In 1823 H. C. von Warnsdorff gave a rule that needs no foresight at "
        "all: always go to the square from which the fewest moves lead on. It is a rule about what would "
        "otherwise be lost: the squares that are nearly cut off are visited while they can still be reached. "
        "It works astonishingly often, and it is not a proof; sometimes the knight arrives on a square with "
        "nothing left around it and the board not yet full. This work lets the rule run as it stands, on "
        "boards of thousands of squares, and lays the path down as one thread. The rule often cannot choose: "
        "about one step in four, two or more squares are equally poor in ways on. What breaks the tie decides "
        "almost everything. Break it toward the rim and the knight circles the board ring by ring and nearly "
        "always arrives; break it toward the middle and it nearly never does. A walk that fails is not "
        "unpicked. It stays where it lies, fainter, and the knight starts again over it, so that the lace on "
        "the board is always the latest thread to have passed each square, with the earlier ones showing "
        "through wherever nothing has come after.",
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
