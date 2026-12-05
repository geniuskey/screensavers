/*
 * 036 Hailstones — port of gallery/src/artworks/036-hailstones (v1.0.0).
 *
 * collatz.ts (exact Collatz map, the grove of trajectories, the moving window)
 * is ported to C with uint64 values and an open-addressing hash map in place
 * of Map<number, number>. Drawing: instanced capsules blended with MAX into an
 * RGBA8 target, hailstone points added into B, three reduce-and-blur levels,
 * one compose pass.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── collatz.ts ────────────────────────────── */

#define SAFE_ODD_MAX 3002399751580330ULL /* floor((2^53 - 1 - 1) / 3) */
#define START_LIMIT (1 << 28)
#define DWELL 3
#define GROW_DELAY 0.5
#define WITHER_DELAY 0.5
#define EASE 0.1
#define GONE 0.02
#define MAX_STONES 4096

static uint32_t mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static uint32_t hash2(uint32_t a, uint32_t b) {
  return mix32(mix32(a ^ 0x9e3779b9u) ^ ((b + 1u) * 0x85ebca6bu));
}

static double quarter_octaves(int j) {
  static double QO = 0;
  if (QO == 0) QO = sqrt(sqrt(2.0));
  double f = 1;
  double q = j < 0 ? 1 / QO : QO;
  for (int i = abs(j); i > 0; i--) f *= q;
  return f;
}

typedef struct {
  uint32_t seed;
  double magnitude, roam;
  int window, stride;
} Itinerary;

static double stretch_start(const Itinerary *it, long e) {
  double span = (double)DWELL * it->window * it->stride;
  uint32_t h = hash2(it->seed, (uint32_t)e);
  int quarters = (int)floor(it->roam * 4 + 0.5);
  int j = quarters > 0 ? (int)(h % (uint32_t)(2 * quarters + 1)) - quarters : 0;
  double jitter = 0.75 + (double)(mix32(h ^ 0x5bd1e995u) % 65536u) / 131072;
  double start = floor(it->magnitude * quarter_octaves(j) * jitter);
  double hi = START_LIMIT - span - 1;
  if (start > hi) start = hi - (double)(mix32(h ^ 0x2545f491u) % (uint32_t)(START_LIMIT >> 2));
  if (start < 2) start = 2;
  if (it->stride % 2 == 0 && fmod(start, 2) == 0) start += 1;
  return start;
}

static uint64_t scheduled(const Itinerary *it, long k) {
  long per = (long)DWELL * it->window;
  long e = (long)floor((double)k / per);
  return (uint64_t)(stretch_start(it, e) + (double)(k - e * per) * it->stride);
}

/* Map<number, number> for values < 2^53: linear probing, backward-shift delete. */
typedef struct {
  uint64_t *keys; /* 0 = empty */
  int32_t *vals;
  uint32_t cap, count;
} Index;

static uint32_t idx_slot(uint64_t k, uint32_t mask) {
  k ^= k >> 33;
  k *= 0xff51afd7ed558ccdULL;
  k ^= k >> 33;
  k *= 0xc4ceb9fe1a85ec53ULL;
  k ^= k >> 33;
  return (uint32_t)k & mask;
}

static void idx_init(Index *m, uint32_t cap) {
  m->cap = cap;
  m->count = 0;
  m->keys = calloc(cap, sizeof(uint64_t));
  m->vals = calloc(cap, sizeof(int32_t));
}

static int32_t idx_get(const Index *m, uint64_t k) {
  uint32_t mask = m->cap - 1;
  for (uint32_t i = idx_slot(k, mask);; i = (i + 1) & mask) {
    if (m->keys[i] == k) return m->vals[i];
    if (m->keys[i] == 0) return -1;
  }
}

static void idx_set(Index *m, uint64_t k, int32_t v);

static void idx_rehash(Index *m) {
  Index n;
  idx_init(&n, m->cap * 2);
  for (uint32_t i = 0; i < m->cap; i++)
    if (m->keys[i]) idx_set(&n, m->keys[i], m->vals[i]);
  free(m->keys);
  free(m->vals);
  *m = n;
}

static void idx_set(Index *m, uint64_t k, int32_t v) {
  if ((m->count + 1) * 2 > m->cap) idx_rehash(m);
  uint32_t mask = m->cap - 1;
  uint32_t i = idx_slot(k, mask);
  while (m->keys[i] && m->keys[i] != k) i = (i + 1) & mask;
  if (!m->keys[i]) m->count++;
  m->keys[i] = k;
  m->vals[i] = v;
}

static void idx_del(Index *m, uint64_t k) {
  uint32_t mask = m->cap - 1;
  uint32_t i = idx_slot(k, mask);
  while (m->keys[i] != k) {
    if (!m->keys[i]) return;
    i = (i + 1) & mask;
  }
  m->keys[i] = 0;
  m->count--;
  for (uint32_t j = (i + 1) & mask; m->keys[j]; j = (j + 1) & mask) {
    uint32_t h = idx_slot(m->keys[j], mask);
    /* Move j into the hole at i unless its home h lies cyclically in (i, j]. */
    int stay = (i <= j) ? (i < h && h <= j) : (i < h || h <= j);
    if (!stay) {
      m->keys[i] = m->keys[j];
      m->vals[i] = m->vals[j];
      m->keys[j] = 0;
      i = j;
    }
  }
}

typedef struct {
  int capacity, size, live, members, refused, deepest;
  uint64_t *val;
  int32_t *par, *kid_even, *kid_odd, *cnt, *dep;
  float *shown;
  double *wake;
  uint32_t *gen;
  double *x, *y, *hx, *hy;
  int32_t *stack, *order;
  int visited;
  int32_t *free_list;
  int nfree, free_cap;
  Index index;
  uint64_t *scratch;
  int scratch_cap;

  int32_t stone_node[MAX_STONES];
  uint32_t stone_gen[MAX_STONES];
  float stone_pos[MAX_STONES];
  double stone_start[MAX_STONES];
  int stone_next;
} Grove;

#define GROW_ARR(p, T, oldc, newc, fillv)                         \
  do {                                                           \
    p = realloc(p, sizeof(T) * (size_t)(newc));                  \
    for (int _i = (oldc); _i < (newc); _i++) (p)[_i] = (T)(fillv); \
  } while (0)

static void grove_alloc(Grove *g, int oldc, int newc) {
  GROW_ARR(g->val, uint64_t, oldc, newc, 0);
  GROW_ARR(g->par, int32_t, oldc, newc, -1);
  GROW_ARR(g->kid_even, int32_t, oldc, newc, -1);
  GROW_ARR(g->kid_odd, int32_t, oldc, newc, -1);
  GROW_ARR(g->cnt, int32_t, oldc, newc, 0);
  GROW_ARR(g->dep, int32_t, oldc, newc, 0);
  GROW_ARR(g->shown, float, oldc, newc, 0);
  GROW_ARR(g->wake, double, oldc, newc, 0);
  GROW_ARR(g->gen, uint32_t, oldc, newc, 0);
  GROW_ARR(g->x, double, oldc, newc, 0);
  GROW_ARR(g->y, double, oldc, newc, 0);
  GROW_ARR(g->hx, double, oldc, newc, 0);
  GROW_ARR(g->hy, double, oldc, newc, 0);
  GROW_ARR(g->stack, int32_t, oldc, newc, 0);
  GROW_ARR(g->order, int32_t, oldc, newc, 0);
  g->capacity = newc;
}

static void grove_init(Grove *g) {
  memset(g, 0, sizeof *g);
  grove_alloc(g, 0, 1 << 15);
  g->size = 1;
  g->live = 1;
  g->val[0] = 1;
  idx_init(&g->index, 1 << 16);
  idx_set(&g->index, 1, 0);
  for (int i = 0; i < MAX_STONES; i++) g->stone_node[i] = -1;
}

static void grove_free(Grove *g) {
  free(g->val); free(g->par); free(g->kid_even); free(g->kid_odd); free(g->cnt); free(g->dep);
  free(g->shown); free(g->wake); free(g->gen); free(g->x); free(g->y); free(g->hx); free(g->hy);
  free(g->stack); free(g->order); free(g->free_list); free(g->scratch);
  free(g->index.keys); free(g->index.vals);
  memset(g, 0, sizeof *g);
}

static int grove_add(Grove *g, uint64_t n, double frame, int stone) {
  int made = 0;
  uint64_t v = n;
  int32_t at = idx_get(&g->index, v);
  while (at < 0) {
    if (made == g->scratch_cap) {
      g->scratch_cap = g->scratch_cap ? g->scratch_cap * 2 : 1024;
      g->scratch = realloc(g->scratch, sizeof(uint64_t) * (size_t)g->scratch_cap);
    }
    g->scratch[made++] = v;
    if (v % 2 == 0) v /= 2;
    else {
      if (v > SAFE_ODD_MAX) {
        g->refused++;
        return 0;
      }
      v = 3 * v + 1;
    }
    at = idx_get(&g->index, v);
  }
  int p = at;
  double from = g->shown[at] < 0.5 && g->wake[at] > frame ? g->wake[at] : frame;
  for (int i = made - 1; i >= 0; i--) {
    int s = -1;
    while (s < 0 && g->nfree) {
      int f = g->free_list[--g->nfree];
      if (f < g->size) s = f;
    }
    if (s < 0) {
      if (g->size == g->capacity) grove_alloc(g, g->capacity, g->capacity * 2);
      s = g->size++;
    }
    uint64_t value = g->scratch[i];
    g->val[s] = value;
    g->par[s] = p;
    g->kid_even[s] = -1;
    g->kid_odd[s] = -1;
    g->cnt[s] = 0;
    g->shown[s] = 0;
    g->dep[s] = g->dep[p] + 1;
    g->wake[s] = from + (made - i) * GROW_DELAY;
    g->x[s] = g->x[p];
    g->y[s] = g->y[p];
    if (value % 2 == 0) g->kid_even[p] = s;
    else g->kid_odd[p] = s;
    idx_set(&g->index, value, s);
    g->live++;
    p = s;
  }
  if (g->dep[p] > g->deepest) g->deepest = g->dep[p];
  int tip = p;
  for (int s = tip; s >= 0; s = g->par[s]) g->cnt[s]++;
  g->members++;
  if (stone && tip != 0) {
    int i = g->stone_next;
    g->stone_next = (i + 1) % MAX_STONES;
    g->stone_node[i] = tip;
    g->stone_gen[i] = g->gen[tip];
    g->stone_pos[i] = 0;
    g->stone_start[i] = g->wake[tip] + 12;
  }
  return 1;
}

static int grove_remove(Grove *g, uint64_t n, double frame) {
  int32_t tip = idx_get(&g->index, n);
  if (tip < 0 || g->cnt[tip] == 0) return 0;
  int j = 0;
  for (int s = tip; s >= 0; s = g->par[s]) {
    if (--g->cnt[s] == 0 && s != 0) {
      double w = frame + j * WITHER_DELAY;
      if (w > g->wake[s]) g->wake[s] = w;
      j++;
    }
  }
  g->members--;
  return 1;
}

static void grove_settle(Grove *g) {
  for (int s = 0; s < g->size; s++) {
    g->shown[s] = (float)g->cnt[s];
    g->wake[s] = 0;
  }
  for (int i = 0; i < MAX_STONES; i++) g->stone_node[i] = -1;
  g->stone_next = 0;
}

static void grove_step(Grove *g, double frame, double stone_speed) {
  uint64_t *val = g->val;
  int32_t *cnt = g->cnt, *par = g->par, *ke = g->kid_even, *ko = g->kid_odd;
  float *shown = g->shown;
  for (int s = g->size - 1; s > 0; s--) {
    if (val[s] == 0 || frame < g->wake[s]) continue;
    int c = cnt[s];
    double d = c - (double)shown[s];
    if (d != 0) shown[s] = d > -1e-3 && d < 1e-3 ? (float)c : (float)(shown[s] + d * EASE);
    if (c == 0 && shown[s] < GONE && ke[s] < 0 && ko[s] < 0) {
      int p = par[s];
      if (ke[p] == s) ke[p] = -1;
      else ko[p] = -1;
      idx_del(&g->index, val[s]);
      val[s] = 0;
      shown[s] = 0;
      par[s] = -1;
      g->gen[s]++;
      if (g->nfree == g->free_cap) {
        g->free_cap = g->free_cap ? g->free_cap * 2 : 1024;
        g->free_list = realloc(g->free_list, sizeof(int32_t) * (size_t)g->free_cap);
      }
      g->free_list[g->nfree++] = s;
      g->live--;
    }
  }
  shown[0] = (float)((double)shown[0] + ((double)cnt[0] - shown[0]) * EASE);
  while (g->size > 1 && val[g->size - 1] == 0) g->size--;

  for (int i = 0; i < MAX_STONES; i++) {
    int s = g->stone_node[i];
    if (s < 0) continue;
    if (s >= g->size || g->gen[s] != g->stone_gen[i] || val[s] == 0) {
      g->stone_node[i] = -1;
      continue;
    }
    if (frame < g->stone_start[i]) continue;
    double t = g->stone_pos[i] + stone_speed;
    while (t >= 1) {
      t -= 1;
      s = par[s];
      if (s <= 0) break;
    }
    if (s <= 0) g->stone_node[i] = -1;
    else {
      g->stone_node[i] = s;
      g->stone_gen[i] = g->gen[s];
      g->stone_pos[i] = (float)t;
    }
  }
}

static void grove_layout(Grove *g, const double *turn, int turn_len) {
  double *x = g->x, *y = g->y, *hx = g->hx, *hy = g->hy;
  int32_t *stack = g->stack, *order = g->order, *dep = g->dep;
  int last = turn_len / 4 - 1;
  x[0] = 0; y[0] = 0; hx[0] = 0; hy[0] = 1;
  int top = 0, seen = 0;
  stack[top++] = 0;
  while (top > 0) {
    int p = stack[--top];
    order[seen++] = p;
    double px = hx[p], py = hy[p];
    for (int k = 0; k < 2; k++) {
      int s = k == 0 ? g->kid_even[p] : g->kid_odd[p];
      if (s < 0) continue;
      int d = dep[s] < last ? dep[s] : last;
      double c = turn[4 * d + 2 * k], n = turn[4 * d + 2 * k + 1];
      double qx = px * c - py * n;
      double qy = px * n + py * c;
      hx[s] = qx;
      hy[s] = qy;
      x[s] = x[p] + qx;
      y[s] = y[p] + qy;
      stack[top++] = s;
    }
  }
  g->visited = seen;
}

typedef struct {
  Grove grove;
  Itinerary it;
  long entered, frame;
  double owed;
} Drift;

static void drift_init(Drift *d, const Itinerary *it) {
  d->it = *it;
  grove_init(&d->grove);
  for (long k = 0; k < it->window; k++) grove_add(&d->grove, scheduled(it, k), 0, 0);
  d->entered = it->window;
  d->frame = 0;
  d->owed = 0;
  grove_settle(&d->grove);
}

static void drift_step(Drift *d, double per_frame, double stone_speed) {
  d->frame++;
  d->owed += per_frame;
  while (d->owed >= 1) {
    d->owed -= 1;
    grove_remove(&d->grove, scheduled(&d->it, d->entered - d->it.window), (double)d->frame);
    grove_add(&d->grove, scheduled(&d->it, d->entered), (double)d->frame, 1);
    d->entered++;
  }
  grove_step(&d->grove, (double)d->frame, stone_speed);
}

/* ────────────────────────────── artwork.ts ───────────────────────────── */

#define RAD (M_PI / 180)
#define BREATH_EVEN 311.0
#define BREATH_ODD 197.0
#define BREATH_EVEN_AMP 0.8
#define BREATH_ODD_AMP 1.5
#define WAVE_A_PERIOD 11.0
#define WAVE_A_LENGTH 96.0
#define WAVE_A_AMP 0.34
#define WAVE_B_PERIOD 29.0
#define WAVE_B_LENGTH 233.0
#define WAVE_B_AMP 0.2
#define STRAND 0.085
#define MARGIN 0.075
#define CAMERA_EASE 0.012
#define ROTATION_EASE 0.006
#define STONE_SPEED 0.5
#define FLOATS 7
#define TIP 12

static const char *STRAND_VERTEX =
    "#version 300 es\n"
    "layout(location = 0) in vec4 aEnds;      // a.xy, b.xy in pixels from the centre\n"
    "layout(location = 1) in vec3 aLook;      // radius (px), intensity, tone\n"
    "uniform vec2 uHalf;                       // half the drawing buffer, pixels\n"
    "out vec2 vP;\n"
    "out vec4 vEnds;\n"
    "out vec3 vLook;\n"
    "void main() {\n"
    "  vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1)) * 2.0 - 1.0;\n"
    "  vec2 a = aEnds.xy, b = aEnds.zw;\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 t = len > 1e-6 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 n = vec2(-t.y, t.x);\n"
    "  float pad = aLook.x + 1.5;\n"
    "  vec2 p = mix(a, b, corner.x * 0.5 + 0.5) + t * corner.x * pad + n * corner.y * pad;\n"
    "  vP = p;\n"
    "  vEnds = aEnds;\n"
    "  vLook = aLook;\n"
    "  gl_Position = vec4(p / uHalf, 0.0, 1.0);\n"
    "}";

static const char *STRAND_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vP;\n"
    "in vec4 vEnds;\n"
    "in vec3 vLook;\n"
    "uniform float uRidge;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 a = vEnds.xy, b = vEnds.zw;\n"
    "  vec2 ab = b - a;\n"
    "  float h = clamp(dot(vP - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);\n"
    "  float d = length(vP - a - ab * h);\n"
    "  float r = vLook.x;\n"
    "  float cov = clamp(r + 0.5 - d, 0.0, 1.0);\n"
    "  // A strand is lit along its middle: thick ones read as round, thin ones are unaffected.\n"
    "  float q = d / max(r, 0.75);\n"
    "  float body = mix(1.0, 1.0 - 0.72 * q * q, uRidge * smoothstep(0.8, 2.6, r));\n"
    "  float v = cov * vLook.y * max(body, 0.0);\n"
    "  o = vec4(v, v * vLook.z, 0.0, 0.0);\n"
    "}";

static const char *STONE_VERTEX =
    "#version 300 es\n"
    "layout(location = 0) in vec3 aStone;     // x, y (pixels from the centre), brightness\n"
    "uniform vec2 uHalf;\n"
    "uniform float uSize;\n"
    "out float vB;\n"
    "void main() {\n"
    "  vB = aStone.z;\n"
    "  gl_Position = vec4(aStone.xy / uHalf, 0.0, 1.0);\n"
    "  gl_PointSize = uSize;\n"
    "}";

static const char *STONE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in float vB;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 c = gl_PointCoord * 2.0 - 1.0;\n"
    "  float d2 = dot(c, c);\n"
    "  float v = vB * exp(-d2 * 4.5) * step(d2, 1.0);\n"
    "  o = vec4(0.0, 0.0, v, 0.0);\n"
    "}";

static const char *REDUCE =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uSrc;\n"
    "uniform vec2 uTexel;                      // one source texel, in uv\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  o = 0.25 * (texture(uSrc, vUv + uTexel * vec2(-1.0, -1.0)) + texture(uSrc, vUv + uTexel * vec2(1.0, -1.0))\n"
    "            + texture(uSrc, vUv + uTexel * vec2(-1.0, 1.0)) + texture(uSrc, vUv + uTexel * vec2(1.0, 1.0)));\n"
    "}";

static const char *BLUR =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uSrc;\n"
    "uniform vec2 uStep;                       // 1.5 texels along the blur direction, in uv\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec4 sum = texture(uSrc, vUv) * 0.2270;\n"
    "  sum += (texture(uSrc, vUv + uStep) + texture(uSrc, vUv - uStep)) * 0.1945;\n"
    "  sum += (texture(uSrc, vUv + 2.0 * uStep) + texture(uSrc, vUv - 2.0 * uStep)) * 0.1216;\n"
    "  sum += (texture(uSrc, vUv + 3.0 * uStep) + texture(uSrc, vUv - 3.0 * uStep)) * 0.0540;\n"
    "  sum += (texture(uSrc, vUv + 4.0 * uStep) + texture(uSrc, vUv - 4.0 * uStep)) * 0.0162;\n"
    "  o = sum;\n"
    "}";

static const char *COMPOSE =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uInk;\n"
    "uniform sampler2D uNear;\n"
    "uniform sampler2D uMid;\n"
    "uniform sampler2D uFar;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uResolution;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uGlow;\n"
    "uniform float uStones;\n"
    "uniform float uFrame;\n"
    "uniform float uReach;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "vec3 ramp(float t) { return texture(uLut, vec2(clamp(t, 0.0, 1.0) * (255.0 / 256.0) + 0.5 / 256.0, 0.5)).rgb; }\n"
    "\n"
    "void main() {\n"
    "  vec3 ink = texture(uInk, vUv).rgb;\n"
    "  float cov = ink.r;\n"
    "  float tone = ink.g / max(ink.r, 1e-3);\n"
    "  vec3 near = texture(uNear, vUv).rgb;\n"
    "  vec3 mid = texture(uMid, vUv).rgb;\n"
    "  vec3 far = texture(uFar, vUv).rgb;\n"
    "  float halo = uGlow * (0.6 * near.g + 0.65 * uReach * mid.g + 0.5 * uReach * uReach * far.g);\n"
    "  float mist = uGlow * uReach * (0.3 * mid.r + 0.9 * uReach * far.r);\n"
    "  float stone = uStones * ink.b;\n"
    "  float stoneHalo = uStones * (5.0 * near.b + 9.0 * mid.b);\n"
    "\n"
    "  vec2 p = (gl_FragCoord.xy - 0.5 * uResolution) / max(uResolution.x, uResolution.y);\n"
    "  float vignette = 1.0 - 0.55 * smoothstep(0.18, 0.78, length(p));\n"
    "  vec3 col;\n"
    "  if (uDark > 0.5) {\n"
    "    col = uBackground * (0.75 + 0.5 * vignette);\n"
    "    col += ramp(0.18) * mist * 0.5 * vignette;\n"
    "    col += ramp(0.5) * halo * 0.9;\n"
    "    vec3 strand = ramp(0.16 + 0.84 * tone) * (0.55 + 0.45 * tone);\n"
    "    col = mix(col, strand + col * 0.35, cov);\n"
    "    col += ramp(1.0) * stone * 1.15 + ramp(0.72) * stoneHalo;\n"
    "    // Compress by the brightest channel so that the hue survives.\n"
    "    float m = max(col.r, max(col.g, col.b));\n"
    "    col *= (1.0 - exp(-1.35 * m)) / max(m, 1e-4) * 1.18;\n"
    "  } else {\n"
    "    col = uBackground * (0.94 + 0.06 * vignette);\n"
    "    col = mix(col, ramp(0.3), clamp(mist * 0.22 + halo * 0.2, 0.0, 0.5));\n"
    "    col = mix(col, ramp(0.2 + 0.8 * tone), cov * (0.55 + 0.45 * tone));\n"
    "    col = mix(col, ramp(1.0), clamp(stone * 1.1 + stoneHalo * 0.06, 0.0, 0.92));\n"
    "  }\n"
    "  uvec2 q = uvec2(gl_FragCoord.xy);\n"
    "  float n = float(pcg(q.x + pcg(q.y + pcg(uint(uFrame))))) / 4294967295.0;\n"
    "  o = vec4(col + (n - 0.5) / 255.0, 1.0);\n"
    "}";

static const ParamDef PARAMS[] = {
    {"magnitude", P_NUM, 1000000}, {"roam", P_NUM, 2},       {"window", P_NUM, 4000},
    {"stride", P_STR, 0, "1"},     {"rate", P_NUM, 60},      {"even", P_NUM, 8.65},
    {"ratio", P_NUM, 1.85},        {"drift", P_NUM, 0.5},    {"sway", P_NUM, 1},
    {"gather", P_NUM, 0.4},        {"thickness", P_NUM, 1},  {"stones", P_NUM, 0.8},
    {"glow", P_NUM, 1},            {"palette", P_STR, 0, "glacier"},
};

static const RefDef REFS[] = {
    {271828, ""},
    {7, "magnitude=2000 roam=0 window=1500 even=7 glow=0.6 palette=silver"},
    {11, "stride=2 even=7 ratio=1.9 stones=0 glow=0.4 palette=ink"},
    {271828, "even=9 ratio=1.6 palette=rose"},
    {271828, "even=5 ratio=1.8 palette=gilt"},
    {271828, "magnitude=100000000 roam=0 window=8000 gather=0.35 palette=cyanotype"},
};

typedef struct {
  int w, h;
  GLuint tex[2], fbo[2];
} Level;

typedef struct {
  const ArtCtx *ctx;
  GLuint strand_prog, stone_prog, compose_prog, reduce_prog, blur_prog;
  GLuint strand_vao, strand_buf, stone_vao, stone_buf, lut;
  GLuint ink_tex, ink_fbo;
  int ink_w, ink_h;
  Level levels[3];
  int nlevels;

  Drift drift;
  double *turn;
  int turn_len;
  float *strands;
  int strands_cap;
  float stones[3 * MAX_STONES];
  int16_t *reach;
  int reach_cap;
  double phases[4];
  double laid_at;

  double rot_c, rot_s, cx, cy, hw, hh;
  int snap;

  float background[3];
  int dark;
} State;

static void release_target(State *s) {
  if (s->ink_fbo) glDeleteFramebuffers(1, &s->ink_fbo);
  if (s->ink_tex) glDeleteTextures(1, &s->ink_tex);
  for (int i = 0; i < s->nlevels; i++) {
    glDeleteFramebuffers(2, s->levels[i].fbo);
    glDeleteTextures(2, s->levels[i].tex);
  }
  s->nlevels = 0;
  s->ink_fbo = s->ink_tex = 0;
  s->ink_w = s->ink_h = 0;
}

static void ensure_target(State *s) {
  int W = s->ctx->w, H = s->ctx->h;
  if (s->ink_tex && s->ink_w == W && s->ink_h == H) return;
  release_target(s);
  s->ink_tex = ss_texture(W, H, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->ink_fbo = ss_fbo(s->ink_tex);
  s->ink_w = W;
  s->ink_h = H;
  int w = W, h = H;
  for (int i = 0; i < 3; i++) {
    w = (w + 3) / 4; if (w < 1) w = 1;
    h = (h + 3) / 4; if (h < 1) h = 1;
    Level *l = &s->levels[i];
    l->w = w;
    l->h = h;
    for (int k = 0; k < 2; k++) {
      l->tex[k] = ss_texture(w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
      l->fbo[k] = ss_fbo(l->tex[k]);
    }
  }
  s->nlevels = 3;
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void place(State *s, double t) {
  if (t == s->laid_at) return;
  s->laid_at = t;
  const Params *P = &s->ctx->params;
  Grove *g = &s->drift.grove;
  int depths = g->deepest + 2;
  if (s->turn_len < 4 * depths) {
    s->turn_len = 4 * (depths + 64);
    s->turn = realloc(s->turn, sizeof(double) * (size_t)s->turn_len);
  }
  double *turn = s->turn;
  double drift = P_num(P, "drift"), sway = P_num(P, "sway");
  double even = (P_num(P, "even") + drift * BREATH_EVEN_AMP * sin(SS_TAU * (t / BREATH_EVEN + s->phases[0]))) * RAD;
  double odd = (P_num(P, "even") * P_num(P, "ratio") +
                drift * BREATH_ODD_AMP * sin(SS_TAU * (t / BREATH_ODD + s->phases[1]))) * RAD;
  double a = SS_TAU * fmod(t / WAVE_A_PERIOD + s->phases[2], 1.0);
  double b = SS_TAU * fmod(t / WAVE_B_PERIOD + s->phases[3], 1.0);
  int last = s->turn_len / 4;
  for (int d = 0; d < last; d++) {
    double hold = d < 40 ? d / 40.0 : 1;
    double w = sway * hold * RAD *
               (WAVE_A_AMP * sin(a - (SS_TAU * d) / WAVE_A_LENGTH) + WAVE_B_AMP * sin(b - (SS_TAU * d) / WAVE_B_LENGTH));
    turn[4 * d] = cos(even + w);
    turn[4 * d + 1] = sin(even + w);
    turn[4 * d + 2] = cos(-odd + w);
    turn[4 * d + 3] = sin(-odd + w);
  }
  grove_layout(g, turn, s->turn_len);
}

static void heading(const State *s, double *tx, double *ty) {
  double aspect = (double)s->ctx->w / s->ctx->h;
  double lean = fmin(5, fmax(0.08, (aspect - 0.7) * 1.3));
  double l = hypot(lean, 1);
  *tx = lean / l;
  *ty = 1 / l;
}

static void frame_camera(State *s) {
  Grove *g = &s->drift.grove;
  const double *x = g->x, *y = g->y;
  const uint64_t *val = g->val;
  const float *shown = g->shown;
  int n = g->size;
  double sx = 0, sy = 0, sxx = 0, sxy = 0, syy = 0, sw = 0;
  for (int i = 1; i < n; i++) {
    if (val[i] == 0 || shown[i] < 0.5) continue;
    double px = x[i], py = y[i];
    sx += px; sy += py;
    sxx += px * px; sxy += px * py; syy += py * py;
    sw++;
  }
  double dx = 0, dy = 1;
  if (sw > 0) {
    double mx = sx / sw, my = sy / sw;
    double len = hypot(mx, my);
    if (len > 1e-9) {
      dx = mx / len;
      dy = my / len;
      double a = sxx / sw - mx * mx;
      double b = sxy / sw - mx * my;
      double c = syy / sw - my * my;
      double root = sqrt(((a - c) / 2) * ((a - c) / 2) + b * b);
      double major = (a + c) / 2 + root;
      double ex = b, ey = major - a;
      if (fabs(major - c) > fabs(ey)) {
        ex = major - c;
        ey = b;
      }
      double el = hypot(ex, ey);
      if (el > 1e-9 && a + c > 1e-9) {
        double along = (ex * dx + ey * dy) / el >= 0 ? 1 / el : -1 / el;
        double elong = (2 * root) / (a + c);
        double bx = dx + (ex * along - dx) * elong;
        double by = dy + (ey * along - dy) * elong;
        double bl = hypot(bx, by);
        if (bl > 1e-6) {
          dx = bx / bl;
          dy = by / bl;
        }
      }
    }
  }
  double tx, ty;
  heading(s, &tx, &ty);
  double c = dx * tx + dy * ty;
  double r = dx * ty - dy * tx;
  int snap = s->snap;
  if (snap) {
    s->rot_c = c;
    s->rot_s = r;
  } else {
    double nc = s->rot_c + (c - s->rot_c) * ROTATION_EASE;
    double ns = s->rot_s + (r - s->rot_s) * ROTATION_EASE;
    double l = hypot(nc, ns);
    if (l < 1e-3) {
      nc = c;
      ns = r;
    } else {
      nc /= l;
      ns /= l;
    }
    s->rot_c = nc;
    s->rot_s = ns;
  }
  double rc = s->rot_c, rs = s->rot_s;
  double x0 = 0, x1 = 0, y0 = 0, y1 = 0;
  for (int i = 1; i < n; i++) {
    if (val[i] == 0 || shown[i] < 0.5) continue;
    double X = rc * x[i] - rs * y[i];
    double Y = rs * x[i] + rc * y[i];
    if (X < x0) x0 = X;
    else if (X > x1) x1 = X;
    if (Y < y0) y0 = Y;
    else if (Y > y1) y1 = Y;
  }
  double tcx = (x0 + x1) / 2, tcy = (y0 + y1) / 2;
  double thw = fmax(6, (x1 - x0) / 2), thh = fmax(6, (y1 - y0) / 2);
  double k = snap ? 1 : CAMERA_EASE;
  s->cx += (tcx - s->cx) * k;
  s->cy += (tcy - s->cy) * k;
  s->hw += (thw - s->hw) * k;
  s->hh += (thh - s->hh) * k;
  s->snap = 0;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *P = &ctx->params;

  s->strand_prog = ss_program(STRAND_VERTEX, STRAND_FRAGMENT);
  s->stone_prog = ss_program(STONE_VERTEX, STONE_FRAGMENT);
  s->compose_prog = ss_program(SS_FULLSCREEN_VERTEX, COMPOSE);
  s->reduce_prog = ss_program(SS_FULLSCREEN_VERTEX, REDUCE);
  s->blur_prog = ss_program(SS_FULLSCREEN_VERTEX, BLUR);

  glGenVertexArrays(1, &s->strand_vao);
  glGenBuffers(1, &s->strand_buf);
  glBindVertexArray(s->strand_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->strand_buf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, FLOATS * 4, (void *)0);
  glVertexAttribDivisor(0, 1);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, FLOATS * 4, (void *)16);
  glVertexAttribDivisor(1, 1);

  glGenVertexArrays(1, &s->stone_vao);
  glGenBuffers(1, &s->stone_buf);
  glBindVertexArray(s->stone_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->stone_buf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, (void *)0);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  const Palette *pal = ss_palette(P_str(P, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  /* reset() */
  Itinerary it = {
      .seed = ctx->seed,
      .magnitude = P_num(P, "magnitude"),
      .roam = P_num(P, "roam"),
      .window = (int)P_num(P, "window"),
      .stride = atoi(P_str(P, "stride")),
  };
  if (it.stride < 1) it.stride = 1;
  drift_init(&s->drift, &it);
  for (uint32_t i = 0; i < 4; i++) s->phases[i] = mix32(ctx->seed ^ ((i + 1u) * 0x9e3779b1u)) / 4294967296.0;
  s->turn_len = 4 * 64;
  s->turn = calloc((size_t)s->turn_len, sizeof(double));
  s->laid_at = -1;
  s->snap = 1;
  s->rot_c = 1;
  s->hw = s->hh = 10;
  place(s, 0);
  frame_camera(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  drift_step(&s->drift, P_num(&s->ctx->params, "rate") * f->dt, STONE_SPEED);
  s->laid_at = -1;
  place(s, s->drift.frame * f->dt);
  frame_camera(s);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *P = &c->params;
  Grove *g = &s->drift.grove;
  int W = c->w, H = c->h;
  double dpr = c->dpr;
  ensure_target(s);
  place(s, (s->drift.frame + f->alpha) * f->dt);
  if (s->snap) frame_camera(s);

  double scale = fmin((W * (1 - 2 * MARGIN)) / (2 * s->hw), (H * (1 - 2 * MARGIN)) / (2 * s->hh));
  double rc = s->rot_c * scale, rs = s->rot_s * scale;
  double ox = -(s->cx * scale), oy = -(s->cy * scale);

  /* Strands. */
  int n = g->size;
  if (s->strands_cap < FLOATS * n) {
    s->strands_cap = FLOATS * (int)ceil(n * 1.25);
    s->strands = realloc(s->strands, sizeof(float) * (size_t)s->strands_cap);
  }
  float *out = s->strands;
  const double *x = g->x, *y = g->y;
  const int32_t *par = g->par;
  const float *shown = g->shown;
  double gamma = P_num(P, "gather");
  double unit = STRAND * P_num(P, "thickness") * scale;
  double floor_r = 0.55 * dpr;
  double cap = 0.02 * (W < H ? W : H);
  double toneScale = 1 / log(1 + fmax(2, g->members));
  if (s->reach_cap < n) {
    s->reach_cap = (int)ceil(n * 1.25);
    s->reach = realloc(s->reach, sizeof(int16_t) * (size_t)s->reach_cap);
  }
  int16_t *reach = s->reach;
  for (int i = 0; i < n; i++) reach[i] = -1;
  for (int i = g->visited - 1; i > 0; i--) {
    int sn = g->order[i];
    if (shown[sn] < 0.05) continue;
    int r = reach[sn] < 0 ? 0 : reach[sn];
    reach[sn] = (int16_t)r;
    int p = par[sn];
    int up = r < TIP ? r + 1 : TIP;
    if (reach[p] < up) reach[p] = (int16_t)up;
  }
  int count = 0;
  for (int sn = 1; sn < n; sn++) {
    double w = shown[sn];
    if (g->val[sn] == 0 || w < 0.02) continue;
    int p = par[sn];
    double radius = unit * pow(w, gamma);
    double strength = w < 1 ? w : 1;
    if (reach[sn] < TIP) strength *= (reach[sn] + 1.5) / (TIP + 1.5);
    if (radius < floor_r) {
      strength *= sqrt(radius / floor_r);
      radius = floor_r;
    } else if (radius > cap) radius = cap;
    float *o = out + count * FLOATS;
    o[0] = (float)(rc * x[sn] - rs * y[sn] + ox);
    o[1] = (float)(rs * x[sn] + rc * y[sn] + oy);
    o[2] = (float)(rc * x[p] - rs * y[p] + ox);
    o[3] = (float)(rs * x[p] + rc * y[p] + oy);
    o[4] = (float)radius;
    o[5] = (float)strength;
    o[6] = (float)fmin(1, log(1 + w) * toneScale);
    count++;
  }

  /* Hailstones, each between the number it is at and the number that comes next. */
  float *stones = s->stones;
  double now = s->drift.frame + f->alpha;
  int stoneCount = 0;
  if (P_num(P, "stones") > 0) {
    for (int i = 0; i < MAX_STONES; i++) {
      int sn = g->stone_node[i];
      if (sn <= 0 || now < g->stone_start[i]) continue;
      int p = par[sn];
      if (p < 0) continue;
      double t = fmin(1, g->stone_pos[i] + STONE_SPEED * f->alpha);
      double px = x[sn] + (x[p] - x[sn]) * t;
      double py = y[sn] + (y[p] - y[sn]) * t;
      float *o = stones + stoneCount * 3;
      o[0] = (float)(rc * px - rs * py + ox);
      o[1] = (float)(rs * px + rc * py + oy);
      o[2] = (float)fmin(1, (now - g->stone_start[i]) / 20);
      stoneCount++;
    }
  }

  glBindFramebuffer(GL_FRAMEBUFFER, s->ink_fbo);
  glViewport(0, 0, W, H);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendEquation(GL_MAX);
  glBlendFunc(GL_ONE, GL_ONE);
  glUseProgram(s->strand_prog);
  glUniform2f(glGetUniformLocation(s->strand_prog, "uHalf"), W / 2.0f, H / 2.0f);
  glUniform1f(glGetUniformLocation(s->strand_prog, "uRidge"), 1);
  glBindVertexArray(s->strand_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->strand_buf);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * (size_t)(count * FLOATS)), out, GL_DYNAMIC_DRAW);
  if (count > 0) glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);

  if (stoneCount > 0) {
    glBlendEquation(GL_FUNC_ADD);
    glEnable(GL_PROGRAM_POINT_SIZE);
    glUseProgram(s->stone_prog);
    glUniform2f(glGetUniformLocation(s->stone_prog, "uHalf"), W / 2.0f, H / 2.0f);
    glUniform1f(glGetUniformLocation(s->stone_prog, "uSize"),
                (float)fmax(6 * dpr, fmin(10 * dpr, scale * 2.4)));
    glBindVertexArray(s->stone_vao);
    glBindBuffer(GL_ARRAY_BUFFER, s->stone_buf);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * (size_t)(stoneCount * 3)), stones,
                 GL_DYNAMIC_DRAW);
    glDrawArrays(GL_POINTS, 0, stoneCount);
    glDisable(GL_PROGRAM_POINT_SIZE);
  }
  glBlendEquation(GL_FUNC_ADD);
  glDisable(GL_BLEND);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  /* Glow: reduce by four, blur, three times over. */
  glActiveTexture(GL_TEXTURE0);
  GLuint source = s->ink_tex;
  int sw = W, sh = H;
  for (int i = 0; i < s->nlevels; i++) {
    Level *l = &s->levels[i];
    glViewport(0, 0, l->w, l->h);
    glUseProgram(s->reduce_prog);
    glUniform1i(glGetUniformLocation(s->reduce_prog, "uSrc"), 0);
    glUniform2f(glGetUniformLocation(s->reduce_prog, "uTexel"), 1.0f / sw, 1.0f / sh);
    glBindFramebuffer(GL_FRAMEBUFFER, l->fbo[0]);
    glBindTexture(GL_TEXTURE_2D, source);
    ss_fullscreen();
    glUseProgram(s->blur_prog);
    GLint ustep = glGetUniformLocation(s->blur_prog, "uStep");
    glUniform1i(glGetUniformLocation(s->blur_prog, "uSrc"), 0);
    glUniform2f(ustep, 1.5f / l->w, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, l->fbo[1]);
    glBindTexture(GL_TEXTURE_2D, l->tex[0]);
    ss_fullscreen();
    glUniform2f(ustep, 0, 1.5f / l->h);
    glBindFramebuffer(GL_FRAMEBUFFER, l->fbo[0]);
    glBindTexture(GL_TEXTURE_2D, l->tex[1]);
    ss_fullscreen();
    source = l->tex[0];
    sw = l->w;
    sh = l->h;
  }

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  GLuint pr = s->compose_prog;
  glUseProgram(pr);
  GLuint texs[5] = {s->ink_tex, s->lut, s->levels[0].tex[0], s->levels[1].tex[0], s->levels[2].tex[0]};
  static const char *names[5] = {"uInk", "uLut", "uNear", "uMid", "uFar"};
  for (int u = 0; u < 5; u++) {
    glActiveTexture(GL_TEXTURE0 + u);
    glBindTexture(GL_TEXTURE_2D, texs[u]);
    glUniform1i(glGetUniformLocation(pr, names[u]), u);
  }
  glUniform2f(glGetUniformLocation(pr, "uResolution"), (float)W, (float)H);
  glUniform3fv(glGetUniformLocation(pr, "uBackground"), 1, s->background);
  glUniform1f(glGetUniformLocation(pr, "uDark"), s->dark ? 1.0f : 0.0f);
  glUniform1f(glGetUniformLocation(pr, "uGlow"), (float)P_num(P, "glow"));
  glUniform1f(glGetUniformLocation(pr, "uStones"), (float)P_num(P, "stones"));
  glUniform1f(glGetUniformLocation(pr, "uFrame"), (float)(f->frame % 251));
  glUniform1f(glGetUniformLocation(pr, "uReach"), (float)fmin(1, fmax(0.3, (W < H ? W : H) / 1000.0)));
  ss_fullscreen();
  for (int u = 4; u >= 0; u--) {
    glActiveTexture(GL_TEXTURE0 + u);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->snap = 1; /* targets are rebuilt by ensure_target on the next render */
}

static void destroy(void *vs) {
  State *s = vs;
  release_target(s);
  glDeleteProgram(s->strand_prog);
  glDeleteProgram(s->stone_prog);
  glDeleteProgram(s->compose_prog);
  glDeleteProgram(s->reduce_prog);
  glDeleteProgram(s->blur_prog);
  glDeleteVertexArrays(1, &s->strand_vao);
  glDeleteVertexArrays(1, &s->stone_vao);
  glDeleteBuffers(1, &s->strand_buf);
  glDeleteBuffers(1, &s->stone_buf);
  glDeleteTextures(1, &s->lut);
  grove_free(&s->drift.grove);
  free(s->turn);
  free(s->strands);
  free(s->reach);
  s->turn = NULL;
  s->strands = NULL;
  s->reach = NULL;
}

const ArtDesc ART = {
    .id = "036",
    .slug = "hailstones",
    .title = "Hailstones",
    .title_ko = "우박수",
    .statement =
        "Every other piece in this collection chooses. This one cannot. Give it a number and the next is "
        "settled: half of it, or three times it and one more. Follow that and the number leaps and falls "
        "like a hailstone in a cloud, and then, every time anyone has ever looked, it comes down to one. "
        "Lothar Collatz asked in 1937 whether it always must. Nobody knows. What can be drawn is the fact, "
        "not the reason: the roads from all numbers run into each other and never part again, and so they "
        "are a tree, whose root is 1 and whose every twig is a number that has not yet met another. The tree "
        "is shown here as something that grows, because that is the only honest way to hold an infinite "
        "thing on a wall: a few thousand numbers at a time, the window always moving, each new arrival "
        "finding that its road was already there.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
