/*
 * 032 Reaching — port of gallery/src/artworks/032-reaching (v1.0.0).
 * Renderer: WebGL2. RRT / RRT* (rrt.ts) runs on the CPU with the same integer
 * hashes; edges are instanced capsules drawn with MAX blending into a float
 * target, soft lights into a half-size one, then developed onto the sheet.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

static const char *LINE_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aEnds;    // u0 v0 u1 v1, fractions of the sheet\n"
    "layout(location = 1) in vec4 aStyle;   // radius (design px), tone, strength, order (0 twig ... 1 trunk)\n"
    "uniform vec2 uResolution;\n"
    "uniform float uPx;\n"
    "uniform float uFade;      // 1: all of it; towards 0 the twigs go first\n"
    "uniform float uSoft;\n"
    "uniform float uTwinkle;   // 0..1, one turn\n"
    "uniform float uSparkle;\n"
    "flat out vec2 vA;\n"
    "flat out vec2 vB;\n"
    "flat out float vRadius;\n"
    "flat out vec2 vTone;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 a = aEnds.xy * uResolution;\n"
    "  vec2 b = aEnds.zw * uResolution;\n"
    "  float r = aStyle.x * uPx;\n"
    "  float tone = aStyle.y;\n"
    "  float strength = aStyle.z;\n"
    "  float order = min(aStyle.w, 1.0);\n"
    "  strength *= clamp((uFade - (1.0 - order) * 0.6) / 0.4, 0.0, 1.0);\n"
    "  if (uSoft < 0.5) {\n"
    "    // Frost glitters: now and then a twig catches the light.\n"
    "    uint h = pcg(uint(gl_InstanceID));\n"
    "    float phase = float(h & 1023u) / 1024.0;\n"
    "    float turns = float(1u + ((h >> 10u) % 3u));\n"
    "    float glint = pow(max(0.0, sin(6.2831853 * (phase + turns * uTwinkle))), 24.0);\n"
    "    glint *= uSparkle * (1.0 - order) * float((h >> 12u) % 4u == 0u);\n"
    "    tone += 0.45 * glint;\n"
    "    strength *= 1.0 + 0.9 * glint;\n"
    "    // A line thinner than a pixel is drawn a pixel wide and that much fainter.\n"
    "    if (r < 0.5) {\n"
    "      strength *= r / 0.5;\n"
    "      r = 0.5;\n"
    "    }\n"
    "  }\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 along = len > 1e-6 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 across = vec2(-along.y, along.x);\n"
    "  float reach = r + 1.0;\n"
    "  float u = float(gl_VertexID & 1);\n"
    "  float v = float(gl_VertexID >> 1) * 2.0 - 1.0;\n"
    "  vec2 p = mix(a, b, u) + along * (u * 2.0 - 1.0) * reach + across * v * reach;\n"
    "  if (strength <= 0.0) p = vec2(-10.0);\n"
    "  vA = a;\n"
    "  vB = b;\n"
    "  vRadius = r;\n"
    "  vTone = vec2(clamp(tone, 0.0, 1.0), strength);\n"
    "  gl_Position = vec4(p / uResolution * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *LINE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "flat in vec2 vA;\n"
    "flat in vec2 vB;\n"
    "flat in float vRadius;\n"
    "flat in vec2 vTone;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uSoft;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 d = vB - vA;\n"
    "  float h = clamp(dot(gl_FragCoord.xy - vA, d) / max(dot(d, d), 1e-8), 0.0, 1.0);\n"
    "  float dist = length(gl_FragCoord.xy - vA - d * h);\n"
    "  float cover;\n"
    "  if (uSoft > 0.5) {\n"
    "    float q = dist / vRadius;\n"
    "    cover = exp(-4.5 * q * q) * smoothstep(1.0, 0.75, q);\n"
    "  } else {\n"
    "    cover = clamp(vRadius + 0.5 - dist, 0.0, 1.0);\n"
    "  }\n"
    "  o = vec4(texture(uLut, vec2(vTone.x, 0.5)).rgb * (vTone.y * cover), 1.0);\n"
    "}\n";

static const char *SHEET_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uCore;\n"
    "uniform sampler2D uHalo;\n"
    "uniform vec2 uResolution;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uBloom;\n"
    "uniform float uExposure;\n"
    "uniform float uFrame;\n"
    "uniform float uPx;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = gl_FragCoord.xy;\n"
    "  vec3 light = texture(uCore, vUv).rgb;\n"
    "  // The breath on the glass: the drawing itself, out of focus.\n"
    "  vec3 bloom = vec3(0.0);\n"
    "  if (uBloom > 0.0) {\n"
    "    bloom += 0.30 * textureLod(uCore, vUv, 1.5).rgb;\n"
    "    bloom += 0.30 * textureLod(uCore, vUv, 2.5).rgb;\n"
    "    bloom += 0.28 * textureLod(uCore, vUv, 3.5).rgb;\n"
    "    bloom += 0.26 * textureLod(uCore, vUv, 4.5).rgb;\n"
    "    bloom += 0.22 * textureLod(uCore, vUv, 5.5).rgb;\n"
    "  }\n"
    "  light += uBloom * bloom + texture(uHalo, vUv).rgb;\n"
    "  light *= uExposure;\n"
    "\n"
    "  vec2 d = vUv - 0.5;\n"
    "  float edge = smoothstep(0.18, 0.95, dot(d, d) * 2.0);\n"
    "  float tooth = hash(floor(p / max(1.0, floor(uPx + 0.5)))) - 0.5;\n"
    "  vec3 ground = uBackground * (1.0 + mix(0.012, 0.05, uDark) * tooth);\n"
    "  ground *= 1.0 - mix(0.08, 0.35, uDark) * edge;\n"
    "\n"
    "  vec3 c;\n"
    "  if (uDark > 0.5) {\n"
    "    vec3 room = max(vec3(1.0) - ground, vec3(1e-3));\n"
    "    c = vec3(1.0) - room * exp(-light / room);\n"
    "  } else {\n"
    "    c = ground * exp(-light / max(ground, vec3(1e-3)));\n"
    "  }\n"
    "  c += (hash(p + uFrame * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

#define STATEMENT \
    "How do you look for a way through a place you have never seen? One answer is to be " \
    "methodical, and it fails as soon as the place is large. The answer here, which Steven " \
    "LaValle wrote down in 1998 and which now steers robot arms and cars, is not to look for " \
    "the way at all. Throw a point anywhere; let whatever you already hold that is nearest to " \
    "it reach one step in its direction; do it again. The tree that grows from this has no idea " \
    "where it is going and yet goes everywhere, quickly, because its outermost twigs are the " \
    "nearest thing to most of the emptiness and so receive most of the throws. It finds a way " \
    "the way frost finds the corner of a window. Thirteen years later Sertac Karaman and Emilio " \
    "Frazzoli added a second thought — let a new twig choose the best parent near it, and let " \
    "its neighbours change their minds — and proved that the crooked first way then " \
    "straightens, for ever, towards the shortest one. Both are run here exactly as published. " \
    "The stones and walls are never drawn; you see them only as what the frost goes round. The " \
    "way that was found is drawn heavy and a light is sent along it, and where it arrives the " \
    "next tree begins. But most of the picture is the other thing: tens of thousands of " \
    "branches that reached nothing, each of which had to be grown before anyone could know " \
    "that."

/* ─────────────────────────────── rrt.ts ────────────────────────────── */

static uint32_t r_mix(uint32_t h, uint32_t k) {
  return ss_hash32(((h ^ 0x9e3779b9u) * 0x01000193u) ^ (k + 0x7f4a7c15u));
}
static double r_unit(uint32_t h, uint32_t k) { return r_mix(h, k) / 4294967296.0; }

#define R_LN2 0.6931471805599453
#define R_SQRT2 1.4142135623730951

static double ln_int(double n) {
  double m = n;
  int k = 0;
  while (m >= 2) {
    m /= 2;
    k++;
  }
  if (m > R_SQRT2) {
    m /= 2;
    k++;
  }
  double z = (m - 1) / (m + 1);
  double z2 = z * z;
  double term = z, sum = 0;
  for (int j = 1; j <= 25; j += 2) {
    sum += term / j;
    term *= z2;
  }
  return k * R_LN2 + 2 * sum;
}

#define GAMMA_STAR 1.381976597885342

static double near_radius(int n, double gamma, double eta) {
  if (n < 2) return 0;
  double r = gamma * sqrt(ln_int(n) / n);
  return r < eta ? r : eta;
}

#define PAD 0.012
#define OBSTACLE_CELL (1.0 / 32)

typedef struct {
  double w, h;
  int count;
  double *discs;
  int gx, gy;
  int32_t *start, *items, *stamp;
  int32_t tick;
} World;

static int world_cell_x(const World *W, double x) {
  double i = floor(x / OBSTACLE_CELL);
  return i < 0 ? 0 : i >= W->gx ? W->gx - 1 : (int)i;
}
static int world_cell_y(const World *W, double y) {
  double j = floor(y / OBSTACLE_CELL);
  return j < 0 ? 0 : j >= W->gy ? W->gy - 1 : (int)j;
}

static void world_free(World *W) {
  free(W->discs);
  free(W->start);
  free(W->items);
  free(W->stamp);
  memset(W, 0, sizeof *W);
}

static void world_init(World *W, double w, double h, const double *discs, int ndoubles) {
  memset(W, 0, sizeof *W);
  W->w = w;
  W->h = h;
  W->count = ndoubles / 3;
  W->discs = malloc(sizeof(double) * (ndoubles > 0 ? ndoubles : 1));
  if (ndoubles > 0) memcpy(W->discs, discs, sizeof(double) * ndoubles);
  W->gx = (int)fmax(1, ceil(w / OBSTACLE_CELL));
  W->gy = (int)fmax(1, ceil(h / OBSTACLE_CELL));
  int cells = W->gx * W->gy;
  int32_t *counts = calloc(cells + 1, sizeof(int32_t));
  for (int pass = 0; pass < 2; pass++) {
    int32_t *fill = NULL;
    if (pass == 1) {
      fill = malloc(sizeof(int32_t) * cells);
      memcpy(fill, counts, sizeof(int32_t) * cells);
    }
    for (int d = 0; d < W->count; d++) {
      double x = W->discs[3 * d], y = W->discs[3 * d + 1], r = W->discs[3 * d + 2] + PAD;
      int i0 = world_cell_x(W, x - r), i1 = world_cell_x(W, x + r);
      int j0 = world_cell_y(W, y - r), j1 = world_cell_y(W, y + r);
      for (int j = j0; j <= j1; j++)
        for (int i = i0; i <= i1; i++) {
          int cell = j * W->gx + i;
          if (pass == 0) counts[cell + 1]++;
          else W->items[fill[cell]++] = d;
        }
    }
    if (pass == 0) {
      for (int c = 0; c < cells; c++) counts[c + 1] += counts[c];
      W->start = counts;
      W->items = malloc(sizeof(int32_t) * (counts[cells] > 0 ? counts[cells] : 1));
    } else {
      free(fill);
    }
  }
  W->stamp = calloc(W->count > 0 ? W->count : 1, sizeof(int32_t));
}

static int world_is_free(const World *W, double x, double y, double margin) {
  int cell = world_cell_y(W, y) * W->gx + world_cell_x(W, x);
  for (int k = W->start[cell]; k < W->start[cell + 1]; k++) {
    int d = 3 * W->items[k];
    double dx = x - W->discs[d], dy = y - W->discs[d + 1];
    double r = W->discs[d + 2] + margin;
    if (dx * dx + dy * dy <= r * r) return 0;
  }
  return 1;
}

static int world_segment_free(World *W, double ax, double ay, double bx, double by) {
  if (W->count == 0) return 1;
  int i0 = world_cell_x(W, ax < bx ? ax : bx), i1 = world_cell_x(W, ax < bx ? bx : ax);
  int j0 = world_cell_y(W, ay < by ? ay : by), j1 = world_cell_y(W, ay < by ? by : ay);
  double ex = bx - ax, ey = by - ay;
  double l2 = ex * ex + ey * ey;
  const double *discs = W->discs;
  int32_t tick = ++W->tick;
  for (int j = j0; j <= j1; j++) {
    for (int i = i0; i <= i1; i++) {
      int cell = j * W->gx + i;
      for (int k = W->start[cell]; k < W->start[cell + 1]; k++) {
        int id = W->items[k];
        if (W->stamp[id] == tick) continue;
        W->stamp[id] = tick;
        int d = 3 * id;
        double fx = discs[d] - ax, fy = discs[d + 1] - ay;
        double r2 = discs[d + 2] * discs[d + 2];
        double t = fx * ex + fy * ey;
        double d2;
        if (t <= 0) d2 = fx * fx + fy * fy;
        else if (t >= l2) {
          double gx = discs[d] - bx, gy = discs[d + 1] - by;
          d2 = gx * gx + gy * gy;
        } else {
          double cross = fx * ey - fy * ex;
          d2 = (cross * cross) / l2;
        }
        if (d2 <= r2) return 0;
      }
    }
  }
  return 1;
}

#define BRUTE 48

typedef void (*RewireFn)(void *owner, int node, int old_parent);

typedef struct {
  int capacity, n;
  double *x, *y;
  int32_t *parent;
  double *edge, *cost;
  int32_t *weight, *child, *next, *prev;
  World *world;
  int star;
  double eta, gamma;
  int iterations, blocked, rewires;
  RewireFn onRewire;
  void *owner;
  int gx, gy;
  double cell;
  int32_t *head, *link;
  int headLen;
  int32_t *nearList;
  double *nearDist;
  int nearCap, nearCount;
  int32_t *stack;
} Tree;

static int tree_cell_of(const Tree *T, double x, double y) {
  double i = floor(x / T->cell), j = floor(y / T->cell);
  i = i < 0 ? 0 : i >= T->gx ? T->gx - 1 : i;
  j = j < 0 ? 0 : j >= T->gy ? T->gy - 1 : j;
  return (int)j * T->gx + (int)i;
}

static void tree_adopt(Tree *T, int parent, int i) {
  int first = T->child[parent];
  T->next[i] = first;
  T->prev[i] = -1;
  if (first >= 0) T->prev[first] = i;
  T->child[parent] = i;
}

static void tree_orphan(Tree *T, int i) {
  int p = T->parent[i], before = T->prev[i], after = T->next[i];
  if (before >= 0) T->next[before] = after;
  else T->child[p] = after;
  if (after >= 0) T->prev[after] = before;
}

static int tree_insert(Tree *T, double x, double y, int parent, double edge) {
  int i = T->n++;
  T->x[i] = x;
  T->y[i] = y;
  T->parent[i] = parent;
  T->edge[i] = edge;
  T->cost[i] = parent < 0 ? 0 : T->cost[parent] + edge;
  T->weight[i] = 1;
  T->child[i] = -1;
  T->next[i] = -1;
  T->prev[i] = -1;
  if (parent >= 0) {
    tree_adopt(T, parent, i);
    for (int a = parent; a >= 0; a = T->parent[a]) T->weight[a]++;
  }
  int c = tree_cell_of(T, x, y);
  T->link[i] = T->head[c];
  T->head[c] = i;
  return i;
}

static void tree_reset(Tree *T, World *world, double rootX, double rootY, int star, double eta, double gamma) {
  T->world = world;
  T->star = star;
  T->eta = eta;
  T->gamma = gamma;
  T->cell = sqrt(2.0 / T->capacity);
  T->gx = (int)fmax(1, ceil(world->w / T->cell));
  T->gy = (int)fmax(1, ceil(world->h / T->cell));
  while (T->gx * T->gy > T->headLen) {
    T->cell *= 1.25;
    T->gx = (int)fmax(1, ceil(world->w / T->cell));
    T->gy = (int)fmax(1, ceil(world->h / T->cell));
  }
  for (int k = 0; k < T->headLen; k++) T->head[k] = -1;
  T->n = 0;
  T->iterations = T->blocked = T->rewires = 0;
  T->nearCount = 0;
  tree_insert(T, rootX, rootY, -1, 0);
}

static void tree_init(Tree *T, int capacity) {
  memset(T, 0, sizeof *T);
  T->capacity = capacity;
  T->x = calloc(capacity, sizeof(double));
  T->y = calloc(capacity, sizeof(double));
  T->parent = calloc(capacity, sizeof(int32_t));
  T->edge = calloc(capacity, sizeof(double));
  T->cost = calloc(capacity, sizeof(double));
  T->weight = calloc(capacity, sizeof(int32_t));
  T->child = calloc(capacity, sizeof(int32_t));
  T->next = calloc(capacity, sizeof(int32_t));
  T->prev = calloc(capacity, sizeof(int32_t));
  T->link = calloc(capacity, sizeof(int32_t));
  T->stack = calloc(capacity, sizeof(int32_t));
  T->headLen = (int)ceil(capacity / 2.0) + 2 * (int)ceil(sqrt(capacity)) + 8;
  T->head = calloc(T->headLen, sizeof(int32_t));
  T->nearCap = 256;
  T->nearList = calloc(T->nearCap, sizeof(int32_t));
  T->nearDist = calloc(T->nearCap, sizeof(double));
}

static void tree_free(Tree *T) {
  free(T->x); free(T->y); free(T->parent); free(T->edge); free(T->cost); free(T->weight);
  free(T->child); free(T->next); free(T->prev); free(T->link); free(T->stack); free(T->head);
  free(T->nearList); free(T->nearDist);
  memset(T, 0, sizeof *T);
}

static int tree_nearest(const Tree *T, double x, double y) {
  const double *X = T->x, *Y = T->y;
  int best = -1;
  double bd = INFINITY;
  if (T->n <= BRUTE) {
    for (int i = 0; i < T->n; i++) {
      double dx = X[i] - x, dy = Y[i] - y;
      double d = dx * dx + dy * dy;
      if (d < bd) {
        bd = d;
        best = i;
      }
    }
    return best;
  }
  int gx = T->gx, gy = T->gy;
  double cell = T->cell;
  double fci = floor(x / cell), fcj = floor(y / cell);
  int ci = fci < 0 ? 0 : fci >= gx ? gx - 1 : (int)fci;
  int cj = fcj < 0 ? 0 : fcj >= gy ? gy - 1 : (int)fcj;
  int limit = gx > gy ? gx : gy;
  for (int ring = 0; ring <= limit; ring++) {
    int j0 = cj - ring, j1 = cj + ring, i0 = ci - ring, i1 = ci + ring;
    for (int j = j0; j <= j1; j++) {
      if (j < 0 || j >= gy) continue;
      int stride = j == j0 || j == j1 || ring == 0 ? 1 : 2 * ring;
      for (int i = i0; i <= i1; i += stride) {
        if (i < 0 || i >= gx) continue;
        for (int v = T->head[j * gx + i]; v >= 0; v = T->link[v]) {
          double dx = X[v] - x, dy = Y[v] - y;
          double d = dx * dx + dy * dy;
          if (d < bd || (d == bd && v < best)) {
            bd = d;
            best = v;
          }
        }
      }
    }
    double reach = ring * cell;
    if (best >= 0 && bd <= reach * reach) break;
  }
  return best;
}

static int tree_near(Tree *T, double x, double y, double r) {
  int gx = T->gx, gy = T->gy;
  double cell = T->cell;
  double fi0 = floor((x - r) / cell), fi1 = floor((x + r) / cell);
  double fj0 = floor((y - r) / cell), fj1 = floor((y + r) / cell);
  if (fi0 < 0) fi0 = 0;
  if (fj0 < 0) fj0 = 0;
  if (fi1 >= gx) fi1 = gx - 1;
  if (fj1 >= gy) fj1 = gy - 1;
  int i0 = (int)fi0, i1 = (int)fi1, j0 = (int)fj0, j1 = (int)fj1;
  double r2 = r * r;
  int count = 0;
  for (int j = j0; j <= j1; j++) {
    for (int i = i0; i <= i1; i++) {
      for (int v = T->head[j * gx + i]; v >= 0; v = T->link[v]) {
        double dx = T->x[v] - x, dy = T->y[v] - y;
        double d = dx * dx + dy * dy;
        if (d > r2) continue;
        if (count == T->nearCap) {
          T->nearCap *= 2;
          T->nearList = realloc(T->nearList, sizeof(int32_t) * T->nearCap);
          T->nearDist = realloc(T->nearDist, sizeof(double) * T->nearCap);
        }
        T->nearList[count] = v;
        T->nearDist[count] = sqrt(d);
        count++;
      }
    }
  }
  T->nearCount = count;
  return count;
}

static void tree_rewire(Tree *T, int v, int to, double edge) {
  int old = T->parent[v];
  if (T->onRewire) T->onRewire(T->owner, v, old);
  T->rewires++;
  int w = T->weight[v];
  for (int a = old; a >= 0; a = T->parent[a]) T->weight[a] -= w;
  tree_orphan(T, v);
  T->parent[v] = to;
  T->edge[v] = edge;
  tree_adopt(T, to, v);
  for (int a = to; a >= 0; a = T->parent[a]) T->weight[a] += w;
  T->cost[v] = T->cost[to] + edge;
  int top = 0;
  T->stack[top++] = v;
  while (top > 0) {
    int p = T->stack[--top];
    for (int c = T->child[p]; c >= 0; c = T->next[c]) {
      T->cost[c] = T->cost[p] + T->edge[c];
      T->stack[top++] = c;
    }
  }
}

static int tree_extend(Tree *T, double sx, double sy) {
  if (T->n >= T->capacity) return -1;
  T->iterations++;
  World *world = T->world;
  int nearest = tree_nearest(T, sx, sy);
  double ox = T->x[nearest], oy = T->y[nearest];
  double dx = sx - ox, dy = sy - oy;
  double d2 = dx * dx + dy * dy;
  if (d2 == 0) return -1;
  double nx = sx, ny = sy;
  if (d2 > T->eta * T->eta) {
    double k = T->eta / sqrt(d2);
    nx = ox + dx * k;
    ny = oy + dy * k;
    if (nx < 0) nx = 0;
    else if (nx > world->w) nx = world->w;
    if (ny < 0) ny = 0;
    else if (ny > world->h) ny = world->h;
  }
  dx = nx - ox;
  dy = ny - oy;
  double edge = sqrt(dx * dx + dy * dy);
  if (edge == 0 || !world_segment_free(world, ox, oy, nx, ny)) {
    T->blocked++;
    return -1;
  }
  if (!T->star) return tree_insert(T, nx, ny, nearest, edge);

  int count = tree_near(T, nx, ny, near_radius(T->n, T->gamma, T->eta));
  const int32_t *list = T->nearList;
  const double *dist = T->nearDist;
  int parent = nearest;
  double best = T->cost[nearest] + edge;
  for (int k = 0; k < count; k++) {
    int v = list[k];
    if (v == nearest || dist[k] == 0) continue;
    double c = T->cost[v] + dist[k];
    if (c < best && world_segment_free(world, T->x[v], T->y[v], nx, ny)) {
      best = c;
      parent = v;
      edge = dist[k];
    }
  }
  int node = tree_insert(T, nx, ny, parent, edge);
  for (int k = 0; k < count; k++) {
    int v = list[k];
    if (v == parent || dist[k] == 0) continue;
    if (T->cost[node] + dist[k] < T->cost[v] && world_segment_free(world, nx, ny, T->x[v], T->y[v]))
      tree_rewire(T, v, node, dist[k]);
  }
  return node;
}

/* ── the scene ── */

typedef enum { G_STONES, G_WALLS, G_CHAMBERS, G_MIXED } Ground;

typedef struct {
  int star;
  double eta, gamma;
  int samples;
  double goals;
  Ground ground;
  double density;
} Settings;

#define MAX_GOALS 5
#define GOAL_RADIUS 0.022
#define CLEARING 0.05
#define GROUND_LIFE 4
#define ASPECT_MIN 0.42
#define ASPECT_MAX 3.6
#define MARGIN 0.07
#define STONES 26
#define WALLS 22
#define CHAMBERS 9

typedef struct {
  int index;
  World world;
  double rootX, rootY;
  double goals[2 * MAX_GOALS];
  int ngoals; /* doubles in goals */
} Scene;

/* A growable list of doubles. */
typedef struct { double *d; int n, cap; } DList;
static void dl_push3(DList *l, double a, double b, double c) {
  if (l->n + 3 > l->cap) {
    l->cap = l->cap ? l->cap * 2 : 48;
    l->d = realloc(l->d, sizeof(double) * l->cap);
  }
  l->d[l->n++] = a;
  l->d[l->n++] = b;
  l->d[l->n++] = c;
}

typedef struct { DList *p; int n, cap; } Pieces;
static DList *pieces_add(Pieces *ps) {
  if (ps->n == ps->cap) {
    ps->cap = ps->cap ? ps->cap * 2 : 16;
    ps->p = realloc(ps->p, sizeof(DList) * ps->cap);
  }
  DList *l = &ps->p[ps->n++];
  memset(l, 0, sizeof *l);
  return l;
}
static void pieces_free(Pieces *ps) {
  for (int i = 0; i < ps->n; i++) free(ps->p[i].d);
  free(ps->p);
  memset(ps, 0, sizeof *ps);
}

static void r_direction(uint32_t h, uint32_t k, double *ox, double *oy) {
  for (uint32_t a = 0; a < 16; a++) {
    double x = 2 * r_unit(h, k + 2 * a) - 1;
    double y = 2 * r_unit(h, k + 2 * a + 1) - 1;
    double d = x * x + y * y;
    if (d > 0.04 && d <= 1) {
      double s = 1 / sqrt(d);
      *ox = x * s;
      *oy = y * s;
      return;
    }
  }
  *ox = 1;
  *oy = 0;
}

static int js_round(double x) { return (int)floor(x + 0.5); }

static void pieces_of(Pieces *out, uint32_t seed, int index, double w, double h, Ground kind, double density,
                      double share) {
  int most = kind == G_STONES ? STONES : kind == G_WALLS ? WALLS : CHAMBERS;
  int count = js_round(density * share * most);
  uint32_t salt = kind == G_STONES ? 0x51 : kind == G_WALLS ? 0x52 : 0x53;
  for (int j = 0; j < count; j++) {
    int generation = (int)floor((double)(index + (j % GROUND_LIFE)) / GROUND_LIFE);
    uint32_t hash = r_mix(r_mix(r_mix(seed, salt), (uint32_t)j), (uint32_t)generation);
    DList *discs = pieces_add(out);
    double cx = w * r_unit(hash, 0), cy = h * r_unit(hash, 1);
    if (kind == G_STONES) {
      double r = 0.034 + 0.05 * r_unit(hash, 2) * r_unit(hash, 3);
      dl_push3(discs, cx, cy, r);
      int more = 1 + (int)floor(3 * r_unit(hash, 4));
      for (int m = 0; m < more; m++) {
        double ux, uy;
        r_direction(hash, 16 + 40 * m, &ux, &uy);
        double rr = r * (0.5 + 0.4 * r_unit(hash, 5 + m));
        double reach = r * (0.55 + 0.6 * r_unit(hash, 9 + m));
        dl_push3(discs, cx + ux * reach, cy + uy * reach, rr);
      }
    } else if (kind == G_WALLS) {
      double r = 0.0055, step = 0.006;
      double length = 0.16 + 0.42 * r_unit(hash, 2);
      int steps = js_round(length / step);
      double ux, uy;
      r_direction(hash, 16, &ux, &uy);
      double turn = (2 * r_unit(hash, 3) - 1) * 0.022;
      double tc = (1 - turn * turn) / (1 + turn * turn);
      double ts = (2 * turn) / (1 + turn * turn);
      int door = r_unit(hash, 4) < 0.6 ? (int)floor(steps * (0.25 + 0.5 * r_unit(hash, 5))) : -100;
      double px = cx - 0.5 * length * ux, py = cy - 0.5 * length * uy;
      for (int s = 0; s < steps; s++) {
        if (s < door - 4 || s > door + 4) dl_push3(discs, px, py, r);
        px += ux * step;
        py += uy * step;
        double vx = ux * tc - uy * ts;
        uy = ux * ts + uy * tc;
        ux = vx;
      }
    } else {
      double r = 0.0055;
      double radius = 0.07 + 0.13 * r_unit(hash, 2);
      int steps = js_round((6.283185307179586 * radius) / 0.006);
      if (steps < 12) steps = 12;
      double t = 3.141592653589793 / steps;
      double tc = (1 - t * t) / (1 + t * t);
      double ts = (2 * t) / (1 + t * t);
      double ux, uy;
      r_direction(hash, 16, &ux, &uy);
      int doors = 1 + (int)floor(2 * r_unit(hash, 3));
      int doorAt = (int)floor(steps * r_unit(hash, 4));
      int second = (doorAt + (int)floor(steps * (0.3 + 0.4 * r_unit(hash, 5)))) % steps;
      for (int s = 0; s < steps; s++) {
        int a1 = (s - doorAt + steps) % steps, a2 = (doorAt - s + steps) % steps;
        int b1 = (s - second + steps) % steps, b2 = (second - s + steps) % steps;
        int gapA = a1 < a2 ? a1 : a2;
        int gapB = b1 < b2 ? b1 : b2;
        if (gapA > 4 && (doors < 2 || gapB > 4)) dl_push3(discs, cx + ux * radius, cy + uy * radius, r);
        double vx = ux * tc - uy * ts;
        uy = ux * ts + uy * tc;
        ux = vx;
      }
    }
  }
}

static void ground_of(Pieces *out, uint32_t seed, int index, double w, double h, const Settings *st) {
  double density = st->density < 0 ? 0 : st->density > 1 ? 1 : st->density;
  if (st->ground != G_MIXED) {
    pieces_of(out, seed, index, w, h, st->ground, density, 1);
    return;
  }
  pieces_of(out, seed, index, w, h, G_CHAMBERS, density, 0.5);
  pieces_of(out, seed, index, w, h, G_WALLS, density, 0.5);
  pieces_of(out, seed, index, w, h, G_STONES, density, 0.3);
}

static int connected(const World *world, double rootX, double rootY, const double *goals, int ngoals) {
  if (world->count == 0) return 1;
  double c = 0.008;
  int nx = (int)fmax(1, ceil(world->w / c));
  int ny = (int)fmax(1, ceil(world->h / c));
  uint8_t *seen = calloc((size_t)nx * ny, 1);
  int32_t *queue = malloc(sizeof(int32_t) * nx * ny);
#define AT(X, Y) ((int)fmin(ny - 1, fmax(0, floor((Y) / c))) * nx + (int)fmin(nx - 1, fmax(0, floor((X) / c))))
  int headAt = 0, tail = 0;
  int first = AT(rootX, rootY);
  seen[first] = 1;
  queue[tail++] = first;
  while (headAt < tail) {
    int cell = queue[headAt++];
    int i = cell % nx, j = cell / nx;
    for (int k = 0; k < 4; k++) {
      int a = i + (k == 0 ? 1 : k == 1 ? -1 : 0);
      int b = j + (k == 2 ? 1 : k == 3 ? -1 : 0);
      if (a < 0 || b < 0 || a >= nx || b >= ny) continue;
      int to = b * nx + a;
      if (seen[to]) continue;
      seen[to] = 1;
      if (world_is_free(world, (a + 0.5) * c, (b + 0.5) * c, 0.004)) queue[tail++] = to;
    }
  }
  int result = 1;
  for (int g = 0; g < ngoals; g += 2) {
    int cell = AT(goals[g], goals[g + 1]);
    int ok = 0;
    int i = cell % nx, j = cell / nx;
    for (int b = j - 1; b <= j + 1 && !ok; b++)
      for (int a = i - 1; a <= i + 1 && !ok; a++) {
        if (a < 0 || b < 0 || a >= nx || b >= ny) continue;
        int to = b * nx + a;
        ok = seen[to] == 1 && world_is_free(world, (a + 0.5) * c, (b + 0.5) * c, 0.004);
      }
    if (!ok) {
      result = 0;
      break;
    }
  }
#undef AT
  free(seen);
  free(queue);
  return result;
}

static int keep_out(const Scene *sc, double x, double y, double r) {
  double reach = r + CLEARING;
  if ((x - sc->rootX) * (x - sc->rootX) + (y - sc->rootY) * (y - sc->rootY) < reach * reach) return 1;
  for (int g = 0; g < sc->ngoals; g += 2) {
    double dx = x - sc->goals[g], dy = y - sc->goals[g + 1];
    if (dx * dx + dy * dy < reach * reach) return 1;
  }
  return 0;
}

/* Builds a new scene into `sc` (whose world must be empty or freed). */
static void make_scene(Scene *sc, uint32_t seed, int index, double aspect, const double *from,
                       const Settings *st) {
  double a = aspect < ASPECT_MIN ? ASPECT_MIN : aspect > ASPECT_MAX ? ASPECT_MAX : aspect;
  double w = sqrt(a), h = 1 / w;
  uint32_t hash = r_mix(r_mix(seed, 0x032), (uint32_t)index);
  double mx = fmin(MARGIN, 0.2 * w), my = fmin(MARGIN, 0.2 * h);
#define PLACE_X(k) (mx + (w - 2 * mx) * r_unit(hash, (k)))
#define PLACE_Y(k) (my + (h - 2 * my) * r_unit(hash, (k) + 1))
  double rootX = PLACE_X(0), rootY = PLACE_Y(0);
  if (from) {
    rootX = fmin(w - 0.5 * mx, fmax(0.5 * mx, from[0] * w));
    rootY = fmin(h - 0.5 * my, fmax(0.5 * my, from[1] * h));
  }
  int count = js_round(st->goals);
  if (count < 1) count = 1;
  if (count > MAX_GOALS) count = MAX_GOALS;
  memset(sc->goals, 0, sizeof sc->goals);
  double span = fmax(w, h);
  for (int g = 0; g < count; g++) {
    double bestScore = -1;
    for (int c = 0; c < 32; c++) {
      uint32_t k = 8 + 100 * g + 2 * c;
      double x = PLACE_X(k), y = PLACE_Y(k);
      double score = sqrt((x - rootX) * (x - rootX) + (y - rootY) * (y - rootY)) / (0.5 * span);
      for (int o = 0; o < g; o++) {
        double dx = x - sc->goals[2 * o], dy = y - sc->goals[2 * o + 1];
        score = fmin(score, sqrt(dx * dx + dy * dy) / (0.3 * span));
      }
      if (score > bestScore) {
        bestScore = score;
        sc->goals[2 * g] = x;
        sc->goals[2 * g + 1] = y;
      }
      if (score >= 1) break;
    }
  }
#undef PLACE_X
#undef PLACE_Y
  sc->index = index;
  sc->rootX = rootX;
  sc->rootY = rootY;
  sc->ngoals = 2 * count;

  Pieces pieces = {0};
  ground_of(&pieces, seed, index, w, h, st);
  DList discs = {0};
  for (int p = 0; p < pieces.n; p++) {
    const DList *pc = &pieces.p[p];
    for (int d = 0; d < pc->n; d += 3)
      if (!keep_out(sc, pc->d[d], pc->d[d + 1], pc->d[d + 2])) dl_push3(&discs, pc->d[d], pc->d[d + 1], pc->d[d + 2]);
  }
  world_init(&sc->world, w, h, discs.d, discs.n);
  if (!connected(&sc->world, rootX, rootY, sc->goals, sc->ngoals)) {
    discs.n = 0;
    world_free(&sc->world);
    world_init(&sc->world, w, h, NULL, 0);
    for (int p = 0; p < pieces.n; p++) {
      const DList *pc = &pieces.p[p];
      int before = discs.n;
      for (int d = 0; d < pc->n; d += 3)
        if (!keep_out(sc, pc->d[d], pc->d[d + 1], pc->d[d + 2]))
          dl_push3(&discs, pc->d[d], pc->d[d + 1], pc->d[d + 2]);
      if (discs.n == before) continue;
      World next;
      world_init(&next, w, h, discs.d, discs.n);
      if (connected(&next, rootX, rootY, sc->goals, sc->ngoals)) {
        world_free(&sc->world);
        sc->world = next;
      } else {
        world_free(&next);
        discs.n = before;
      }
    }
  }
  free(discs.d);
  pieces_free(&pieces);
}

static int samples_by(int step, int steps, int total) {
  if (step >= steps) return total;
  if (step <= 0) return 0;
  double u = (double)step / steps;
  double g = u * (0.12 + 0.88 * u);
  double v = floor(total * g);
  return v < total ? (int)v : total;
}

typedef void (*SampleFn)(void *owner, double x, double y, int node);

typedef struct {
  Scene *scene;
  Tree tree;
  uint32_t key;
  Settings settings;
  int32_t *reached[MAX_GOALS];
  int nreached[MAX_GOALS];
  SampleFn onSample;
  void *owner;
} Search;

static void search_note(Search *S, int node) {
  double x = S->tree.x[node], y = S->tree.y[node];
  for (int g = 0; 2 * g < S->scene->ngoals; g++) {
    double dx = x - S->scene->goals[2 * g], dy = y - S->scene->goals[2 * g + 1];
    if (dx * dx + dy * dy <= GOAL_RADIUS * GOAL_RADIUS) S->reached[g][S->nreached[g]++] = node;
  }
}

static void search_begin(Search *S, uint32_t seed, Scene *scene) {
  S->scene = scene;
  S->key = r_mix(r_mix(seed, 0x5a3f), (uint32_t)scene->index);
  tree_reset(&S->tree, &scene->world, scene->rootX, scene->rootY, S->settings.star, S->settings.eta,
             S->settings.gamma * GAMMA_STAR);
  for (int g = 0; g < MAX_GOALS; g++) S->nreached[g] = 0;
  search_note(S, 0);
}

static void search_init(Search *S, uint32_t seed, Scene *scene, const Settings *st) {
  memset(S, 0, sizeof *S);
  S->settings = *st;
  tree_init(&S->tree, st->samples + 1);
  for (int g = 0; g < MAX_GOALS; g++) S->reached[g] = malloc(sizeof(int32_t) * (st->samples + 1));
  search_begin(S, seed, scene);
}

static void search_free(Search *S) {
  tree_free(&S->tree);
  for (int g = 0; g < MAX_GOALS; g++) free(S->reached[g]);
}

static void search_step(Search *S, int count) {
  Tree *T = &S->tree;
  World *world = &S->scene->world;
  int limit = S->settings.samples < T->iterations + count ? S->settings.samples : T->iterations + count;
  while (T->iterations < limit) {
    uint32_t h = r_mix(S->key, (uint32_t)T->iterations);
    double sx = 0, sy = 0;
    int free_ = 0;
    for (uint32_t a = 0; a < 64 && !free_; a++) {
      sx = world->w * r_unit(h, 2 * a);
      sy = world->h * r_unit(h, 2 * a + 1);
      free_ = world_is_free(world, sx, sy, 0);
    }
    if (!free_) {
      T->iterations++;
      continue;
    }
    int node = tree_extend(T, sx, sy);
    if (node >= 0) search_note(S, node);
    if (S->onSample) S->onSample(S->owner, sx, sy, node);
  }
}

static int search_best(const Search *S, int g) {
  int best = -1;
  for (int k = 0; k < S->nreached[g]; k++) {
    int v = S->reached[g][k];
    if (best < 0 || S->tree.cost[v] < S->tree.cost[best]) best = v;
  }
  return best;
}

/* ───────────────────────────── artwork.ts ──────────────────────────── */

#define SPROUT 16
#define COOL 70
#define GHOSTS 16384
#define MOTES 1024
#define MOTE_LIFE 40
#define MELT 9
#define TRAILS 4
#define TRAIL_LIFE 2.6
#define SOFT 8192
#define TAKE 0.1
#define RELEASE 0.02
#define PATH_WEIGHT 1
#define MOTE_STRENGTH 0.55
#define SPARKLE 1
#define EXPOSURE 1

static const ParamDef PARAMS[] = {
    {"rule", P_STR, 0, "star"},      {"eta", P_NUM, 0.05},     {"gamma", P_NUM, 1.1},
    {"samples", P_NUM, 30000},       {"goals", P_NUM, 3},      {"ground", P_STR, 0, "mixed"},
    {"density", P_NUM, 0.7},         {"growth", P_NUM, 80},    {"rest", P_NUM, 20},
    {"memory", P_NUM, 8},            {"taper", P_NUM, 0.6},    {"tint", P_STR, 0, "weight"},
    {"bloom", P_NUM, 0.5},           {"palette", P_STR, 0, "aurora"},
};

static const RefDef REFS[] = {
    {199810, ""},
    {42, ""},
    {1998, "rule=rrt eta=0.015 goals=1 ground=stones palette=gilt"},
    {11, "eta=0.01 goals=2 taper=1 palette=rose"},
    {1513, "ground=walls density=1 goals=2 palette=ink"},
    {12, "ground=chambers density=1 goals=5 tint=reach palette=glacier"},
};

typedef enum { T_WEIGHT, T_REACH, T_AGE } Tint;

typedef struct {
  float *uv;
  int count;
  double since;
  int used;
} Trail;

typedef struct {
  const ArtCtx *ctx;
  Search search;
  Scene scene;
  Settings settings;
  int step;
  long tick;
  int growSteps, restSteps, cycleSteps;
  int32_t *born, *flash, *mark;
  float *hold;
  int held;
  float ghostEnds[GHOSTS * 4];
  long ghostTick[GHOSTS];
  int ghostHead;
  float moteAt[MOTES * 2];
  long moteTick[MOTES];
  uint8_t moteMade[MOTES];
  int moteHead;
  float *old;
  int oldCount;
  double oldSince;
  int oldDirty;
  Trail trails[TRAILS];
  int ntrails;
  /* drawing */
  GLuint lineProg, sheetProg, lut;
  GLuint vaos[3], buffers[3];
  long bufferSize[3];
  float *core;
  int coreCap; /* instances */
  float soft[SOFT * 8];
  GLuint coreTexture, coreFbo, haloTexture, haloFbo;
  int haloW, haloH, targetW, targetH;
  float background[3];
  int dark;
  GLint l_res, l_px, l_fade, l_soft, l_twinkle, l_sparkle, l_lut, l_soft_f;
  GLint s_core, s_halo, s_res, s_bg, s_dark, s_bloom, s_exposure, s_frame, s_px;
} State;

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static double heavy(double radius, double hold) { return radius * (1 - 0.5 * hold) + (0.35 + PATH_WEIGHT) * hold; }
static double smooth(double v) {
  double t = clamp01(v);
  return t * t * (3 - 2 * t);
}

static Settings read_settings(const Params *p) {
  Settings s;
  s.star = P_is(p, "rule", "star");
  s.eta = P_num(p, "eta");
  s.gamma = P_num(p, "gamma");
  s.samples = (int)P_num(p, "samples");
  s.goals = P_num(p, "goals");
  s.ground = P_is(p, "ground", "stones") ? G_STONES : P_is(p, "ground", "walls") ? G_WALLS
           : P_is(p, "ground", "chambers") ? G_CHAMBERS : G_MIXED;
  s.density = P_num(p, "density");
  return s;
}

static double sheet_aspect(const ArtCtx *c) {
  double width = c->w / c->dpr, height = c->h / c->dpr;
  return floor((64 * fmax(1, width)) / fmax(1, height) + 0.5) / 64;
}

static Tint tint_of(const Params *p) {
  return P_is(p, "tint", "reach") ? T_REACH : P_is(p, "tint", "age") ? T_AGE : T_WEIGHT;
}

static void on_rewire(void *owner, int node, int oldParent) {
  State *s = owner;
  const Tree *tree = &s->search.tree;
  double w = s->scene.world.w, h = s->scene.world.h;
  int g = 4 * s->ghostHead;
  s->ghostEnds[g] = (float)(tree->x[oldParent] / w);
  s->ghostEnds[g + 1] = (float)(tree->y[oldParent] / h);
  s->ghostEnds[g + 2] = (float)(tree->x[node] / w);
  s->ghostEnds[g + 3] = (float)(tree->y[node] / h);
  s->ghostTick[s->ghostHead] = s->tick;
  s->ghostHead = (s->ghostHead + 1) % GHOSTS;
  s->flash[node] = s->step;
}

static void on_sample(void *owner, double x, double y, int node) {
  State *s = owner;
  double w = s->scene.world.w, h = s->scene.world.h;
  s->moteAt[2 * s->moteHead] = (float)(x / w);
  s->moteAt[2 * s->moteHead + 1] = (float)(y / h);
  s->moteTick[s->moteHead] = s->tick;
  s->moteMade[s->moteHead] = node >= 0 ? 1 : 0;
  s->moteHead = (s->moteHead + 1) % MOTES;
}

static void begin(State *s) {
  const Params *p = &s->ctx->params;
  double ts = s->ctx->timestep;
  int n = s->settings.samples + 1;
  s->step = 0;
  s->growSteps = js_round(P_num(p, "growth") / ts);
  if (s->growSteps < 60) s->growSteps = 60;
  s->restSteps = js_round(P_num(p, "rest") / ts);
  if (s->restSteps < 60) s->restSteps = 60;
  s->cycleSteps = s->growSteps + s->restSteps;
  for (int i = 0; i < n; i++) {
    s->born[i] = 0;
    s->flash[i] = -1000000000;
    s->hold[i] = 0;
    s->mark[i] = -1;
  }
  s->held = 0;
}

/* One instance per edge of the tree into `out` from instance `at`, as it stands at step `now`. */
static int fill_tree(State *s, float *out, int at, double now, double taper, Tint tint) {
  const Tree *T = &s->search.tree;
  int n = T->n;
  double iw = 1 / s->scene.world.w, ih = 1 / s->scene.world.h;
  double logN = log(n > 2 ? n : 2);
  double far = 1e-9;
  if (tint == T_REACH)
    for (int i = 0; i < n; i++)
      if (T->cost[i] > far) far = T->cost[i];
  double cap = 0.36 + 3.4 * taper;
  int o = 8 * at;
  for (int i = 1; i < n; i++) {
    int p = T->parent[i];
    double age = now - s->born[i];
    double run = age >= SPROUT ? 1 : 1 - (1 - age / SPROUT) * (1 - age / SPROUT);
    double px = T->x[p], py = T->y[p];
    double wgt = T->weight[i];
    double order = log(wgt) / logN;
    double warm = age < 6 * COOL ? exp(-age / COOL) : 0;
    double since = now - s->flash[i];
    if (since < 6 * COOL) warm = fmax(warm, 0.8 * exp(-since / COOL));
    double tone;
    if (tint == T_REACH) tone = 0.1 + 0.72 * pow(1 - T->cost[i] / far, 1.6) + 0.12 * order;
    else if (tint == T_AGE) tone = 0.1 + 0.7 * pow(1 - (double)i / n, 3) + 0.1 * order;
    else tone = 0.1 + 0.66 * pow(order, 1.15);
    double radius = 0.36 + taper * 0.085 * (pow(wgt, 0.45) - 1);
    if (radius > cap) radius = cap;
    out[o] = (float)(px * iw);
    out[o + 1] = (float)(py * ih);
    out[o + 2] = (float)((px + (T->x[i] - px) * run) * iw);
    out[o + 3] = (float)((py + (T->y[i] - py) * run) * ih);
    out[o + 4] = (float)(radius + 0.25 * warm);
    out[o + 5] = (float)(tone + 0.6 * warm);
    out[o + 6] = (float)(0.62 + 0.38 * order + 0.5 * warm);
    out[o + 7] = (float)order;
    o += 8;
  }
  return n - 1;
}

static void keep(State *s) {
  const Params *p = &s->ctx->params;
  const Tree *T = &s->search.tree;
  s->oldCount = fill_tree(s, s->old, 0, s->step + 1e6, P_num(p, "taper"), tint_of(p));
  for (int i = 1; i < T->n; i++) {
    double hd = s->hold[i];
    if (hd <= 0) continue;
    int o = 8 * (i - 1);
    s->old[o + 4] = (float)heavy(s->old[o + 4], hd);
    s->old[o + 5] = (float)(0.72 + 0.28 * hd);
    s->old[o + 6] = (float)fmax(s->old[o + 6], hd);
    s->old[o + 7] = 1;
  }
  s->oldSince = (double)s->tick;
  s->oldDirty = 1;
}

static void release_targets(State *s) {
  if (s->coreFbo) glDeleteFramebuffers(1, &s->coreFbo);
  if (s->coreTexture) glDeleteTextures(1, &s->coreTexture);
  if (s->haloFbo) glDeleteFramebuffers(1, &s->haloFbo);
  if (s->haloTexture) glDeleteTextures(1, &s->haloTexture);
  s->coreFbo = s->haloFbo = s->coreTexture = s->haloTexture = 0;
}

static void allocate_targets(State *s) {
  release_targets(s);
  int width = s->ctx->w > 1 ? s->ctx->w : 1, height = s->ctx->h > 1 ? s->ctx->h : 1;
  s->targetW = width;
  s->targetH = height;
  s->coreTexture = ss_texture(width, height, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  s->coreFbo = ss_fbo(s->coreTexture);
  s->haloW = width >> 1 > 1 ? width >> 1 : 1;
  s->haloH = height >> 1 > 1 ? height >> 1 : 1;
  s->haloTexture = ss_texture(s->haloW, s->haloH, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->haloFbo = ss_fbo(s->haloTexture);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->lineProg = ss_program(LINE_VERTEX, LINE_FRAGMENT);
  s->sheetProg = ss_program(SS_FULLSCREEN_VERTEX, SHEET_FRAGMENT);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(l_res, lineProg, "uResolution"); U(l_px, lineProg, "uPx"); U(l_fade, lineProg, "uFade");
  U(l_soft, lineProg, "uSoft"); U(l_twinkle, lineProg, "uTwinkle"); U(l_sparkle, lineProg, "uSparkle");
  U(l_lut, lineProg, "uLut");
  U(s_core, sheetProg, "uCore"); U(s_halo, sheetProg, "uHalo"); U(s_res, sheetProg, "uResolution");
  U(s_bg, sheetProg, "uBackground"); U(s_dark, sheetProg, "uDark"); U(s_bloom, sheetProg, "uBloom");
  U(s_exposure, sheetProg, "uExposure"); U(s_frame, sheetProg, "uFrame"); U(s_px, sheetProg, "uPx");
#undef U
  for (int k = 0; k < 3; k++) {
    glGenVertexArrays(1, &s->vaos[k]);
    glGenBuffers(1, &s->buffers[k]);
    glBindVertexArray(s->vaos[k]);
    glBindBuffer(GL_ARRAY_BUFFER, s->buffers[k]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 32, (void *)0);
    glVertexAttribDivisor(0, 1);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 32, (void *)16);
    glVertexAttribDivisor(1, 1);
    s->bufferSize[k] = 0;
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  /* applyPalette: what each tone adds to the ground (or, on paper, takes from it). */
  const Palette *pal = ss_palette(P_str(p, "palette"));
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  uint8_t data[256 * 4];
  for (int i = 0; i < 256; i++) {
    float c[3];
    ss_sample_ramp(pal->stops, pal->nstops, i / 255.0, c);
    for (int k = 0; k < 3; k++) data[4 * i + k] = (uint8_t)floor(255 * fabs((double)c[k] - s->background[k]) + 0.5);
    data[4 * i + 3] = 255;
  }
  s->lut = ss_texture(256, 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, data);
  allocate_targets(s);

  /* reset */
  s->settings = read_settings(p);
  int n = s->settings.samples + 1;
  make_scene(&s->scene, ctx->seed, -1, sheet_aspect(ctx), NULL, &s->settings);
  search_init(&s->search, ctx->seed, &s->scene, &s->settings);
  s->born = calloc(n, sizeof(int32_t));
  s->flash = calloc(n, sizeof(int32_t));
  s->hold = calloc(n, sizeof(float));
  s->mark = calloc(n, sizeof(int32_t));
  s->old = calloc((size_t)8 * n, sizeof(float));
  s->coreCap = 2 * n + GHOSTS + MOTES + 64;
  s->core = calloc((size_t)8 * s->coreCap, sizeof(float));
  s->oldCount = 0;
  s->oldSince = -1e9;
  s->oldDirty = 1;
  s->ntrails = 0;
  s->tick = 0;
  for (int k = 0; k < GHOSTS; k++) s->ghostTick[k] = -1000000000;
  for (int k = 0; k < MOTES; k++) s->moteTick[k] = -1000000000;
  s->ghostHead = s->moteHead = 0;
  begin(s);
  search_step(&s->search, s->settings.samples);
  for (int g = 0; g < s->settings.goals; g++)
    for (int v = search_best(&s->search, g); v >= 0 && s->hold[v] == 0; v = s->search.tree.parent[v]) s->hold[v] = 1;
  keep(s);
  world_free(&s->scene.world);
  make_scene(&s->scene, ctx->seed, 0, sheet_aspect(ctx), NULL, &s->settings);
  search_begin(&s->search, ctx->seed, &s->scene);
  s->search.tree.onRewire = on_rewire;
  s->search.tree.owner = s;
  s->search.onSample = on_sample;
  s->search.owner = s;
  begin(s);
}

/* Leave this tree where it stands and root the next where it arrived. */
static void advance_tree(State *s) {
  Search *search = &s->search;
  const Tree *T = &search->tree;
  double w = s->scene.world.w, h = s->scene.world.h;
  int best = search_best(search, 0);
  if (best >= 0) {
    int count = 0;
    for (int v = best; v >= 0; v = T->parent[v]) count++;
    if (s->ntrails == TRAILS) {
      free(s->trails[0].uv);
      memmove(&s->trails[0], &s->trails[1], sizeof(Trail) * (TRAILS - 1));
      s->ntrails--;
    }
    Trail *tr = &s->trails[s->ntrails++];
    tr->uv = malloc(sizeof(float) * 2 * count);
    tr->count = count;
    tr->since = (double)s->tick;
    int k = count;
    for (int v = best; v >= 0; v = T->parent[v]) {
      k--;
      tr->uv[2 * k] = (float)(T->x[v] / w);
      tr->uv[2 * k + 1] = (float)(T->y[v] / h);
    }
  }
  keep(s);
  double from[2] = {s->scene.goals[0] / w, s->scene.goals[1] / h};
  int next = s->scene.index + 1;
  world_free(&s->scene.world);
  make_scene(&s->scene, s->ctx->seed, next, sheet_aspect(s->ctx), from, &s->settings);
  search_begin(search, s->ctx->seed, &s->scene);
  begin(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  Search *search = &s->search;
  Tree *T = &search->tree;
  int st = ++s->step;
  if (st <= s->growSteps) {
    int from = T->n;
    search_step(search, samples_by(st, s->growSteps, s->settings.samples) - T->iterations);
    for (int i = from; i < T->n; i++) s->born[i] = st;
  }
  int found = 0;
  for (int g = 0; g < s->settings.goals; g++) {
    int v = search_best(search, g);
    if (v >= 0) found = 1;
    while (v >= 0 && s->mark[v] != st) {
      s->mark[v] = st;
      v = T->parent[v];
    }
  }
  if (found || s->held > 0) {
    int held = 0;
    for (int i = 0; i < T->n; i++) {
      float now = s->hold[i];
      float next = s->mark[i] == st ? (float)(now + (1 - now) * TAKE) : now < 0.004 ? 0 : (float)(now * (1 - RELEASE));
      s->hold[i] = next;
      if (next > 0) held++;
    }
    s->held = held;
  }
  s->tick++;
  if (st >= s->cycleSteps) advance_tree(s);
}

static void upload(State *s, int k, const float *data, long capFloats, int count) {
  glBindBuffer(GL_ARRAY_BUFFER, s->buffers[k]);
  if (s->bufferSize[k] < capFloats) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)capFloats * 4, NULL, GL_DYNAMIC_DRAW);
    s->bufferSize[k] = capFloats;
  }
  if (count > 0) glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)count * 32, data);
}

typedef struct {
  float *buf;
  int count, cap;
} Sink;

static void put(Sink *k, double u0, double v0, double u1, double v1, double radius, double tone, double strength) {
  if (k->count >= k->cap) return;
  float *o = k->buf + 8 * k->count++;
  o[0] = (float)u0;
  o[1] = (float)v0;
  o[2] = (float)u1;
  o[3] = (float)v1;
  o[4] = (float)radius;
  o[5] = (float)tone;
  o[6] = (float)strength;
  o[7] = 1;
}
static void light(Sink *k, double u, double v, double radius, double tone, double strength) {
  if (strength <= 0) return;
  put(k, u, v, u, v, radius, tone, strength);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->targetW != c->w || s->targetH != c->h) allocate_targets(s);
  int pw = c->w, ph = c->h;
  const Search *search = &s->search;
  const Tree *T = &search->tree;
  double iw = 1 / s->scene.world.w, ih = 1 / s->scene.world.h;
  double ts = c->timestep;
  double alpha = f->alpha;
  double now = s->step + alpha;
  double tick = s->tick + alpha;
  double seconds = tick * ts;
  double px = fmin(4, fmax(0.5, sqrt((double)pw * ph) / 1100));
  int low = c->quality == Q_LOW;
  double pathWeight = PATH_WEIGHT;
  double memory = P_num(p, "memory") / ts;
  Sink soft = {s->soft, 0, SOFT};
  Sink core = {s->core, 0, s->coreCap};

  /* 1 — the tree. */
  core.count = fill_tree(s, s->core, 0, now, P_num(p, "taper"), tint_of(p));

  /* 2 — what rewiring let go of. */
  if (memory > 0) {
    for (int k = 0; k < GHOSTS; k++) {
      double age = tick - s->ghostTick[k];
      if (age >= memory) continue;
      double left = 1 - age / memory;
      const float *g = s->ghostEnds + 4 * k;
      put(&core, g[0], g[1], g[2], g[3], 0.34, 0.04 + 0.1 * left * left, 0.55 * left * left);
    }
  }

  /* 3 — where the samples fell. */
  for (int k = 0; k < MOTES; k++) {
    double age = tick - s->moteTick[k];
    if (age >= MOTE_LIFE || age < 0) continue;
    double left = 1 - age / MOTE_LIFE;
    double u = s->moteAt[2 * k], v = s->moteAt[2 * k + 1];
    put(&core, u, v, u, v, 0.75, s->moteMade[k] ? 0.75 : 0.25, MOTE_STRENGTH * left * left);
  }

  /* 4 — the ways found before. */
  double life = TRAIL_LIFE * s->cycleSteps;
  for (int t = 0; t < s->ntrails; t++) {
    const Trail *tr = &s->trails[t];
    double left = 1 - (tick - tr->since) / life;
    if (left <= 0) continue;
    double strength = 0.75 * left * left;
    const float *uv = tr->uv;
    for (int k = 1; k < tr->count; k++) {
      put(&core, uv[2 * k - 2], uv[2 * k - 1], uv[2 * k], uv[2 * k + 1], 0.45 + 0.9 * pathWeight * left * left,
          0.6 + 0.4 * left, strength);
      if (!low && (k & 1) == 0) light(&soft, uv[2 * k], uv[2 * k + 1], 5 * pathWeight, 0.6, 0.1 * strength);
    }
  }

  /* 5 — the way found now, heavy. */
  if (s->held > 0) {
    for (int i = 1; i < T->n; i++) {
      double hd = s->hold[i];
      if (hd <= 0) continue;
      int pa = T->parent[i];
      double base = s->core[8 * (i - 1) + 4];
      put(&core, T->x[pa] * iw, T->y[pa] * ih, T->x[i] * iw, T->y[i] * ih, heavy(base, hd), 0.72 + 0.28 * hd, hd);
      if (!low) light(&soft, T->x[i] * iw, T->y[i] * ih, 3 + 7 * pathWeight, 0.9, 0.16 * hd);
    }
  }

  /* 6 — the root, the places to be reached, and the one who goes there. */
  double breath = 0.5 + 0.5 * sin(SS_TAU * fmod(seconds / 5.3, 1));
  double rootU = s->scene.rootX * iw, rootV = s->scene.rootY * ih;
  put(&core, rootU, rootV, rootU, rootV, 1.9, 1, 1);
  light(&soft, rootU, rootV, 16, 0.85, 0.42);
  double goalPx = (GOAL_RADIUS * sqrt((double)pw * ph)) / px;
  for (int g = 0; g < s->settings.goals; g++) {
    double u = s->scene.goals[2 * g] * iw, v = s->scene.goals[2 * g + 1] * ih;
    int reached = search_best(search, g) >= 0;
    put(&core, u, v, u, v, reached ? 1.7 : 1.1 + 0.4 * breath, reached ? 1 : 0.8, 1);
    light(&soft, u, v, fmax(10, goalPx * (reached ? 1.2 : 0.9 + 0.5 * breath)), reached ? 0.9 : 0.7,
          reached ? 0.5 : 0.16 + 0.2 * breath);
  }
  double arriving = (now - s->growSteps) / s->restSteps;
  int way = search_best(search, 0);
  if (arriving > 0 && way >= 0) {
    double at = smooth(arriving) * T->cost[way];
    int v = way;
    while (T->parent[v] >= 0 && T->cost[T->parent[v]] > at) v = T->parent[v];
    int pa = T->parent[v] >= 0 ? T->parent[v] : v;
    double span = T->cost[v] - T->cost[pa];
    double fr = span > 0 ? clamp01((at - T->cost[pa]) / span) : 1;
    double u = (T->x[pa] + (T->x[v] - T->x[pa]) * fr) * iw;
    double vv = (T->y[pa] + (T->y[v] - T->y[pa]) * fr) * ih;
    double shine = smooth(arriving * 12) * (1 - smooth((arriving - 0.9) * 10) * 0.4);
    put(&core, u, vv, u, vv, 2.6, 1, shine);
    light(&soft, u, vv, 22, 1, 0.8 * shine);
    light(&soft, u, vv, 60, 0.6, 0.12 * shine);
  }

  /* The tree before, melting. */
  double melt = clamp01((tick - s->oldSince) / (MELT / ts));
  double fade = 1 - smooth(melt);
  int n = s->settings.samples + 1;
  if (s->oldDirty) {
    upload(s, 2, s->old, 8L * n, s->oldCount);
    s->oldDirty = 0;
  }
  upload(s, 0, s->core, 8L * s->coreCap, core.count);
  upload(s, 1, s->soft, 8L * SOFT, soft.count);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  glUseProgram(s->lineProg);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->l_lut, 0);
  glUniform1f(s->l_twinkle, (float)fmod(seconds / 41, 1));
  glUniform1f(s->l_sparkle, low ? 0.0f : (float)SPARKLE);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glClearColor(0, 0, 0, 1);

  /* Lines never add up: where two cross, the lighter one is seen. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->coreFbo);
  glViewport(0, 0, pw, ph);
  glClear(GL_COLOR_BUFFER_BIT);
  glBlendEquation(GL_MAX);
  glUniform2f(s->l_res, (float)pw, (float)ph);
  glUniform1f(s->l_px, (float)px);
  glUniform1f(s->l_soft, 0);
  if (fade > 0 && s->oldCount > 0) {
    glUniform1f(s->l_fade, (float)fade);
    glBindVertexArray(s->vaos[2]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, s->oldCount);
  }
  glUniform1f(s->l_fade, 1);
  glBindVertexArray(s->vaos[0]);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, core.count);

  /* Lights do. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->haloFbo);
  glViewport(0, 0, s->haloW, s->haloH);
  glClear(GL_COLOR_BUFFER_BIT);
  glBlendEquation(GL_FUNC_ADD);
  glUniform2f(s->l_res, (float)s->haloW, (float)s->haloH);
  glUniform1f(s->l_px, (float)(0.5 * px));
  glUniform1f(s->l_soft, 1);
  glBindVertexArray(s->vaos[1]);
  if (soft.count > 0) glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, soft.count);
  glBindVertexArray(0);
  glDisable(GL_BLEND);

  /* The sheet. */
  double bloom = low ? 0 : P_num(p, "bloom");
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, pw, ph);
  glUseProgram(s->sheetProg);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->coreTexture);
  glGenerateMipmap(GL_TEXTURE_2D);
  glUniform1i(s->s_core, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->haloTexture);
  glUniform1i(s->s_halo, 1);
  glUniform2f(s->s_res, (float)pw, (float)ph);
  glUniform3fv(s->s_bg, 1, s->background);
  glUniform1f(s->s_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->s_bloom, (float)bloom);
  glUniform1f(s->s_exposure, (float)EXPOSURE);
  glUniform1f(s->s_frame, (float)(f->frame % 61));
  glUniform1f(s->s_px, (float)px);
  ss_fullscreen();
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  (void)ctx;
  allocate_targets(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release_targets(s);
  glDeleteProgram(s->lineProg);
  glDeleteProgram(s->sheetProg);
  glDeleteTextures(1, &s->lut);
  glDeleteVertexArrays(3, s->vaos);
  glDeleteBuffers(3, s->buffers);
  search_free(&s->search);
  world_free(&s->scene.world);
  free(s->born); free(s->flash); free(s->hold); free(s->mark); free(s->old); free(s->core);
  for (int t = 0; t < s->ntrails; t++) free(s->trails[t].uv);
}

const ArtDesc ART = {
    .id = "032",
    .slug = "reaching",
    .title = "Reaching",
    .title_ko = "뻗는 가지",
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
