/*
 * 026 Erased Wanderings — port of gallery/src/artworks/026-erased-wanderings.
 * Renderer: Canvas 2D (core/c2d). Wilson's algorithm (wilson.ts) runs in
 * integers and the lattice (lattice.ts) in + − × ÷ √ on doubles, exactly as
 * the original, so a seed and the window's proportions give the same walks
 * and the same mazes. This file keeps the clock, remembers the erased loops
 * and draws, as artwork.ts does.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdlib.h>
#include <string.h>

/* The gallery's arithmetic is IEEE double without fused multiply-adds (the
 * starting orders sort by squared distance, where ties matter). */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#define TAU_ 6.283185307179586

/* ── time (all at Tempo 1) ── */
#define RATE_BARE 12.0
#define RATE_GROWN 32.0
#define IMPATIENCE 3.0
#define FILL_SECONDS 45.0
#define PAUSE_MAX 80.0
#define HEAT 100.0
#define TARNISH 420.0

/* ── what was erased ── */
#define GHOST_POINTS (1 << 16)
#define GHOST_LOOPS (1 << 14)
#define GHOST_LEVELS 8
#define FLARE 45.0
#define FLARE_LEVELS 5
#define HAZE_WIDTH 1.5
#define HAZE_GRAIN 1.0

/* ── the lights that run the maze while it rests ── */
#define ROUTES 6
#define ROUTE_SPEED 200.0
#define ROUTE_MIN 2.5
#define ROUTE_MAX 8.0
#define ROUTE_FADE 3.0

/* ── drawing ── */
#define WIDTHS 8
#define TONES 20
#define KEYS (WIDTHS * TONES)
#define MARGIN 0.022
#define GRAIN_SIZE 128

/* ── lattice.ts ── */
#define SQRT3 1.7320508075688772
#define MEDALLION_STRETCH 1.7
#define RING_HOLE 0.46
#define ASPECT_MIN 0.42
#define ASPECT_MAX 3.6
#define PI_ 3.141592653589793

enum { K_SQUARE = 0, K_TRIANGULAR, K_HONEYCOMB };
enum { S_SHEET = 0, S_MEDALLION, S_RING };
enum { O_SCATTERED = 0, O_OUTWARD, O_INWARD };
enum { ST_WALK = 0, ST_REST };

#define ROOT -1
#define FREE -2

static const ParamDef PARAMS[] = {
    {"lattice", P_STR, 0, "triangular"}, {"ground", P_STR, 0, "sheet"}, {"cells", P_NUM, 12000},
    {"order", P_STR, 0, "scattered"},    {"tempo", P_NUM, 1},           {"rest", P_NUM, 24},
    {"paths", P_NUM, 3},                 {"afterglow", P_NUM, 8},       {"former", P_NUM, 0.6},
    {"tint", P_STR, 0, "flow"},          {"swell", P_NUM, 0.7},         {"weight", P_NUM, 1},
    {"hand", P_NUM, 0.14},               {"palette", P_STR, 0, "gilt"},
};

static const RefDef REFS[] = {
    {196026, ""},
    {141421, "order=inward"},
    {161803, "lattice=honeycomb palette=silver paths=6 rest=120"},
    {173205, "ground=medallion tint=depth palette=ember rest=120"},
    {100003, "ground=ring order=outward tint=order palette=glacier"},
    {123457, "lattice=square hand=0 palette=ink rest=120"},
};

static double jround(double x) { return floor(x + 0.5); } /* Math.round */
static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static double smooth(double v) {
  double t = clamp01(v);
  return t * t * (3 - 2 * t);
}
/* 2^q with the fractional part taken linearly. */
static double doubling(double q) {
  double m = 1;
  while (q >= 1 && m < 4096) {
    m *= 2;
    q -= 1;
  }
  return m * (1 + fmin(1, q));
}

/* ─────────────────────────────── wilson.ts ────────────────────────────── */
static uint32_t draw32(uint32_t key, uint32_t counter) { return ss_hash32(key + counter * 0x9e3779b9u); }

typedef struct {
  int n;
  int *start, *adj;
  double *x, *y;
  double halfWidth, halfHeight, aspect;
} Lattice;

/* Build a graph from a list of undirected edges (each listed once). */
static void make_graph(int n, const int *edges, int ne, int **start_out, int **adj_out) {
  int *start = calloc((size_t)n + 1, sizeof(int));
  for (int e = 0; e < ne; e++) {
    start[edges[2 * e] + 1]++;
    start[edges[2 * e + 1] + 1]++;
  }
  for (int v = 0; v < n; v++) start[v + 1] += start[v];
  int *fill = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
  memcpy(fill, start, sizeof(int) * (size_t)n);
  int *adj = malloc(sizeof(int) * (size_t)(ne > 0 ? 2 * ne : 1));
  for (int e = 0; e < ne; e++) {
    int a = edges[2 * e], b = edges[2 * e + 1];
    adj[fill[a]++] = b;
    adj[fill[b]++] = a;
  }
  free(fill);
  *start_out = start;
  *adj_out = adj;
}

typedef struct {
  int n, root;
  int *parent, *depth, *size, *path, *at, *order;
  uint8_t *kids;
  int length, covered, deepest, done, orderAt;
  uint32_t key, counter;
  int eraseHook;
} Wilson;

static Wilson *wilson_new(int n, int root, int *order, uint32_t seed) {
  Wilson *m = calloc(1, sizeof(Wilson));
  m->n = n;
  m->root = root;
  m->order = order;
  m->key = ss_hash32(seed ^ 0x3c6ef372u);
  m->parent = malloc(sizeof(int) * (size_t)n);
  m->depth = calloc((size_t)n, sizeof(int));
  m->size = calloc((size_t)n, sizeof(int));
  m->kids = calloc((size_t)n, 1);
  m->path = calloc((size_t)n, sizeof(int));
  m->at = malloc(sizeof(int) * (size_t)n);
  for (int v = 0; v < n; v++) {
    m->parent[v] = FREE;
    m->at[v] = -1;
  }
  m->parent[root] = ROOT;
  m->size[root] = 1;
  m->covered = 1;
  m->done = n <= 1;
  m->eraseHook = 1;
  return m;
}

static void wilson_free(Wilson *m) {
  if (!m) return;
  free(m->parent);
  free(m->depth);
  free(m->size);
  free(m->kids);
  free(m->path);
  free(m->at);
  free(m->order);
  free(m);
}

static int wilson_pick(Wilson *m, int d) {
  if (d == 1) return 0;
  if (d == 2) return (int)(draw32(m->key, m->counter++) >> 31);
  if (d == 4) return (int)(draw32(m->key, m->counter++) >> 30);
  uint64_t limit = (4294967296ull / (uint64_t)d) * (uint64_t)d;
  uint32_t h = draw32(m->key, m->counter++);
  while (h >= limit) h = draw32(m->key, m->counter++);
  return (int)(h % (uint32_t)d);
}

/* ──────────────────────────────── lattice.ts ──────────────────────────── */
static void lattice_free(Lattice *L) {
  free(L->start);
  free(L->adj);
  free(L->x);
  free(L->y);
  memset(L, 0, sizeof *L);
}

static void build_lattice(Lattice *L, int kind, int shape, double cells, double aspect) {
  static const double CELL_AREA[3] = {1, SQRT3 / 2, (3 * SQRT3) / 4};
  double a = fmin(ASPECT_MAX, fmax(ASPECT_MIN, aspect));
  double rx = shape == S_SHEET ? a : fmin(a, MEDALLION_STRETCH);
  double ry = shape == S_SHEET ? 1 : fmin(1, MEDALLION_STRETCH * a);
  double fill = shape == S_SHEET       ? 4 * a
                : shape == S_MEDALLION ? PI_ * rx * ry
                                       : PI_ * rx * ry * (1 - RING_HOLE * RING_HOLE);
  double half = sqrt((fmax(2, cells) * CELL_AREA[kind]) / fill);
  double halfW = rx * half;
  double halfH = ry * half;

  double dx = kind == K_HONEYCOMB ? SQRT3 / 2 : 1;
  double dy = kind == K_SQUARE ? 1 : kind == K_TRIANGULAR ? SQRT3 / 2 : 1.5;
  int cols = (int)fmax(2, jround((2 * halfW) / dx));
  int rows = (int)fmax(2, jround((2 * halfH) / dy));
  int total = cols * rows;

  double *px = malloc(sizeof(double) * (size_t)total);
  double *py = malloc(sizeof(double) * (size_t)total);
  int *id = malloc(sizeof(int) * (size_t)total);
  double spanX = (cols - 1) * dx + (kind == K_TRIANGULAR ? 0.5 : 0);
  double spanY = (rows - 1) * dy + (kind == K_HONEYCOMB ? 0.5 : 0);
  int count = 0;
  for (int j = 0; j < rows; j++) {
    for (int i = 0; i < cols; i++) {
      double x = i * dx;
      double y = j * dy;
      if (kind == K_TRIANGULAR) x += (j & 1) * 0.5;
      if (kind == K_HONEYCOMB) y += ((i + j) & 1) ? 0 : 0.5;
      x -= spanX / 2;
      y -= spanY / 2;
      int at = j * cols + i;
      px[at] = x;
      py[at] = y;
      id[at] = -1;
      if (shape != S_SHEET) {
        double u = x / (halfW + 0.25);
        double v = y / (halfH + 0.25);
        double r2 = u * u + v * v;
        if (r2 > 1) continue;
        if (shape == S_RING && r2 < RING_HOLE * RING_HOLE) continue;
      }
      id[at] = count++;
    }
  }

  int *edges = calloc((size_t)total * 6 + 2, sizeof(int));
  int ne = 0;
#define LINK(I, J)                                                   \
  do {                                                               \
    int li = (I), lj = (J);                                          \
    if (li >= 0 && lj >= 0 && li < cols && lj < rows) {              \
      int other = id[lj * cols + li];                                \
      if (other >= 0) {                                              \
        edges[2 * ne] = id[at];                                      \
        edges[2 * ne + 1] = other;                                   \
        ne++;                                                        \
      }                                                              \
    }                                                                \
  } while (0)
  for (int j = 0; j < rows; j++) {
    for (int i = 0; i < cols; i++) {
      int at = j * cols + i;
      if (id[at] < 0) continue;
      LINK(i + 1, j);
      if (kind == K_SQUARE) {
        LINK(i, j + 1);
      } else if (kind == K_TRIANGULAR) {
        if (j & 1) {
          LINK(i, j + 1);
          LINK(i + 1, j + 1);
        } else {
          LINK(i - 1, j + 1);
          LINK(i, j + 1);
        }
      } else if (((i + j) & 1) == 0) {
        LINK(i, j + 1);
      }
    }
  }
#undef LINK
  int *wstart, *wadj;
  make_graph(count, edges, ne, &wstart, &wadj);

  /* Keep the largest connected piece. */
  int *piece = malloc(sizeof(int) * (size_t)(count > 0 ? count : 1));
  int *queue = malloc(sizeof(int) * (size_t)(count > 0 ? count : 1));
  for (int v = 0; v < count; v++) piece[v] = -1;
  int best = -1, bestSize = 0, pieces = 0;
  for (int s0 = 0; s0 < count; s0++) {
    if (piece[s0] >= 0) continue;
    int head = 0, tail = 0;
    queue[tail++] = s0;
    piece[s0] = pieces;
    while (head < tail) {
      int v = queue[head++];
      for (int e = wstart[v]; e < wstart[v + 1]; e++) {
        int w = wadj[e];
        if (piece[w] < 0) {
          piece[w] = pieces;
          queue[tail++] = w;
        }
      }
    }
    if (tail > bestSize) {
      bestSize = tail;
      best = pieces;
    }
    pieces++;
  }
  int *renumber = malloc(sizeof(int) * (size_t)(count > 0 ? count : 1));
  int n = 0;
  for (int v = 0; v < count; v++) renumber[v] = piece[v] == best ? n++ : -1;
  int nk = 0;
  for (int e = 0; e < ne; e++) {
    int p = edges[2 * e], q = edges[2 * e + 1];
    if (piece[p] == best && piece[q] == best) {
      edges[2 * nk] = renumber[p];
      edges[2 * nk + 1] = renumber[q];
      nk++;
    }
  }
  L->n = n;
  make_graph(n, edges, nk, &L->start, &L->adj);

  L->x = malloc(sizeof(double) * (size_t)(n > 0 ? n : 1));
  L->y = malloc(sizeof(double) * (size_t)(n > 0 ? n : 1));
  double minX = INFINITY, maxX = -INFINITY, minY = INFINITY, maxY = -INFINITY;
  for (int at = 0; at < total; at++) {
    int v = id[at] < 0 ? -1 : renumber[id[at]];
    if (v < 0) continue;
    L->x[v] = px[at];
    L->y[v] = py[at];
    if (px[at] < minX) minX = px[at];
    if (px[at] > maxX) maxX = px[at];
    if (py[at] < minY) minY = py[at];
    if (py[at] > maxY) maxY = py[at];
  }
  double cx = (minX + maxX) / 2, cy = (minY + maxY) / 2;
  for (int v = 0; v < n; v++) {
    L->x[v] -= cx;
    L->y[v] -= cy;
  }
  L->halfWidth = (maxX - minX) / 2;
  L->halfHeight = (maxY - minY) / 2;
  L->aspect = a;

  free(px);
  free(py);
  free(id);
  free(edges);
  free(wstart);
  free(wadj);
  free(piece);
  free(queue);
  free(renumber);
}

/* A uniformly random integer in [0, d) from the stream `key`. */
static int below(uint32_t key, uint32_t *counter, int d) {
  uint64_t limit = (4294967296ull / (uint64_t)d) * (uint64_t)d;
  uint32_t h = draw32(key, (*counter)++);
  while (h >= limit) h = draw32(key, (*counter)++);
  return (int)(h % (uint32_t)d);
}

static int choose_root(const Lattice *L, uint32_t seed) {
  uint32_t key = ss_hash32(seed ^ 0x7f4a7c15u);
  uint32_t counter = 0;
  int cell = 0;
  for (int attempt = 0; attempt < 64; attempt++) {
    cell = below(key, &counter, L->n);
    double u = L->x[cell] / (L->halfWidth + 0.5);
    double v = L->y[cell] / (L->halfHeight + 0.5);
    if (u * u < 0.42 && v * v < 0.42) break;
  }
  return cell;
}

typedef struct {
  double d2;
  int rank, v;
  int sign;
} OrderKey;

static int order_cmp(const void *pa, const void *pb) {
  const OrderKey *p = pa, *q = pb;
  double d = p->sign * (p->d2 - q->d2);
  if (d < 0) return -1;
  if (d > 0) return 1;
  return p->rank - q->rank;
}

static int *starting_order(int kind, const Lattice *L, int root, uint32_t seed) {
  int n = L->n;
  int *order = malloc(sizeof(int) * (size_t)n);
  for (int i = 0; i < n; i++) order[i] = i;
  uint32_t key = ss_hash32(seed ^ 0x2545f491u);
  uint32_t counter = 0;
  for (int i = n - 1; i > 0; i--) {
    int j = below(key, &counter, i + 1);
    int t = order[i];
    order[i] = order[j];
    order[j] = t;
  }
  if (kind == O_SCATTERED) return order;
  OrderKey *keys = malloc(sizeof(OrderKey) * (size_t)n);
  int sign = kind == O_OUTWARD ? 1 : -1;
  for (int i = 0; i < n; i++) {
    int v = order[i];
    double dx = L->x[v] - L->x[root];
    double dy = L->y[v] - L->y[root];
    keys[i].d2 = dx * dx + dy * dy;
    keys[i].rank = i;
    keys[i].v = v;
    keys[i].sign = sign;
  }
  /* The comparison is a total order (ties fall to the shuffled rank), so any
   * correct sort gives the same result as the gallery's. */
  qsort(keys, (size_t)n, sizeof(OrderKey), order_cmp);
  for (int i = 0; i < n; i++) order[i] = keys[i].v;
  free(keys);
  return order;
}

/* The only path in the tree from a to b, both ends included. */
static int *path_between(const int *parent, const int *depth, int a, int b, int n, int *len) {
  int *up = malloc(sizeof(int) * (size_t)n), *down = malloc(sizeof(int) * (size_t)n);
  int nu = 0, nd = 0;
  int u = a, v = b;
  while (depth[u] > depth[v]) {
    up[nu++] = u;
    u = parent[u];
  }
  while (depth[v] > depth[u]) {
    down[nd++] = v;
    v = parent[v];
  }
  while (u != v) {
    up[nu++] = u;
    down[nd++] = v;
    u = parent[u];
    v = parent[v];
  }
  int *out = malloc(sizeof(int) * (size_t)(nu + 1 + nd));
  memcpy(out, up, sizeof(int) * (size_t)nu);
  out[nu] = u;
  for (int i = 0; i < nd; i++) out[nu + 1 + i] = down[nd - 1 - i];
  free(up);
  free(down);
  *len = nu + 1 + nd;
  return out;
}

/* ──────────────────────────────── artwork ─────────────────────────────── */
typedef struct {
  const ArtCtx *ctx;
  C2D *g, *haze, *grainTile;
  C2DPaint grain;

  /* the simulation */
  Lattice L;
  Wilson *cur, *prev;
  double *joinedAt;
  float *rank, *prevRank;
  int cycle, stage;
  double tick, cycleStart, stageStart, walkClock, owed, joinDebt;
  int ghostCell[GHOST_POINTS];
  int ghostFrom[GHOST_LOOPS];
  int ghostLength[GHOST_LOOPS];
  double ghostTick[GHOST_LOOPS];
  int ghostHead, ghostCount, ghostPointHead, ghostPoints;
  int *routes[ROUTES];
  int routeLen[ROUTES];
  int nroutes;

  /* layout */
  float *jitterX, *jitterY, *sx, *sy;
  double cell;

  /* scratch for drawing */
  int *next, *hot;
  int head[KEYS];
  float *flowLevel;

  /* colour */
  const Palette *pal;
  float line[TONES][3];
  C2DColor lineCol[TONES], hazeCol[GHOST_LEVELS], flareCol[FLARE_LEVELS];
  float tarnish[3], ground[3];
  C2DColor walker, glow, bg;
} State;

static C2DColor css3(const float c[3], double alpha) {
  return c2d_rgba8((int)jround(c[0] * 255), (int)jround(c[1] * 255), (int)jround(c[2] * 255), alpha);
}
static void mix3(const float a[3], const float b[3], double t, float out[3]) {
  for (int i = 0; i < 3; i++) out[i] = (float)(a[i] + (b[i] - a[i]) * t);
}

static int lattice_kind(const Params *p) {
  return P_is(p, "lattice", "square") ? K_SQUARE : P_is(p, "lattice", "honeycomb") ? K_HONEYCOMB : K_TRIANGULAR;
}
static int ground_shape(const Params *p) {
  return P_is(p, "ground", "medallion") ? S_MEDALLION : P_is(p, "ground", "ring") ? S_RING : S_SHEET;
}
static int start_kind(const Params *p) {
  return P_is(p, "order", "outward") ? O_OUTWARD : P_is(p, "order", "inward") ? O_INWARD : O_SCATTERED;
}
static double css_aspect(const ArtCtx *ctx) {
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  return width / fmax(1, height);
}

/* Lattice → screen. */
static void place(State *s) {
  const ArtCtx *ctx = s->ctx;
  const Lattice *L = &s->L;
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  double room = 1 - 2 * MARGIN;
  double scale = fmin((width * room) / (2 * L->halfWidth + 1.4), (height * room) / (2 * L->halfHeight + 1.4));
  double hand = P_num(&ctx->params, "hand");
  for (int v = 0; v < L->n; v++) {
    s->sx[v] = (float)(width / 2 + scale * (L->x[v] + hand * s->jitterX[v]));
    s->sy[v] = (float)(height / 2 + scale * (L->y[v] + hand * s->jitterY[v]));
  }
  s->cell = scale;
}

static void free_layout(State *s) {
  free(s->joinedAt);
  free(s->rank);
  free(s->prevRank);
  free(s->next);
  free(s->hot);
  free(s->flowLevel);
  free(s->jitterX);
  free(s->jitterY);
  free(s->sx);
  free(s->sy);
  s->joinedAt = NULL;
  s->rank = s->prevRank = NULL;
  s->next = s->hot = NULL;
  s->flowLevel = s->jitterX = s->jitterY = s->sx = s->sy = NULL;
}

/* Build the lattice for the window as it is now. */
static void lay(State *s, int fresh) {
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  lattice_free(&s->L);
  free_layout(s);
  build_lattice(&s->L, lattice_kind(p), ground_shape(p), P_num(p, "cells"), css_aspect(ctx));
  int n = s->L.n;
  s->joinedAt = malloc(sizeof(double) * (size_t)n);
  for (int v = 0; v < n; v++) s->joinedAt[v] = -1e9;
  s->rank = calloc((size_t)n, sizeof(float));
  s->prevRank = calloc((size_t)n, sizeof(float));
  s->next = calloc((size_t)n, sizeof(int));
  s->hot = calloc((size_t)n, sizeof(int));
  s->flowLevel = calloc((size_t)n + 1, sizeof(float));
  double ln = log(fmax(2, n));
  for (int k = 1; k <= n; k++) s->flowLevel[k] = (float)(log(k) / ln);
  s->jitterX = malloc(sizeof(float) * (size_t)n);
  s->jitterY = malloc(sizeof(float) * (size_t)n);
  uint32_t key = ss_hash32(ctx->seed ^ 0x68e31da4u);
  for (int v = 0; v < n; v++) {
    s->jitterX[v] = (float)(draw32(key, 2 * (uint32_t)v) / 2147483648.0 - 1);
    s->jitterY[v] = (float)(draw32(key, 2 * (uint32_t)v + 1) / 2147483648.0 - 1);
  }
  s->sx = malloc(sizeof(float) * (size_t)n);
  s->sy = malloc(sizeof(float) * (size_t)n);
  if (!fresh) {
    wilson_free(s->prev);
    s->prev = NULL;
  }
  place(s);
}

/* The `cycle`-th maze of this seed, not yet begun. */
static Wilson *maze(State *s, int cycle) {
  uint32_t seed = ss_hash32(s->ctx->seed ^ ((uint32_t)(cycle + 2) * 0x85ebca6bu));
  int root = choose_root(&s->L, seed);
  int *order = starting_order(start_kind(&s->ctx->params), &s->L, root, seed);
  return wilson_new(s->L.n, root, order, seed);
}

/* Keep the loop path[from − 1], path[from … to) that the walk has just closed and forgotten. */
static void remember(State *s, const int *path, int from, int to) {
  int first = from - 1;
  int count = to - first;
  if (count > GHOST_POINTS >> 1) {
    first = to - (GHOST_POINTS >> 1);
    count = GHOST_POINTS >> 1;
  }
  while (s->ghostCount > 0 && (s->ghostPoints + count > GHOST_POINTS || s->ghostCount == GHOST_LOOPS)) {
    int oldest = (s->ghostHead - s->ghostCount + GHOST_LOOPS) % GHOST_LOOPS;
    s->ghostPoints -= s->ghostLength[oldest];
    s->ghostCount--;
  }
  int slot = s->ghostHead;
  s->ghostFrom[slot] = s->ghostPointHead;
  s->ghostLength[slot] = count;
  s->ghostTick[slot] = s->tick;
  int at = s->ghostPointHead;
  for (int i = 0; i < count; i++) {
    s->ghostCell[at] = path[first + i];
    at = (at + 1) & (GHOST_POINTS - 1);
  }
  s->ghostPointHead = at;
  s->ghostPoints += count;
  s->ghostHead = (slot + 1) % GHOST_LOOPS;
  s->ghostCount++;
}

/* The maze's onJoin: path[0 … length) has joined the tree. */
static void on_join(State *s, const Wilson *m, int length) {
  float at = (float)((double)m->covered / s->L.n);
  for (int i = 0; i < length; i++) {
    s->joinedAt[m->path[i]] = s->tick;
    s->rank[m->path[i]] = at;
  }
  s->joinDebt += length;
  s->walkClock = 0;
}

static void wilson_join(State *s, Wilson *m, int anchor) {
  int *parent = m->parent, *depth = m->depth, *size = m->size, *path = m->path, *at = m->at;
  int length = m->length;
  int base = depth[anchor];
  for (int i = 0; i < length; i++) {
    int v = path[i];
    int nx = i + 1 < length ? path[i + 1] : anchor;
    parent[v] = nx;
    m->kids[nx]++;
    depth[v] = base + length - i;
    size[v] = i + 1;
    at[v] = -1;
  }
  for (int v = anchor; v != ROOT; v = parent[v]) size[v] += length;
  if (base + length > m->deepest) m->deepest = base + length;
  m->covered += length;
  m->length = 0;
  if (m->covered == m->n) m->done = 1;
  on_join(s, m, length);
}

/* One step of the random walk (beginning a new walk first if none is in progress). */
static void wilson_step(State *s, Wilson *m) {
  if (m->done) return;
  int *parent = m->parent, *path = m->path, *at = m->at;
  if (m->length == 0) {
    while (parent[m->order[m->orderAt]] != FREE) m->orderAt++;
    int first = m->order[m->orderAt];
    path[0] = first;
    at[first] = 0;
    m->length = 1;
  }
  const int *start = s->L.start, *adj = s->L.adj;
  int here = path[m->length - 1];
  int to = adj[start[here] + wilson_pick(m, start[here + 1] - start[here])];
  if (parent[to] != FREE) {
    wilson_join(s, m, to);
    return;
  }
  int k = at[to];
  if (k >= 0) {
    int length = m->length;
    if (m->eraseHook) remember(s, path, k + 1, length);
    for (int i = k + 1; i < length; i++) at[path[i]] = -1;
    m->length = k + 1;
    return;
  }
  at[to] = m->length;
  path[m->length++] = to;
}

static void clear_routes(State *s) {
  for (int r = 0; r < s->nroutes; r++) free(s->routes[r]);
  s->nroutes = 0;
}

static void reset(State *s) {
  s->cycle = 0;
  s->stage = ST_WALK;
  s->tick = 0;
  s->cycleStart = 0;
  s->stageStart = 0;
  s->walkClock = 0;
  s->owed = 0;
  s->joinDebt = 0;
  s->ghostHead = s->ghostCount = s->ghostPointHead = s->ghostPoints = 0;
  clear_routes(s);
  lay(s, 1);
  /* The maze before the first: complete and already tarnished. */
  wilson_free(s->prev);
  s->prev = maze(s, -1);
  s->prev->eraseHook = 0;
  while (!s->prev->done) wilson_step(s, s->prev);
  float *spare = s->prevRank;
  s->prevRank = s->rank;
  memset(spare, 0, sizeof(float) * (size_t)s->L.n);
  s->rank = spare;
  for (int v = 0; v < s->L.n; v++) s->joinedAt[v] = -1e9;
  s->joinDebt = 0;
  wilson_free(s->cur);
  s->cur = maze(s, 0);
}

/* The maze is complete: choose the pairs of cells between which lights will run. */
static void chart(State *s) {
  const Wilson *m = s->cur;
  int n = s->L.n;
  const double *x = s->L.x, *y = s->L.y;
  uint32_t key = ss_hash32(s->ctx->seed ^ ((uint32_t)(s->cycle + 1) * 0x27d4eb2fu));
  clear_routes(s);
  uint32_t counter = 0;
  for (int r = 0; r < ROUTES; r++) {
    int a = 0, b = 0;
    double best = -1;
    for (int attempt = 0; attempt < 5; attempt++) {
      int p = (int)(draw32(key, counter++) % (uint32_t)n);
      int q = (int)(draw32(key, counter++) % (uint32_t)n);
      double d = (x[p] - x[q]) * (x[p] - x[q]) + (y[p] - y[q]) * (y[p] - y[q]);
      if (d > best) {
        best = d;
        a = p;
        b = q;
      }
    }
    s->routes[r] = path_between(m->parent, m->depth, a, b, n, &s->routeLen[r]);
    s->nroutes = r + 1;
  }
}

/* The finished maze becomes the one before; the next is begun. */
static void turn(State *s) {
  s->cycle++;
  s->stage = ST_WALK;
  s->cycleStart = s->tick;
  s->stageStart = s->tick;
  s->walkClock = 0;
  s->owed = 0;
  s->joinDebt = 0;
  clear_routes(s);
  double aspect = css_aspect(s->ctx);
  double laid = s->L.aspect;
  double fits = fmin(3.6, fmax(0.42, aspect));
  if (fits > laid * 1.06 || fits < laid / 1.06) {
    /* The window has changed shape: lay the ground again, and begin on bare ground. */
    s->ghostCount = 0;
    s->ghostPoints = 0;
    wilson_free(s->cur);
    s->cur = NULL;
    lay(s, 0);
  } else {
    wilson_free(s->prev);
    s->prev = s->cur;
    float *spare = s->prevRank;
    s->prevRank = s->rank;
    s->rank = spare;
    for (int v = 0; v < s->L.n; v++) s->joinedAt[v] = -1e9;
  }
  s->cur = maze(s, s->cycle);
}

/* One step of the piece. */
static void advance(State *s) {
  const Params *p = &s->ctx->params;
  s->tick++;
  double tempo = P_num(p, "tempo");
  int n = s->L.n;
  if (s->stage == ST_WALK) {
    Wilson *m = s->cur;
    s->walkClock += tempo / 60;
    double cap = (n * tempo) / (60 * FILL_SECONDS);
    s->joinDebt = fmax(0, fmin(s->joinDebt, cap * PAUSE_MAX) - cap);
    double rate = tempo * (RATE_BARE + (RATE_GROWN * m->covered) / n) * doubling(s->walkClock / IMPATIENCE);
    s->owed += rate;
    while (s->owed >= 1 && !m->done && s->joinDebt < cap) {
      wilson_step(s, m);
      s->owed -= 1;
    }
    if (s->owed > 1) s->owed = 1;
    if (m->done) {
      s->stage = ST_REST;
      s->stageStart = s->tick;
      s->owed = 0;
      s->joinDebt = 0;
      chart(s);
    }
  } else if (s->tick - s->stageStart >= P_num(p, "rest") * 60) {
    turn(s);
  }
}

/* ─────────────────────────────── drawing ──────────────────────────────── */

/* Add the pieces of one bucket to the current path. */
static void trace(State *s, const Wilson *tree, int first) {
  C2D *g = s->g;
  const float *sx = s->sx, *sy = s->sy;
  const int *parent = tree->parent, *next = s->next;
  const uint8_t *kids = tree->kids;
  for (int v = first; v >= 0; v = next[v]) {
    int p = parent[v];
    double px = sx[p], py = sy[p];
    double mx = (sx[v] + px) / 2, my = (sy[v] + py) / 2;
    if (kids[v] == 0) {
      c2d_move_to(g, sx[v], sy[v]);
      c2d_line_to(g, mx, my);
    } else {
      c2d_move_to(g, mx, my);
    }
    int gp = parent[p];
    if (gp >= 0) c2d_quadratic_curve_to(g, px, py, (px + sx[gp]) / 2, (py + sy[gp]) / 2);
    else c2d_line_to(g, px, py);
  }
}

static void draw_tree(State *s, const Wilson *tree, const float *rank, const Wilson *over, double now, double unit,
                      double settle, double former, int glowing) {
  C2D *g = s->g;
  const Params *p = &s->ctx->params;
  int *next = s->next, *head = s->head, *hot = s->hot;
  const float *flowLevel = s->flowLevel;
  const double *joinedAt = s->joinedAt;
  const int *parent = tree->parent, *size = tree->size, *depth = tree->depth;
  int n = s->L.n;
  double swell = P_num(p, "swell");
  int tintDepth = P_is(p, "tint", "depth"), tintOrder = P_is(p, "tint", "order");
  double deepest = tree->deepest > 1 ? tree->deepest : 1;
  int live = over == NULL;
  int flat = settle >= 1;
  int hotCount = 0;
  int trunks = 0;

  for (int v = n - 1; v >= 0; v--) {
    int pv = parent[v];
    if (pv < 0) continue;
    if (over && over->parent[v] != FREE) continue;
    double u = flowLevel[size[v]];
    int w = (int)fmin(WIDTHS - 1, floor(u * u * swell * WIDTHS));
    double tone = 0;
    if (!flat) {
      tone = tintDepth   ? 0.86 - 0.74 * (depth[v] / deepest)
             : tintOrder ? 0.84 - 0.72 * rank[v]
                         : 0.14 + 0.7 * u * sqrt(u);
      if (live) {
        double age = now - joinedAt[v];
        if (age < HEAT) {
          double h = 1 - age / HEAT;
          tone += (1 - tone) * h * h;
          hot[hotCount++] = v;
        }
      }
    }
    if (w >= 3) trunks = 1;
    int key = w * TONES + (int)jround(clamp01(tone) * (TONES - 1));
    next[v] = head[key];
    head[key] = v;
  }

  /* The widest threads are drawn last, over the twigs that run into them. */
  double thin = live ? 1 : 1 - 0.3 * settle;
  float oldColour[3];
  mix3(s->ground, s->tarnish, former, oldColour);
  for (int w = 0; w < WIDTHS; w++) {
    c2d_line_width(g, fmax(0.6, unit * thin * (0.17 + 0.5 * ((double)w / (WIDTHS - 1)))));
    for (int t = 0; t < TONES; t++) {
      int key = w * TONES + t;
      if (head[key] < 0) continue;
      if (live) {
        c2d_stroke_color(g, s->lineCol[t]);
      } else {
        float c[3];
        mix3(s->line[t], oldColour, settle, c);
        c2d_stroke_color(g, css3(c, 1));
      }
      c2d_begin_path(g);
      trace(s, tree, head[key]);
      c2d_stroke(g);
      if (!glowing || w < 3) head[key] = -1;
    }
  }

  if (!glowing) return;
  c2d_composite(g, C2D_LIGHTER);
  c2d_stroke_color(g, s->glow);
  if (trunks) {
    /* A soft light along the threads much of the ground drains through. */
    for (int w = 3; w < WIDTHS; w++) {
      c2d_line_width(g, unit * (0.17 + 0.5 * ((double)w / (WIDTHS - 1))) * 2.6);
      c2d_global_alpha(g, 0.07 + 0.012 * w);
      c2d_begin_path(g);
      int any = 0;
      for (int t = 0; t < TONES; t++) {
        int key = w * TONES + t;
        if (head[key] < 0) continue;
        any = 1;
        trace(s, tree, head[key]);
        head[key] = -1;
      }
      if (any) c2d_stroke(g);
    }
  } else {
    for (int key = 3 * TONES; key < KEYS; key++) head[key] = -1;
  }
  if (hotCount > 0) {
    /* Branches that have only just joined are still glowing. */
    const float *sx = s->sx, *sy = s->sy;
    c2d_line_width(g, unit * 0.9);
    for (int band = 0; band < 3; band++) {
      c2d_global_alpha(g, 0.1 + 0.14 * band);
      c2d_begin_path(g);
      int any = 0;
      for (int i = 0; i < hotCount; i++) {
        int v = hot[i];
        double h = 1 - (now - joinedAt[v]) / HEAT;
        if ((int)fmin(2, floor(h * h * 3)) != band) continue;
        int pv = parent[v];
        c2d_move_to(g, sx[v], sy[v]);
        c2d_line_to(g, sx[pv], sy[pv]);
        any = 1;
      }
      if (any) c2d_stroke(g);
    }
  }
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
}

/* Add one remembered loop to the current path: a closed curve through the midpoints of its edges. */
static void ghost_loop(State *s, C2D *c, int slot) {
  const float *sx = s->sx, *sy = s->sy;
  const int *ghostCell = s->ghostCell;
  const int mask = GHOST_POINTS - 1;
  int from = s->ghostFrom[slot];
  int count = s->ghostLength[slot];
  int a = ghostCell[(from + count - 1) & mask];
  int b = ghostCell[from];
  if (count == 2) {
    c2d_move_to(c, sx[a], sy[a]);
    c2d_line_to(c, sx[b], sy[b]);
    return;
  }
  c2d_move_to(c, ((double)sx[a] + sx[b]) / 2, ((double)sy[a] + sy[b]) / 2);
  for (int i = 0; i < count; i++) {
    a = b;
    b = ghostCell[(from + ((i + 1) % count)) & mask];
    c2d_quadratic_curve_to(c, sx[a], sy[a], ((double)sx[a] + sx[b]) / 2, ((double)sy[a] + sy[b]) / 2);
  }
}

static void draw_ghosts(State *s, double now, double unit) {
  const ArtCtx *ctx = s->ctx;
  C2D *g = s->g;
  double life = P_num(&ctx->params, "afterglow") * 60;
  if (s->ghostCount == 0) return;
  int dark = s->pal->dark;

  if (life > 0) {
    /* Drawn small and enlarged, so that the warmth has no edge. The haze
     * canvas is only touched when at least one loop is warm enough to show:
     * otherwise the original clears it and draws nothing from it. */
    int slot0 = (s->ghostHead - 1 + GHOST_LOOPS) % GHOST_LOOPS;
    double age0 = now - s->ghostTick[slot0];
    double young0 = 1 - age0 / life;
    double a0 = young0 * sqrt(young0);
    if (age0 < life && a0 >= 0.03) {
      double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
      double shrink = fmin(1, HAZE_GRAIN / s->cell);
      int w = (int)fmax(2, ceil(width * shrink));
      int h = (int)fmax(2, ceil(height * shrink));
      C2D *soft = s->haze;
      if (c2d_width(soft) != w || c2d_height(soft) != h) c2d_resize(soft, w, h);
      c2d_set_transform(soft, 1, 0, 0, 1, 0, 0);
      c2d_clear_rect(soft, 0, 0, w, h);
      c2d_set_transform(soft, w / width, 0, 0, h / height, 0, 0);
      c2d_line_cap(soft, C2D_ROUND);
      c2d_line_join(soft, C2D_ROUND_JOIN);
      c2d_line_width(soft, s->cell * HAZE_WIDTH);
      int level = -1, open = 0;
      int seen = 0;
      for (int r = 0; r < s->ghostCount; r++) {
        int slot = (s->ghostHead - 1 - r + GHOST_LOOPS) % GHOST_LOOPS;
        double age = now - s->ghostTick[slot];
        if (age >= life) break;
        double young = 1 - age / life;
        double room = 1 - (double)seen / GHOST_POINTS;
        seen += s->ghostLength[slot];
        double a = young * sqrt(young) * room * room;
        if (a < 0.03) break;
        int l = (int)fmin(GHOST_LEVELS - 1, floor(a * GHOST_LEVELS));
        if (l != level) {
          if (open) c2d_stroke(soft);
          level = l;
          c2d_stroke_color(soft, s->hazeCol[l]);
          c2d_begin_path(soft);
          open = 1;
        }
        ghost_loop(s, soft, slot);
      }
      if (open) c2d_stroke(soft);
      if (level >= 0) {
        c2d_composite(g, dark ? C2D_LIGHTER : C2D_SOURCE_OVER);
        c2d_image_smoothing(g, 1);
        c2d_image_smoothing_quality(g, C2D_SMOOTH_HIGH);
        c2d_draw_image_scaled(g, soft, 0, 0, width, height);
        c2d_composite(g, C2D_SOURCE_OVER);
      }
    }
  }

  c2d_line_width(g, fmax(0.7, unit * 0.14));
  int level = -1, open = 0;
  for (int r = 0; r < s->ghostCount; r++) {
    int slot = (s->ghostHead - 1 - r + GHOST_LOOPS) % GHOST_LOOPS;
    double age = now - s->ghostTick[slot];
    if (age >= FLARE) break;
    double young = 1 - age / FLARE;
    int l = (int)fmin(FLARE_LEVELS - 1, floor(young * young * FLARE_LEVELS));
    if (l != level) {
      if (open) c2d_stroke(g);
      level = l;
      c2d_stroke_color(g, s->flareCol[l]);
      c2d_begin_path(g);
      open = 1;
    }
    ghost_loop(s, g, slot);
  }
  if (open) c2d_stroke(g);
}

static void draw_root(State *s, int root, double unit, int dark) {
  C2D *g = s->g;
  double x = s->sx[root], y = s->sy[root];
  double r = fmax(1.6, s->cell * 0.34);
  c2d_fill_color(g, s->bg);
  c2d_stroke_color(g, s->walker);
  c2d_line_width(g, fmax(0.8, unit * 0.16));
  c2d_begin_path(g);
  c2d_arc(g, x, y, r, 0, TAU_, 0);
  c2d_fill(g);
  c2d_stroke(g);
  if (dark && s->ctx->quality != Q_LOW) {
    c2d_composite(g, C2D_LIGHTER);
    c2d_fill_color(g, s->glow);
    c2d_global_alpha(g, 0.12);
    c2d_begin_path(g);
    c2d_arc(g, x, y, r * 3.2, 0, TAU_, 0);
    c2d_fill(g);
    c2d_global_alpha(g, 1);
    c2d_composite(g, C2D_SOURCE_OVER);
  }
}

/* A run of cells as one rounded line. */
static void thread(State *s, const int *cells, int from, int to) {
  C2D *g = s->g;
  const float *sx = s->sx, *sy = s->sy;
  if (to - from < 2) return;
  c2d_move_to(g, sx[cells[from]], sy[cells[from]]);
  for (int i = from + 1; i < to - 1; i++) {
    int a = cells[i], b = cells[i + 1];
    c2d_quadratic_curve_to(g, sx[a], sy[a], ((double)sx[a] + sx[b]) / 2, ((double)sy[a] + sy[b]) / 2);
  }
  c2d_line_to(g, sx[cells[to - 1]], sy[cells[to - 1]]);
}

static void bead(State *s, double x, double y, double r, int glowing) {
  C2D *g = s->g;
  if (glowing) {
    c2d_composite(g, C2D_LIGHTER);
    c2d_fill_color(g, s->glow);
    c2d_global_alpha(g, 0.16);
    c2d_begin_path(g);
    c2d_arc(g, x, y, r * 4.5, 0, TAU_, 0);
    c2d_fill(g);
    c2d_global_alpha(g, 0.3);
    c2d_begin_path(g);
    c2d_arc(g, x, y, r * 2.2, 0, TAU_, 0);
    c2d_fill(g);
    c2d_composite(g, C2D_SOURCE_OVER);
  }
  c2d_global_alpha(g, 1);
  c2d_fill_color(g, s->walker);
  c2d_begin_path(g);
  c2d_arc(g, x, y, r, 0, TAU_, 0);
  c2d_fill(g);
}

static void draw_walk(State *s, double unit, int glowing) {
  C2D *g = s->g;
  const Wilson *m = s->cur;
  c2d_line_cap(g, C2D_ROUND);
  if (glowing) {
    c2d_composite(g, C2D_LIGHTER);
    c2d_stroke_color(g, s->glow);
    c2d_global_alpha(g, 0.2);
    c2d_line_width(g, unit * 0.85);
    c2d_begin_path(g);
    thread(s, m->path, 0, m->length);
    c2d_stroke(g);
    c2d_composite(g, C2D_SOURCE_OVER);
    c2d_global_alpha(g, 1);
  }
  c2d_stroke_color(g, s->walker);
  c2d_line_width(g, fmax(0.9, unit * 0.2));
  c2d_begin_path(g);
  thread(s, m->path, 0, m->length);
  c2d_stroke(g);
  int tip = m->path[m->length - 1];
  bead(s, s->sx[tip], s->sy[tip], fmax(1.4, s->cell * 0.3), glowing);
}

static void draw_routes(State *s, double now, double unit, int glowing) {
  C2D *g = s->g;
  const Params *p = &s->ctx->params;
  int count = (int)fmin(s->nroutes, jround(P_num(p, "paths")));
  if (count <= 0) return;
  double rest = P_num(p, "rest");
  double t = (now - s->stageStart) / 60;
  double out = clamp01((rest - t) / fmin(ROUTE_FADE, rest / 2));
  if (out <= 0) return;
  double gap = fmax(0.4, (rest - ROUTE_FADE - 3) / count);
  c2d_line_cap(g, C2D_ROUND);
  for (int r = 0; r < count; r++) {
    const int *route = s->routes[r];
    int length = s->routeLen[r];
    if (length < 2) continue;
    double took = fmin(ROUTE_MAX, fmax(ROUTE_MIN, length / ROUTE_SPEED));
    double along = (t - 0.8 - r * gap) / took;
    if (along <= 0) continue;
    int reach = (int)fmin(length, fmax(2, floor(smooth(along) * length) + 1));
    /* Bright while it runs, then it stays as a quieter line until the lights go out. */
    double lit = out * (along < 1 ? 1 : 0.5 + 0.5 / (1 + (along - 1) * took * 0.6));
    if (glowing) {
      c2d_composite(g, C2D_LIGHTER);
      c2d_stroke_color(g, s->glow);
      c2d_global_alpha(g, 0.3 * lit);
      c2d_line_width(g, unit * 1.5);
      c2d_begin_path(g);
      thread(s, route, 0, reach);
      c2d_stroke(g);
      c2d_composite(g, C2D_SOURCE_OVER);
    }
    c2d_stroke_color(g, s->walker);
    c2d_global_alpha(g, lit);
    c2d_line_width(g, fmax(1, unit * 0.34));
    c2d_begin_path(g);
    thread(s, route, 0, reach);
    c2d_stroke(g);
    c2d_global_alpha(g, 1);
    if (along < 1) {
      int tip = route[reach - 1];
      bead(s, s->sx[tip], s->sy[tip], fmax(1.4, s->cell * 0.3), glowing);
    }
  }
  c2d_global_alpha(g, 1);
}

/* ±1 level of static noise over the whole frame: breaks up banding in the glows. */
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
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  double now = s->tick + f->alpha;
  int dark = s->pal->dark;
  int glowing = dark && ctx->quality != Q_LOW;
  double cell = s->cell;
  double unit = P_num(p, "weight") * cell;

  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_line_dash(g, NULL, 0);
  c2d_fill_color(g, s->bg);
  c2d_fill_rect(g, 0, 0, width, height);
  c2d_line_join(g, C2D_ROUND_JOIN);
  c2d_line_cap(g, unit * 0.16 * dpr < 1.6 ? C2D_BUTT : C2D_ROUND);

  /* the maze before this one, tarnished, where the new one has not yet been stitched */
  double former = P_num(p, "former");
  double settle = smooth((now - s->cycleStart) / TARNISH);
  if (s->prev && s->stage == ST_WALK && (former > 0 || settle < 1))
    draw_tree(s, s->prev, s->prevRank, s->cur, now, unit, settle, former, 0);

  /* what the walk forgot */
  draw_ghosts(s, now, unit);

  /* the tree */
  draw_tree(s, s->cur, s->rank, NULL, now, unit, 0, 1, glowing);

  /* where the tree began */
  draw_root(s, s->cur->root, unit, dark);

  /* the walk in progress */
  if (s->cur->length > 0) draw_walk(s, unit, glowing);

  /* the one way between two cells */
  if (s->stage == ST_REST) draw_routes(s, now, unit, glowing);

  draw_grain(s);
  c2d_present(g);
}

/* ────────────────────────────── resources ─────────────────────────────── */
static void apply_palette(State *s) {
  const Palette *pal = ss_palette(P_str(&s->ctx->params, "palette"));
  s->pal = pal;
  const char *const *stops = pal->stops;
  int ns = pal->nstops;
  float white[3] = {1, 1, 1}, tmp[3];
  ss_hex(pal->background, s->ground);
  s->bg = css3(s->ground, 1);
  for (int t = 0; t < TONES; t++) {
    ss_sample_ramp(stops, ns, (double)t / (TONES - 1), s->line[t]);
    s->lineCol[t] = css3(s->line[t], 1);
  }
  if (pal->dark) {
    ss_sample_ramp(stops, ns, 0.1, tmp);
    mix3(tmp, s->ground, 0.2, s->tarnish);
  } else {
    ss_sample_ramp(stops, ns, 0.0, tmp);
    mix3(tmp, s->ground, 0.35, s->tarnish);
  }
  for (int l = 0; l < GHOST_LEVELS; l++) {
    double a = (l + 0.5) / GHOST_LEVELS;
    /* The warmth sinks through the ramp into the ground as it fades. */
    ss_sample_ramp(stops, ns, pal->dark ? 0.08 + 0.3 * a : 0.0, tmp);
    s->hazeCol[l] = css3(tmp, pal->dark ? 0.04 + 0.34 * a : 0.04 + 0.26 * a);
  }
  for (int l = 0; l < FLARE_LEVELS; l++) {
    double a = (l + 0.5) / FLARE_LEVELS;
    ss_sample_ramp(stops, ns, pal->dark ? 0.45 + 0.5 * a : 0.35 + 0.5 * a, tmp);
    s->flareCol[l] = css3(tmp, 0.15 + 0.85 * a);
  }
  float last[3];
  ss_hex(stops[ns - 1], last);
  if (pal->dark) {
    mix3(last, white, 0.35, tmp);
    s->walker = css3(tmp, 1);
  } else {
    s->walker = css3(last, 1);
  }
  ss_sample_ramp(stops, ns, pal->dark ? 0.55 : 0.5, tmp);
  s->glow = css3(tmp, 1);
}

static void build_grain(State *s) {
  static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
  /* A fixed pattern, not the seed's: it lies below the visible threshold. */
  uint32_t h = 0x9e3779b9u;
  for (int i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
    h = ss_hash32(h);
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
  apply_palette(s);
  build_grain(s);
  for (int k = 0; k < KEYS; k++) s->head[k] = -1;
  s->haze = c2d_new(2, 2);
  reset(s);
}

static void update(void *sp, const Frame *f) {
  (void)f;
  advance((State *)sp);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
  if (s->L.n > 0) place(s);
}

static void destroy(void *sp) {
  State *s = sp;
  c2d_free(s->haze);
  c2d_free(s->grainTile);
  c2d_free(s->g);
  wilson_free(s->cur);
  wilson_free(s->prev);
  clear_routes(s);
  lattice_free(&s->L);
  free_layout(s);
}

const ArtDesc ART = {
    .id = "026",
    .slug = "erased-wanderings",
    .title = "Erased Wanderings",
    .title_ko = "지워진 헤맴",
    .statement =
        "To wander is to come back to where one has already been. This walker does so constantly, and each time "
        "it does, it lets go of everything it did since it was last there: the loop is erased as though it had "
        "never been walked. What survives of an hour of wandering is a short, crooked line that crosses nothing, "
        "least of all itself. In 1996 David Wilson showed what such lines add up to. Let one walk until it meets "
        "a chosen cell; let another walk until it meets the first; go on until no cell is left out. The branches "
        "form a tree that reaches everywhere and closes no circuit — a maze, with one way and only one between "
        "any two places — and of all the mazes the ground admits, each is exactly as likely to appear as any "
        "other. Nothing in the procedure looks fair. The first walk is enormous and the last ones are a step "
        "long; the tree seems to favour whatever happened early. The fairness is in what was thrown away. Here "
        "the thrown-away part is shown: every forgotten loop flares where it lay and leaves a warmth that takes "
        "some seconds to go. The thread that remains is drawn heavier where more of the maze passes through it "
        "on the way to the root, so that the finished cloth reads like a river system. Then it tarnishes, and "
        "another is stitched over it, because one sample says nothing about a distribution.",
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
