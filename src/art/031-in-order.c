/*
 * 031 In Order — port of gallery/src/artworks/031-in-order.
 * Renderer: Canvas 2D (core/c2d). The cloth (sorting.ts) is a function of
 * seed, piece number and parameters in integers and doubles, ported line for
 * line; this file keeps the one clock — how much warp has passed the reed —
 * and draws, as artwork.ts does.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdlib.h>
#include <string.h>

#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#define TAU_ 6.283185307179586

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

/* ─────────────────────────────── sorting.ts ───────────────────────────── */
#define STAY 0
#define EXCHANGE 1
#define MOVE 2

enum { A_INSERTION = 0, A_SHELL, A_QUICK, A_MERGE, A_BITONIC, A_BRICK, NALGORITHMS };
static const char *const ALGORITHMS[NALGORITHMS] = {"insertion", "shell", "quick", "merge", "bitonic", "brick"};
/* Sorting networks: their comparators are laid out alike whether or not they exchange. */
static const int OBLIVIOUS[NALGORITHMS] = {1, 1, 0, 1, 1, 1};

typedef struct {
  int n, count;
  int *a, *b;
  uint8_t *kind;
} Trace;

typedef struct {
  int n;
  double *keys;
  int *a, *b;
  uint8_t *kind;
  int count, cap;
  int lastI, lastJ;
} Recorder;

static void rec_init(Recorder *r, const double *keys, int n) {
  memset(r, 0, sizeof *r);
  r->n = n;
  r->keys = malloc(sizeof(double) * (size_t)(n > 0 ? n : 1));
  memcpy(r->keys, keys, sizeof(double) * (size_t)n);
  r->lastI = r->lastJ = -1;
}

static void rec_push(Recorder *r, int i, int j, int kind) {
  if (r->count == r->cap) {
    r->cap = r->cap ? r->cap * 2 : 1024;
    r->a = realloc(r->a, sizeof(int) * (size_t)r->cap);
    r->b = realloc(r->b, sizeof(int) * (size_t)r->cap);
    r->kind = realloc(r->kind, (size_t)r->cap);
  }
  r->a[r->count] = i < j ? i : j;
  r->b[r->count] = i < j ? j : i;
  r->kind[r->count] = (uint8_t)kind;
  r->count++;
}

/* Is the key in lane i greater than the key in lane j? */
static int rec_greater(Recorder *r, int i, int j) {
  rec_push(r, i, j, STAY);
  r->lastI = i;
  r->lastJ = j;
  return r->keys[i] > r->keys[j];
}

/* The keys in lanes i and j change places. */
static void rec_exchange(Recorder *r, int i, int j) {
  if (i == j) return;
  int compared = (r->lastI == i && r->lastJ == j) || (r->lastI == j && r->lastJ == i);
  if (compared) r->kind[r->count - 1] = EXCHANGE;
  else rec_push(r, i, j, MOVE);
  r->lastI = -1;
  r->lastJ = -1;
  double k = r->keys[i];
  r->keys[i] = r->keys[j];
  r->keys[j] = k;
}

static void rec_order(Recorder *r, int i, int j) {
  if (rec_greater(r, i, j)) rec_exchange(r, i, j);
}

/* Hands the record over as a Trace (the recorder keeps only its keys). */
static Trace rec_trace(Recorder *r) {
  Trace t = {r->n, r->count, r->a, r->b, r->kind};
  r->a = r->b = NULL;
  r->kind = NULL;
  r->count = r->cap = 0;
  return t;
}

static void trace_free(Trace *t) {
  free(t->a);
  free(t->b);
  free(t->kind);
  t->a = t->b = NULL;
  t->kind = NULL;
}

static void sort_insertion(Recorder *r, int lo, int hi) {
  for (int k = lo + 1; k <= hi; k++) {
    for (int j = k; j > lo; j--) {
      if (!rec_greater(r, j - 1, j)) break;
      rec_exchange(r, j - 1, j);
    }
  }
}

static const int SHELL_GAPS[] = {1, 4, 10, 23, 57, 132, 301, 701, 1577, 3548};

static void sort_shell(Recorder *r) {
  for (int g = SS_COUNT(SHELL_GAPS) - 1; g >= 0; g--) {
    int h = SHELL_GAPS[g];
    if (h >= r->n) continue;
    for (int k = h; k < r->n; k++) {
      for (int j = k; j >= h; j -= h) {
        if (!rec_greater(r, j - h, j)) break;
        rec_exchange(r, j - h, j);
      }
    }
  }
}

#define QUICK_CUTOFF 3

static void sort_quick(Recorder *r) {
  int cap = 64, top = 0;
  int *stack = malloc(sizeof(int) * (size_t)cap);
  stack[top++] = 0;
  stack[top++] = r->n - 1;
  while (top > 0) {
    int hi = stack[--top];
    int lo = stack[--top];
    if (hi - lo + 1 <= QUICK_CUTOFF) {
      sort_insertion(r, lo, hi);
      continue;
    }
    int mid = (lo + hi) >> 1;
    rec_order(r, mid, hi);
    rec_order(r, mid, lo);
    rec_order(r, lo, hi);
    int i = lo + 1, j = hi - 1;
    for (;;) {
      while (i <= j && rec_greater(r, lo, i)) i++;
      while (i <= j && rec_greater(r, j, lo)) j--;
      if (i >= j) break;
      rec_exchange(r, i, j);
      i++;
      j--;
    }
    int p = i - 1;
    rec_exchange(r, lo, p);
    if (top + 4 > cap) {
      cap *= 2;
      stack = realloc(stack, sizeof(int) * (size_t)cap);
    }
    stack[top++] = p + 1;
    stack[top++] = hi;
    stack[top++] = lo;
    stack[top++] = p - 1;
  }
  free(stack);
}

static void merge_cmp(Recorder *r, int i, int j) {
  if (j < r->n) rec_order(r, i, j);
}
static void merge_odd_even(Recorder *r, int lo, int count, int step) {
  int twice = step * 2;
  if (twice < count) {
    merge_odd_even(r, lo, count, twice);
    merge_odd_even(r, lo + step, count, twice);
    for (int i = lo + step; i + step < lo + count; i += twice) merge_cmp(r, i, i + step);
  } else {
    merge_cmp(r, lo, lo + step);
  }
}
static void merge_sort(Recorder *r, int lo, int count) {
  if (count < 2 || lo >= r->n) return;
  int half = count >> 1;
  merge_sort(r, lo, half);
  merge_sort(r, lo + half, half);
  merge_odd_even(r, lo, count, 1);
}
static void sort_merge(Recorder *r) {
  int size = 1;
  while (size < r->n) size <<= 1;
  merge_sort(r, 0, size);
}

static void sort_bitonic(Recorder *r) {
  int n = r->n;
  int size = 1;
  while (size < n) size <<= 1;
  for (int s = 2; s <= size; s <<= 1) {
    for (int base = 0; base < n; base += s) {
      for (int i = 0; i < s >> 1; i++) {
        int j = base + s - 1 - i;
        if (j < n) rec_order(r, base + i, j);
      }
    }
    for (int m = s >> 1; m >= 2; m >>= 1) {
      int h = m >> 1;
      for (int base = 0; base < n; base += m) {
        for (int i = 0; i < h; i++) {
          if (base + i + h < n) rec_order(r, base + i, base + i + h);
        }
      }
    }
  }
}

static void sort_brick(Recorder *r) {
  for (int round = 0; round < r->n; round++) {
    for (int i = round & 1; i + 1 < r->n; i += 2) rec_order(r, i, i + 1);
  }
}

static void sort_with(int algorithm, Recorder *r) {
  switch (algorithm) {
  case A_INSERTION: sort_insertion(r, 0, r->n - 1); break;
  case A_SHELL: sort_shell(r); break;
  case A_QUICK: sort_quick(r); break;
  case A_MERGE: sort_merge(r); break;
  case A_BITONIC: sort_bitonic(r); break;
  default: sort_brick(r); break;
  }
}

/* Run an algorithm on a row of keys and return what it did. */
static Trace run_sort(int algorithm, const double *keys, int n) {
  Recorder r;
  rec_init(&r, keys, n);
  sort_with(algorithm, &r);
  Trace t = rec_trace(&r);
  free(r.keys);
  return t;
}

enum { D_SHUFFLE = 0, D_REVERSE, D_SLIGHT };
#define SLIGHT_SWAPS 2

static void disarrange(int kind, Recorder *r, Rng *rng) {
  int n = r->n;
  if (kind == D_REVERSE) {
    for (int i = 0; i < n >> 1; i++) rec_exchange(r, i, n - 1 - i);
  } else if (kind == D_SLIGHT) {
    if (n < 2) return;
    for (int m = 0; m < SLIGHT_SWAPS * n; m++) {
      int i = rng_int(rng, 0, n - 2);
      rec_exchange(r, i, i + 1);
    }
  } else {
    for (int i = n - 1; i > 0; i--) rec_exchange(r, i, rng_int(rng, 0, i));
  }
}

#define KNOT 1.0
#define TURN 1.0
#define THROW 0.4

static double span_of(int kind, int distance, double slope, int even) {
  return kind == STAY && !even ? KNOT : slope * distance + TURN;
}

static void place(const Trace *trace, int from, int to, double slope, double *free_, double *start, double *span,
                  int even) {
  for (int e = from; e < to; e++) {
    int a = trace->a[e], b = trace->b[e];
    double s = free_[a] > free_[b] ? free_[a] : free_[b];
    double l = span_of(trace->kind[e], b - a, slope, even);
    start[e] = s;
    span[e] = l;
    free_[a] = s + l;
    free_[b] = s + l;
  }
}

static double ramp(double u, double turn) {
  if (u <= 0) return 0;
  if (u >= 1) return 1;
  double k = 1 / (2 * turn * (1 - turn));
  if (u < turn) return k * u * u;
  if (u > 1 - turn) return 1 - k * (1 - u) * (1 - u);
  return (u - turn / 2) / (1 - turn);
}

static double turn_of(double span) { return fmin(0.5, TURN / span); }

typedef struct {
  int threads, algorithm, disorder, unweave; /* unweave −1: thrown */
  double slope, rest;
} ClothSpec;

typedef struct {
  int n, count, split, algorithm;
  int *ta, *tb;
  uint8_t *tkind;
  double *start, *span;
  double sortStart, sortEnd, length;
  int *moveAt, *moveFrom, *moveTo;
  double *moveStart, *moveSpan;
  int *knotAt, *knotLane;
  double *knotTime;
} Cloth;

static Rng piece_rng(uint32_t seed, int index) {
  Rng r;
  rng_init(&r, ss_hash32(seed ^ ((uint32_t)index * 0x9e3779b1u)));
  return r;
}

static double *disorder_of(int kind, int n, uint32_t seed, int index) {
  double *identity = malloc(sizeof(double) * (size_t)(n > 0 ? n : 1));
  for (int i = 0; i < n; i++) identity[i] = i;
  Recorder r;
  rec_init(&r, identity, n);
  Rng rng = piece_rng(seed, index);
  disarrange(kind, &r, &rng);
  free(identity);
  free(r.a);
  free(r.b);
  free(r.kind);
  return r.keys;
}

static void cloth_free(Cloth *c) {
  if (!c) return;
  free(c->ta);
  free(c->tb);
  free(c->tkind);
  free(c->start);
  free(c->span);
  free(c->moveAt);
  free(c->moveFrom);
  free(c->moveTo);
  free(c->moveStart);
  free(c->moveSpan);
  free(c->knotAt);
  free(c->knotLane);
  free(c->knotTime);
  free(c);
}

#define ALLOC(T, n) ((T *)calloc((size_t)((n) > 0 ? (n) : 1), sizeof(T)))

/* Weave one piece. A function of (spec, seed, index) only. */
static Cloth *weave(const ClothSpec *spec, uint32_t seed, int index) {
  int n = spec->threads;
  double *identity = ALLOC(double, n);
  for (int i = 0; i < n; i++) identity[i] = i;
  double *free_ = ALLOC(double, n);

  /* out of order */
  Trace undo;
  double *undoStart, *undoSpan;
  double undoEnd = 0;
  double *disorder;
  if (spec->unweave >= 0) {
    disorder = disorder_of(spec->disorder, n, seed, index);
    Trace forward = run_sort(spec->unweave, disorder, n);
    double *start = ALLOC(double, forward.count), *span = ALLOC(double, forward.count);
    place(&forward, 0, forward.count, spec->slope, free_, start, span, OBLIVIOUS[spec->unweave]);
    for (int i = 0; i < n; i++)
      if (free_[i] > undoEnd) undoEnd = free_[i];
    int c = forward.count;
    undo.n = n;
    undo.count = c;
    undo.a = ALLOC(int, c);
    undo.b = ALLOC(int, c);
    undo.kind = ALLOC(uint8_t, c);
    undoStart = ALLOC(double, c);
    undoSpan = ALLOC(double, c);
    for (int e = 0; e < c; e++) {
      int f = c - 1 - e;
      undo.a[e] = forward.a[f];
      undo.b[e] = forward.b[f];
      undo.kind[e] = forward.kind[f];
      undoSpan[e] = span[f];
      undoStart[e] = fmax(0, undoEnd - start[f] - span[f]);
    }
    free(start);
    free(span);
    trace_free(&forward);
  } else {
    Recorder r;
    rec_init(&r, identity, n);
    Rng rng = piece_rng(seed, index);
    disarrange(spec->disorder, &r, &rng);
    disorder = r.keys;
    undo = rec_trace(&r);
    undoStart = ALLOC(double, undo.count);
    undoSpan = ALLOC(double, undo.count);
    place(&undo, 0, undo.count, spec->slope * THROW, free_, undoStart, undoSpan, 0);
    for (int i = 0; i < n; i++)
      if (free_[i] > undoEnd) undoEnd = free_[i];
  }
  int split = undo.count;

  /* and back */
  Trace sort = run_sort(spec->algorithm, disorder, n);
  int count = split + sort.count;
  Cloth *c = calloc(1, sizeof(Cloth));
  c->n = n;
  c->count = count;
  c->split = split;
  c->algorithm = spec->algorithm;
  c->ta = ALLOC(int, count);
  c->tb = ALLOC(int, count);
  c->tkind = ALLOC(uint8_t, count);
  memcpy(c->ta, undo.a, sizeof(int) * (size_t)split);
  memcpy(c->tb, undo.b, sizeof(int) * (size_t)split);
  memcpy(c->tkind, undo.kind, (size_t)split);
  memcpy(c->ta + split, sort.a, sizeof(int) * (size_t)sort.count);
  memcpy(c->tb + split, sort.b, sizeof(int) * (size_t)sort.count);
  memcpy(c->tkind + split, sort.kind, (size_t)sort.count);
  c->start = ALLOC(double, count);
  c->span = ALLOC(double, count);
  memcpy(c->start, undoStart, sizeof(double) * (size_t)split);
  memcpy(c->span, undoSpan, sizeof(double) * (size_t)split);
  double sortStart = undoEnd + spec->rest;
  for (int i = 0; i < n; i++) free_[i] = sortStart;
  Trace whole = {n, count, c->ta, c->tb, c->tkind};
  place(&whole, split, count, spec->slope, free_, c->start, c->span, OBLIVIOUS[spec->algorithm]);
  double sortEnd = sortStart;
  for (int i = 0; i < n; i++)
    if (free_[i] > sortEnd) sortEnd = free_[i];

  /* Follow every thread through the piece. */
  int *moves = ALLOC(int, n), *knots = ALLOC(int, n), *lane = ALLOC(int, n);
  for (int i = 0; i < n; i++) lane[i] = i;
  for (int e = 0; e < count; e++) {
    int a = c->ta[e], b = c->tb[e];
    if (c->tkind[e] == STAY) {
      knots[lane[a]]++;
      knots[lane[b]]++;
    } else {
      moves[lane[a]]++;
      moves[lane[b]]++;
      int k = lane[a];
      lane[a] = lane[b];
      lane[b] = k;
    }
  }
  c->moveAt = ALLOC(int, n + 1);
  c->knotAt = ALLOC(int, n + 1);
  for (int k = 0; k < n; k++) {
    c->moveAt[k + 1] = c->moveAt[k] + moves[k];
    c->knotAt[k + 1] = c->knotAt[k] + knots[k];
  }
  int nm = c->moveAt[n], nk = c->knotAt[n];
  c->moveStart = ALLOC(double, nm);
  c->moveSpan = ALLOC(double, nm);
  c->moveFrom = ALLOC(int, nm);
  c->moveTo = ALLOC(int, nm);
  c->knotTime = ALLOC(double, nk);
  c->knotLane = ALLOC(int, nk);
  memset(moves, 0, sizeof(int) * (size_t)n);
  memset(knots, 0, sizeof(int) * (size_t)n);
  for (int i = 0; i < n; i++) lane[i] = i;
  for (int e = 0; e < count; e++) {
    int a = c->ta[e], b = c->tb[e];
    if (c->tkind[e] == STAY) {
      int ls[2] = {a, b};
      for (int q = 0; q < 2; q++) {
        int l = ls[q];
        int k = lane[l];
        int at = c->knotAt[k] + knots[k]++;
        c->knotTime[at] = c->start[e] + c->span[e] / 2;
        c->knotLane[at] = l;
      }
    } else {
      int ka = lane[a], kb = lane[b];
      int at = c->moveAt[ka] + moves[ka]++;
      c->moveStart[at] = c->start[e];
      c->moveSpan[at] = c->span[e];
      c->moveFrom[at] = a;
      c->moveTo[at] = b;
      at = c->moveAt[kb] + moves[kb]++;
      c->moveStart[at] = c->start[e];
      c->moveSpan[at] = c->span[e];
      c->moveFrom[at] = b;
      c->moveTo[at] = a;
      lane[a] = kb;
      lane[b] = ka;
    }
  }
  c->sortStart = sortStart;
  c->sortEnd = sortEnd;
  c->length = sortEnd + spec->rest;

  free(moves);
  free(knots);
  free(lane);
  free(undoStart);
  free(undoSpan);
  trace_free(&undo);
  trace_free(&sort);
  free(disorder);
  free(identity);
  free(free_);
  return c;
}

/* Index of the first entry in [lo, hi) of an ascending array that is ≥ value. */
static int lower_bound(const double *values, double value, int lo, int hi) {
  while (lo < hi) {
    int m = (lo + hi) >> 1;
    if (values[m] < value) lo = m + 1;
    else hi = m;
  }
  return lo;
}

/* The first crossing of thread k that has not ended by time t (or moveAt[k+1]). */
static int first_move(const Cloth *c, int k, double t) {
  int lo = c->moveAt[k], hi = c->moveAt[k + 1];
  while (lo < hi) {
    int m = (lo + hi) >> 1;
    if (c->moveStart[m] + c->moveSpan[m] <= t) lo = m + 1;
    else hi = m;
  }
  return lo;
}

/* Where thread k lies at time t, in lanes (fractional while it is crossing). */
static double lane_at(const Cloth *c, int k, double t) {
  int m = first_move(c, k, t);
  if (m == c->moveAt[k + 1]) return m == c->moveAt[k] ? k : c->moveTo[m - 1];
  int from = c->moveFrom[m];
  double s = c->moveStart[m];
  if (t <= s) return from;
  double l = c->moveSpan[m];
  return from + (c->moveTo[m] - from) * ramp((t - s) / l, turn_of(l));
}

/* Which algorithm weaves piece `index`: with choice −1 ('all') the six take turns in an order the seed draws. */
static int algorithm_for(uint32_t seed, int index, int choice) {
  if (choice >= 0) return choice;
  const int count = NALGORITHMS;
  int round = (int)floor((double)index / count);
  int turn = index - round * count;
  Rng rng;
  rng_init(&rng, ss_hash32(seed ^ ((uint32_t)round * 0x85ebca6bu) ^ 0x51ed270bu));
  int order[NALGORITHMS];
  for (int i = 0; i < count; i++) order[i] = i;
  for (int i = count - 1; i > 0; i--) {
    int j = rng_int(&rng, 0, i);
    int t = order[i];
    order[i] = order[j];
    order[j] = t;
  }
  return order[turn];
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
#define OPEN_AT 0.42
#define KEEP_BEHIND 8
#define LOOSE_FADE 0.5
#define SLUB 0.09
#define KNOT_HALF 0.27
#define SWAY 0.012
#define SWAY_PERIOD 211.0
#define REED_PERIOD 173.0
#define GRAIN_SIZE 128
#define CACHE 16
#define MAX_THREADS 512

static const ParamDef PARAMS[] = {
    {"algorithm", P_STR, 0, "all"},  {"disorder", P_STR, 0, "shuffle"}, {"undoing", P_STR, 0, "unwoven"},
    {"threads", P_NUM, 160},         {"slope", P_NUM, 1.2},             {"rest", P_NUM, 24},
    {"pace", P_NUM, 8},              {"reed", P_NUM, 0.74},             {"scale", P_NUM, 0.78},
    {"weight", P_NUM, 0.72},         {"relief", P_NUM, 0.6},            {"knots", P_NUM, 0.8},
    {"dye", P_STR, 0, "gradient"},   {"palette", P_STR, 0, "vermilion"},
};

static const RefDef REFS[] = {
    {196800, ""},
    {195900, "algorithm=insertion disorder=reverse undoing=thrown threads=120"},
    {195400, "algorithm=brick palette=gilt"},
    {196801, "algorithm=bitonic dye=halves palette=ink"},
    {196107, "algorithm=quick palette=cyanotype"},
    {196802, "algorithm=bitonic disorder=reverse palette=rose"},
};

typedef struct {
  const Cloth *cloth;
  double origin; /* time of the piece's beginning, relative to the reed's piece (≤ 0) */
} Piece;

typedef struct {
  const ArtCtx *ctx;
  C2D *g, *grainTile;
  C2DPaint grain;

  /* the clock (the whole simulation state) */
  int index;
  double offset;

  int cacheIndex[CACHE];
  Cloth *cache[CACHE];
  Piece pieces[KEEP_BEHIND + 2];
  int npieces;

  /* colour */
  const Palette *pal;
  int nthreads;
  C2DColor body[MAX_THREADS], light[MAX_THREADS], knot[MAX_THREADS];
  float girth[MAX_THREADS];
  C2DColor shade, bg;
  float ground[3];

  /* frame geometry, set by render() for the path builders */
  double pitch, reedX, laneY, tLeft, tReed, xEnd;
} State;

static int threads_of(const ArtCtx *ctx) {
  int n = (int)P_num(&ctx->params, "threads");
  return n < 2 ? 2 : n > MAX_THREADS ? MAX_THREADS : n;
}

/* Piece `index` of the cloth (woven on first use; a function of seed, index and parameters). */
static const Cloth *cloth_at(State *s, int index) {
  for (int i = 0; i < CACHE; i++)
    if (s->cache[i] && s->cacheIndex[i] == index) return s->cache[i];
  const Params *p = &s->ctx->params;
  int choice = -1;
  for (int a = 0; a < NALGORITHMS; a++)
    if (P_is(p, "algorithm", ALGORITHMS[a])) choice = a;
  ClothSpec spec;
  spec.threads = threads_of(s->ctx);
  spec.algorithm = algorithm_for(s->ctx->seed, index, choice);
  spec.disorder = P_is(p, "disorder", "reverse") ? D_REVERSE : P_is(p, "disorder", "slight") ? D_SLIGHT : D_SHUFFLE;
  spec.unweave = P_is(p, "undoing", "unwoven") ? algorithm_for(s->ctx->seed, index - 1, choice) : -1;
  spec.slope = P_num(p, "slope");
  spec.rest = P_num(p, "rest");
  Cloth *c = weave(&spec, s->ctx->seed, index);
  /* A free slot, else the piece farthest from the reed's (the result does not depend on the cache). */
  int slot = -1, far = -1;
  for (int i = 0; i < CACHE; i++) {
    if (!s->cache[i]) {
      slot = i;
      break;
    }
    int d = abs(s->cacheIndex[i] - s->index);
    if (s->cacheIndex[i] > s->index + 1) d += 1000;
    if (d > far) {
      far = d;
      slot = i;
    }
  }
  cloth_free(s->cache[slot]);
  s->cache[slot] = c;
  s->cacheIndex[slot] = index;
  return c;
}

static void cache_clear(State *s) {
  for (int i = 0; i < CACHE; i++) {
    cloth_free(s->cache[i]);
    s->cache[i] = NULL;
  }
}

static C2DColor css3(const float c[3], double alpha) {
  return c2d_rgba8((int)jround(c[0] * 255), (int)jround(c[1] * 255), (int)jround(c[2] * 255), alpha);
}
static void mix3(const float a[3], const float b[3], double t, float out[3]) {
  for (int i = 0; i < 3; i++) out[i] = (float)(a[i] + (b[i] - a[i]) * t);
}

/* Dye the threads: thread k is the k-th in order, and its colour says so. */
static void dress(State *s) {
  const Params *p = &s->ctx->params;
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->pal = pal;
  int n = threads_of(s->ctx);
  s->nthreads = n;
  float first[3], last[3], white[3] = {1, 1, 1}, black[3] = {0, 0, 0}, colour[3], tmp[3], dim[3], lit[3];
  ss_hex(pal->background, s->ground);
  s->bg = css3(s->ground, 1);
  ss_hex(pal->stops[0], first);
  ss_hex(pal->stops[pal->nstops - 1], last);
  for (int k = 0; k < n; k++) {
    double rank = n > 1 ? (double)k / (n - 1) : 0.5;
    double t = rank;
    if (P_is(p, "dye", "halves")) t = k < n / 2.0 ? 0.1 : 0.9;
    else if (P_is(p, "dye", "bands")) t = (fmin(5, floor(rank * 6)) + 0.5) / 6;
    ss_sample_ramp(pal->stops, pal->nstops, t, colour);
    s->body[k] = css3(colour, 1);
    mix3(colour, white, pal->dark ? 0.22 : 0.3, tmp);
    s->light[k] = css3(tmp, 0.55);
    /* A knot is a tighter, darker place in the thread; on the darkest threads it catches the light instead. */
    if (pal->dark) {
      mix3(colour, s->ground, 0.4, dim);
      mix3(colour, white, 0.4, lit);
    } else {
      mix3(colour, last, 0.4, dim);
      mix3(colour, first, 0.5, lit);
    }
    int farFromDim = pal->dark ? t > 0.3 : t < 0.7;
    s->knot[k] = css3(farFromDim ? dim : lit, 1);
    s->girth[k] = (float)(1 + SLUB * (2 * (ss_hash32(s->ctx->seed ^ ((uint32_t)(k + 1) * 0x9e3779b1u)) / 4294967296.0) - 1));
  }
  if (pal->dark) {
    s->shade = css3(black, 0.5);
  } else {
    mix3(last, black, 0.3, tmp);
    s->shade = css3(tmp, 0.3);
  }
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  s->offset += P_num(&s->ctx->params, "pace") * f->dt;
  for (int guard = 0; guard < 64; guard++) {
    double length = cloth_at(s, s->index)->length;
    if (s->offset < length) break;
    s->offset -= length;
    s->index++;
  }
}

/* ─────────────────────────────── drawing ──────────────────────────────── */

/*
 * Add thread k's course across the window to the current path: straight
 * along its lane, across to another lane at every exchange, and from the
 * reed to the edge of the frame straight on from wherever it then is.
 * With `crossings`, only the stretches where it changes lane.
 */
static void thread(State *s, int k, int crossings, double dy) {
  C2D *g = s->g;
  double pitch = s->pitch;
  double y0 = s->laneY + 0.5 * pitch + dy;
  double x0 = s->reedX - s->tReed * pitch;
  int last = s->npieces - 1;
  double lane = lane_at(s->pieces[0].cloth, k, s->tLeft - s->pieces[0].origin);
  if (!crossings) c2d_move_to(g, x0 + s->tLeft * pitch, y0 + lane * pitch);

  for (int p = 0; p <= last; p++) {
    const Cloth *cloth = s->pieces[p].cloth;
    double origin = s->pieces[p].origin;
    double stop = p == last ? s->tReed : INFINITY;
    int end = cloth->moveAt[k + 1];
    for (int m = first_move(cloth, k, s->tLeft - origin); m < end; m++) {
      double st = cloth->moveStart[m] + origin;
      if (st >= stop) break;
      double l = cloth->moveSpan[m];
      int from = cloth->moveFrom[m], to = cloth->moveTo[m];
      double turn = l < 2 * TURN ? l / 2 : TURN;
      /* Share of the way made in each turn (see `ramp`). */
      double a = turn / l;
      double gg = a / (2 * (1 - a));
      double yFrom = y0 + from * pitch;
      double yTo = y0 + to * pitch;
      double yIn = yFrom + (yTo - yFrom) * gg;
      double yOut = yTo - (yTo - yFrom) * gg;
      double xs = x0 + st * pitch;
      double xIn = xs + turn * pitch;
      double xOut = xs + (l - turn) * pitch;
      if (crossings) c2d_move_to(g, xs, yFrom);
      else c2d_line_to(g, xs, yFrom);

      if (st + l <= stop) {
        c2d_quadratic_curve_to(g, xs + 0.5 * turn * pitch, yFrom, xIn, yIn);
        c2d_line_to(g, xOut, yOut);
        c2d_quadratic_curve_to(g, xOut + 0.5 * turn * pitch, yTo, xs + l * pitch, yTo);
        lane = to;
        continue;
      }
      /* The reed is in the middle of this crossing: draw as far as it has come. */
      double xr = x0 + stop * pitch;
      double into = stop - st;
      double yr;
      if (into < turn) {
        double u = into / turn;
        yr = yFrom + (yIn - yFrom) * u * u;
        c2d_quadratic_curve_to(g, xs + 0.5 * into * pitch, yFrom, xr, yr);
      } else if (into <= l - turn) {
        c2d_quadratic_curve_to(g, xs + 0.5 * turn * pitch, yFrom, xIn, yIn);
        double u = l - 2 * turn > 0 ? (into - turn) / (l - 2 * turn) : 0;
        yr = yIn + (yOut - yIn) * u;
        c2d_line_to(g, xr, yr);
      } else {
        c2d_quadratic_curve_to(g, xs + 0.5 * turn * pitch, yFrom, xIn, yIn);
        c2d_line_to(g, xOut, yOut);
        double u = (into - (l - turn)) / turn;
        yr = (1 - u) * (1 - u) * yOut + (1 - (1 - u) * (1 - u)) * yTo;
        c2d_quadratic_curve_to(g, xOut + 0.5 * u * turn * pitch, yOut + (yTo - yOut) * u, xr, yr);
      }
      lane = (yr - y0) / pitch;
      break;
    }
  }
  if (!crossings) c2d_line_to(g, s->xEnd, y0 + lane * pitch);
}

/* Add the knots of thread k in the window to the current path. */
static void knots_of(State *s, int k) {
  C2D *g = s->g;
  double pitch = s->pitch;
  double y0 = s->laneY + 0.5 * pitch;
  double x0 = s->reedX - s->tReed * pitch;
  double half = KNOT_HALF * pitch;
  int last = s->npieces - 1;
  for (int p = 0; p <= last; p++) {
    const Cloth *cloth = s->pieces[p].cloth;
    double origin = s->pieces[p].origin;
    double stop = (p == last ? s->tReed : INFINITY) - origin;
    int end = cloth->knotAt[k + 1];
    for (int i = lower_bound(cloth->knotTime, s->tLeft - origin, cloth->knotAt[k], end); i < end; i++) {
      double t = cloth->knotTime[i];
      if (t >= stop) break;
      double x = x0 + (t + origin) * pitch;
      double y = y0 + cloth->knotLane[i] * pitch;
      c2d_move_to(g, x - half, y);
      c2d_line_to(g, x + half, y);
    }
  }
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  C2D *g = s->g;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int n = threads_of(ctx);
  if (s->nthreads != n) dress(s);

  /* composition: the warp runs along the long side */
  int upright = height > width;
  double lng = upright ? height : width;
  double shrt = upright ? width : height;
  double breadth = P_num(p, "scale") * shrt;
  double pitch = breadth / n;
  double time = f->time + f->alpha * f->dt;
  double phase = (TAU_ * (ctx->seed % 1000)) / 1000;
  double reed = fmin(1, P_num(p, "reed") + SWAY * sin((TAU_ * time) / REED_PERIOD + 2 * phase)) * lng;
  s->pitch = pitch;
  s->reedX = reed;
  s->laneY = (shrt - breadth) / 2 + SWAY * shrt * sin((TAU_ * time) / SWAY_PERIOD + phase);
  s->xEnd = lng + 4 * pitch;

  /* which pieces are in the window */
  double offset = s->offset + P_num(p, "pace") * f->alpha * f->dt;
  int index = s->index;
  double length = cloth_at(s, index)->length;
  if (offset >= length) {
    offset -= length;
    index++;
  }
  s->tReed = offset;
  s->tLeft = offset - reed / pitch - 2;
  /* Behind the reed's piece, as many as reach the left edge (oldest first). */
  const Cloth *behind[KEEP_BEHIND];
  double origins[KEEP_BEHIND];
  int nb = 0;
  {
    const Cloth *cur = cloth_at(s, index);
    double origin = 0;
    for (int i = index - 1; origin > s->tLeft && index - i <= KEEP_BEHIND; i--) {
      const Cloth *c = cloth_at(s, i);
      origin -= c->length;
      behind[nb] = c;
      origins[nb] = origin;
      nb++;
    }
    /* cloth_at may have evicted nothing we hold: the cache keeps the KEEP_BEHIND + 2 nearest. */
    s->npieces = 0;
    for (int i = nb - 1; i >= 0; i--) {
      s->pieces[s->npieces].cloth = behind[i];
      s->pieces[s->npieces].origin = origins[i];
      s->npieces++;
    }
    s->pieces[s->npieces].cloth = cur;
    s->pieces[s->npieces].origin = 0;
    s->npieces++;
  }

  /* ground */
  c2d_set_transform(g, dpr, 0, 0, dpr, 0, 0);
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_fill_color(g, s->bg);
  c2d_fill_rect(g, 0, 0, width, height);
  if (upright) c2d_transform(g, 0, 1, 1, 0, 0, 0);

  /* the threads, the least first: the greater passes over the lesser */
  double weight = P_num(p, "weight");
  double relief = P_num(p, "relief");
  double knots = P_num(p, "knots");
  int fine = pitch * weight * dpr < 2.2 || ctx->quality == Q_LOW;
  c2d_line_join(g, C2D_ROUND_JOIN);
  for (int k = 0; k < n; k++) {
    double w = fmax(0.75 / dpr, pitch * weight * s->girth[k]);
    if (relief > 0) {
      c2d_line_cap(g, C2D_BUTT);
      c2d_stroke_color(g, s->shade);
      c2d_global_alpha(g, relief);
      c2d_line_width(g, w + 0.5 * pitch);
      c2d_begin_path(g);
      thread(s, k, 1, 0.16 * pitch);
      c2d_stroke(g);
      c2d_global_alpha(g, 1);
    }
    c2d_line_cap(g, C2D_BUTT);
    c2d_stroke_color(g, s->body[k]);
    c2d_line_width(g, w);
    c2d_begin_path(g);
    thread(s, k, 0, 0);
    c2d_stroke(g);
    if (!fine) {
      c2d_stroke_color(g, s->light[k]);
      c2d_line_width(g, w * 0.3);
      c2d_begin_path(g);
      thread(s, k, 0, -0.2 * w);
      c2d_stroke(g);
    }
    if (knots > 0) {
      c2d_stroke_color(g, s->knot[k]);
      c2d_global_alpha(g, knots);
      c2d_line_width(g, w);
      c2d_begin_path(g);
      knots_of(s, k);
      c2d_stroke(g);
      c2d_global_alpha(g, 1);
    }
  }

  /* the loose warp beyond the reed sinks into the ground */
  if (reed < lng) {
    C2DPaint veil = c2d_linear_gradient(reed, 0, lng, 0);
    c2d_add_stop(&veil, 0, c2d_rgba8((int)jround(s->ground[0] * 255), (int)jround(s->ground[1] * 255),
                                     (int)jround(s->ground[2] * 255), 0));
    c2d_add_stop(&veil, 1, c2d_rgba8((int)jround(s->ground[0] * 255), (int)jround(s->ground[1] * 255),
                                     (int)jround(s->ground[2] * 255), LOOSE_FADE));
    c2d_fill_paint(g, &veil);
    c2d_fill_rect(g, reed, 0, lng - reed, shrt);
  }

  c2d_set_transform(g, dpr, 0, 0, dpr, 0, 0);
  if (ctx->quality != Q_LOW) {
    c2d_save(g);
    c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
    c2d_fill_paint(g, &s->grain);
    c2d_fill_rect(g, 0, 0, ctx->w, ctx->h);
    c2d_restore(g);
  }
  c2d_present(g);
}

/* ────────────────────────────── resources ─────────────────────────────── */
static void build_grain(State *s) {
  static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
  /* Fixed pattern (not seed-dependent): it is at the threshold of visibility. */
  uint32_t h = 0x9e3779b9u;
  for (int i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12)) * 0x297a2d39u;
    h ^= h >> 15;
    uint8_t v = (h & 1) ? 255 : 0;
    data[i * 4] = v;
    data[i * 4 + 1] = v;
    data[i * 4 + 2] = v;
    data[i * 4 + 3] = 4;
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
  build_grain(s);
  /* reset() */
  cache_clear(s);
  s->index = 0;
  const Cloth *first = cloth_at(s, 0);
  s->offset = first->sortStart + OPEN_AT * (first->sortEnd - first->sortStart);
  dress(s);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
}

static void destroy(void *sp) {
  State *s = sp;
  cache_clear(s);
  c2d_free(s->grainTile);
  c2d_free(s->g);
}

const ArtDesc ART = {
    .id = "031",
    .slug = "in-order",
    .title = "In Order",
    .title_ko = "차례",
    .statement =
        "To put things in order without knowing where they belong, one can do very little: hold two of them side "
        "by side, see which is greater, and perhaps make them change places. Every sorting method that looks only "
        "at comparisons is a way of deciding which two to hold up next. This work gives that poverty of means a "
        "material. The things are threads of a warp, dyed from pale to dark by the place they should end in; an "
        "exchange is the crossing of two threads, and the greater always passes over the lesser, so that each "
        "crossing shows which way its comparison fell. A comparison that changed nothing is not thrown away: it "
        "stays on both threads as a knot. What comes off the loom is therefore not a picture of the result — the "
        "result is always the same plain gradient — but of the way there, and of everything that was asked on "
        "the way and answered “stay”. Six methods take turns. Those that only ever compare neighbours weave a "
        "close lattice in which every disordered pair meets exactly once; the sorting networks, which decide in "
        "advance whom to compare, send whole ribbons across the cloth; quicksort keeps dividing. Between two "
        "orders the cloth is unwoven by running a sort backwards, so that order is lost by the same crossings by "
        "which it is found.",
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
