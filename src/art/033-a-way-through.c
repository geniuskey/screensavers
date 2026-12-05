/*
 * 033 A Way Through — port of gallery/src/artworks/033-a-way-through (v1.0.0).
 * Renderer: WebGL2, one presentation shader. Invasion percolation, the
 * backbone (biconnected components) and the per-site fields (percolation.ts)
 * are computed on the CPU with the same integer hashes and uploaded as
 * mipmapped textures.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform sampler2D uField;\n"
    "uniform sampler2D uTone;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uGrid;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uCell;\n"
    "uniform float uUnit;\n"
    "uniform float uWay;\n"
    "uniform float uTide;\n"
    "uniform float uBloom;\n"
    "uniform float uFrame;\n"
    "uniform int uFine;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "// The field through a cubic B-spline at a mip level: sixteen exact reads.\n"
    "// Also returns the gradient of A (the stain as it is seen), per site.\n"
    "vec4 cubic(sampler2D field, vec2 p, int lod, out vec2 slope) {\n"
    "  ivec2 size = textureSize(field, lod);\n"
    "  vec2 scale = vec2(size) / uGrid;\n"
    "  vec2 q = p * scale - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 f = q - i;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  vec2 d[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  w[2] = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  d[0] = -0.5 * (1.0 - f) * (1.0 - f);\n"
    "  d[1] = 1.5 * f2 - 2.0 * f;\n"
    "  d[2] = 0.5 + f - 1.5 * f2;\n"
    "  d[3] = 0.5 * f2;\n"
    "  vec4 sum = vec4(0.0);\n"
    "  slope = vec2(0.0);\n"
    "  ivec2 base = ivec2(i) - 1;\n"
    "  ivec2 last = size - 1;\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      vec4 c = texelFetch(field, clamp(base + ivec2(a, b), ivec2(0), last), lod);\n"
    "      sum += w[a].x * w[b].y * c;\n"
    "      slope += vec2(d[a].x * w[b].y, w[a].x * d[b].y) * c.r;\n"
    "    }\n"
    "  }\n"
    "  slope *= scale;\n"
    "  return sum;\n"
    "}\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float hash(ivec2 p) {\n"
    "  return float(pcg(uint(p.x) + pcg(uint(p.y)))) * (1.0 / 4294967295.0);\n"
    "}\n"
    "float noise(vec2 p) {\n"
    "  ivec2 i = ivec2(floor(p));\n"
    "  vec2 f = fract(p);\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(hash(i), hash(i + ivec2(1, 0)), f.x),\n"
    "             mix(hash(i + ivec2(0, 1)), hash(i + ivec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  // Every pore is drawn a little out of place, so that the paper shows no grid.\n"
    "  vec2 g = vUv * uGrid;\n"
    "  vec2 p = g + 0.9 * (vec2(noise(g * 0.43 + 19.0), noise(g * 0.43 + 71.0)) - 0.5)\n"
    "             + 2.4 * (vec2(noise(g * 0.09 + 43.0), noise(g * 0.09 + 97.0)) - 0.5);\n"
    "  vec2 uv = p / uGrid;\n"
    "  vec2 unused;\n"
    "  vec2 lean;\n"
    "  vec4 near;\n"
    "  vec4 mid;\n"
    "  vec4 damp;\n"
    "  vec4 far;\n"
    "  float when;\n"
    "  if (uFine > 0) {\n"
    "    near = cubic(uField, p, 0, unused);\n"
    "    mid = cubic(uField, p, 1, unused);\n"
    "    damp = cubic(uField, p, 2, lean);\n"
    "    far = textureLod(uField, uv, 4.0);\n"
    "    when = mix(cubic(uTone, p, 0, unused).r / max(near.r, 0.004), textureLod(uTone, uv, 1.0).r / max(mid.r, 0.004), 0.35);\n"
    "  } else {\n"
    "    when = texture(uTone, uv).r / max(texture(uField, uv).r, 0.004);\n"
    "    near = texture(uField, uv);\n"
    "    mid = textureLod(uField, uv, 1.0);\n"
    "    damp = textureLod(uField, uv, 2.0);\n"
    "    vec2 e = 3.0 / uGrid;\n"
    "    lean = vec2(\n"
    "      textureLod(uField, uv + vec2(e.x, 0.0), 2.0).r - textureLod(uField, uv - vec2(e.x, 0.0), 2.0).r,\n"
    "      textureLod(uField, uv + vec2(0.0, e.y), 2.0).r - textureLod(uField, uv - vec2(0.0, e.y), 2.0).r) / 6.0;\n"
    "    far = textureLod(uField, uv, 4.0);\n"
    "  }\n"
    "\n"
    "  // The paper: slow clouds, a few long fibres, and tooth.\n"
    "  vec2 d = gl_FragCoord.xy / uUnit;\n"
    "  vec2 r = vec2(0.86 * d.x - 0.5 * d.y, 0.5 * d.x + 0.86 * d.y);\n"
    "  float fibre = 0.5 * noise(r * vec2(0.4, 0.035)) + 0.5 * noise(vec2(0.94 * d.y + 0.34 * d.x, 0.94 * d.x - 0.34 * d.y) * vec2(0.3, 0.03) + 31.0);\n"
    "  float cloud = 0.6 * noise(d * 0.011 + 5.0) + 0.4 * noise(d * 0.037 + 11.0);\n"
    "  float grain = 0.6 * noise(d * 0.45 + 3.0) + 0.4 * noise(d * 0.19 + 17.0);\n"
    "  float tooth = hash(ivec2(gl_FragCoord.xy));\n"
    "  float paper = 0.3 * fibre + 0.4 * cloud + 0.3 * grain;\n"
    "\n"
    "  // The stain: its shape is where the pores are wet; its strength is how\n"
    "  // much of their tone they keep (dead ends lose it as they dry).\n"
    "  when = clamp(when, 0.0, 1.0);\n"
    "  float here = near.r;\n"
    "  float about = mid.r;\n"
    "  float around = damp.r;\n"
    "  float strength = clamp((near.a + mid.a) / max(here + about, 0.004), 0.0, 1.0);\n"
    "  float weight = smoothstep(0.08, 0.7, far.a);\n"
    "  float soft = max(0.6 / uCell, 0.04);\n"
    "  float edge = 0.3 + 0.1 * (grain - 0.5);\n"
    "  // Water stands in the pores and the paper between them takes it up unevenly:\n"
    "  // lace stays thin, and where the pores are close the wash is full.\n"
    "  float body = smoothstep(edge - 0.14 - soft, edge + 0.14 + soft, 0.6 * here + 0.4 * about);\n"
    "  float wash = body * (0.3 + 0.7 * smoothstep(0.1, 0.8, 0.5 * about + 0.5 * around)) * strength;\n"
    "  wash *= 0.84 + 0.32 * (grain - 0.5) + 0.2 * (fibre - 0.5);\n"
    "  // Tide line: along the smoothed shore, where a wash leaves most of what it carried.\n"
    "  float steep = length(lean);\n"
    "  float shore = (around - 0.36) / max(steep, 0.02);\n"
    "  float tide = exp(-shore * shore / 1.6) * smoothstep(0.015, 0.06, steep) * smoothstep(0.02, 0.2, here + about)\n"
    "    * clamp(damp.a / max(around, 0.004), 0.0, 1.0);\n"
    "  // What was wetted first has been washed longest.\n"
    "  float washed = 1.0 - when;\n"
    "\n"
    "  float way = smoothstep(0.2, 0.62, near.b);\n"
    "  float lace = smoothstep(0.06, 0.4, near.b);\n"
    "  // Where every pore is on the way there is no line to draw: the paper is simply washed.\n"
    "  float crowd = 1.0 - 0.6 * smoothstep(0.22, 0.5, damp.b);\n"
    "  way *= crowd;\n"
    "  lace *= crowd;\n"
    "  float glow = mid.b * 0.6 + damp.b * 0.4;\n"
    "  float fresh = near.g;\n"
    "  float freshAbout = damp.g;\n"
    "\n"
    "  vec3 c;\n"
    "  if (uDark > 0.5) {\n"
    "    c = uBackground * (0.86 + 0.3 * paper) + ramp(0.0) * 0.03 * (tooth - 0.5);\n"
    "    // Damp spreads a little beyond the wetted pores.\n"
    "    c = mix(c, ramp(0.0), smoothstep(0.0, 0.5, damp.a) * 0.45 * uBloom);\n"
    "    float tone = 0.03 + 0.34 * washed + 0.2 * washed * washed + 0.08 * weight;\n"
    "    c = mix(c, ramp(tone), wash * 0.86);\n"
    "    c = mix(c, ramp(tone + 0.3), tide * 0.4 * uTide);\n"
    "    // The way through: washed to the white of the paper.\n"
    "    c = mix(c, ramp(0.8), min(0.6, glow * 0.5 * uWay));\n"
    "    c = mix(c, ramp(0.86), min(1.0, lace * 0.55 * uWay));\n"
    "    c = mix(c, ramp(1.0), min(1.0, way * (0.92 + 0.08 * tooth) * uWay));\n"
    "    // Water that has only just arrived still shines.\n"
    "    c += ramp(0.85) * (0.3 * fresh + 0.16 * freshAbout);\n"
    "    c = c / (1.0 + 0.08 * max(max(c.r, c.g), c.b));\n"
    "    c *= 1.08;\n"
    "  } else {\n"
    "    c = uBackground * (0.94 + 0.1 * paper) - 0.02 * (tooth - 0.5);\n"
    "    c = mix(c, ramp(0.0), smoothstep(0.0, 0.5, damp.a) * 0.3 * uBloom);\n"
    "    float tone = 0.03 + 0.3 * washed + 0.15 * washed * washed + 0.08 * weight;\n"
    "    c = mix(c, ramp(tone), wash * 0.78);\n"
    "    c = mix(c, ramp(tone + 0.35), tide * 0.45 * uTide);\n"
    "    c = mix(c, ramp(0.7), min(0.5, glow * 0.5 * uWay));\n"
    "    c = mix(c, ramp(1.0), min(1.0, way * (0.92 + 0.08 * tooth) * uWay));\n"
    "    c = mix(c, ramp(0.8), min(0.8, 0.35 * fresh + 0.2 * freshAbout));\n"
    "  }\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.25, 1.0, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.07, 0.34, uDark) * vignette;\n"
    "  c += (hash(ivec2(gl_FragCoord.xy) + ivec2(int(uFrame) * 17, 0)) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

#define STATEMENT \
    "Nothing here decides where to go. Each passage in the paper resists a little more or a " \
    "little less than its neighbour, and the water does the only thing it can: of every door it " \
    "is touching, it opens the easiest. It knows nothing of the far side. Yet a moment comes " \
    "when it is there, and at that moment the stain it has made is neither a line nor a flood " \
    "but something between the two, with bays inside bays at every scale. Then comes the " \
    "reckoning the piece is about. Of everything the water wetted, about one pore in five lies " \
    "on a way across; the rest led somewhere and stopped. The way is washed white, as a " \
    "cyanotype is washed, and what was tried and not needed stays on the sheet as a pale mark " \
    "while the next sheet begins."

/* ─────────────────────────── percolation.ts ────────────────────────── */

#define TWO_32 4294967296.0
#define FIRST_SHEET (-1)
#define LOOKBACK 4096

typedef enum { M_BONDS, M_SITES } Medium;
typedef enum { S_EDGE, S_PORE } Source;

typedef struct {
  int width, height, size, vertical, length, breadth;
} Lattice;

static double js_round(double x) { return floor(x + 0.5); }

static Lattice lattice_for(double aspect, double pores) {
  double a = fmin(4, fmax(0.25, isfinite(aspect) && aspect > 0 ? aspect : 1));
  int height = (int)fmax(12, js_round(sqrt(pores / a)));
  int width = (int)fmax(12, js_round(height * a));
  Lattice L;
  L.width = width;
  L.height = height;
  L.size = width * height;
  L.vertical = a < 1;
  L.length = L.vertical ? height : width;
  L.breadth = L.vertical ? width : height;
  return L;
}

static int door_count(const Lattice *L, Medium m) { return m == M_BONDS ? 2 * L->size : L->size; }

static void paper_weights(uint32_t seed, int sheet, double renewal, int count, uint32_t *out) {
  uint32_t salt = ss_hash32(seed ^ 0x51ed270bu);
  double threshold = fmin(TWO_32, fmax(0, js_round(renewal * TWO_32)));
  int oldest = sheet - LOOKBACK > FIRST_SHEET ? sheet - LOOKBACK : FIRST_SHEET;
  int span = sheet - oldest + 1;
  uint32_t *renewed = malloc(sizeof(uint32_t) * span);
  uint32_t *drawn = malloc(sizeof(uint32_t) * span);
  for (int j = 0; j < span; j++) {
    uint32_t g = (uint32_t)(oldest + j + 2);
    renewed[j] = ss_hash32(salt + g * 0x9e3779b1u);
    drawn[j] = ss_hash32((salt ^ 0x7f4a7c15u) + g * 0x85ebca77u);
  }
  for (int id = 0; id < count; id++) {
    uint32_t h = ss_hash32((uint32_t)id + 0x2545f491u);
    int j = span - 1;
    if (threshold == 0) j = 0;
    else
      while (j > 0 && (double)ss_hash32(h ^ renewed[j]) >= threshold) j--;
    out[id] = ss_hash32((h * 0x27d4eb2fu) ^ drawn[j]);
  }
  free(renewed);
  free(drawn);
}

static double *tilted(const Lattice *L, Medium m, const uint32_t *weights, int n, double gravity) {
  double *key = malloc(sizeof(double) * n);
  double unit = (gravity * TWO_32) / fmax(1, L->length - 1);
  int width = L->width;
  if (m == M_SITES) {
    for (int s = 0; s < L->size; s++) {
      int d = L->vertical ? s / width : s % width;
      key[s] = weights[s] + js_round(unit * d);
    }
    return key;
  }
  for (int s = 0; s < L->size; s++) {
    int d = L->vertical ? s / width : s % width;
    double along = js_round(unit * (d + 0.5));
    double level = js_round(unit * d);
    key[2 * s] = weights[2 * s] + (L->vertical ? level : along);
    key[2 * s + 1] = weights[2 * s + 1] + (L->vertical ? along : level);
  }
  return key;
}

static int source_sites(const Lattice *L, Source src, uint32_t seed, int sheet, int32_t *out) {
  int width = L->width, breadth = L->breadth;
#define AT(j) (L->vertical ? (j) : (j) * width)
  if (src == S_EDGE) {
    for (int j = 0; j < breadth; j++) out[j] = AT(j);
    return breadth;
  }
  uint32_t h = ss_hash32(ss_hash32(seed ^ 0x3c6ef372u) + (uint32_t)(sheet + 2) * 0x9e3779b1u);
  int q = breadth / 4;
  int mod = breadth - 2 * q > 1 ? breadth - 2 * q : 1;
  int j = q + (int)(h % (uint32_t)mod);
  out[0] = AT(j);
  return 1;
#undef AT
}

typedef struct {
  int32_t *order, *parent, *seq;
  double *level;
  int steps;
  int32_t *sources;
  int nsources;
  int exit;
  double threshold;
} Invasion;

static int heap_less(const double *key, int a, int b) { return key[a] < key[b] || (key[a] == key[b] && a < b); }

static void invade(const Lattice *L, Medium m, const double *key, int32_t *sources, int nsources, Invasion *inv) {
  int width = L->width, height = L->height, size = L->size, vertical = L->vertical, length = L->length;
  int32_t *order = malloc(sizeof(int32_t) * size);
  int32_t *parent = malloc(sizeof(int32_t) * size);
  for (int s = 0; s < size; s++) order[s] = parent[s] = -1;
  int32_t *seq = malloc(sizeof(int32_t) * size);
  double *level = malloc(sizeof(double) * size);
  int bonds = m == M_BONDS;
  int32_t *heap = malloc(sizeof(int32_t) * (bonds ? 2 * size : size));
  int n = 0;
#define PUSH(idv)                                         \
  do {                                                    \
    int id_ = (idv);                                      \
    int i_ = n++;                                         \
    while (i_ > 0) {                                      \
      int up_ = (i_ - 1) >> 1;                            \
      if (!heap_less(key, id_, heap[up_])) break;              \
      heap[i_] = heap[up_];                               \
      i_ = up_;                                           \
    }                                                     \
    heap[i_] = id_;                                       \
  } while (0)
  const int QUEUED = -2;
#define OPEN(sv)                                                              \
  do {                                                                        \
    int s_ = (sv);                                                            \
    int x_ = s_ % width, y_ = s_ / width;                                     \
    if (bonds) {                                                              \
      if (x_ + 1 < width && order[s_ + 1] < 0) PUSH(2 * s_);                  \
      if (x_ > 0 && order[s_ - 1] < 0) PUSH(2 * (s_ - 1));                    \
      if (y_ + 1 < height && order[s_ + width] < 0) PUSH(2 * s_ + 1);         \
      if (y_ > 0 && order[s_ - width] < 0) PUSH(2 * (s_ - width) + 1);        \
    } else {                                                                  \
      int nb_[4], nn_ = 0;                                                    \
      if (x_ + 1 < width) nb_[nn_++] = s_ + 1;                                \
      if (x_ > 0) nb_[nn_++] = s_ - 1;                                        \
      if (y_ + 1 < height) nb_[nn_++] = s_ + width;                           \
      if (y_ > 0) nb_[nn_++] = s_ - width;                                    \
      for (int k_ = 0; k_ < nn_; k_++) {                                      \
        int t_ = nb_[k_];                                                     \
        if (order[t_] != -1) continue;                                        \
        order[t_] = QUEUED;                                                   \
        parent[t_] = s_;                                                      \
        PUSH(t_);                                                             \
      }                                                                       \
    }                                                                         \
  } while (0)
  for (int i = 0; i < nsources; i++) order[sources[i]] = 0;
  for (int i = 0; i < nsources; i++) OPEN(sources[i]);

  int steps = 0;
  double highest = -INFINITY;
  int exit_ = -1;
  while (n > 0) {
    /* pop */
    int id = heap[0];
    int last = heap[--n];
    {
      int i = 0;
      for (;;) {
        int child = 2 * i + 1;
        if (child >= n) break;
        if (child + 1 < n && heap_less(key, heap[child + 1], heap[child])) child++;
        if (!heap_less(key, heap[child], last)) break;
        heap[i] = heap[child];
        i = child;
      }
      heap[i] = last;
    }
    int target;
    if (bonds) {
      int a = id >> 1;
      int b = a + (id & 1 ? width : 1);
      if (order[a] >= 0 && order[b] >= 0) continue;
      target = order[a] >= 0 ? b : a;
      parent[target] = order[a] >= 0 ? a : b;
    } else {
      target = id;
    }
    if (key[id] > highest) highest = key[id];
    order[target] = ++steps;
    seq[steps - 1] = target;
    level[steps - 1] = highest;
    if ((vertical ? target / width : target % width) == length - 1) {
      exit_ = target;
      break;
    }
    OPEN(target);
  }
#undef OPEN
#undef PUSH
  if (!bonds)
    for (int s = 0; s < size; s++)
      if (order[s] == QUEUED) {
        order[s] = -1;
        parent[s] = -1;
      }
  free(heap);
  inv->order = order;
  inv->parent = parent;
  inv->seq = seq;
  inv->level = level;
  inv->steps = steps;
  inv->sources = sources;
  inv->nsources = nsources;
  inv->exit = exit_;
  inv->threshold = highest;
}

/* Biconnected components (Hopcroft & Tarjan), without recursion. comp must hold m entries. */
static int biconnected(int nodes, const int32_t *eu, const int32_t *ev, int m, int32_t *comp) {
  int32_t *start = calloc(nodes + 1, sizeof(int32_t));
  for (int e = 0; e < m; e++) {
    start[eu[e] + 1]++;
    start[ev[e] + 1]++;
  }
  for (int i = 0; i < nodes; i++) start[i + 1] += start[i];
  int32_t *fill = malloc(sizeof(int32_t) * (nodes > 0 ? nodes : 1));
  memcpy(fill, start, sizeof(int32_t) * nodes);
  int32_t *adj = malloc(sizeof(int32_t) * (2 * m > 0 ? 2 * m : 1));
  for (int e = 0; e < m; e++) {
    adj[fill[eu[e]]++] = e;
    adj[fill[ev[e]]++] = e;
  }
  for (int e = 0; e < m; e++) comp[e] = -1;
  int32_t *disc = calloc(nodes, sizeof(int32_t));
  int32_t *low = calloc(nodes, sizeof(int32_t));
  int32_t *via = malloc(sizeof(int32_t) * nodes);
  for (int i = 0; i < nodes; i++) via[i] = -1;
  int32_t *next = malloc(sizeof(int32_t) * nodes);
  memcpy(next, start, sizeof(int32_t) * nodes);
  int32_t *path = malloc(sizeof(int32_t) * nodes);
  int32_t *edges = malloc(sizeof(int32_t) * (m > 0 ? m : 1));
  int time = 0, count = 0;
  for (int root = 0; root < nodes; root++) {
    if (disc[root] != 0 || start[root] == start[root + 1]) continue;
    int depth = 0, held = 0;
    path[depth++] = root;
    disc[root] = low[root] = ++time;
    while (depth > 0) {
      int u = path[depth - 1];
      if (next[u] < start[u + 1]) {
        int e = adj[next[u]++];
        if (e == via[u]) continue;
        int v = eu[e] == u ? ev[e] : eu[e];
        if (disc[v] == 0) {
          edges[held++] = e;
          via[v] = e;
          disc[v] = low[v] = ++time;
          path[depth++] = v;
        } else if (disc[v] < disc[u]) {
          edges[held++] = e;
          if (disc[v] < low[u]) low[u] = disc[v];
        }
      } else {
        depth--;
        if (depth == 0) break;
        int p = path[depth - 1];
        if (low[u] < low[p]) low[p] = low[u];
        if (low[u] >= disc[p]) {
          int tree = via[u];
          for (;;) {
            int e = edges[--held];
            comp[e] = count;
            if (e == tree) break;
          }
          count++;
        }
      }
    }
  }
  free(start); free(fill); free(adj); free(disc); free(low); free(via); free(next); free(path); free(edges);
  return count;
}

#define DRY 0
#define DEAD_END 1
#define BACKBONE 2
#define RED 3

typedef struct {
  uint8_t *role;
  int32_t *dist;
  int reach;
} Way;

static void trace_way(const Lattice *L, Medium m, const double *key, const Invasion *inv, Way *way) {
  int size = L->size, width = L->width, height = L->height;
  const int32_t *order = inv->order;
  uint8_t *role = calloc(size, 1);
  int32_t *dist = malloc(sizeof(int32_t) * size);
  for (int s = 0; s < size; s++) {
    dist[s] = -1;
    if (order[s] >= 0) role[s] = DEAD_END;
  }
  way->role = role;
  way->dist = dist;
  way->reach = 0;

  /* openDoors */
  int cap = 2 * (inv->steps + inv->nsources);
  int32_t *da = malloc(sizeof(int32_t) * (cap > 0 ? cap : 1));
  int32_t *db = malloc(sizeof(int32_t) * (cap > 0 ? cap : 1));
  int dcount = 0;
  int bonds = m == M_BONDS;
  double threshold = inv->threshold;
  for (int s = 0; s < size; s++) {
    if (order[s] < 0) continue;
    int x = s % width;
    if (x + 1 < width && order[s + 1] >= 0 && (!bonds || key[2 * s] <= threshold)) {
      da[dcount] = s;
      db[dcount++] = s + 1;
    }
    if (s + width < height * width && order[s + width] >= 0 && (!bonds || key[2 * s + 1] <= threshold)) {
      da[dcount] = s;
      db[dcount++] = s + width;
    }
  }
  if (inv->exit < 0) {
    free(da);
    free(db);
    return;
  }

  int RESERVOIR = size;
  int mm = dcount + inv->nsources + 1;
  int32_t *eu = malloc(sizeof(int32_t) * mm), *ev = malloc(sizeof(int32_t) * mm);
  memcpy(eu, da, sizeof(int32_t) * dcount);
  memcpy(ev, db, sizeof(int32_t) * dcount);
  for (int i = 0; i < inv->nsources; i++) {
    eu[dcount + i] = RESERVOIR;
    ev[dcount + i] = inv->sources[i];
  }
  eu[mm - 1] = RESERVOIR;
  ev[mm - 1] = inv->exit;
  free(da);
  free(db);
  int32_t *comp1 = malloc(sizeof(int32_t) * mm);
  biconnected(size + 1, eu, ev, mm, comp1);
  int main_ = comp1[mm - 1];

  int k = 0;
  int32_t *su = malloc(sizeof(int32_t) * mm), *sv = malloc(sizeof(int32_t) * mm);
  for (int e = 0; e < mm - 1; e++) {
    if (comp1[e] != main_) continue;
    su[k] = eu[e];
    sv[k++] = ev[e];
  }
  int32_t *comp2 = malloc(sizeof(int32_t) * (k > 0 ? k : 1));
  int count2 = biconnected(size + 1, su, sv, k, comp2);
  int32_t *members = calloc(count2 > 0 ? count2 : 1, sizeof(int32_t));
  for (int e = 0; e < k; e++) members[comp2[e]]++;
  for (int e = 0; e < k; e++) {
    int u = su[e], v = sv[e];
    int bridge = members[comp2[e]] == 1;
    int ends[2] = {u, v};
    for (int q = 0; q < 2; q++) {
      int s = ends[q];
      if (s == RESERVOIR) continue;
      if (bridge) role[s] = RED;
      else if (role[s] != RED) role[s] = BACKBONE;
    }
  }

  int32_t *start = calloc(size + 2, sizeof(int32_t));
  for (int e = 0; e < k; e++) {
    start[su[e] + 1]++;
    start[sv[e] + 1]++;
  }
  for (int i = 0; i <= size; i++) start[i + 1] += start[i];
  int32_t *fill = malloc(sizeof(int32_t) * (size + 1));
  memcpy(fill, start, sizeof(int32_t) * (size + 1));
  int32_t *adj = malloc(sizeof(int32_t) * (2 * k > 0 ? 2 * k : 1));
  for (int e = 0; e < k; e++) {
    adj[fill[su[e]]++] = sv[e];
    adj[fill[sv[e]]++] = su[e];
  }
  int32_t *queue = malloc(sizeof(int32_t) * (size + 1));
  int head = 0, tail = 0, reach = 0;
  for (int i = start[RESERVOIR]; i < start[RESERVOIR + 1]; i++) {
    int s = adj[i];
    if (dist[s] >= 0) continue;
    dist[s] = 0;
    queue[tail++] = s;
  }
  while (head < tail) {
    int u = queue[head++];
    if (dist[u] > reach) reach = dist[u];
    for (int i = start[u]; i < start[u + 1]; i++) {
      int v = adj[i];
      if (v == RESERVOIR || dist[v] >= 0) continue;
      dist[v] = dist[u] + 1;
      queue[tail++] = v;
    }
  }
  way->reach = reach;
  free(eu); free(ev); free(comp1); free(su); free(sv); free(comp2); free(members);
  free(start); free(fill); free(adj); free(queue);
}

typedef struct {
  Medium medium;
  Source source;
  double gravity, renewal;
} SheetOptions;

typedef struct {
  int index;
  int valid;
  Invasion inv;
  Way way;
} Sheet;

static void sheet_free(Sheet *sh) {
  if (!sh->valid) return;
  free(sh->inv.order); free(sh->inv.parent); free(sh->inv.seq); free(sh->inv.level); free(sh->inv.sources);
  free(sh->way.role); free(sh->way.dist);
  memset(sh, 0, sizeof *sh);
}

static void sheet_of(Sheet *sh, uint32_t seed, int index, const Lattice *L, const SheetOptions *o) {
  int n = door_count(L, o->medium);
  uint32_t *weights = malloc(sizeof(uint32_t) * n);
  paper_weights(seed, index, o->renewal, n, weights);
  double *key = tilted(L, o->medium, weights, n, o->gravity);
  free(weights);
  int32_t *sources = malloc(sizeof(int32_t) * (L->breadth > 0 ? L->breadth : 1));
  int ns = source_sites(L, o->source, seed, index, sources);
  invade(L, o->medium, key, sources, ns, &sh->inv);
  trace_way(L, o->medium, key, &sh->inv, &sh->way);
  free(key);
  sh->index = index;
  sh->valid = 1;
}

#define WASH_SECONDS 7
typedef struct { int seep, wash, rest; } Timing;

static Timing timing_of(double seep, double rest, double dt) {
  Timing t;
  t.seep = (int)fmax(1, js_round(seep / dt));
  t.wash = (int)fmax(1, js_round(WASH_SECONDS / dt));
  t.rest = (int)fmax(1, js_round(rest / dt));
  return t;
}

#define SEEP 0
#define WASH 1
#define REST 2
typedef struct {
  int sheet, phase;
  double u;
  long elapsed;
} Moment;

static Moment moment_at(long step, const Timing *t) {
  long period = t->seep + t->wash + t->rest;
  long s = step > 0 ? step : 0;
  Moment m;
  m.sheet = (int)(s / period);
  m.elapsed = s - (long)m.sheet * period;
  if (m.elapsed < t->seep) {
    m.phase = SEEP;
    m.u = (double)m.elapsed / t->seep;
  } else if (m.elapsed < t->seep + t->wash) {
    m.phase = WASH;
    m.u = (double)(m.elapsed - t->seep) / t->wash;
  } else {
    m.phase = REST;
    m.u = (double)(m.elapsed - t->seep - t->wash) / t->rest;
  }
  return m;
}

#define RISE_STEPS 24
#define GLISTEN_STEPS 170
#define BLOB_TONE 0.5

static double ease(double x) {
  double t = fmin(1, fmax(0, x));
  return t * t * (3 - 2 * t);
}

static uint8_t byte_of(double v) { return (uint8_t)floor(v * 255 + 0.5); }

static void compose(uint8_t *field, uint8_t *tone, int size, const Sheet *now, const Sheet *before,
                    const Moment *moment, const Timing *timing, double dry, double ghost) {
  const int32_t *order = now->inv.order;
  const uint8_t *role = now->way.role;
  const int32_t *dist = now->way.dist;
  double rate = (double)now->inv.steps / timing->seep;
  double clock = moment->elapsed * rate;
  double rise = fmax(1e-6, rate * RISE_STEPS);
  double glisten = fmax(1e-6, rate * GLISTEN_STEPS);
  double soft = fmax(3, now->way.reach * 0.06);
  double front = moment->phase == WASH ? moment->u * (now->way.reach + soft)
               : moment->phase == REST ? INFINITY : -INFINITY;
  double dried = moment->phase == REST ? 1 - (1 - dry) * ease(moment->u * 1.25) : 1;
  double span = fmax(1, now->inv.steps);
  double fade = 0;
  if (before && moment->phase == SEEP && ghost > 0) fade = 1 - ease(moment->elapsed / (ghost * timing->seep));
  double under = fmin(1, fade * 8);
  double spanBefore = before ? fmax(1, before->inv.steps) : 1;

  for (int s = 0, o = 0; s < size; s++, o += 4) {
    double stain = 0, fresh = 0, way = 0, strength = 0, when = 0;
    int n = order[s];
    if (n >= 0) {
      double age = n == 0 ? INFINITY : clock - n;
      if (age > 0) {
        stain = age >= rise ? 1 : age / rise;
        when = n / span;
        if (age < glisten) {
          double g = 1 - age / glisten;
          fresh = g * g * stain;
        }
        int r = role[s];
        if (r >= BACKBONE) {
          strength = 1;
          double lit = front == INFINITY ? 1 : fmin(1, fmax(0, (front - dist[s]) / soft));
          way = lit * (r == RED ? 1 : BLOB_TONE);
        } else {
          strength = dried;
        }
        strength *= stain;
      }
    }
    if (fade > 0 && before->inv.order[s] >= 0) {
      int r = before->way.role[s];
      double keep = (r >= BACKBONE ? fade : fade * dry) * under;
      if (keep > strength) {
        strength = keep;
        when = before->inv.order[s] / spanBefore;
      }
      if (under > stain) stain = under;
      double w = r == RED ? fade : r == BACKBONE ? fade * BLOB_TONE : 0;
      if (w > way) way = w;
    }
    field[o] = byte_of(stain);
    field[o + 1] = byte_of(fresh);
    field[o + 2] = byte_of(way);
    field[o + 3] = byte_of(strength);
    tone[s] = byte_of(when * stain);
  }
}

/* ───────────────────────────── artwork.ts ──────────────────────────── */

static const ParamDef PARAMS[] = {
    {"medium", P_STR, 0, "bonds"}, {"source", P_STR, 0, "edge"}, {"gravity", P_NUM, 0},
    {"pores", P_NUM, 300},        {"renewal", P_NUM, 0.2},      {"seep", P_NUM, 80},
    {"rest", P_NUM, 30},          {"way", P_NUM, 1},            {"deadEnds", P_NUM, 0.5},
    {"tide", P_NUM, 0.5},         {"bloom", P_NUM, 0.5},        {"ghost", P_NUM, 0.6},
    {"palette", P_STR, 0, "cyanotype"},
};

static const RefDef REFS[] = {
    {195703, ""},
    {196807, "medium=sites palette=ink"},
    {198211, "gravity=0.15 palette=glacier"},
    {200001, "gravity=-0.2 palette=gilt"},
    {195704, "source=pore gravity=-0.05 palette=aurora"},
    {161803, "deadEnds=0 bloom=0 tide=0 palette=vermilion"},
};

#define CACHE 4

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut, fieldTexture, toneTexture;
  uint8_t *fieldData, *toneData;
  Lattice lattice;
  int haveLattice;
  Timing timing;
  SheetOptions options;
  Sheet sheets[CACHE];
  long step;
  long shown;
  float background[3];
  int dark;
  GLint u_field, u_tone, u_lut, u_grid, u_bg, u_dark, u_cell, u_unit, u_way, u_tide, u_bloom, u_frame, u_fine;
} State;

static void clear_sheets(State *s) {
  for (int i = 0; i < CACHE; i++) sheet_free(&s->sheets[i]);
}

static const Sheet *get_sheet(State *s, int index) {
  for (int i = 0; i < CACHE; i++)
    if (s->sheets[i].valid && s->sheets[i].index == index) return &s->sheets[i];
  for (int i = 0; i < CACHE; i++)
    if (s->sheets[i].valid && (s->sheets[i].index < index - 2 || s->sheets[i].index > index + 1))
      sheet_free(&s->sheets[i]);
  int slot = -1;
  for (int i = 0; i < CACHE && slot < 0; i++)
    if (!s->sheets[i].valid) slot = i;
  if (slot < 0) {
    slot = 0;
    sheet_free(&s->sheets[0]);
  }
  sheet_of(&s->sheets[slot], s->ctx->seed, index, &s->lattice, &s->options);
  return &s->sheets[slot];
}

static GLuint make_texture(int w, int h, GLint ifmt, GLenum fmt) {
  GLuint t = ss_texture(w, h, ifmt, fmt, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  return t;
}

static void lay(State *s) {
  const ArtCtx *c = s->ctx;
  Lattice L = lattice_for((double)c->w / c->h, P_num(&c->params, "pores") * 1000);
  int same = s->haveLattice && s->lattice.width == L.width && s->lattice.height == L.height && s->fieldTexture;
  s->lattice = L;
  s->haveLattice = 1;
  clear_sheets(s);
  s->shown = -1;
  if (same) return;
  if (s->fieldTexture) glDeleteTextures(1, &s->fieldTexture);
  if (s->toneTexture) glDeleteTextures(1, &s->toneTexture);
  free(s->fieldData);
  free(s->toneData);
  s->fieldData = calloc((size_t)L.size * 4, 1);
  s->toneData = calloc((size_t)L.size, 1);
  s->fieldTexture = make_texture(L.width, L.height, GL_RGBA8, GL_RGBA);
  s->toneTexture = make_texture(L.width, L.height, GL_R8, GL_RED);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(field, name) s->field = glGetUniformLocation(s->prog, name)
  U(u_field, "uField"); U(u_tone, "uTone"); U(u_lut, "uLut"); U(u_grid, "uGrid"); U(u_bg, "uBackground");
  U(u_dark, "uDark"); U(u_cell, "uCell"); U(u_unit, "uUnit"); U(u_way, "uWay"); U(u_tide, "uTide");
  U(u_bloom, "uBloom"); U(u_frame, "uFrame"); U(u_fine, "uFine");
#undef U
  const Palette *pal = ss_palette(P_str(p, "palette"));
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);

  s->options.medium = P_is(p, "medium", "sites") ? M_SITES : M_BONDS;
  s->options.source = P_is(p, "source", "pore") ? S_PORE : S_EDGE;
  s->options.gravity = P_num(p, "gravity");
  s->options.renewal = P_num(p, "renewal");
  s->timing = timing_of(P_num(p, "seep"), P_num(p, "rest"), ctx->timestep);
  s->step = 0;
  lay(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->step++;
  Moment m = moment_at(s->step, &s->timing);
  if (m.phase == REST && m.u > 0.85) get_sheet(s, m.sheet + 1);
}

static long signature(const State *s, const Moment *m) {
  int still = m->phase == REST && m->u >= 0.8;
  return still ? -2 - m->sheet : s->step;
}

static void upload(State *s, const Moment *m) {
  const Sheet *now = get_sheet(s, m->sheet);
  const Sheet *before = NULL;
  if (m->sheet - 1 >= FIRST_SHEET && m->phase == SEEP) {
    before = get_sheet(s, m->sheet - 1);
    now = get_sheet(s, m->sheet); /* still cached: the window keeps sheet-1 … sheet+1 */
  }
  const Params *p = &s->ctx->params;
  compose(s->fieldData, s->toneData, s->lattice.size, now, before, m, &s->timing, P_num(p, "deadEnds"),
          P_num(p, "ghost"));
  int w = s->lattice.width, h = s->lattice.height;
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->fieldTexture);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, s->fieldData);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, s->toneTexture);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RED, GL_UNSIGNED_BYTE, s->toneData);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  Moment m = moment_at(s->step, &s->timing);
  long sig = signature(s, &m);
  if (sig != s->shown) {
    upload(s, &m);
    s->shown = sig;
  }
  int pw = c->w, ph = c->h;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, pw, ph);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->fieldTexture);
  glUniform1i(s->u_field, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->u_lut, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->toneTexture);
  glUniform1i(s->u_tone, 2);
  glUniform2f(s->u_grid, (float)s->lattice.width, (float)s->lattice.height);
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_cell, (float)ph / s->lattice.height);
  glUniform1f(s->u_unit, (float)fmin(4, fmax(0.5, sqrt((double)pw * ph) / 1000)));
  glUniform1f(s->u_way, (float)P_num(p, "way"));
  glUniform1f(s->u_tide, (float)P_num(p, "tide"));
  glUniform1f(s->u_bloom, (float)P_num(p, "bloom"));
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  ss_fullscreen();
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  Lattice L = lattice_for((double)ctx->w / ctx->h, P_num(&ctx->params, "pores") * 1000);
  if (L.width != s->lattice.width || L.height != s->lattice.height) lay(s);
}

static void destroy(void *vs) {
  State *s = vs;
  clear_sheets(s);
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->lut);
  if (s->fieldTexture) glDeleteTextures(1, &s->fieldTexture);
  if (s->toneTexture) glDeleteTextures(1, &s->toneTexture);
  free(s->fieldData);
  free(s->toneData);
}

const ArtDesc ART = {
    .id = "033",
    .slug = "a-way-through",
    .title = "A Way Through",
    .title_ko = "건너가는 길",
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
