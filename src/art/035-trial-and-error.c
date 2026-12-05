/*
 * 035 Trial and Error — port of gallery/src/artworks/035-trial-and-error (v4.0.0).
 * Renderer: Canvas 2D (core/c2d). The search (cover.ts: Algorithm X on dancing
 * links), its tempo (bench.ts), the floor plan (floor.ts) and the veneers
 * (woods.ts) are integer/IEEE-double code, ported line for line, so every
 * panel lays and lifts the same pieces as the gallery on the same tick.
 *
 * Drawing differs from the browser only in how the same pixels are reached:
 *   - A piece (and its stain, its shadow in the bed) is filled cell by cell
 *     instead of as one outline with a clip: with MSAA the cells cover every
 *     sample of the outline exactly once, so the result is the same and the
 *     fills stay on c2d's batched convex path.
 *   - The panels repainted in one frame are painted together: their stains
 *     go into one atlas (instead of one scrap each), then one clip holds all
 *     their beds. Panels do not overlap, so the order does not matter.
 *   - The drop shadows of pieces in the air are blurred together in one
 *     atlas per frame (each drawn at the scale that turns the atlas blur into
 *     its own shadowBlur), instead of one full-canvas blur per piece.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdlib.h>
#include <string.h>

/* The gallery's arithmetic is IEEE double without fused multiply-adds. */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#define TAU_ 6.283185307179586

static const ParamDef PARAMS[] = {
    {"board", P_STR, 0, "mixed"},  {"rule", P_STR, 0, "fewest"}, {"order", P_STR, 0, "shuffled"},
    {"tempo", P_NUM, 1},           {"haste", P_NUM, 4},          {"patience", P_NUM, 30},
    {"rest", P_NUM, 120},          {"solutions", P_NUM, 3},      {"giveUp", P_NUM, 5},
    {"wood", P_STR, 0, "twelve"},  {"memory", P_NUM, 0.7},       {"stain", P_NUM, 0.8},
    {"relief", P_NUM, 0.6},        {"layout", P_STR, 0, "single"}, {"across", P_NUM, 22},
};

static const RefDef REFS[] = {
    {196512, ""},
    {195812, "layout=floor board=8x8 wood=walnut across=18"},
    {196011, "layout=floor board=4x15 rule=cell wood=limed"},
    {200011, "layout=floor board=3x20 wood=dyed across=16"},
    {195405, "layout=floor board=5x12 wood=ebony across=28"},
    {196009, "layout=floor board=6x10 wood=orchard across=40 tempo=12"},
    {196512, "layout=floor"},
};

static uint32_t imul_(int32_t a, uint32_t b) { return (uint32_t)a * b; }
static double jround(double x) { return floor(x + 0.5); } /* Math.round */
static double jsign(double x) { return x > 0 ? 1 : x < 0 ? -1 : 0; }

/* ──────────────────────────────── cover.ts ───────────────────────────────── */
#define NPIECES 12
#define MAXCELLS 64
static const char *const PICTURES[NPIECES][3] = {
    {".##", "##.", ".#."}, {"#####", 0, 0},     {"#...", "####", 0}, {"##..", ".###", 0},
    {"##.", "###", 0},     {"###", ".#.", ".#."}, {"#.#", "###", 0},   {"#..", "#..", "###"},
    {"#..", "##.", ".##"}, {".#.", "###", ".#."}, {".#..", "####", 0}, {"##.", ".#.", ".##"},
};

typedef struct { int x, y; } TCell;
static TCell PENTO[NPIECES][5];

typedef struct {
  int turn, flip;
  TCell cells[5];
  int width, height;
} TOrient;

static void te_transform(const TCell *shape, int turn, int flip, TCell *out) {
  int minX = 1 << 30, minY = 1 << 30;
  for (int i = 0; i < 5; i++) {
    int x = flip ? -shape[i].x : shape[i].x, y = shape[i].y;
    for (int t = 0; t < turn; t++) {
      int nx = -y, ny = x;
      x = nx;
      y = ny;
    }
    out[i].x = x;
    out[i].y = y;
    if (x < minX) minX = x;
    if (y < minY) minY = y;
  }
  for (int i = 0; i < 5; i++) { out[i].x -= minX; out[i].y -= minY; }
  for (int i = 1; i < 5; i++) { /* sort by (y, x) */
    TCell v = out[i];
    int j = i - 1;
    while (j >= 0 && (out[j].y > v.y || (out[j].y == v.y && out[j].x > v.x))) { out[j + 1] = out[j]; j--; }
    out[j + 1] = v;
  }
}

static int te_orientations(const TCell *shape, TOrient *out) {
  int n = 0;
  for (int flip = 0; flip < 2; flip++) {
    for (int turn = 0; turn < 4; turn++) {
      TCell cells[5];
      te_transform(shape, turn, flip, cells);
      int seen = 0;
      for (int k = 0; k < n && !seen; k++) seen = memcmp(out[k].cells, cells, sizeof cells) == 0;
      if (seen) continue;
      TOrient *o = &out[n++];
      o->turn = turn;
      o->flip = flip;
      memcpy(o->cells, cells, sizeof cells);
      o->width = o->height = 0;
      for (int i = 0; i < 5; i++) {
        if (cells[i].x + 1 > o->width) o->width = cells[i].x + 1;
        if (cells[i].y + 1 > o->height) o->height = cells[i].y + 1;
      }
    }
  }
  return n;
}

enum { B_6X10 = 0, B_5X12, B_4X15, B_3X20, B_8X8, NBOARDS };
typedef struct {
  const char *id;
  int width, height;
  int holes[4], nholes;
} TBoard;
static const TBoard BOARDS[NBOARDS] = {
    {"6x10", 10, 6, {0}, 0}, {"5x12", 12, 5, {0}, 0}, {"4x15", 15, 4, {0}, 0},
    {"3x20", 20, 3, {0}, 0}, {"8x8", 8, 8, {27, 28, 35, 36}, 4},
};
static int board_index(const char *id) {
  for (int i = 0; i < NBOARDS; i++)
    if (strcmp(BOARDS[i].id, id) == 0) return i;
  return -1;
}

typedef struct {
  int piece, orientation, turn, flip, x, y;
  int cells[5];
} TOption;

/* What is needed to draw one placement. */
typedef struct {
  int piece;
  float loop[2 * 16]; /* outline, clockwise on a y-down board */
  int n;
  double matrix[6]; /* reference picture → board */
  double cx, cy;
} TShape;

typedef struct {
  float pts[2 * MAXCELLS * 2];
  int n;
} TLoop;

typedef struct {
  int board;
  int columns;
  int columnOfCell[MAXCELLS];
  int cellOfColumn[NPIECES + MAXCELLS];
  TOption *options;
  int noptions;
  TShape *shapes;
  TLoop loops[4];
  int nloops;
} TProblem;

/* A permutation of 0‥n−1 drawn from a 32-bit seed (Fisher–Yates on an integer hash). */
static void te_shuffled(int n, uint32_t seed, int32_t *order) {
  for (int i = 0; i < n; i++) order[i] = i;
  uint32_t state = seed;
  for (int i = n - 1; i > 0; i--) {
    state = ss_hash32(state + 0x9e3779b9u);
    int j = (int)floor((state / 4294967296.0) * (i + 1));
    int32_t t = order[i];
    order[i] = order[j];
    order[j] = t;
  }
}

/* The boundary of a set of unit cells as closed loops (cells on the right). */
static int te_outline(const TCell *cells, int ncells, TLoop *loops, int maxloops) {
  enum { G = 26 };
  static unsigned char filled[(G + 2) * (G + 2)];
  memset(filled, 0, sizeof filled);
#define FILLED(x, y) filled[((y) + 1) * (G + 2) + (x) + 1]
  for (int i = 0; i < ncells; i++) FILLED(cells[i].x, cells[i].y) = 1;
  /* directed unit edges keyed by start point, keys in insertion order */
  static int keyOrder[G * G], nkeys;
  static signed char listN[G * G];
  static short listX[G * G][4], listY[G * G][4];
  static unsigned char known[G * G];
  memset(known, 0, sizeof known);
  nkeys = 0;
#define ADD(x0, y0, x1, y1)                                                            \
  do {                                                                                 \
    int k_ = (y0) * G + (x0);                                                          \
    if (!known[k_]) { known[k_] = 1; listN[k_] = 0; keyOrder[nkeys++] = k_; }          \
    if (listN[k_] < 4) { listX[k_][listN[k_]] = (short)(x1); listY[k_][listN[k_]] = (short)(y1); listN[k_]++; } \
  } while (0)
  for (int i = 0; i < ncells; i++) {
    int x = cells[i].x, y = cells[i].y;
    if (!FILLED(x, y - 1)) ADD(x, y, x + 1, y);
    if (!FILLED(x + 1, y)) ADD(x + 1, y, x + 1, y + 1);
    if (!FILLED(x, y + 1)) ADD(x + 1, y + 1, x, y + 1);
    if (!FILLED(x - 1, y)) ADD(x, y + 1, x, y);
  }
#undef ADD
#undef FILLED
  int nloops = 0;
  static int px_[4 * MAXCELLS + 4], py_[4 * MAXCELLS + 4];
  for (int ki = 0; ki < nkeys; ki++) {
    int start = keyOrder[ki];
    while (listN[start] > 0) {
      int sx = start % G, sy = start / G;
      int np = 0;
      px_[np] = sx;
      py_[np] = sy;
      np++;
      int px = sx, py = sy, dx = 0, dy = 0;
      for (;;) {
        int k = py * G + px;
        if (!known[k] || listN[k] == 0) break;
        int pick = 0;
        if (listN[k] > 1) {
          int rx = -dy, ry = dx;
          for (int i = 0; i < listN[k]; i++)
            if (listX[k][i] - px == rx && listY[k][i] - py == ry) { pick = i; break; }
        }
        int nx = listX[k][pick], ny = listY[k][pick];
        for (int i = pick; i + 1 < listN[k]; i++) { listX[k][i] = listX[k][i + 1]; listY[k][i] = listY[k][i + 1]; }
        listN[k]--;
        dx = nx - px;
        dy = ny - py;
        px = nx;
        py = ny;
        if (px == sx && py == sy) break;
        px_[np] = px;
        py_[np] = py;
        np++;
      }
      TLoop *L = nloops < maxloops ? &loops[nloops] : NULL;
      int n = 0;
      for (int i = 0; i < np; i++) {
        int a = (i + np - 1) % np, c = (i + 1) % np;
        int cr = (px_[i] - px_[a]) * (py_[c] - py_[i]) - (py_[i] - py_[a]) * (px_[c] - px_[i]);
        if (cr != 0 && L) {
          L->pts[2 * n] = (float)px_[i];
          L->pts[2 * n + 1] = (float)py_[i];
          n++;
        }
      }
      if (L) { L->n = n; nloops++; }
    }
  }
  return nloops;
}

static void te_placement_matrix(const TCell *shape, int turn, int flip, int ox, int oy, double out[6]) {
  int a = flip ? -1 : 1, b = 0, c = 0, d = 1;
  for (int t = 0; t < turn; t++) {
    int na = -b, nb = a, nc = -d, nd = c;
    a = na; b = nb; c = nc; d = nd;
  }
  int minX = 1 << 30, minY = 1 << 30;
  for (int i = 0; i < 5; i++)
    for (int k = 0; k < 4; k++) {
      int px = shape[i].x + (k & 1), py = shape[i].y + (k >> 1);
      int X = a * px + c * py, Y = b * px + d * py;
      if (X < minX) minX = X;
      if (Y < minY) minY = Y;
    }
  out[0] = a; out[1] = b; out[2] = c; out[3] = d; out[4] = ox - minX; out[5] = oy - minY;
}

static TProblem *te_problem(int bi) {
  const TBoard *B = &BOARDS[bi];
  int width = B->width, height = B->height;
  TProblem *P = calloc(1, sizeof *P);
  P->board = bi;
  unsigned char hole[MAXCELLS] = {0};
  for (int i = 0; i < B->nholes; i++) hole[B->holes[i]] = 1;
  int columns = NPIECES;
  for (int i = 0; i < NPIECES + MAXCELLS; i++) P->cellOfColumn[i] = -1;
  for (int i = 0; i < width * height; i++) {
    P->columnOfCell[i] = -1;
    if (hole[i]) continue;
    P->columnOfCell[i] = columns;
    P->cellOfColumn[columns] = i;
    columns++;
  }
  P->columns = columns;
  int cap = 4096;
  P->options = malloc(sizeof(TOption) * cap);
  for (int piece = 0; piece < NPIECES; piece++) {
    TOrient os[8];
    int no = te_orientations(PENTO[piece], os);
    for (int oi = 0; oi < no; oi++) {
      const TOrient *o = &os[oi];
      for (int y = 0; y + o->height <= height; y++)
        for (int x = 0; x + o->width <= width; x++) {
          TOption op;
          int bad = 0;
          for (int k = 0; k < 5; k++) {
            op.cells[k] = (y + o->cells[k].y) * width + x + o->cells[k].x;
            if (hole[op.cells[k]]) bad = 1;
          }
          if (bad) continue;
          op.piece = piece;
          op.orientation = oi;
          op.turn = o->turn;
          op.flip = o->flip;
          op.x = x;
          op.y = y;
          if (P->noptions == cap) {
            cap *= 2;
            P->options = realloc(P->options, sizeof(TOption) * cap);
          }
          P->options[P->noptions++] = op;
        }
    }
  }
  /* shapes */
  P->shapes = calloc((size_t)P->noptions, sizeof(TShape));
  for (int r = 0; r < P->noptions; r++) {
    const TOption *op = &P->options[r];
    TShape *s = &P->shapes[r];
    TCell cells[5];
    for (int k = 0; k < 5; k++) { cells[k].x = op->cells[k] % width; cells[k].y = op->cells[k] / width; }
    TLoop L[2];
    te_outline(cells, 5, L, 2);
    s->n = L[0].n < 16 ? L[0].n : 16;
    double x0 = 1e30, x1 = -1e30, y0 = 1e30, y1 = -1e30;
    for (int i = 0; i < s->n; i++) {
      s->loop[2 * i] = L[0].pts[2 * i];
      s->loop[2 * i + 1] = L[0].pts[2 * i + 1];
      x0 = fmin(x0, s->loop[2 * i]);
      x1 = fmax(x1, s->loop[2 * i]);
      y0 = fmin(y0, s->loop[2 * i + 1]);
      y1 = fmax(y1, s->loop[2 * i + 1]);
    }
    s->piece = op->piece;
    te_placement_matrix(PENTO[op->piece], op->turn, op->flip, op->x, op->y, s->matrix);
    s->cx = (x0 + x1) / 2;
    s->cy = (y0 + y1) / 2;
  }
  /* outline of the whole board (and its holes) */
  TCell cells[MAXCELLS];
  int nc = 0;
  for (int i = 0; i < width * height; i++)
    if (!hole[i]) { cells[nc].x = i % width; cells[nc].y = i / width; nc++; }
  P->nloops = te_outline(cells, nc, P->loops, 4);
  return P;
}

static void te_problem_free(TProblem *P) {
  if (!P) return;
  free(P->options);
  free(P->shapes);
  free(P);
}

/* dancing links */
typedef struct {
  int columns, nodes;
  int32_t *left, *right, *up, *down, *head, *row, *size;
} TLinks;

static void links_alloc(TLinks *L, const TProblem *P) {
  L->columns = P->columns;
  L->nodes = P->columns + 1 + 6 * P->noptions;
  int32_t *block = malloc(sizeof(int32_t) * ((size_t)L->nodes * 6 + (size_t)P->columns + 1));
  L->left = block;
  L->right = L->left + L->nodes;
  L->up = L->right + L->nodes;
  L->down = L->up + L->nodes;
  L->head = L->down + L->nodes;
  L->row = L->head + L->nodes;
  L->size = L->row + L->nodes;
}

static void links_build(TLinks *L, const TProblem *P, const int32_t *order) {
  int columns = P->columns;
  for (int c = 0; c <= columns; c++) {
    L->left[c] = c == 0 ? columns : c - 1;
    L->right[c] = c == columns ? 0 : c + 1;
    L->up[c] = c;
    L->down[c] = c;
    L->head[c] = c;
    L->row[c] = -1;
    L->size[c] = 0;
  }
  int node = columns + 1;
  for (int i = 0; i < P->noptions; i++) {
    int index = order ? order[i] : i;
    const TOption *op = &P->options[index];
    int rowc[6];
    rowc[0] = op->piece;
    for (int k = 0; k < 5; k++) rowc[k + 1] = P->columnOfCell[op->cells[k]];
    int first = node;
    for (int k = 0; k < 6; k++, node++) {
      int c = rowc[k] + 1;
      L->head[node] = c;
      L->row[node] = index;
      L->up[node] = L->up[c];
      L->down[node] = c;
      L->down[L->up[c]] = node;
      L->up[c] = node;
      L->size[c]++;
      L->left[node] = k == 0 ? first + 5 : node - 1;
      L->right[node] = k == 5 ? first : node + 1;
    }
  }
}

static void links_cover(TLinks *L, int c) {
  int32_t *left = L->left, *right = L->right, *up = L->up, *down = L->down, *head = L->head, *size = L->size;
  right[left[c]] = right[c];
  left[right[c]] = left[c];
  for (int i = down[c]; i != c; i = down[i])
    for (int j = right[i]; j != i; j = right[j]) {
      down[up[j]] = down[j];
      up[down[j]] = up[j];
      size[head[j]]--;
    }
}

static void links_uncover(TLinks *L, int c) {
  int32_t *left = L->left, *right = L->right, *up = L->up, *down = L->down, *head = L->head, *size = L->size;
  for (int i = up[c]; i != c; i = up[i])
    for (int j = left[i]; j != i; j = left[j]) {
      size[head[j]]++;
      down[up[j]] = j;
      up[down[j]] = j;
    }
  right[left[c]] = c;
  left[right[c]] = c;
}

enum { PLACE = 1, REMOVE = 2, DEAD_END = 3, SOLVED = 4, EXHAUSTED = 5 };
enum { M_FORWARD = 0, M_BACK = 1, M_NEXT = 2, M_DONE = 3 };
enum { R_FEWEST = 0, R_CELL, R_PIECE };

typedef struct {
  TLinks links;
  int32_t *stack;
  int depth, row, column, candidates;
  long solutions, placements, deadEnds;
  int mode, pending, rule, firstCell;
} TSearch;

static int search_lay(TSearch *S, int r) {
  TLinks *L = &S->links;
  S->stack[S->depth++] = r;
  for (int j = L->right[r]; j != r; j = L->right[j]) links_cover(L, L->head[j]);
  S->row = L->row[r];
  S->column = L->head[r] - 1;
  S->placements++;
  S->mode = M_FORWARD;
  return PLACE;
}

static int search_step(TSearch *S) {
  TLinks *L = &S->links;
  int32_t *right = L->right, *left = L->left, *down = L->down, *head = L->head, *size = L->size;
  switch (S->mode) {
  case M_FORWARD: {
    if (right[0] == 0) {
      S->solutions++;
      S->mode = M_BACK;
      return SOLVED;
    }
    int c = right[0];
    if (S->rule == R_FEWEST) {
      for (int j = right[c]; j != 0 && size[c] > 0; j = right[j])
        if (size[j] < size[c]) c = j;
    } else if (S->rule == R_CELL) {
      for (int j = c; j != 0; j = right[j])
        if (j > S->firstCell) { c = j; break; }
    }
    int best = size[c];
    S->column = c - 1;
    S->candidates = best;
    if (best == 0) {
      S->deadEnds++;
      S->mode = M_BACK;
      return DEAD_END;
    }
    links_cover(L, c);
    return search_lay(S, down[c]);
  }
  case M_NEXT:
    return search_lay(S, S->pending);
  case M_BACK: {
    if (S->depth == 0) {
      S->mode = M_DONE;
      return EXHAUSTED;
    }
    int r = S->stack[--S->depth];
    for (int j = left[r]; j != r; j = left[j]) links_uncover(L, head[j]);
    int c = head[r];
    S->row = L->row[r];
    S->column = c - 1;
    int next = down[r];
    if (next != c) {
      S->pending = next;
      S->mode = M_NEXT;
    } else {
      links_uncover(L, c);
    }
    return REMOVE;
  }
  default:
    return EXHAUSTED;
  }
}

/* Give the search up: take up every chosen row, last first. */
static int search_abandon(TSearch *S, int *taken) {
  TLinks *L = &S->links;
  int n = 0;
  if (S->mode == M_NEXT) links_uncover(L, L->head[S->pending]);
  while (S->depth > 0) {
    int r = S->stack[--S->depth];
    for (int j = L->left[r]; j != r; j = L->left[j]) links_uncover(L, L->head[j]);
    links_uncover(L, L->head[r]);
    taken[n++] = L->row[r];
  }
  S->mode = M_DONE;
  return n;
}

/* ──────────────────────────────── bench.ts ───────────────────────────────── */
enum { PH_SEARCH = 0, PH_REST = 1, PH_CLEAR = 2, PH_BARE = 3 };
#define RATE 60
#define SETTLE 27
#define LIFT 39
#define PRELUDE 700
#define MAX_ACTS 4
#define CLEAR_GAP 9
#define BARE_TICKS 240
#define TRACE_CAP 384
#define PRICK_CAP 512
#define LEAVING_CAP 256

typedef struct {
  int order_shuffled, rule;
  double tempo, haste, patience, rest, solutions, giveUp;
} TSpec;

static double leave_ticks(double solid) { return LIFT * (0.3 + 0.7 * solid); }

static double solidity(double age) {
  double x = age <= 0 ? 0 : age >= SETTLE ? 1 : age / SETTLE;
  return x * x * (3 - 2 * x);
}

static double tempo_at(const TSpec *spec, double since) {
  double u = since / (spec->patience * RATE);
  double k = floor(u);
  double multiple = spec->haste;
  if (k < 8) {
    double power = 1;
    for (int i = 0; i < k; i++) power *= 2;
    multiple = fmin(spec->haste, power * (1 + u - k));
  }
  return fmin(MAX_ACTS * RATE, spec->tempo * multiple);
}

typedef struct {
  uint32_t seed;
  long now;
  int chapter;
  const TProblem *problem;
  TSearch search;
  int32_t *order;
  uint32_t chapterSeed;
  int phase;
  long phaseStart, phaseEnd, chapterStart, since;
  double credit;
  int found, exhausted;
  double solvedAt;
  int rowOf[NPIECES];
  double placedAt[NPIECES];
  int leavingRow[LEAVING_CAP];
  double leavingAt[LEAVING_CAP];
  float leavingSolid[LEAVING_CAP];
  long leavingCount;
  int traceRow[TRACE_CAP];
  long traceCount;
  int prickCell[PRICK_CAP];
  long prickCount;
  long placements, deadEnds, solutions;
  double goneAt[NPIECES];
  int pendingRow;
  double pendingAt;
  int queue[NPIECES + 4], nqueue;
  long nextLift;
} TBench;

static void bench_begin(TBench *b, int chapter, const TSpec *spec) {
  b->chapter = chapter;
  b->chapterSeed = ss_hash32(b->seed ^ imul_(chapter + 1, 0x9e3779b1u));
  for (int i = 0; i < NPIECES; i++) b->rowOf[i] = -1;
  const TProblem *P = b->problem;
  if (spec->order_shuffled) te_shuffled(P->noptions, b->chapterSeed, b->order);
  links_build(&b->search.links, P, spec->order_shuffled ? b->order : NULL);
  TSearch *S = &b->search;
  S->depth = 0;
  S->row = -1;
  S->column = -1;
  S->candidates = 0;
  S->solutions = S->placements = S->deadEnds = 0;
  S->mode = M_FORWARD;
  S->pending = 0;
  S->rule = spec->rule;
  S->firstCell = NPIECES;
  b->found = 0;
  b->exhausted = 0;
  b->chapterStart = b->now;
  b->since = 0;
  b->credit = 0;
  b->pendingRow = -1;
  b->nqueue = 0;
  b->phase = PH_SEARCH;
  b->phaseStart = b->now;
  b->phaseEnd = b->now;
}

static void bench_lift(TBench *b, int row, int quiet) {
  int piece = b->problem->options[row].piece;
  if (!quiet) {
    int i = (int)(b->leavingCount % LEAVING_CAP);
    b->leavingRow[i] = row;
    b->leavingAt[i] = (double)b->now;
    double solid = solidity(b->now - b->placedAt[piece]);
    b->leavingSolid[i] = (float)solid;
    b->leavingCount++;
    b->goneAt[piece] = b->now + leave_ticks(solid);
  }
  b->traceRow[b->traceCount % TRACE_CAP] = row;
  b->traceCount++;
  b->rowOf[piece] = -1;
}

static int bench_act(TBench *b, const TSpec *spec, int quiet) {
  TSearch *S = &b->search;
  int what = search_step(S);
  switch (what) {
  case PLACE: {
    int piece = b->problem->options[S->row].piece;
    b->placements++;
    if (!quiet && b->goneAt[piece] > b->now) {
      b->pendingRow = S->row;
      b->pendingAt = ceil(b->goneAt[piece]);
      break;
    }
    b->rowOf[piece] = S->row;
    b->placedAt[piece] = quiet ? -1e9 : (double)b->now;
    break;
  }
  case REMOVE:
    bench_lift(b, S->row, quiet);
    break;
  case DEAD_END: {
    b->deadEnds++;
    int cell = b->problem->cellOfColumn[S->column];
    if (cell >= 0) {
      b->prickCell[b->prickCount % PRICK_CAP] = cell;
      b->prickCount++;
    }
    break;
  }
  case SOLVED:
    if (quiet) break;
    b->found++;
    b->solutions++;
    b->solvedAt = (double)b->now;
    b->phase = PH_REST;
    b->phaseStart = b->now;
    b->phaseEnd = b->now + (long)jround(spec->rest * RATE);
    break;
  case EXHAUSTED:
    b->exhausted = 1;
    b->phase = PH_BARE;
    b->phaseStart = b->now;
    b->phaseEnd = b->now + BARE_TICKS;
    break;
  }
  return what;
}

static void bench_clear(TBench *b) {
  int taken[NPIECES + 4];
  int n = search_abandon(&b->search, taken);
  b->nqueue = 0;
  for (int i = 0; i < n; i++) {
    if (b->pendingRow >= 0 && taken[i] == b->pendingRow) continue;
    b->queue[b->nqueue++] = taken[i];
  }
  b->pendingRow = -1;
  b->phase = PH_CLEAR;
  b->phaseStart = b->now;
  b->nextLift = b->now;
}

static void bench_tick(TBench *b, const TSpec *spec) {
  b->now++;
  switch (b->phase) {
  case PH_SEARCH: {
    if (b->now - b->chapterStart >= spec->giveUp * 60 * RATE) {
      bench_clear(b);
      break;
    }
    b->since++;
    if (b->pendingRow >= 0) {
      if (b->now < b->pendingAt) break;
      int piece = b->problem->options[b->pendingRow].piece;
      b->rowOf[piece] = b->pendingRow;
      b->placedAt[piece] = (double)b->now;
      b->pendingRow = -1;
      b->credit = 0;
    }
    b->credit += tempo_at(spec, (double)b->since) / RATE;
    for (int n = 0; n < MAX_ACTS && b->credit >= 1 && b->phase == PH_SEARCH && b->pendingRow < 0; n++) {
      b->credit -= 1;
      bench_act(b, spec, 0);
    }
    if (b->credit > MAX_ACTS) b->credit = MAX_ACTS;
    break;
  }
  case PH_REST:
    if (b->now >= b->phaseEnd) {
      if (b->found >= spec->solutions) {
        bench_clear(b);
      } else {
        b->phase = PH_SEARCH;
        b->phaseStart = b->now;
        b->since = 0;
        b->credit = 0;
      }
    }
    break;
  case PH_CLEAR:
    if (b->now >= b->nextLift) {
      if (b->nqueue > 0) {
        int row = b->queue[0];
        memmove(b->queue, b->queue + 1, sizeof(int) * (size_t)(b->nqueue - 1));
        b->nqueue--;
        bench_lift(b, row, 0);
        b->nextLift = b->now + CLEAR_GAP;
      }
      if (b->nqueue == 0) {
        b->phase = PH_BARE;
        b->phaseStart = b->now;
        b->phaseEnd = b->now + BARE_TICKS;
      }
    }
    break;
  case PH_BARE:
    if (b->now >= b->phaseEnd) bench_begin(b, b->chapter + 1, spec);
    break;
  }
}

static void bench_init(TBench *b, uint32_t seed, const TProblem *P, const TSpec *spec, double lead) {
  memset(b, 0, sizeof *b);
  b->seed = seed;
  b->problem = P;
  links_alloc(&b->search.links, P);
  b->search.stack = malloc(sizeof(int32_t) * (size_t)(P->columns + 1));
  b->order = malloc(sizeof(int32_t) * (size_t)P->noptions);
  b->solvedAt = -1e9;
  for (int i = 0; i < NPIECES; i++) b->goneAt[i] = -1e9;
  b->now = lead >= 1 ? -(long)floor(lead) : 0;
  bench_begin(b, 0, spec);
  b->phase = PH_SEARCH;
  for (int i = 0; i < PRELUDE; i++)
    if (bench_act(b, spec, 1) == EXHAUSTED) break;
  if (b->search.mode == M_DONE) bench_begin(b, 1, spec);
  b->phase = PH_SEARCH;
  b->phaseStart = b->now;
  while (b->now < 0) bench_tick(b, spec);
}

static void bench_free(TBench *b) {
  free(b->search.links.left);
  free(b->search.stack);
  free(b->order);
}

/* ──────────────────────────────── floor.ts ───────────────────────────────── */
#define GAP 0.5
#define LONGEST 3.7
#define LEAD_SPAN 18000u
#define SINGLE_ACROSS 0.62
#define SINGLE_ALONG 0.72
static const int COURSES[4] = {B_6X10, B_8X8, B_5X12, B_4X15};

typedef struct {
  int board, course, index;
  double u, v, w, h;
  uint32_t seed;
  double lead;
} TSlot;

static int board_of_course(uint32_t seed, int layout, int j) {
  if (layout >= 0) return layout;
  int n = 4;
  int turn = (int)(ss_hash32(seed ^ 0x51ed270bu) % (uint32_t)n);
  return COURSES[(((j + turn) % n) + n) % n];
}

/* ─────────────────────────────── woods.ts ────────────────────────────────── */
typedef struct {
  uint32_t light, dark;
  int rings;
  double warp, contrast, fibre, pores, figure, ripple;
} TSpecies;

enum {
  W_HOLLY, W_SYCAMORE, W_MAPLE, W_SATINWOOD, W_ASH, W_OAK, W_PEAR, W_CHERRY, W_PADAUK, W_MAHOGANY,
  W_WALNUT, W_ROSEWOOD, W_WENGE, W_EBONY, W_BOGOAK, W_HAREWOOD, W_GREENWOOD, W_BLUEWOOD, W_PURPLEHEART,
  W_PLUM, W_APPLE, W_SMOKED, W_FUMED, W_BAIZE, W_SLATE, W_POPLAR, W_LIMED, W_IVORY, W_PLASTER, NSPECIES
};
static const TSpecies SPECIES[NSPECIES] = {
    {0xefe5cc, 0xdccfae, 15, 1.4, 0.4, 0.4, 0, 0.3, 0.25},   {0xe8d6ae, 0xd0b78a, 21, 1.8, 0.42, 0.45, 0, 0.45, 0.9},
    {0xe3c898, 0xc8a772, 23, 2.4, 0.45, 0.45, 0, 0.5, 1},    {0xe6bd62, 0xc7973f, 29, 1.6, 0.4, 0.5, 0, 0.5, 0.8},
    {0xdcc493, 0xaf905b, 17, 2.6, 0.7, 0.4, 0.5, 0.25, 0.1}, {0xc9a265, 0x99763f, 25, 1.7, 0.55, 0.5, 0.8, 0.3, 0.15},
    {0xd8a784, 0xc08b68, 19, 1.4, 0.35, 0.4, 0, 0.4, 0.3},   {0xc98852, 0xa56638, 21, 2.2, 0.48, 0.45, 0.15, 0.45, 0.35},
    {0xc6522a, 0x983315, 25, 1.8, 0.5, 0.5, 0.45, 0.4, 0.2}, {0xa8522c, 0x7c351d, 21, 2.8, 0.45, 0.55, 0.4, 0.5, 0.7},
    {0x80583a, 0x4f3522, 19, 3.4, 0.6, 0.45, 0.55, 0.5, 0.4}, {0x74392a, 0x34170f, 27, 3.6, 0.7, 0.4, 0.35, 0.6, 0.15},
    {0x4d382a, 0x211612, 41, 1.2, 0.7, 0.5, 0.7, 0.25, 0},   {0x2c2622, 0x15110f, 21, 1.6, 0.55, 0.45, 0.2, 0.4, 0.2},
    {0x40372e, 0x211b16, 25, 2.0, 0.6, 0.5, 0.7, 0.35, 0.1}, {0xaaa89c, 0x888780, 21, 1.8, 0.42, 0.45, 0, 0.45, 0.9},
    {0x87906f, 0x667357, 21, 2.0, 0.45, 0.45, 0, 0.45, 0.7}, {0x6a8493, 0x4b6677, 21, 2.0, 0.45, 0.45, 0, 0.45, 0.7},
    {0x7a4f63, 0x59384d, 23, 1.6, 0.45, 0.5, 0.3, 0.4, 0.2}, {0xa0584e, 0x73373b, 21, 2.8, 0.55, 0.45, 0.1, 0.55, 0.3},
    {0xd9b58c, 0xbd9168, 19, 2.0, 0.42, 0.4, 0, 0.45, 0.4},  {0x3a2a1f, 0x251910, 23, 2.8, 0.6, 0.5, 0.6, 0.45, 0.2},
    {0x2b211a, 0x1a130e, 25, 2.2, 0.55, 0.5, 0.6, 0.4, 0.1}, {0x1c2a25, 0x111a17, 31, 1.6, 0.55, 0.8, 0.5, 0.5, 0},
    {0x242220, 0x161514, 27, 1.4, 0.5, 0.7, 0.3, 0.5, 0},    {0xcdbd97, 0xb5a37b, 15, 1.8, 0.4, 0.5, 0, 0.5, 0.2},
    {0xd8cdb4, 0xb9aa8b, 25, 1.7, 0.5, 0.5, 0.7, 0.3, 0.1},  {0xe9e0c9, 0xd8ccae, 13, 1.2, 0.3, 0.5, 0, 0.4, 0.2},
    {0xcfd6d3, 0xb9c2c0, 17, 1.2, 0.35, 0.7, 0.4, 0.5, 0},
};

typedef struct {
  const char *id;
  int pieces[NPIECES];
  int table, bed;
  double score[3], string[3], seam[3];
} TWoodSet;

static const TWoodSet WOOD_SETS[] = {
    {"twelve",
     {W_CHERRY, W_HOLLY, W_WALNUT, W_SATINWOOD, W_PADAUK, W_HAREWOOD, W_MAPLE, W_ROSEWOOD, W_OAK, W_EBONY,
      W_MAHOGANY, W_PEAR},
     W_SMOKED, W_BAIZE, {236, 214, 176}, {222, 200, 160}, {18, 11, 7}},
    {"walnut",
     {W_WALNUT, W_WALNUT, W_WALNUT, W_WALNUT, W_WALNUT, W_WALNUT, W_WALNUT, W_WALNUT, W_WALNUT, W_WALNUT,
      W_WALNUT, W_WALNUT},
     W_FUMED, W_BAIZE, {214, 176, 130}, {196, 160, 110}, {14, 8, 5}},
    {"ebony",
     {W_EBONY, W_HOLLY, W_BOGOAK, W_SYCAMORE, W_WENGE, W_HOLLY, W_SYCAMORE, W_EBONY, W_HOLLY, W_WENGE,
      W_SYCAMORE, W_BOGOAK},
     W_SLATE, W_BAIZE, {232, 226, 208}, {226, 218, 196}, {10, 9, 8}},
    {"dyed",
     {W_BLUEWOOD, W_HOLLY, W_GREENWOOD, W_SATINWOOD, W_PLUM, W_HAREWOOD, W_PURPLEHEART, W_EBONY, W_SYCAMORE,
      W_BLUEWOOD, W_GREENWOOD, W_PEAR},
     W_FUMED, W_SLATE, {214, 224, 226}, {206, 208, 196}, {10, 10, 10}},
    {"orchard",
     {W_CHERRY, W_APPLE, W_PLUM, W_PEAR, W_MAHOGANY, W_APPLE, W_PEAR, W_PLUM, W_CHERRY, W_PADAUK, W_APPLE,
      W_MAHOGANY},
     W_SMOKED, W_FUMED, {240, 200, 160}, {226, 190, 150}, {24, 10, 6}},
    {"limed",
     {W_OAK, W_ASH, W_WALNUT, W_SYCAMORE, W_CHERRY, W_HAREWOOD, W_MAPLE, W_WENGE, W_OAK, W_BOGOAK, W_ASH,
      W_PEAR},
     W_LIMED, W_PLASTER, {52, 58, 64}, {70, 54, 40}, {40, 28, 18}},
};

static const TWoodSet *get_wood_set(const char *id) {
  for (int i = 0; i < SS_COUNT(WOOD_SETS); i++)
    if (strcmp(WOOD_SETS[i].id, id) == 0) return &WOOD_SETS[i];
  return &WOOD_SETS[0];
}

static double chan(uint32_t hex, int i) { return (double)((hex >> (16 - 8 * i)) & 255); }

static void mean_colour(int id, double out[3]) {
  const TSpecies *s = &SPECIES[id];
  double t = 0.3 * s->contrast;
  for (int i = 0; i < 3; i++) out[i] = chan(s->light, i) + (chan(s->dark, i) - chan(s->light, i)) * t;
}

static int is_light(const TWoodSet *set) {
  double c[3];
  mean_colour(set->bed, c);
  return c[0] + c[1] + c[2] > 384;
}

static double lattice(int32_t ix, int32_t iy, uint32_t seed) {
  return ss_hash32(imul_(ix, 0x9e3779b1u) ^ imul_(iy, 0x85ebca77u) ^ seed) / 4294967296.0;
}

static double periodic_noise(double x, double y, int px, int py, uint32_t seed) {
  double fx = floor(x), fy = floor(y);
  double tx = x - fx, ty = y - fy;
  long ix = (long)fx, iy = (long)fy;
  int x0 = (int)(((ix % px) + px) % px), y0 = (int)(((iy % py) + py) % py);
  int x1 = (x0 + 1) % px, y1 = (y0 + 1) % py;
  double sx = tx * tx * (3 - 2 * tx);
  double sy = ty * ty * (3 - 2 * ty);
  double a = lattice(x0, y0, seed), b = lattice(x1, y0, seed), c = lattice(x0, y1, seed), d = lattice(x1, y1, seed);
  return a + (b - a) * sx + (c - a + (a - b + d - c) * sx) * sy;
}

/* Uint8ClampedArray store: clamp, round half to even. */
static uint8_t clamp_u8(double v) {
  if (!(v > 0)) return 0;
  if (v >= 255) return 255;
  double f = floor(v), d = v - f;
  if (d > 0.5) return (uint8_t)(f + 1);
  if (d < 0.5) return (uint8_t)f;
  return ((long)f & 1) ? (uint8_t)(f + 1) : (uint8_t)f;
}

static void grain_tile(int id, int width, int height, uint8_t *out) {
  const TSpecies *s = &SPECIES[id];
  uint32_t base = ss_hash32(imul_(s->rings + 1, 0x2545f491u) ^ ((uint32_t)chan(s->light, 0) << 16) ^
                            ((uint32_t)chan(s->dark, 1) << 8));
  int fibreAcross = (int)fmax(8, floor(height / 1.5));
  int threadAcross = height >> 3 > 8 ? height >> 3 : 8;
  int poreAcross = (int)fmax(8, floor(height / 2.5));
  int poreAlong = (int)fmax(4, floor(width / 3.0));
  double L[3], D[3];
  for (int k = 0; k < 3; k++) { L[k] = chan(s->light, k); D[k] = chan(s->dark, k); }
  for (int j = 0; j < height; j++) {
    double v = (double)j / height;
    for (int i = 0; i < width; i++) {
      double u = (double)i / width;
      double bend = periodic_noise(u * 2, v * 3, 2, 3, base) - 0.5 +
                    0.4 * (periodic_noise(u * 5, v * 9, 5, 9, base + 1) - 0.5);
      double phase = v * s->rings + s->warp * bend * 2;
      double f = phase - floor(phase);
      double saw = f < 0.8 ? f / 0.8 : (1 - f) / 0.2;
      int32_t ring = (int32_t)((long)floor(phase) % s->rings);
      double year = 0.55 + 0.9 * lattice(ring, 7, base + 6) * lattice(ring, 9, base + 6);
      double band = saw * (0.35 + 0.65 * saw) * year;
      double fibre = periodic_noise(u * 14, v * fibreAcross, 14, fibreAcross, base + 2) - 0.5;
      double thread = periodic_noise(u * 6, v * threadAcross, 6, threadAcross, base + 7) - 0.5;
      double figure = periodic_noise(u * 3, v * 2, 3, 2, base + 3) - 0.5;
      double t = s->contrast * band + s->fibre * (0.4 * fibre + 0.3 * thread) + s->figure * 0.5 * figure;
      if (s->ripple > 0) {
        double q = u * 11 + 1.6 * (periodic_noise(u * 2, v * 6, 2, 6, base + 8) - 0.5) + 0.5 * bend;
        double g = q - floor(q);
        double bar = g < 0.5 ? 2 * g : 2 - 2 * g;
        t += s->ripple * 0.22 * (bar * bar * (3 - 2 * bar) - 0.5);
      }
      if (s->pores > 0) {
        double p = periodic_noise(u * poreAlong, v * poreAcross, poreAlong, poreAcross, base + 4);
        double open = p - (1 - 0.3 * s->pores);
        if (open > 0) t += fmin(1, open * 10) * 0.45 * (1 - 0.6 * saw);
      }
      t = t < 0 ? 0 : t > 1 ? 1 : t;
      double tooth = (lattice(i, j, base + 5) - 0.5) * 3;
      uint8_t *o = out + ((size_t)j * width + i) * 4;
      for (int k = 0; k < 3; k++) o[k] = clamp_u8(L[k] + (D[k] - L[k]) * t + tooth);
      o[3] = 255;
    }
  }
}

/* ─────────────────────────────── artwork.ts ──────────────────────────────── */
#define TILE_ALONG 256
#define TILE_ACROSS 512
#define CELLS_ALONG 7.0
#define CELLS_ACROSS 2.6
#define MIN_CELL 17.0
#define APPEAR 8.0
#define SWEEP 2.8
#define DRIFT 0.007
#define DRIFT_X 197.0
#define DRIFT_Y 241.0
#define GLOSS_PERIOD 263.0
#define SCORES 24
#define PRICKS 72
#define STAINS 8
#define STAIN 0.7
#define STAIN_RES 3
#define NOISE_SIZE 128

/* stain atlas: one 22-cell scrap per panel repainted in a frame, at most 16 × 16
 * of them and never larger than the frame (so that c2d's scratch never grows) */
#define STAIN_SIDE (22 * STAIN_RES)
#define STAIN_MAX_COLS 16
/* shadow atlas (frame-sized): blur in atlas pixels, and the largest scale a shadow is drawn at */
#define SHADOW_SIGMA 1.5
#define SHADOW_MAX_SCALE 0.5

typedef double Mat6[6];

static void mul6(const double *m, const double *n, double *out) {
  double r[6] = {
      m[0] * n[0] + m[2] * n[1],        m[1] * n[0] + m[3] * n[1],        m[0] * n[2] + m[2] * n[3],
      m[1] * n[2] + m[3] * n[3],        m[0] * n[4] + m[2] * n[5] + m[4], m[1] * n[4] + m[3] * n[5] + m[5],
  };
  memcpy(out, r, sizeof r);
}

static C2DColor css3(const double *c, double alpha) {
  return c2d_rgba8((int)jround(c[0]), (int)jround(c[1]), (int)jround(c[2]), alpha);
}

static double smooth_(double x) {
  double t = x <= 0 ? 0 : x >= 1 ? 1 : x;
  return t * t * (3 - 2 * t);
}

typedef struct {
  TSlot slot;
  TBench bench;
  double x, y;
  int visible;
  int32_t cut[NPIECES];
  int64_t painted;
} TPanel;

typedef struct {
  double cell;
  int upright;
  double pad, margin;
} TLayout;

/* A thing drawn over the still layer this frame. */
typedef struct {
  int panel, row, sweep;
  double m[6]; /* board → canvas (CSS), before the lift */
  double alpha, lift;
  int shadow;  /* sprite in the shadow atlas */
  int sx, sy, sw, sh;
  double dx, dy, dw, dh;
} TMove;

typedef struct {
  const ArtCtx *ctx;
  TSpec spec;
  int single;
  TSlot *slots;
  int nslots;
  double floorLength, floorBreadth;
  TPanel *panels;
  int npanels;
  TProblem *problems[NBOARDS];

  const TWoodSet *woods;
  int light;
  double tileScale;
  C2D *tiles[NSPECIES];
  C2DPaint patterns[NSPECIES];
  C2D *noiseCanvas;
  C2DPaint noise;

  TLayout layout;
  int layoutValid;
  C2D *g, *table, *layer, *stains, *shadows;
  int stainCols, stainRows;
  int tableValid;
  C2D *beds[NBOARDS];
  int bedsValid;
  int layerW, layerH;

  double pts[64];
  TMove *moves;
  int nmoves, capmoves;
  int *dirty;
} State;

/* ─────────────────────────────── materials ──────────────────────────────── */
static void drop_tiles(State *s) {
  for (int i = 0; i < NSPECIES; i++) {
    c2d_free(s->tiles[i]);
    s->tiles[i] = NULL;
  }
}

static void dress(State *s) {
  const TWoodSet *set = get_wood_set(P_str(&s->ctx->params, "wood"));
  double scale = s->ctx->quality == Q_LOW ? 0.5 : 1;
  if (set != s->woods || scale != s->tileScale) drop_tiles(s);
  s->woods = set;
  s->tileScale = scale;
  s->light = is_light(set);
  s->tableValid = 0;
  s->bedsValid = 0;
  for (int i = 0; i < s->npanels; i++) s->panels[i].painted = -1;
}

static const C2DPaint *veneer(State *s, int id) {
  if (s->tiles[id]) return &s->patterns[id];
  int w = (int)jround(TILE_ALONG * s->tileScale), h = (int)jround(TILE_ACROSS * s->tileScale);
  uint8_t *px = malloc((size_t)w * h * 4);
  grain_tile(id, w, h, px);
  s->tiles[id] = c2d_new(w, h);
  c2d_put_image_data(s->tiles[id], px, w, h, 0, 0);
  free(px);
  s->patterns[id] = c2d_pattern(s->tiles[id]);
  return &s->patterns[id];
}

static void tile_to_cells(const State *s, double out[6]) {
  out[0] = CELLS_ALONG / (TILE_ALONG * s->tileScale);
  out[1] = 0;
  out[2] = 0;
  out[3] = CELLS_ACROSS / (TILE_ACROSS * s->tileScale);
  out[4] = 0;
  out[5] = 0;
}

/* ──────────────────────────────── geometry ──────────────────────────────── */
static int project(State *s, const float *loop, int n, const double *m) {
  for (int i = 0; i < n; i++) {
    double x = loop[2 * i], y = loop[2 * i + 1];
    s->pts[2 * i] = m[0] * x + m[2] * y + m[4];
    s->pts[2 * i + 1] = m[1] * x + m[3] * y + m[5];
  }
  return n;
}

static void trace(State *s, C2D *g, int n, double inset) {
  const double *p = s->pts;
  if (inset == 0) {
    c2d_move_to(g, p[0], p[1]);
    for (int i = 1; i < n; i++) c2d_line_to(g, p[2 * i], p[2 * i + 1]);
    c2d_close_path(g);
    return;
  }
  double area = 0;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    area += p[2 * i] * p[2 * j + 1] - p[2 * j] * p[2 * i + 1];
  }
  double side = area > 0 ? inset : -inset;
  for (int i = 0; i < n; i++) {
    int a = (i + n - 1) % n, b = (i + 1) % n;
    double ux = jsign(p[2 * i] - p[2 * a]), uy = jsign(p[2 * i + 1] - p[2 * a + 1]);
    double vx = jsign(p[2 * b] - p[2 * i]), vy = jsign(p[2 * b + 1] - p[2 * i + 1]);
    double x = p[2 * i] + side * (-uy - vy);
    double y = p[2 * i + 1] + side * (ux + vx);
    if (i == 0) c2d_move_to(g, x, y);
    else c2d_line_to(g, x, y);
  }
  c2d_close_path(g);
}

static void edges(State *s, C2D *g, int n, double inset, int lit) {
  const double *p = s->pts;
  double area = 0;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    area += p[2 * i] * p[2 * j + 1] - p[2 * j] * p[2 * i + 1];
  }
  double sg = area > 0 ? 1 : -1;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    double dx = jsign(p[2 * j] - p[2 * i]), dy = jsign(p[2 * j + 1] - p[2 * i + 1]);
    double nx = -dy * sg, ny = dx * sg;
    if ((nx + ny > 0) != lit) continue;
    c2d_move_to(g, p[2 * i] + (nx + dx) * inset, p[2 * i + 1] + (ny + dy) * inset);
    c2d_line_to(g, p[2 * j] + (nx - dx) * inset, p[2 * j + 1] + (ny - dy) * inset);
  }
}

static void board_to_canvas(const TLayout *l, double ox, double oy, double out[6]) {
  if (l->upright) {
    out[0] = 0; out[1] = l->cell; out[2] = l->cell; out[3] = 0;
  } else {
    out[0] = l->cell; out[1] = 0; out[2] = 0; out[3] = l->cell;
  }
  out[4] = ox;
  out[5] = oy;
}

static void set_tm(C2D *g, const double *G, const double *m) {
  double t[6];
  mul6(G, m, t);
  c2d_set_transform(g, t[0], t[1], t[2], t[3], t[4], t[5]);
}

/* Fill the five cells of a placement: transform G·m (board cells → device). */
static void fill_cells(C2D *g, const TProblem *P, int row, const double *G, const double *m) {
  set_tm(g, G, m);
  int w = BOARDS[P->board].width;
  const int *cells = P->options[row].cells;
  for (int k = 0; k < 5; k++) c2d_fill_rect(g, cells[k] % w, cells[k] / w, 1, 1);
}

/* ───────────────────────────────── layout ───────────────────────────────── */
static void place(State *s) {
  const ArtCtx *ctx = s->ctx;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int upright = height > width;
  double shrt = fmin(width, height), lng = fmax(width, height);
  double cell;
  if (s->single) {
    cell = fmin((SINGLE_ACROSS * shrt) / s->floorBreadth, (SINGLE_ALONG * lng) / s->floorLength);
  } else {
    cell = fmax(shrt / P_num(&ctx->params, "across"), MIN_CELL);
    cell = fmax(cell, fmax(lng / (s->floorLength - 2), shrt / (s->floorBreadth - 2)));
  }
  cell = fmax(1, jround(cell * dpr)) / dpr;
#define SNAP(v) (jround((v) * dpr) / dpr)
  double u0 = lng / 2 - (s->floorLength / 2) * cell;
  double v0 = shrt / 2 - (s->floorBreadth / 2) * cell;
  double margin = ceil(DRIFT * shrt) + 2;
  double pad = SNAP((GAP / 2) * cell);
  for (int i = 0; i < s->npanels; i++) {
    TPanel *p = &s->panels[i];
    double pu = u0 + p->slot.u * cell, pv = v0 + p->slot.v * cell;
    p->x = SNAP(upright ? pv : pu);
    p->y = SNAP(upright ? pu : pv);
    double w = (upright ? p->slot.h : p->slot.w) * cell;
    double h = (upright ? p->slot.w : p->slot.h) * cell;
    p->visible = p->x + w + pad > -margin && p->x - pad < width + margin && p->y + h + pad > -margin &&
                 p->y - pad < height + margin;
    p->painted = -1;
  }
#undef SNAP
  s->layout.cell = cell;
  s->layout.upright = upright;
  s->layout.pad = pad;
  s->layout.margin = margin;
  s->layoutValid = 1;
  s->tableValid = 0;
  s->bedsValid = 0;
}

/* ───────────────────────────── cached layers ───────────────────────────── */
static void sheet(C2D **c, int w, int h) {
  if (!*c) *c = c2d_new(w, h);
  else if (c2d_width(*c) != w || c2d_height(*c) != h) c2d_resize(*c, w, h);
}

static void build_table(State *s) {
  const ArtCtx *ctx = s->ctx;
  const TLayout *l = &s->layout;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int tw = (int)jround((width + 2 * l->margin) * dpr), th = (int)jround((height + 2 * l->margin) * dpr);
  sheet(&s->table, tw, th);
  C2D *g = s->table;
  double G[6] = {dpr, 0, 0, dpr, l->margin * dpr, l->margin * dpr};
  c2d_set_transform(g, G[0], G[1], G[2], G[3], G[4], G[5]);
  double mc[3];
  mean_colour(s->woods->table, mc);
  c2d_fill_color(g, css3(mc, 1));
  c2d_fill_rect(g, -l->margin, -l->margin, width + 2 * l->margin, height + 2 * l->margin);
  const C2DPaint *pattern = veneer(s, s->woods->table);
  {
    double k = l->cell * 1.6, a[6], m[6], t[6];
    if (l->upright) { double u[6] = {0, k, k, 0, 0, 0}; memcpy(a, u, sizeof a); }
    else { double u[6] = {k, 0, 0, k, 0, 0}; memcpy(a, u, sizeof a); }
    tile_to_cells(s, t);
    mul6(a, t, m);
    c2d_begin_path(g);
    c2d_rect(g, -l->margin, -l->margin, width + 2 * l->margin, height + 2 * l->margin);
    set_tm(g, G, m);
    c2d_fill_paint(g, pattern);
    c2d_fill(g);
    c2d_set_transform(g, G[0], G[1], G[2], G[3], G[4], G[5]);
  }
  /* the stringing */
  double c = l->cell, out = (GAP / 2) * c;
  c2d_begin_path(g);
  for (int i = 0; i < s->npanels; i++) {
    TPanel *p = &s->panels[i];
    if (!p->visible) continue;
    double w = (l->upright ? p->slot.h : p->slot.w) * c;
    double h = (l->upright ? p->slot.w : p->slot.h) * c;
    c2d_rect(g, p->x - out, p->y - out, w + 2 * out, h + 2 * out);
    const TProblem *P = s->problems[p->slot.board];
    double m[6];
    board_to_canvas(l, p->x, p->y, m);
    for (int k = 1; k < P->nloops; k++) trace(s, g, project(s, P->loops[k].pts, P->loops[k].n, m), 0.28 * c);
  }
  c2d_line_join(g, C2D_MITER);
  c2d_stroke_color(g, css3(s->woods->seam, 0.5));
  c2d_line_width(g, fmax(1 / dpr, 0.045 * c) + 2 / dpr);
  c2d_stroke(g);
  c2d_stroke_color(g, css3(s->woods->string, s->light ? 0.8 : 0.66));
  c2d_line_width(g, fmax(1 / dpr, 0.045 * c));
  c2d_stroke(g);
  s->tableValid = 1;
}

static void bed_path(State *s, C2D *g, const TProblem *P, const double *m, double inset) {
  c2d_begin_path(g);
  for (int k = 0; k < P->nloops; k++) trace(s, g, project(s, P->loops[k].pts, P->loops[k].n, m), inset);
}

static void build_bed(State *s, int bi) {
  const ArtCtx *ctx = s->ctx;
  const TLayout *l = &s->layout;
  double dpr = ctx->dpr, relief = P_num(&ctx->params, "relief");
  const TBoard *board = &BOARDS[bi];
  const TProblem *P = s->problems[bi];
  int cols = l->upright ? board->height : board->width;
  int rows = l->upright ? board->width : board->height;
  int bw = (int)jround((cols * l->cell + 2 * l->pad) * dpr), bh = (int)jround((rows * l->cell + 2 * l->pad) * dpr);
  if (s->beds[bi]) c2d_resize(s->beds[bi], bw, bh);
  else s->beds[bi] = c2d_new(bw, bh);
  C2D *g = s->beds[bi];
  c2d_set_transform(g, dpr, 0, 0, dpr, 0, 0);
  double m[6];
  board_to_canvas(l, l->pad, l->pad, m);
  double c = l->cell;
  double G[6] = {dpr, 0, 0, dpr, 0, 0};

  bed_path(s, g, P, m, 0);
  double mc[3];
  mean_colour(s->woods->bed, mc);
  c2d_fill_color(g, css3(mc, 1));
  c2d_fill(g);
  c2d_save(g);
  c2d_clip(g);
  {
    const C2DPaint *pattern = veneer(s, s->woods->bed);
    double sw[6] = {0, 1, 1, 0, 0, 0}, t[6], tc[6];
    mul6(m, sw, t);
    tile_to_cells(s, tc);
    mul6(t, tc, t);
    c2d_begin_path(g);
    c2d_rect(g, 0, 0, bw / dpr, bh / dpr);
    set_tm(g, G, t);
    c2d_fill_paint(g, pattern);
    c2d_fill(g);
    c2d_set_transform(g, dpr, 0, 0, dpr, 0, 0);
  }
  double shade = (s->light ? 0.05 : 0.1) * (0.4 + relief);
  c2d_line_join(g, C2D_ROUND_JOIN);
  c2d_stroke_color(g, c2d_rgba(0, 0, 0, shade));
  for (int k = 1; k <= 5; k++) {
    c2d_save(g);
    c2d_translate(g, 0.04 * c, 0.05 * c);
    bed_path(s, g, P, m, 0);
    c2d_line_width(g, 0.07 * c * k);
    c2d_stroke(g);
    c2d_restore(g);
  }
  c2d_restore(g);
  c2d_begin_path(g);
  for (int k = 0; k < P->nloops; k++) edges(s, g, project(s, P->loops[k].pts, P->loops[k].n, m), -0.5 / dpr, 0);
  c2d_stroke_color(g, c2d_rgba8(255, 240, 215, (s->light ? 0.5 : 0.18) * (0.4 + relief)));
  c2d_line_width(g, fmax(1 / dpr, 0.02 * c));
  c2d_stroke(g);
  c2d_begin_path(g);
  for (int k = 0; k < P->nloops; k++) edges(s, g, project(s, P->loops[k].pts, P->loops[k].n, m), -0.5 / dpr, 1);
  c2d_stroke_color(g, c2d_rgba(0, 0, 0, 0.5 * (0.4 + relief)));
  c2d_stroke(g);
}

static uint32_t panel_state(const TBench *b) {
  uint32_t h = imul_((int32_t)b->traceCount, 31) + imul_((int32_t)b->prickCount, 17) + (uint32_t)b->chapter;
  for (int p = 0; p < NPIECES; p++) {
    int row = b->rowOf[p];
    h = (h * 0x01000193u) ^ (uint32_t)(row >= 0 && b->now - b->placedAt[p] >= SETTLE ? row + 1 : 0);
  }
  return h;
}

/* ──────────────────────────────── drawing ──────────────────────────────── */
static void lifted(const TLayout *l, const TShape *shape, const double *base, double lift, double *m) {
  memcpy(m, base, sizeof(double) * 6);
  if (lift > 0.001) {
    double k = 1 + 0.06 * lift;
    double px = base[0] * shape->cx + base[2] * shape->cy + base[4];
    double py = base[1] * shape->cx + base[3] * shape->cy + base[5];
    double d = 0.07 * lift * l->cell;
    double a[6] = {k, 0, 0, k, px - k * px - d, py - k * py - d};
    mul6(a, base, m);
  }
}

/* One piece of veneer (canvas transform base G). The shadow, if any, is drawn by the caller. */
static void draw_piece(State *s, C2D *g, const double *G, const TPanel *p, int row, const double *base,
                       double alpha, double lift) {
  if (alpha <= 0.004) return;
  const ArtCtx *ctx = s->ctx;
  const TLayout *l = &s->layout;
  const TProblem *P = s->problems[p->slot.board];
  const TShape *shape = &P->shapes[row];
  double dpr = ctx->dpr, c = l->cell, relief = P_num(&ctx->params, "relief");
  double m[6];
  lifted(l, shape, base, lift, m);
  int n = project(s, shape->loop, shape->n, m);
  int id = s->woods->pieces[p->cut[shape->piece % 12]];

  c2d_save(g);
  c2d_global_alpha(g, alpha);
  double mc[3];
  mean_colour(id, mc);
  c2d_fill_color(g, css3(mc, 1));
  fill_cells(g, P, row, G, m);

  const C2DPaint *pattern = veneer(s, id);
  double full[6];
  mul6(m, shape->matrix, full);
  {
    double t[6], tc[6];
    tile_to_cells(s, tc);
    mul6(full, tc, t);
    uint32_t h = ss_hash32(p->slot.seed ^ imul_(shape->piece + 1, 0x2545f491u));
    int tw = (int)jround(TILE_ALONG * s->tileScale), th = (int)jround(TILE_ACROSS * s->tileScale);
    double ou = (double)((h & 0xffff) % (uint32_t)tw), ov = (double)((h >> 16) % (uint32_t)th);
    double tr[6] = {1, 0, 0, 1, -ou, -ov};
    mul6(t, tr, t);
    double PT[6];
    mul6(G, t, PT);
    double Gm[6];
    mul6(G, m, Gm);
    int w = BOARDS[P->board].width;
    c2d_fill_paint(g, pattern);
    for (int k = 0; k < 5; k++) {
      int cell = P->options[row].cells[k];
      c2d_set_transform(g, Gm[0], Gm[1], Gm[2], Gm[3], Gm[4], Gm[5]);
      c2d_begin_path(g);
      c2d_rect(g, cell % w, cell / w, 1, 1);
      c2d_set_transform(g, PT[0], PT[1], PT[2], PT[3], PT[4], PT[5]);
      c2d_fill(g);
    }
  }
  int along = fabs(full[0]) > fabs(full[1]);
  int sense = full[0] + full[1] > 0;
  double tone = ((along ? 0.05 : -0.075) + (sense ? 0.02 : -0.025)) * (0.35 + 1.1 * relief);
  c2d_fill_color(g, tone > 0 ? c2d_rgba8(255, 236, 200, tone) : c2d_rgba8(10, 4, 0, -tone));
  fill_cells(g, P, row, G, m);
  c2d_restore(g);

  c2d_save(g);
  c2d_set_transform(g, G[0], G[1], G[2], G[3], G[4], G[5]);
  c2d_global_alpha(g, alpha);
  c2d_line_join(g, C2D_ROUND_JOIN);
  c2d_line_cap(g, C2D_BUTT);
  double hair = fmax(1 / dpr, 0.022 * c);
  if (relief > 0) {
    c2d_line_width(g, hair);
    c2d_begin_path(g);
    edges(s, g, n, hair * 1.1, 1);
    c2d_stroke_color(g, c2d_rgba8(255, 244, 220, 0.36 * relief));
    c2d_stroke(g);
    c2d_begin_path(g);
    edges(s, g, n, hair * 1.1, 0);
    c2d_stroke_color(g, c2d_rgba(0, 0, 0, 0.4 * relief));
    c2d_stroke(g);
  }
  c2d_begin_path(g);
  trace(s, g, n, 0);
  c2d_line_width(g, hair);
  c2d_stroke_color(g, css3(s->woods->seam, 0.8));
  c2d_stroke(g);
  c2d_restore(g);
}

/* Paint the panels in `list` into the layer (bed, stains, scores, pricks, settled pieces). */
static void paint_panels(State *s, const int *list, int count) {
  const ArtCtx *ctx = s->ctx;
  const Params *pr = &ctx->params;
  const TLayout *l = &s->layout;
  double dpr = ctx->dpr, c = l->cell;
  int low = ctx->quality == Q_LOW;
  double memory = P_num(pr, "memory"), stain = P_num(pr, "stain"), relief = P_num(pr, "relief");
  double strength = (s->light ? 1.25 : 1) * memory;
  const double *score = s->woods->score;
  double G[6] = {dpr, 0, 0, dpr, l->margin * dpr, l->margin * dpr};

  /* 1. stains, one scrap per panel in the atlas */
  if (stain > 0) {
    C2D *q = s->stains;
    double ground[3];
    mean_colour(s->woods->bed, ground);
    c2d_global_alpha(q, 1);
    for (int k = 0; k < count; k++) {
      const TPanel *p = &s->panels[list[k]];
      const TBench *b = &p->bench;
      long stains = b->traceCount < TRACE_CAP ? b->traceCount : TRACE_CAP;
      if (stains > (low ? STAINS >> 1 : STAINS)) stains = low ? STAINS >> 1 : STAINS;
      if (stains <= 0) continue;
      double ox = (k % s->stainCols) * STAIN_SIDE, oy = (k / s->stainCols) * STAIN_SIDE;
      c2d_set_transform(q, 1, 0, 0, 1, 0, 0);
      c2d_clear_rect(q, ox, oy, STAIN_SIDE, STAIN_SIDE);
      double sm[6], T[6] = {1, 0, 0, 1, ox, oy};
      if (l->upright) { double u[6] = {0, STAIN_RES, STAIN_RES, 0, STAIN_RES, STAIN_RES}; memcpy(sm, u, sizeof sm); }
      else { double u[6] = {STAIN_RES, 0, 0, STAIN_RES, STAIN_RES, STAIN_RES}; memcpy(sm, u, sizeof sm); }
      const TProblem *P = s->problems[p->slot.board];
      for (long age = stains - 1; age >= 0; age--) {
        long serial = b->traceCount - 1 - age;
        int row = b->traceRow[serial % TRACE_CAP];
        double wood[3], col[3];
        mean_colour(s->woods->pieces[p->cut[P->shapes[row].piece % 12]], wood);
        for (int i = 0; i < 3; i++) col[i] = ground[i] + (wood[i] - ground[i]) * STAIN;
        c2d_fill_color(q, css3(col, 0.4 / (1 + age / 2.0)));
        fill_cells(q, P, row, T, sm);
      }
    }
  }

  C2D *g = s->layer;
  c2d_set_transform(g, G[0], G[1], G[2], G[3], G[4], G[5]);
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  /* 2. beds */
  for (int k = 0; k < count; k++) {
    const TPanel *p = &s->panels[list[k]];
    int cols = l->upright ? (int)p->slot.h : (int)p->slot.w;
    int rows = l->upright ? (int)p->slot.w : (int)p->slot.h;
    c2d_clear_rect(g, p->x - l->pad, p->y - l->pad, cols * c + 2 * l->pad, rows * c + 2 * l->pad);
    C2D *bed = s->beds[p->slot.board];
    c2d_draw_image_scaled(g, bed, p->x - l->pad, p->y - l->pad, c2d_width(bed) / dpr, c2d_height(bed) / dpr);
  }
  /* 3. what the search left in the beds, clipped to the boards */
  c2d_save(g);
  c2d_begin_path(g);
  for (int k = 0; k < count; k++) {
    const TPanel *p = &s->panels[list[k]];
    const TProblem *P = s->problems[p->slot.board];
    double m[6];
    board_to_canvas(l, p->x, p->y, m);
    for (int i = 0; i < P->nloops; i++) trace(s, g, project(s, P->loops[i].pts, P->loops[i].n, m), 0);
  }
  c2d_clip(g);
  for (int k = 0; k < count; k++) {
    const TPanel *p = &s->panels[list[k]];
    const TBench *b = &p->bench;
    const TProblem *P = s->problems[p->slot.board];
    int cols = l->upright ? (int)p->slot.h : (int)p->slot.w;
    int rows = l->upright ? (int)p->slot.w : (int)p->slot.h;
    double m[6];
    board_to_canvas(l, p->x, p->y, m);

    long stains = b->traceCount < TRACE_CAP ? b->traceCount : TRACE_CAP;
    if (stains > (low ? STAINS >> 1 : STAINS)) stains = low ? STAINS >> 1 : STAINS;
    if (stain > 0 && stains > 0) {
      int sw = (cols + 2) * STAIN_RES, sh = (rows + 2) * STAIN_RES;
      c2d_global_alpha(g, (s->light ? 0.4 : 0.42) * stain);
      c2d_image_smoothing(g, 1);
      c2d_image_smoothing_quality(g, C2D_SMOOTH_HIGH);
      c2d_draw_image_sub(g, s->stains, (k % s->stainCols) * STAIN_SIDE, (k / s->stainCols) * STAIN_SIDE, sw, sh,
                         p->x - c, p->y - c, (cols + 2) * c, (rows + 2) * c);
      c2d_global_alpha(g, 1);
    }

    long scores = b->traceCount < TRACE_CAP ? b->traceCount : TRACE_CAP;
    if (scores > (low ? SCORES >> 1 : SCORES)) scores = low ? SCORES >> 1 : SCORES;
    if (strength > 0) {
      c2d_line_join(g, C2D_ROUND_JOIN);
      c2d_line_cap(g, C2D_ROUND);
      c2d_line_width(g, fmax(1 / dpr, 0.028 * c));
      for (long from = 0, span = 2; from < scores; from += span, span *= 2) {
        long to = scores < from + span ? scores : from + span;
        c2d_begin_path(g);
        for (long age = from; age < to; age++) {
          long serial = b->traceCount - 1 - age;
          int row = b->traceRow[serial % TRACE_CAP];
          const TShape *shape = &P->shapes[row];
          uint32_t h = ss_hash32((uint32_t)serial ^ imul_(row + 1, 0x9e3779b1u) ^ b->seed);
          double inset = (0.03 + 0.14 * ((h & 1023) / 1023.0)) * c;
          trace(s, g, project(s, shape->loop, shape->n, m), inset);
        }
        double mid = from + span / 2.0;
        double f = 1 + mid / 5;
        c2d_stroke_color(g, css3(score, strength * (0.06 + 0.8 / (f * f))));
        c2d_stroke(g);
      }
      long pricks = b->prickCount < PRICK_CAP ? b->prickCount : PRICK_CAP;
      if (pricks > (low ? PRICKS >> 1 : PRICKS)) pricks = low ? PRICKS >> 1 : PRICKS;
      int width = BOARDS[P->board].width;
      double r = fmax(0.7 / dpr, 0.022 * c);
      for (int kk = 0; kk < 3; kk++) {
        c2d_begin_path(g);
        long to = pricks < (kk + 1) * PRICKS / 3 ? pricks : (kk + 1) * PRICKS / 3;
        for (long age = kk * PRICKS / 3; age < to; age++) {
          long serial = b->prickCount - 1 - age;
          int cell = b->prickCell[serial % PRICK_CAP];
          uint32_t h = ss_hash32(imul_((int32_t)(serial + 1), 0x85ebca77u) ^ b->seed ^ ((uint32_t)cell << 20));
          double jx = ((h & 255) + ((h >> 8) & 255)) / 510.0;
          double jy = (((h >> 16) & 255) + (h >> 24)) / 510.0;
          double bx = (cell % width) + 0.14 + 0.72 * jx;
          double by = (cell / width) + 0.14 + 0.72 * jy;
          double x = m[0] * bx + m[2] * by + m[4], y = m[1] * bx + m[3] * by + m[5];
          c2d_move_to(g, x + r, y);
          c2d_arc(g, x, y, r, 0, TAU_, 0);
        }
        c2d_fill_color(g, css3(score, strength * (0.6 - 0.2 * kk)));
        c2d_fill(g);
      }
    }

    if (relief > 0) {
      double sm[6];
      board_to_canvas(l, p->x + 0.07 * c, p->y + 0.09 * c, sm);
      c2d_fill_color(g, c2d_rgba(0, 0, 0, (s->light ? 0.22 : 0.5) * relief));
      for (int i = 0; i < NPIECES; i++) {
        int row = b->rowOf[i];
        if (row < 0 || b->now - b->placedAt[i] < SETTLE) continue;
        fill_cells(g, P, row, G, sm);
      }
      c2d_set_transform(g, G[0], G[1], G[2], G[3], G[4], G[5]);
    }
  }
  c2d_restore(g);
  /* 4. the pieces that lie still */
  for (int k = 0; k < count; k++) {
    const TPanel *p = &s->panels[list[k]];
    const TBench *b = &p->bench;
    double m[6];
    board_to_canvas(l, p->x, p->y, m);
    for (int i = 0; i < NPIECES; i++) {
      int row = b->rowOf[i];
      if (row < 0 || b->now - b->placedAt[i] < SETTLE) continue;
      draw_piece(s, g, G, p, row, m, 1, 0);
    }
  }
}

/* ─────────────────────────────── lifecycle ─────────────────────────────── */
static void build_noise(State *s) {
  static uint8_t data[NOISE_SIZE * NOISE_SIZE * 4];
  for (int i = 0; i < NOISE_SIZE * NOISE_SIZE; i++) {
    uint8_t v = (ss_hash32((uint32_t)i + 0x9e3779b9u) & 1) ? 255 : 0;
    data[i * 4] = data[i * 4 + 1] = data[i * 4 + 2] = v;
    data[i * 4 + 3] = 4;
  }
  s->noiseCanvas = c2d_new(NOISE_SIZE, NOISE_SIZE);
  c2d_put_image_data(s->noiseCanvas, data, NOISE_SIZE, NOISE_SIZE, 0, 0);
  s->noise = c2d_pattern(s->noiseCanvas);
}

static void read_spec(State *s) {
  const Params *p = &s->ctx->params;
  s->spec.order_shuffled = P_is(p, "order", "shuffled");
  s->spec.rule = P_is(p, "rule", "cell") ? R_CELL : P_is(p, "rule", "piece") ? R_PIECE : R_FEWEST;
  s->spec.tempo = P_num(p, "tempo");
  s->spec.haste = P_num(p, "haste");
  s->spec.patience = P_num(p, "patience");
  s->spec.rest = P_num(p, "rest");
  s->spec.solutions = P_num(p, "solutions");
  s->spec.giveUp = P_num(p, "giveUp");
}

static void lay_floor(State *s) {
  const Params *pr = &s->ctx->params;
  uint32_t seed = s->ctx->seed;
  int layout = board_index(P_str(pr, "board"));
  if (s->single) {
    int bi = layout >= 0 ? layout : B_6X10;
    uint32_t seedOf = ss_hash32(seed ^ 0x1b873593u);
    s->nslots = 1;
    s->slots = calloc(1, sizeof(TSlot));
    TSlot *t = &s->slots[0];
    t->board = bi;
    t->u = 0;
    t->v = 0;
    t->w = BOARDS[bi].width;
    t->h = BOARDS[bi].height;
    t->seed = seedOf;
    t->lead = (double)(ss_hash32(seedOf ^ 0x7f4a7c15u) % LEAD_SPAN);
    s->floorLength = t->w;
    s->floorBreadth = t->h;
    return;
  }
  double across = P_num(pr, "across");
  double breadthWanted = across + 2;
  double length = ceil(LONGEST * across) + 2;
  int cboard[64];
  double cv[64];
  int ncourses = 0;
  double v = GAP;
  for (int j = 0; (v < breadthWanted || ncourses < 2) && ncourses < 64; j++) {
    int board = board_of_course(seed, layout, j);
    cboard[ncourses] = board;
    cv[ncourses] = v;
    ncourses++;
    v += BOARDS[board].height + GAP;
  }
  int cap = 64;
  s->slots = malloc(sizeof(TSlot) * cap);
  s->nslots = 0;
  for (int j = 0; j < ncourses; j++) {
    double w = BOARDS[cboard[j]].width;
    double shift = fmod((double)ss_hash32(seed ^ imul_(j + 1, 0x2545f491u)), w + GAP);
    int k = 0;
    for (double u = -shift; u < length; k++, u += w + GAP) {
      uint32_t seedOf = ss_hash32(seed ^ imul_(j + 1, 0x9e3779b1u) ^ imul_(k + 1, 0x85ebca77u));
      if (s->nslots == cap) {
        cap *= 2;
        s->slots = realloc(s->slots, sizeof(TSlot) * cap);
      }
      TSlot *t = &s->slots[s->nslots++];
      t->board = cboard[j];
      t->course = j;
      t->index = k;
      t->u = u;
      t->v = cv[j];
      t->w = w;
      t->h = BOARDS[cboard[j]].height;
      t->seed = seedOf;
      t->lead = (double)(ss_hash32(seedOf ^ 0x7f4a7c15u) % LEAD_SPAN);
    }
  }
  s->floorLength = length;
  s->floorBreadth = v;
}

static void init_pentominoes(void) {
  for (int p = 0; p < NPIECES; p++) {
    int n = 0;
    for (int y = 0; y < 3 && PICTURES[p][y]; y++)
      for (int x = 0; PICTURES[p][y][x]; x++)
        if (PICTURES[p][y][x] == '#') { PENTO[p][n].x = x; PENTO[p][n].y = y; n++; }
  }
}

static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  init_pentominoes();
  s->g = c2d_new_main(ctx);
  build_noise(s);
  s->tileScale = 0;
  /* reset() */
  read_spec(s);
  s->single = P_is(&ctx->params, "layout", "single");
  lay_floor(s);
  s->npanels = s->nslots;
  s->panels = calloc((size_t)s->npanels, sizeof(TPanel));
  s->dirty = malloc(sizeof(int) * (size_t)s->npanels);
  for (int i = 0; i < s->npanels; i++) {
    TPanel *p = &s->panels[i];
    p->slot = s->slots[i];
    int bi = p->slot.board;
    if (!s->problems[bi]) s->problems[bi] = te_problem(bi);
    bench_init(&p->bench, p->slot.seed, s->problems[bi], &s->spec, p->slot.lead);
    te_shuffled(12, ss_hash32(p->slot.seed ^ 0x3c6ef372u), p->cut);
    p->painted = -1;
  }
  dress(s);
  s->layoutValid = 0;
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  for (int i = 0; i < s->npanels; i++) bench_tick(&s->panels[i].bench, &s->spec);
}

static TMove *push_move(State *s) {
  if (s->nmoves == s->capmoves) {
    s->capmoves = s->capmoves ? s->capmoves * 2 : 64;
    s->moves = realloc(s->moves, sizeof(TMove) * (size_t)s->capmoves);
  }
  TMove *mv = &s->moves[s->nmoves++];
  memset(mv, 0, sizeof *mv);
  return mv;
}

/* Lay out and blur the shadows of the pieces in the air into the shadow atlas. */
static void build_shadows(State *s) {
  const ArtCtx *ctx = s->ctx;
  const TLayout *l = &s->layout;
  double dpr = ctx->dpr, c = l->cell;
  double G[6] = {dpr, 0, 0, dpr, 0, 0};
  int any = 0;
  for (int i = 0; i < s->nmoves; i++) {
    TMove *mv = &s->moves[i];
    mv->shadow = !mv->sweep && mv->alpha > 0.004 && mv->lift > 0.02 && ctx->quality != Q_LOW;
    any |= mv->shadow;
  }
  if (!any) return;
  int aw = ctx->w, ah = ctx->h;
  sheet(&s->shadows, aw, ah);
  C2D *q = s->shadows;
  c2d_set_transform(q, 1, 0, 0, 1, 0, 0);
  c2d_global_alpha(q, 1);
  c2d_clear_rect(q, 0, 0, aw, ah);
  int R = (int)ceil(3 * SHADOW_SIGMA) + 2;
  int shelfX = 0, shelfY = 0, shelfH = 0;
  for (int i = 0; i < s->nmoves; i++) {
    TMove *mv = &s->moves[i];
    if (!mv->shadow) continue;
    const TPanel *p = &s->panels[mv->panel];
    const TProblem *P = s->problems[p->slot.board];
    const TShape *shape = &P->shapes[mv->row];
    double m[6];
    lifted(l, shape, mv->m, mv->lift, m);
    int n = project(s, shape->loop, shape->n, m);
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    for (int k = 0; k < n; k++) {
      double x = s->pts[2 * k] * dpr, y = s->pts[2 * k + 1] * dpr;
      x0 = fmin(x0, x); x1 = fmax(x1, x); y0 = fmin(y0, y); y1 = fmax(y1, y);
    }
    double blur = (0.05 + 0.3 * mv->lift) * c * dpr;
    double sigma = blur / 2;
    double sc = fmin(SHADOW_MAX_SCALE, SHADOW_SIGMA / sigma);
    int sw = (int)ceil((x1 - x0) * sc) + 2 * R, sh = (int)ceil((y1 - y0) * sc) + 2 * R;
    if (shelfX + sw > aw) { shelfX = 0; shelfY += shelfH; shelfH = 0; }
    if (shelfY + sh > ah || sw > aw) { mv->shadow = 0; continue; }
    mv->sx = shelfX;
    mv->sy = shelfY;
    mv->sw = sw;
    mv->sh = sh;
    shelfX += sw;
    if (sh > shelfH) shelfH = sh;
    /* atlas pixel = slot + R + sc·(device − bbox corner) */
    double A[6] = {sc, 0, 0, sc, mv->sx + R - sc * x0, mv->sy + R - sc * y0}, AG[6];
    mul6(A, G, AG);
    c2d_fill_color(q, c2d_rgba(0, 0, 0, 0.6 * mv->alpha * mv->alpha));
    fill_cells(q, P, mv->row, AG, m);
    double ox = 0.16 * mv->lift * c * dpr, oy = 0.2 * mv->lift * c * dpr;
    mv->dx = x0 - R / sc + ox;
    mv->dy = y0 - R / sc + oy;
    mv->dw = sw / sc;
    mv->dh = sh / sc;
  }
  c2d_blur(q, SHADOW_SIGMA);
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *pr = &ctx->params;
  C2D *g = s->g;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  int low = ctx->quality == Q_LOW;
  if (!s->layoutValid) place(s);
  const TLayout *l = &s->layout;
  if (!s->tableValid) build_table(s);
  if (!s->bedsValid) {
    for (int bi = 0; bi < NBOARDS; bi++)
      if (s->problems[bi]) build_bed(s, bi);
    s->bedsValid = 1;
  }

  /* the layer of everything that lies still */
  int lw = (int)jround((width + 2 * l->margin) * dpr), lh = (int)jround((height + 2 * l->margin) * dpr);
  if (!s->layer || lw != s->layerW || lh != s->layerH) {
    sheet(&s->layer, lw, lh);
    c2d_set_transform(s->layer, 1, 0, 0, 1, 0, 0);
    c2d_clear_rect(s->layer, 0, 0, lw, lh);
    s->layerW = lw;
    s->layerH = lh;
    for (int i = 0; i < s->npanels; i++) s->panels[i].painted = -1;
  }
  int ndirty = 0;
  for (int i = 0; i < s->npanels; i++) {
    TPanel *p = &s->panels[i];
    if (!p->visible) continue;
    uint32_t st = panel_state(&p->bench);
    if ((int64_t)st == p->painted) continue;
    s->dirty[ndirty++] = i;
    p->painted = st;
  }
  if (ndirty) {
    int cols = ctx->w / STAIN_SIDE, rows = ctx->h / STAIN_SIDE;
    cols = cols < 1 ? 1 : cols > STAIN_MAX_COLS ? STAIN_MAX_COLS : cols;
    rows = rows < 1 ? 1 : rows > STAIN_MAX_COLS ? STAIN_MAX_COLS : rows;
    sheet(&s->stains, cols * STAIN_SIDE, rows * STAIN_SIDE);
    s->stainCols = cols;
    s->stainRows = rows;
    int slots = cols * rows;
    for (int from = 0; from < ndirty; from += slots)
      paint_panels(s, s->dirty + from, ndirty - from < slots ? ndirty - from : slots);
  }

  double seconds = f->time + f->alpha * f->dt;
  double phase = (TAU_ * (ctx->seed % 1000)) / 1000;
  double shrt = fmin(width, height);
  double dx = jround(DRIFT * shrt * sin((TAU_ * seconds) / DRIFT_X + phase) * dpr) / dpr;
  double dy = jround(DRIFT * shrt * sin((TAU_ * seconds) / DRIFT_Y + 2 * phase) * dpr) / dpr;

  /* what moves: pieces settling into their beds, pieces being taken up, the light over a full panel */
  s->nmoves = 0;
  int limit = low ? 6 : 16;
  for (int pi = 0; pi < s->npanels; pi++) {
    const TPanel *p = &s->panels[pi];
    if (!p->visible) continue;
    const TBench *b = &p->bench;
    double now = b->now + f->alpha;
    double m[6];
    board_to_canvas(l, p->x + dx, p->y + dy, m);
    for (int k = 0; k < NPIECES; k++) {
      int row = b->rowOf[k];
      if (row < 0 || b->now - b->placedAt[k] >= SETTLE) continue;
      double age = now - b->placedAt[k];
      TMove *mv = push_move(s);
      mv->panel = pi;
      mv->row = row;
      memcpy(mv->m, m, sizeof m);
      mv->alpha = smooth_(age / APPEAR);
      mv->lift = 1 - solidity(age);
    }
    long leaving = b->leavingCount < LEAVING_CAP ? b->leavingCount : LEAVING_CAP;
    if (leaving > limit) leaving = limit;
    long first = 0;
    while (first < leaving && now - b->leavingAt[(b->leavingCount - 1 - first) % LEAVING_CAP] < LIFT) first++;
    for (long k = first - 1; k >= 0; k--) {
      int i = (int)((b->leavingCount - 1 - k) % LEAVING_CAP);
      double solid = b->leavingSolid[i];
      double u = (now - b->leavingAt[i]) / leave_ticks(solid);
      if (u < 0 || u >= 1) continue;
      double gone = smooth_((u - 0.7) / 0.3);
      TMove *mv = push_move(s);
      mv->panel = pi;
      mv->row = b->leavingRow[i];
      memcpy(mv->m, m, sizeof m);
      mv->alpha = 1 - gone;
      mv->lift = fmax(1 - solid, smooth_(u));
    }
    double since = (now - b->solvedAt) / RATE;
    if (since >= 0 && since < SWEEP) {
      TMove *mv = push_move(s);
      mv->panel = pi;
      mv->sweep = 1;
      memcpy(mv->m, m, sizeof m);
      mv->alpha = since;
    }
  }
  build_shadows(s);

  double G[6] = {dpr, 0, 0, dpr, 0, 0};
  c2d_set_transform(g, dpr, 0, 0, dpr, 0, 0);
  c2d_global_alpha(g, 1);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_image_smoothing(g, 1);
  c2d_draw_image_scaled(g, s->table, dx - l->margin, dy - l->margin, c2d_width(s->table) / dpr,
                        c2d_height(s->table) / dpr);
  c2d_draw_image_scaled(g, s->layer, dx - l->margin, dy - l->margin, lw / dpr, lh / dpr);

  for (int i = 0; i < s->nmoves; i++) {
    TMove *mv = &s->moves[i];
    const TPanel *p = &s->panels[mv->panel];
    if (!mv->sweep) {
      if (mv->shadow) {
        c2d_save(g);
        c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
        c2d_draw_image_sub(g, s->shadows, mv->sx, mv->sy, mv->sw, mv->sh, mv->dx, mv->dy, mv->dw, mv->dh);
        c2d_restore(g);
      }
      draw_piece(s, g, G, p, mv->row, mv->m, mv->alpha, mv->lift);
      continue;
    }
    /* a full panel: the light crosses it once */
    double since = mv->alpha;
    double w = (l->upright ? p->slot.h : p->slot.w) * l->cell;
    double h = (l->upright ? p->slot.w : p->slot.h) * l->cell;
    double ox = p->x + dx, oy = p->y + dy;
    double u = -0.4 + 1.8 * smooth_(since / SWEEP);
    C2DPaint band = c2d_linear_gradient(ox + (u - 0.4) * w, oy + (u - 0.4) * h, ox + (u + 0.4) * w, oy + (u + 0.4) * h);
    double glow = s->light ? 0.13 : 0.24;
    c2d_add_stop(&band, 0, c2d_rgba8(255, 238, 205, 0));
    c2d_add_stop(&band, 0.5, c2d_rgba8(255, 238, 205, glow));
    c2d_add_stop(&band, 1, c2d_rgba8(255, 238, 205, 0));
    const TProblem *P = s->problems[p->slot.board];
    c2d_save(g);
    c2d_begin_path(g);
    for (int k = 0; k < P->nloops; k++) trace(s, g, project(s, P->loops[k].pts, P->loops[k].n, mv->m), 0);
    c2d_composite(g, C2D_LIGHTER);
    c2d_fill_paint(g, &band);
    c2d_fill(g);
    c2d_restore(g);
  }

  /* polish: a broad soft light lies on the floor and wanders very slowly */
  double relief = P_num(pr, "relief");
  if (relief > 0 && !low) {
    double gx = width * (0.36 + 0.2 * sin((TAU_ * seconds) / GLOSS_PERIOD + phase));
    double gy = height * (0.34 + 0.16 * sin((TAU_ * seconds) / (GLOSS_PERIOD * 0.618) + 3 * phase));
    C2DPaint gloss = c2d_radial_gradient(gx, gy, 0, gx, gy, fmax(width, height) * 0.7);
    double k = 0.3 * relief;
    c2d_add_stop(&gloss, 0, c2d_rgba8(255, 244, 222, k));
    c2d_add_stop(&gloss, 0.45, c2d_rgba8(255, 244, 222, k * 0.4));
    c2d_add_stop(&gloss, 1, c2d_rgba8(255, 244, 222, 0));
    c2d_composite(g, C2D_OVERLAY);
    c2d_fill_paint(g, &gloss);
    c2d_fill_rect(g, 0, 0, width, height);
    c2d_composite(g, C2D_SOURCE_OVER);
  }

  /* the light fails towards the corners */
  C2DPaint fall = c2d_radial_gradient(width * 0.46, height * 0.44, shrt * 0.25, width * 0.5, height * 0.5,
                                      hypot(width, height) * 0.6);
  double depth = s->light ? 0.3 : 0.6;
  c2d_add_stop(&fall, 0, c2d_rgba(0, 0, 0, 0));
  c2d_add_stop(&fall, 0.55, c2d_rgba(0, 0, 0, depth * 0.3));
  c2d_add_stop(&fall, 1, c2d_rgba(0, 0, 0, depth));
  c2d_fill_paint(g, &fall);
  c2d_fill_rect(g, 0, 0, width, height);

  /* ±1 level of static noise */
  if (!low) {
    c2d_save(g);
    c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
    c2d_fill_paint(g, &s->noise);
    c2d_fill_rect(g, 0, 0, ctx->w, ctx->h);
    c2d_restore(g);
  }
  c2d_present(g);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
  dress(s);
  s->layoutValid = 0;
}

static void destroy(void *sp) {
  State *s = sp;
  drop_tiles(s);
  c2d_free(s->noiseCanvas);
  c2d_free(s->table);
  c2d_free(s->layer);
  c2d_free(s->stains);
  c2d_free(s->shadows);
  for (int i = 0; i < NBOARDS; i++) c2d_free(s->beds[i]);
  c2d_free(s->g);
  for (int i = 0; i < s->npanels; i++) bench_free(&s->panels[i].bench);
  free(s->panels);
  free(s->slots);
  free(s->dirty);
  free(s->moves);
  for (int i = 0; i < NBOARDS; i++) te_problem_free(s->problems[i]);
}

const ArtDesc ART = {
    .id = "035",
    .slug = "trial-and-error",
    .title = "Trial and Error",
    .title_ko = "시행착오",
    .statement =
        "Nobody knows a quick way to fill the tray. There are twelve pieces of five squares each and sixty "
        "squares to cover, and the only method is the oldest one: put a piece down, go on, and when you find a "
        "square that nothing left can cover, admit it — pick the last piece up and try the next. The program "
        "that does this is a few lines long and has no idea what a good tiling looks like. Its one piece of "
        "wisdom is where to look first: wherever the fewest possibilities remain, because a mistake found early "
        "costs least. Here that search is given wood to work in, and a floor of panels to work on, so that it "
        "can be watched the way one watches a craftsman — not for the finished floor, which never comes, but "
        "for the hands. The finished panels are the smallest part of the labour. For each of them thousands of "
        "pieces were laid and lifted again, and the bed keeps their outlines: the picture of a solution, drawn "
        "on top of everything it was not.",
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
