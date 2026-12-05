/*
 * 045 Three Rivals — port of gallery/src/artworks/045-three-rivals (v1.0.0).
 * Renderer: the Reichenbach–Mobilia–Frey lattice runs on the CPU (bit-exact
 * integer model); one fragment shader paints the running means as marbling.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#define GRID_WIDTH 320
#define GRID_HEIGHT 180
#define GRID_SIZE (GRID_WIDTH * GRID_HEIGHT)
#define TICKS_PER_UNIT 32
#define MEAN_SHIFT 6
#define PREROLL 60
#define DROP_SPAN 14
#define EXCHANGE_MAX 256.0
#define TANGLE 0
#define REST 1
#define DROPS 2
#define TWO_32 4294967296.0
#define TWO_30 1073741824.0
#define LN2 0.6931471805599453
#define DRIFT_SPEED 0.42
#define EVENT_CAP 240000

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform sampler2D uField;\n"
    "uniform vec2 uGrid;\n"
    "uniform vec2 uCentre;\n"
    "uniform vec2 uSpan;\n"
    "uniform int uTurn;\n"
    "uniform int uFine;\n"
    "uniform vec3 uPaper;\n"
    "uniform vec3 uPigment[3];\n"
    "uniform float uDark;\n"
    "uniform float uPixel;\n"
    "uniform float uLevel;\n"
    "uniform float uVeins;\n"
    "uniform float uComb;\n"
    "const float uGrain = 1.0;\n"
    "uniform float uFrame;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "\n"
    "float hash(ivec2 c) {\n"
    "  return float(pcg(uint(c.x) + pcg(uint(c.y)))) * (1.0 / 4294967295.0);\n"
    "}\n"
    "\n"
    "// Value noise that repeats with the sheet, so the paper has no seam where the torus closes.\n"
    "float vnoise(vec2 x, vec2 period) {\n"
    "  vec2 i = floor(x);\n"
    "  vec2 f = x - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  ivec2 a = ivec2(mod(i, period));\n"
    "  ivec2 b = ivec2(mod(i + 1.0, period));\n"
    "  return mix(\n"
    "    mix(hash(a), hash(ivec2(b.x, a.y)), f.x),\n"
    "    mix(hash(ivec2(a.x, b.y)), hash(b), f.x),\n"
    "    f.y);\n"
    "}\n"
    "\n"
    "// The field through a cubic B-spline at a mip level: sixteen exact reads,\n"
    "// with the slope of each of the three densities, per site.\n"
    "vec3 cubic(vec2 p, int lod, out vec3 gx, out vec3 gy) {\n"
    "  ivec2 size = textureSize(uField, lod);\n"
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
    "  vec3 sum = vec3(0.0);\n"
    "  gx = vec3(0.0);\n"
    "  gy = vec3(0.0);\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      ivec2 t = ivec2(mod(i + vec2(float(a) - 1.0, float(b) - 1.0), vec2(size)));\n"
    "      vec3 c = texelFetch(uField, t, lod).rgb;\n"
    "      sum += w[a].x * w[b].y * c;\n"
    "      gx += d[a].x * w[b].y * c;\n"
    "      gy += w[a].x * d[b].y * c;\n"
    "    }\n"
    "  }\n"
    "  gx *= scale.x;\n"
    "  gy *= scale.y;\n"
    "  return sum;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 uv = vUv - 0.5;\n"
    "  // A tall window looks at the sheet turned a quarter.\n"
    "  vec2 p = uCentre + (uTurn == 1 ? vec2(uv.y * uSpan.x, -uv.x * uSpan.y) : uv * uSpan);\n"
    "\n"
    "  // The hand: nothing on a marbled sheet follows a grid. Sites are read a\n"
    "  // little out of place, by a smooth field fixed to the sheet.\n"
    "  vec2 fineP = uGrid * 0.35;\n"
    "  vec2 wideP = uGrid * 0.1;\n"
    "  vec2 wob = vec2(vnoise(p * 0.35 + 3.7, fineP), vnoise(p * 0.35 + 11.3, fineP)) - 0.5;\n"
    "  vec2 sway = vec2(vnoise(p * 0.1 + 5.1, wideP), vnoise(p * 0.1 + 8.9, wideP)) - 0.5;\n"
    "  vec2 ps = p + 0.9 * wob + 3.5 * sway;\n"
    "\n"
    "  vec3 gx;\n"
    "  vec3 gy;\n"
    "  vec3 hx;\n"
    "  vec3 hy;\n"
    "  vec3 d;\n"
    "  vec3 mid;\n"
    "  vec3 far;\n"
    "  if (uFine > 0) {\n"
    "    vec3 g1x;\n"
    "    vec3 g1y;\n"
    "    int level = int(floor(uLevel));\n"
    "    float between = uLevel - float(level);\n"
    "    vec3 d0 = cubic(ps, level, gx, gy);\n"
    "    vec3 d1 = cubic(ps, level + 1, g1x, g1y);\n"
    "    d = mix(d0, d1, between);\n"
    "    gx = mix(gx, g1x, between);\n"
    "    gy = mix(gy, g1y, between);\n"
    "    mid = cubic(ps, 2, hx, hy);\n"
    "    far = cubic(ps, 3, hx, hy);\n"
    "  } else {\n"
    "    vec2 t = ps / uGrid;\n"
    "    vec2 e = 1.0 / uGrid;\n"
    "    d = textureLod(uField, t, uLevel).rgb;\n"
    "    gx = (textureLod(uField, t + vec2(e.x, 0.0), uLevel).rgb - textureLod(uField, t - vec2(e.x, 0.0), uLevel).rgb) * 0.5;\n"
    "    gy = (textureLod(uField, t + vec2(0.0, e.y), uLevel).rgb - textureLod(uField, t - vec2(0.0, e.y), uLevel).rgb) * 0.5;\n"
    "    mid = textureLod(uField, t, 2.0).rgb;\n"
    "    far = textureLod(uField, t, 3.0).rgb;\n"
    "  }\n"
    "\n"
    "  // Each pigment against the stronger of the other two: a signed distance to\n"
    "  // its edge, in sites. The floor on the slope keeps ground where the three\n"
    "  // are evenly mixed soft, instead of drawing a hard contour through it.\n"
    "  float soft = max(uPixel * 0.9, 0.2);\n"
    "  vec3 dist;\n"
    "  vec3 decided;\n"
    "  for (int k = 0; k < 3; k++) {\n"
    "    int a = k == 0 ? 1 : 0;\n"
    "    int b = k == 2 ? 1 : 2;\n"
    "    int j = d[a] > d[b] ? a : b;\n"
    "    float m = d[k] - d[j];\n"
    "    float steep = length(vec2(gx[k] - gx[j], gy[k] - gy[j]));\n"
    "    dist[k] = m / max(steep, 0.2);\n"
    "    decided[k] = smoothstep(0.1, 0.22, steep);\n"
    "  }\n"
    "  vec3 cover = smoothstep(vec3(-soft), vec3(soft), dist);\n"
    "  vec3 w = cover / max(cover.r + cover.g + cover.b, 1e-3);\n"
    "\n"
    "  // Wet pigments that meet mix the way pigments do: by what each absorbs.\n"
    "  vec3 body = exp(w.r * log(uPigment[0]) + w.g * log(uPigment[1]) + w.b * log(uPigment[2]));\n"
    "\n"
    "  // Paper grain: fibres along the sheet, a slow unevenness of the size, and\n"
    "  // the granulation of the pigment where it settles into the paper.\n"
    "  float fibre = vnoise(p * vec2(3.0, 0.25) + 1.3, uGrid * vec2(3.0, 0.25))\n"
    "    + vnoise(p * vec2(0.25, 3.0) + 7.9, uGrid * vec2(0.25, 3.0)) - 1.0;\n"
    "  float cloud = vnoise(p * 0.05 + 2.2, uGrid * 0.05) - 0.5;\n"
    "  float speck = vnoise(p * 2.0 + 4.4, uGrid * 2.0) - 0.5;\n"
    "\n"
    "  // Pigment gathers at its own edge and dries darker there.\n"
    "  float rim = dot(w, exp(-(dist * dist) / 3.2));\n"
    "  // The phase of the cycle, from the wider field: it turns once across a\n"
    "  // wave train, so its level lines run along the arms like the teeth of a comb.\n"
    "  vec2 z = vec2(far.r - 0.5 * (far.g + far.b), 0.8660254 * (far.g - far.b));\n"
    "  float amp = length(z) / max(far.r + far.g + far.b, 1e-3);\n"
    "  float phi = atan(z.y, z.x);\n"
    "  float lines = 0.5 + 0.5 * cos(15.0 * phi + 0.6);\n"
    "  lines = lines * lines;\n"
    "  lines = lines * lines * smoothstep(0.12, 0.4, amp) * (1.0 - smoothstep(0.75, 0.97, amp));\n"
    "  float tone = 1.0\n"
    "    - 0.2 * rim\n"
    "    + uGrain * (0.05 * speck + 0.05 * cloud + 0.025 * fibre);\n"
    "  body *= tone;\n"
    "  // The comb leaves hair lines where it lifted pigment off.\n"
    "  body = mix(body, mix(body, uPaper, 0.5), min(1.0, 0.48 * uComb * lines));\n"
    "\n"
    "  // Where individuals have just been removed the sites are empty: bare paper\n"
    "  // shows along the fronts, as the veins of the sheet.\n"
    "  float bare = clamp(1.0 - (d.r + d.g + d.b), 0.0, 1.0);\n"
    "  float bareWide = clamp(1.0 - (mid.r + mid.g + mid.b), 0.0, 1.0);\n"
    "  vec3 off = abs(dist);\n"
    "  float nearest = min(off.r, min(off.g, off.b));\n"
    "  // A seam is only drawn where there is an edge to draw it along.\n"
    "  float sharp = off.r <= nearest ? decided.r : off.g <= nearest ? decided.g : decided.b;\n"
    "  float width = 0.1 + 1.7 * smoothstep(0.06, 0.3, bareWide);\n"
    "  float seam = (1.0 - smoothstep(width - 0.5 * soft, width + 0.35 + soft, nearest)) * smoothstep(0.04, 0.11, bareWide) * sharp;\n"
    "  float vein = min(1.0, uVeins * max(seam, smoothstep(0.2, 0.5, bare)));\n"
    "  vec3 paper = uPaper * (1.0 + uGrain * (0.035 * fibre + 0.03 * cloud));\n"
    "  vec3 c = mix(body, paper, vein);\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.25, 1.0, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.1, 0.3, uDark) * vignette;\n"
    "  ivec2 px = ivec2(gl_FragCoord.xy) + ivec2(int(uFrame) * 17, int(uFrame) * 29);\n"
    "  c += (hash(px) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n"
    ;

static const ParamDef PARAMS[] = {
    {"mobility", P_NUM, 0.7},   {"selection", P_NUM, 1},   {"reproduction", P_NUM, 1},
    {"peak", P_NUM, 48},        {"dwell", P_NUM, 75},      {"swell", P_NUM, 12},
    {"rest", P_NUM, 8},         {"drops", P_NUM, 90},      {"tempo", P_NUM, 3.5},
    {"pigments", P_STR, 0, "ebru"}, {"veins", P_NUM, 1},   {"comb", P_NUM, 1},
    {"scale", P_NUM, 1.2},      {"drift", P_NUM, 1},
};

static const RefDef REFS[] = {
    {200707, ""},
    {200707, "mobility=8 peak=0"},
    {200707, "selection=2 reproduction=0.5 pigments=florentine"},
    {271828, "peak=96 dwell=10 swell=3"},
    {271828, "peak=96 dwell=10 swell=3 pigments=hanji"},
    {314159, "mobility=0.25 pigments=suminagashi"},
};

typedef struct {
  const char *id, *paper, *pigments[3];
  int dark;
} PigmentSet;

static const PigmentSet PIGMENT_SETS[] = {
    {"ebru", "#ece4d0", {"#283a58", "#a04a39", "#d6b472"}, 0},
    {"suminagashi", "#f0ece2", {"#23211f", "#6c8296", "#c9bfae"}, 0},
    {"hanji", "#eee6d2", {"#2f4a4a", "#86a58f", "#bf6f3a"}, 0},
    {"florentine", "#f1e9d8", {"#7a2f45", "#5f7f86", "#d9b36a"}, 0},
    {"prism", "#08080c", {"#3a43c4", "#1fb08e", "#e2643c"}, 1},
};

static const PigmentSet *get_pigments(const char *id) {
  for (int i = 0; i < SS_COUNT(PIGMENT_SETS); i++)
    if (strcmp(PIGMENT_SETS[i].id, id) == 0) return &PIGMENT_SETS[i];
  return &PIGMENT_SETS[0];
}

/* ───────────────────────────── the model (rivals.ts) ───────────────────── */

typedef struct {
  double selection, reproduction, exchange, peak, dwell, doubling, rest, drops;
} RivalOptions;

typedef struct { double x, y, radius; int species; } Drop;

typedef struct {
  uint8_t cells[GRID_SIZE];
  uint16_t mean[GRID_SIZE * 3];
  int32_t counts[4];
  RivalOptions o;
  long ticks;
  int phase;
  long clock;
  int cycle;
  double exchange;
  int winner;
  double events;
  uint32_t seed;
  long left, cursor;
  uint32_t key_site, key_move;
  uint32_t thr_exchange, thr_selection;
  double owed;
  int dropped;
  int tracing;
} Sheet;

static uint32_t mix32(uint32_t x) { return ss_hash32(x); }

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

static double exp2_exact(double x) {
  if (x > 1000) return INFINITY;
  if (x < -1000) return 0;
  double n = floor(x);
  double r = (x - n) * LN2;
  double term = 1, sum = 1;
  for (int k = 1; k <= 18; k++) {
    term = (term * r) / k;
    sum += term;
  }
  if (n > 0) for (int i = 0; i < n; i++) sum *= 2;
  else for (int i = 0; i < -n; i++) sum *= 0.5;
  return sum;
}

static double exchange_at(double time, const RivalOptions *o) {
  double ceiling = fmin(EXCHANGE_MAX, fmax(o->exchange, o->peak));
  if (time <= o->dwell || ceiling <= o->exchange) return fmin(o->exchange, EXCHANGE_MAX);
  double grown = o->exchange * exp2_exact((time - o->dwell) / fmax(o->doubling, 1e-6));
  return grown < ceiling ? grown : ceiling;
}

static int sheet_alive(const Sheet *s) {
  return (s->counts[1] > 0) + (s->counts[2] > 0) + (s->counts[3] > 0);
}

static double sheet_exchange_now(const Sheet *s) {
  if (s->phase != TANGLE || sheet_alive(s) < 3) return fmin(s->o.exchange, EXCHANGE_MAX);
  return exchange_at((double)s->clock / TICKS_PER_UNIT, &s->o);
}

static double sheet_events_per_unit(const Sheet *s) {
  return GRID_SIZE * (s->o.selection + s->o.reproduction + s->exchange);
}

static void sheet_recount(Sheet *s) {
  memset(s->counts, 0, sizeof s->counts);
  for (int i = 0; i < GRID_SIZE; i++) s->counts[s->cells[i]]++;
}

static void sheet_settle_means(Sheet *s) {
  for (int i = 0, o = 0; i < GRID_SIZE; i++, o += 3) {
    int c = s->cells[i];
    s->mean[o] = c == 1 ? 65535 : 0;
    s->mean[o + 1] = c == 2 ? 65535 : 0;
    s->mean[o + 2] = c == 3 ? 65535 : 0;
  }
}

static Drop sheet_drop_of(const Sheet *s, int cycle, int index, int count) {
  uint32_t base = mix32(s->seed ^ mix32(((uint32_t)cycle + 0x1234567u) * 0x9e3779b1u ^
                                        ((uint32_t)index + 1u) * 0x85ebca77u));
  uint32_t h1 = mix32(base ^ 0x2545f491u);
  uint32_t h2 = mix32(base ^ 0x6c8e9cf5u);
  uint32_t h3 = mix32(base ^ 0x1b873593u);
  double shorter = GRID_HEIGHT < GRID_WIDTH ? GRID_HEIGHT : GRID_WIDTH;
  double order = count > 1 ? (double)index / (count - 1) : 0;
  double u = h3 / TWO_32;
  double radius = shorter * (0.035 + 0.165 * (1 - order) * (1 - order)) * (0.7 + 0.6 * u);
  Drop d = {(h1 / TWO_32) * GRID_WIDTH, (h2 / TWO_32) * GRID_HEIGHT, radius, 1 + (index % 3)};
  return d;
}

static void sheet_place(Sheet *s, Drop d) {
  const int w = GRID_WIDTH, h = GRID_HEIGHT;
  double r = fmax(0.5, d.radius);
  int cx = (int)floor(d.x), cy = (int)floor(d.y);
  int reach = (int)ceil(r);
  int species = d.species;
  for (int dy = -reach; dy <= reach; dy++) {
    int y = (((cy + dy) % h) + h) % h;
    for (int dx = -reach; dx <= reach; dx++) {
      if (dx * dx + dy * dy > r * r) continue;
      int i = y * w + ((((cx + dx) % w) + w) % w);
      int was = s->cells[i];
      if (was != species) {
        s->counts[was]--;
        s->counts[species]++;
        s->cells[i] = (uint8_t)species;
      }
    }
  }
}

static void sheet_begin_tick(Sheet *s) {
  const RivalOptions *o = &s->o;
  double exchange = sheet_exchange_now(s);
  s->exchange = exchange;
  double total = o->selection + o->reproduction + exchange;
  s->thr_exchange = (uint32_t)floor((exchange / total) * TWO_30);
  s->thr_selection = (uint32_t)floor(((exchange + o->selection) / total) * TWO_30);
  double due = (GRID_SIZE * (o->selection + o->reproduction + exchange)) / TICKS_PER_UNIT + s->owed;
  double whole = fmax(1, floor(due));
  s->owed = fmax(0, due - whole);
  s->left = (long)whole;
  s->cursor = 0;
  s->key_site = mix32(s->seed ^ mix32((uint32_t)s->ticks + 0x9e3779b9u));
  s->key_move = mix32(s->key_site ^ 0x68bc21ebu);
}

static void sheet_react(Sheet *s, long count) {
  uint8_t *cells = s->cells;
  int32_t *counts = s->counts;
  const uint32_t w = GRID_WIDTH, size = GRID_SIZE, last = GRID_WIDTH - 1;
  const uint32_t key_site = s->key_site, key_move = s->key_move;
  const uint32_t thr_x = s->thr_exchange, thr_s = s->thr_selection;
  uint32_t i = (uint32_t)s->cursor;
  uint32_t end = i + (uint32_t)count;
  for (; i < end; i++) {
    uint32_t r = i ^ key_site;
    r = (r ^ (r >> 16)) * 0x85ebca6bu;
    r = (r ^ (r >> 13)) * 0xc2b2ae35u;
    r = r ^ (r >> 16);
    uint32_t sidx = (uint32_t)(((uint64_t)r * size) >> 32);
    uint32_t q = i ^ key_move;
    q = (q ^ (q >> 16)) * 0x85ebca6bu;
    q = (q ^ (q >> 13)) * 0xc2b2ae35u;
    q = q ^ (q >> 16);
    uint32_t dir = q & 3, u = q >> 2;
    uint32_t t;
    if (dir == 0) {
      t = sidx % w == last ? sidx - last : sidx + 1;
    } else if (dir == 1) {
      t = sidx % w == 0 ? sidx + last : sidx - 1;
    } else if (dir == 2) {
      t = sidx + w;
      if (t >= size) t -= size;
    } else {
      t = sidx >= w ? sidx - w : sidx + size - w;
    }
    uint8_t a = cells[sidx], b = cells[t];
    if (u < thr_x) {
      if (a != b) {
        cells[sidx] = b;
        cells[t] = a;
      }
    } else if (a != 0) {
      if (u < thr_s) {
        if (b != 0 && b == (a == 3 ? 1 : a + 1)) {
          cells[t] = 0;
          counts[b]--;
          counts[0]++;
        }
      } else if (b == 0) {
        cells[t] = a;
        counts[a]++;
        counts[0]--;
      }
    }
  }
  s->cursor = i;
  s->events += count;
}

static void sheet_turn(Sheet *s) {
  const RivalOptions *o = &s->o;
  if (s->phase == TANGLE) {
    if (sheet_alive(s) <= 1) {
      const int32_t *c = s->counts;
      s->winner = c[1] > 0 ? 1 : c[2] > 0 ? 2 : c[3] > 0 ? 3 : 0;
      s->phase = REST;
      s->clock = 0;
    }
  } else if (s->phase == REST) {
    if (s->clock >= jround(o->rest * TICKS_PER_UNIT) && o->drops >= 1) {
      s->phase = DROPS;
      s->clock = 0;
      s->dropped = 0;
    }
  } else {
    int count = (int)jround(o->drops);
    long span = DROP_SPAN * TICKS_PER_UNIT;
    while (s->dropped < count && (double)s->dropped * span <= (double)s->clock * count) {
      sheet_place(s, sheet_drop_of(s, s->cycle, s->dropped, count));
      s->dropped++;
    }
    if (s->dropped >= count && s->clock >= span) {
      s->phase = TANGLE;
      s->clock = 0;
      s->cycle++;
    }
  }
}

static void sheet_end_tick(Sheet *s) {
  if (s->tracing) {
    uint16_t *mean = s->mean;
    for (int i = 0, o = 0; i < GRID_SIZE; i++, o += 3) {
      int c = s->cells[i];
      int a = mean[o], b = mean[o + 1], d = mean[o + 2];
      mean[o] = (uint16_t)(a + (((c == 1 ? 65535 : 0) - a) >> MEAN_SHIFT));
      mean[o + 1] = (uint16_t)(b + (((c == 2 ? 65535 : 0) - b) >> MEAN_SHIFT));
      mean[o + 2] = (uint16_t)(d + (((c == 3 ? 65535 : 0) - d) >> MEAN_SHIFT));
    }
  }
  s->ticks++;
  s->clock++;
  sheet_turn(s);
}

static void sheet_advance(Sheet *s, long count) {
  while (count > 0) {
    if (s->left == 0) sheet_begin_tick(s);
    long n = count < s->left ? count : s->left;
    sheet_react(s, n);
    s->left -= n;
    count -= n;
    if (s->left == 0) sheet_end_tick(s);
  }
}

static void sheet_tick(Sheet *s) {
  if (s->left == 0) sheet_begin_tick(s);
  sheet_react(s, s->left);
  s->left = 0;
  sheet_end_tick(s);
}

static void sheet_compose(Sheet *s) {
  int ground = 1 + (int)(mix32(s->seed ^ 0x7f4a7c15u) % 3);
  memset(s->cells, ground, sizeof s->cells);
  int count = (int)fmax(24, jround(s->o.drops));
  for (int k = 0; k < count; k++) sheet_place(s, sheet_drop_of(s, -1, k, count));
  sheet_recount(s);
  RivalOptions saved = s->o;
  s->o.peak = 0;
  s->o.dwell = 1e9;
  s->o.rest = 1e9;
  int ticks = PREROLL * TICKS_PER_UNIT;
  int tail = 6 << MEAN_SHIFT;
  s->tracing = 0;
  for (int i = 0; i < ticks - tail; i++) sheet_tick(s);
  s->tracing = 1;
  sheet_settle_means(s);
  for (int i = 0; i < tail; i++) sheet_tick(s);
  s->o = saved;
  s->ticks = 0;
  s->events = 0;
  s->phase = TANGLE;
  s->clock = ticks;
  s->cycle = 0;
}

static void sheet_init(Sheet *s, uint32_t seed, const RivalOptions *o) {
  memset(s, 0, sizeof *s);
  s->seed = seed;
  s->o = *o;
  s->counts[0] = GRID_SIZE;
  s->phase = TANGLE;
  s->tracing = 1;
  sheet_compose(s);
  sheet_settle_means(s);
  s->exchange = sheet_exchange_now(s);
}

/* ───────────────────────────── the piece (artwork.ts) ──────────────────── */

typedef struct {
  const ArtCtx *ctx;
  Sheet *sheet;
  GLuint prog, field;
  uint8_t field_data[GRID_SIZE * 4];
  double carry, drift_angle;
  int stale;
  GLint u_field, u_grid, u_centre, u_span, u_turn, u_fine, u_paper, u_pigment, u_dark, u_pixel,
      u_level, u_veins, u_comb, u_frame;
} State;

static RivalOptions options_of(const Params *p) {
  double tempo = P_num(p, "tempo");
  RivalOptions o = {
      .selection = P_num(p, "selection"),
      .reproduction = P_num(p, "reproduction"),
      .exchange = P_num(p, "mobility"),
      .peak = P_num(p, "peak"),
      .dwell = P_num(p, "dwell") * tempo,
      .doubling = P_num(p, "swell") * tempo,
      .rest = P_num(p, "rest") * tempo,
      .drops = P_num(p, "drops"),
  };
  return o;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  Rng r;
  rng_init(&r, ctx->seed);
  s->drift_angle = rng_range(&r, 0, M_PI * 2);
  s->sheet = malloc(sizeof(Sheet));
  RivalOptions o = options_of(p);
  sheet_init(s->sheet, ctx->seed, &o);
  s->carry = 0;
  s->stale = 1;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_field, "uField"); U(u_grid, "uGrid"); U(u_centre, "uCentre"); U(u_span, "uSpan");
  U(u_turn, "uTurn"); U(u_fine, "uFine"); U(u_paper, "uPaper"); U(u_pigment, "uPigment[0]");
  U(u_dark, "uDark"); U(u_pixel, "uPixel"); U(u_level, "uLevel"); U(u_veins, "uVeins");
  U(u_comb, "uComb"); U(u_frame, "uFrame");
#undef U

  s->field = ss_texture(GRID_WIDTH, GRID_HEIGHT, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR,
                        GL_REPEAT, NULL);
  glBindTexture(GL_TEXTURE_2D, s->field);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  Sheet *sheet = s->sheet;
  double want = P_num(&s->ctx->params, "tempo") * f->dt * sheet_events_per_unit(sheet) + s->carry;
  double events = floor(want);
  if (events > EVENT_CAP) {
    events = EVENT_CAP;
    s->carry = 0;
  } else {
    s->carry = want - events;
  }
  if (events > 0) {
    sheet_advance(sheet, (long)events);
    s->stale = 1;
  }
}

static void upload(State *s) {
  const uint16_t *mean = s->sheet->mean;
  uint8_t *field = s->field_data;
  for (int i = 0, o = 0, m = 0; i < GRID_SIZE; i++, o += 4, m += 3) {
    field[o] = (uint8_t)(mean[m] >> 8);
    field[o + 1] = (uint8_t)(mean[m + 1] >> 8);
    field[o + 2] = (uint8_t)(mean[m + 2] >> 8);
    field[o + 3] = 255;
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->field);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_WIDTH, GRID_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, field);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->stale = 0;
}

static double fmodp(double x, double n) { return fmod(fmod(x, n) + n, n); }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->stale) upload(s);

  double aspect = (double)c->w / c->h;
  int turned = aspect < 1;
  double lng = fmax(aspect, 1 / aspect);
  double rows = fmin(GRID_HEIGHT / P_num(p, "scale"), GRID_WIDTH / lng);
  double span[2] = {rows * lng, rows};
  double seconds = f->time + f->alpha * f->dt;
  double distance = seconds * DRIFT_SPEED * P_num(p, "drift");
  double centre[2] = {fmodp(GRID_WIDTH / 2.0 + distance * cos(s->drift_angle), GRID_WIDTH),
                      fmodp(GRID_HEIGHT / 2.0 + distance * sin(s->drift_angle), GRID_HEIGHT)};
  double e = fmax(0.7, s->sheet->exchange);
  double level = fmin(2.6, 0.8 + 0.37 * log2(e / 0.7));
  const PigmentSet *set = get_pigments(P_str(p, "pigments"));
  float paper[3], pigments[9];
  ss_hex(set->paper, paper);
  for (int k = 0; k < 3; k++) ss_hex(set->pigments[k], pigments + k * 3);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->field);
  glUniform1i(s->u_field, 0);
  glUniform2f(s->u_grid, GRID_WIDTH, GRID_HEIGHT);
  glUniform2f(s->u_centre, (float)centre[0], (float)centre[1]);
  glUniform2f(s->u_span, (float)span[0], (float)span[1]);
  glUniform1i(s->u_turn, turned);
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  glUniform3fv(s->u_paper, 1, paper);
  glUniform3fv(s->u_pigment, 3, pigments);
  glUniform1f(s->u_dark, set->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_pixel, (float)(span[0] / (c->w > c->h ? c->w : c->h)));
  glUniform1f(s->u_level, (float)level);
  glUniform1f(s->u_veins, (float)P_num(p, "veins"));
  glUniform1f(s->u_comb, (float)P_num(p, "comb"));
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->field);
  free(s->sheet);
}

const ArtDesc ART = {
    .id = "045",
    .slug = "three-rivals",
    .title = "Three Rivals",
    .title_ko = "세 맞수",
    .statement =
        "Rock blunts scissors, scissors cut paper, paper wraps rock. Where three kinds hold each "
        "other in check this way — strains of bacteria, the three throat colours of a lizard, "
        "corals on a reef — none of them can win, because whoever gets ahead feeds the one that "
        "removes it. But this only holds if they stay near where they were born. Tobias "
        "Reichenbach, Mauro Mobilia and Erwin Frey showed in 2007 that there is a sharp limit: "
        "below a certain mobility the three coexist in spiral waves that chase one another without "
        "end, and above it the waves outgrow the world they live in and two of the three vanish. "
        "The piece is a sheet of marbled paper that is held below that limit, carried slowly across"
        " it, and mixed again by hand once a single colour is all that is left."
        ,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the shader reads ctx->w/h every frame; the lattice is size-independent */
    .destroy = destroy,
};
