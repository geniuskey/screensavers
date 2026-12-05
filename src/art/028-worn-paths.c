/*
 * 028 Worn Paths — port of gallery/src/artworks/028-worn-paths (v1.0.0).
 * Simple-ACO colony on a 512² torus, computed on the CPU in doubles exactly as
 * colony.ts does; the ground shader and the walker sparks are verbatim.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── colony constants ────────────────────────── */
#define DIRS 256
#define SPEED 1
#define SENSE_RANGE 5
#define NEAR_RANGE 2
static const int SENSE_OFFSETS[5] = {-32, -16, 0, 16, 32};
static const int TURN_OFFSETS[5] = {-16, -8, 0, 8, 16};
static const double ETA[5] = {0.25, 0.7, 1, 0.7, 0.25};
#define HEADING_JITTER 3
#define DEPOSIT_Q 100
#define DEPOSIT_MAX 4
#define MEMORY 1024
#define TAU_MAX 400
#define DIFFUSION 0.004
#define WEATHER_INTERVAL 4
#define NEST_RADIUS 7
#define FOOD_RADIUS 6
#define SCOUTS 8
#define MAX_FOODS 8
#define MAX_STONES 40
#define STONE_INTERVAL 16
#define WEAR_LIFE 1500
#define WEAR_INTERVAL 8
#define GIFT_SLOT (MAX_FOODS - 1)
#define ZONE_NEST 1
#define ZONE_FOOD 2

/* ───────────────────────────── artwork constants ───────────────────────── */
#define SIZE 512
#define GLOW (SIZE / 4)
#define HALO (GLOW / 4)
#define WARM_STEPS 200
#define VIEW_ROWS 256
#define ORBIT_RADIUS 14
#define ORBIT_PERIOD 420
#define LN2 0.6931471805599453

static const char *GROUND =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform sampler2D uTau;\n"
    "uniform sampler2D uWear;\n"
    "uniform sampler2D uGlow;\n"
    "uniform sampler2D uHalo;\n"
    "uniform sampler2D uOpen;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uSize;\n"
    "uniform float uTauMax;\n"
    "uniform vec2 uCentre;\n"
    "uniform vec2 uSpan;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uExposure;\n"
    "uniform float uFootfall;\n"
    "uniform float uFrame;\n"
    "uniform int uView;\n"
    "uniform int uFine;\n"
    "uniform vec2 uNest;\n"
    "uniform vec3 uFood[8];\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "// One channel through a cubic B-spline: sixteen exact reads on the torus.\n"
    "float cubic(sampler2D tex, vec2 p, float cells) {\n"
    "  int n = textureSize(tex, 0).x;\n"
    "  vec2 q = p * (float(n) / cells) - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 f = q - i;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  w[2] = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  ivec2 base = ivec2(i) - 1;\n"
    "  float sum = 0.0;\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      ivec2 t = (base + ivec2(a, b)) & (n - 1);\n"
    "      sum += w[a].x * w[b].y * texelFetch(tex, t, 0).r;\n"
    "    }\n"
    "  }\n"
    "  return sum;\n"
    "}\n"
    "\n"
    "float bilinear(sampler2D tex, vec2 p, float cells) {\n"
    "  int n = textureSize(tex, 0).x;\n"
    "  vec2 q = p * (float(n) / cells) - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 f = q - i;\n"
    "  ivec2 t = ivec2(i);\n"
    "  int m = n - 1;\n"
    "  float a = texelFetch(tex, t & m, 0).r;\n"
    "  float b = texelFetch(tex, (t + ivec2(1, 0)) & m, 0).r;\n"
    "  float c = texelFetch(tex, (t + ivec2(0, 1)) & m, 0).r;\n"
    "  float d = texelFetch(tex, (t + ivec2(1, 1)) & m, 0).r;\n"
    "  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
    "}\n"
    "\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "vec2 wrapDelta(vec2 d) {\n"
    "  return mod(d + 0.5 * uSize, uSize) - 0.5 * uSize;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = uCentre + (vUv - 0.5) * uSpan;\n"
    "\n"
    "  float tau;\n"
    "  float wear;\n"
    "  if (uFine > 0) {\n"
    "    tau = cubic(uTau, p, uSize);\n"
    "    wear = cubic(uWear, p, uSize);\n"
    "  } else {\n"
    "    tau = bilinear(uTau, p, uSize);\n"
    "    wear = bilinear(uWear, p, uSize);\n"
    "  }\n"
    "  float glow = cubic(uGlow, p, uSize);\n"
    "  float halo = cubic(uHalo, p, uSize);\n"
    "  float openSoft = textureLod(uOpen, p / uSize, 1.0).r;\n"
    "  float openWide = textureLod(uOpen, p / uSize, 2.5).r;\n"
    "\n"
    "  // Both fields span four decades; the eye gets their logarithm.\n"
    "  float t = min(1.0, log2(1.0 + max(tau, 0.0) * 1.6) / log2(1.0 + uTauMax * 1.6));\n"
    "  float g = min(1.0, log2(1.0 + max(glow, 0.0) * 1.6) / log2(1.0 + uTauMax * 1.6));\n"
    "  float hl = min(1.0, log2(1.0 + max(halo, 0.0) * 6.0) / log2(1.0 + uTauMax * 1.6));\n"
    "  float w = clamp(log2(1.0 + max(wear, 0.0) * 0.5) / 12.0, 0.0, 1.0);\n"
    "  if (uView == 1) w = 0.0;\n"
    "  if (uView == 2) { t = 0.0; g = 0.0; hl = 0.0; }\n"
    "\n"
    "  // The nest and the food are part of the ground: a hollow, and kernels of light.\n"
    "  float nest = length(wrapDelta(p - uNest));\n"
    "  float seeds = 0.0;\n"
    "  for (int k = 0; k < 8; k++) {\n"
    "    float d = length(wrapDelta(p - uFood[k].xy));\n"
    "    float r = 1.0 + 2.6 * sqrt(uFood[k].z);\n"
    "    seeds += step(0.001, uFood[k].z) * (exp(-d * d / (r * r)) + 0.12 * exp(-d * d / (r * r * 9.0)));\n"
    "  }\n"
    "\n"
    "  vec3 c = uBackground;\n"
    "  if (uDark > 0.5) {\n"
    "    // Footfall: every way ever tried, in the colours of a fire going out.\n"
    "    float haze = w * (0.5 + 2.0 * w) * (uView == 2 ? 1.0 : 0.62 * uFootfall);\n"
    "    c += ramp(0.06 + 0.5 * w) * haze * 0.27;\n"
    "    // Pheromone: cold and violet where it is drying out, white-hot where it is laid over and over.\n"
    "    float hot = smoothstep(0.42, 0.9, t);\n"
    "    c += ramp(0.62 * t) * 0.45 * t * t;\n"
    "    c += ramp(0.2 + 0.62 * t) * 1.6 * hot * hot;\n"
    "    c += ramp(0.3 + 0.35 * g) * g * g * 0.35;\n"
    "    c += ramp(0.22 + 0.2 * hl) * hl * hl * 0.22;\n"
    "    c += ramp(0.86) * seeds * 0.9;\n"
    "    c *= 1.0 - 0.82 * exp(-nest * nest / 9.0);\n"
    "    c += ramp(0.7) * 0.5 * exp(-(nest - 4.6) * (nest - 4.6) / 1.6);\n"
    "    // Stones: the ground closed. Dark, and lit at the rim by whatever burns nearby.\n"
    "    float rim = smoothstep(0.0, 0.5, openWide);\n"
    "    vec3 stone = uBackground * 0.5 + ramp(0.25 + 0.3 * hl) * hl * rim * rim * 0.5 + ramp(0.1) * 0.03 * rim;\n"
    "    c = mix(stone, c, smoothstep(0.42, 0.58, openSoft));\n"
    "    c *= uExposure;\n"
    "    // Compress the brightness, keep the hue; only the very hottest goes to white.\n"
    "    float peak = max(max(c.r, c.g), c.b);\n"
    "    c *= (1.0 - exp(-1.25 * peak)) / max(peak, 1e-4);\n"
    "    c = mix(c, vec3(1.0, 0.97, 0.9), 0.55 * smoothstep(1.3, 3.2, peak));\n"
    "  } else {\n"
    "    // Paper: the same quantities as ink laid over.\n"
    "    float e = min(1.0, uExposure);\n"
    "    float haze = w * w * uFootfall;\n"
    "    if (uView == 2) haze = w * (0.4 + 0.6 * w) * 1.6;\n"
    "    c = mix(c, ramp(0.1 + 0.3 * w), min(0.5, haze * 0.45) * e);\n"
    "    float heat = t * t * (3.0 - 2.0 * t);\n"
    "    c = mix(c, ramp(0.25 + 0.75 * t), min(1.0, 0.1 * t + 1.1 * heat) * e);\n"
    "    c = mix(c, ramp(0.5), min(0.5, g * g * 0.35) * e);\n"
    "    c = mix(c, ramp(1.0), min(1.0, seeds * 0.9) * e);\n"
    "    c = mix(c, uBackground, 0.9 * exp(-nest * nest / 9.0));\n"
    "    c = mix(c, ramp(1.0), 0.6 * exp(-(nest - 4.6) * (nest - 4.6) / 1.6) * e);\n"
    "    vec3 stone = mix(uBackground, ramp(0.0), 0.1) * (0.97 + 0.03 * openWide);\n"
    "    c = mix(stone, c, smoothstep(0.42, 0.58, openSoft));\n"
    "  }\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.25, 1.0, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.08, 0.34, uDark) * vignette;\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";
static const char *WALKER_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec3 aWalker;\n"
    "uniform float uSize;\n"
    "uniform vec2 uCentre;\n"
    "uniform vec2 uSpan;\n"
    "uniform float uPoint;\n"
    "out float vLaden;\n"
    "void main() {\n"
    "  vec2 d = mod(aWalker.xy - uCentre + 0.5 * uSize, uSize) - 0.5 * uSize;\n"
    "  gl_Position = vec4(d / (0.5 * uSpan), 0.0, 1.0);\n"
    "  gl_PointSize = uPoint * (1.0 + 0.35 * aWalker.z);\n"
    "  vLaden = aWalker.z;\n"
    "}\n";
static const char *WALKER_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec3 uSearching;\n"
    "uniform vec3 uCarrying;\n"
    "uniform float uAlpha;\n"
    "uniform float uDark;\n"
    "in float vLaden;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 q = gl_PointCoord - 0.5;\n"
    "  float a = smoothstep(0.25, 0.0, dot(q, q)) * uAlpha * mix(0.22, 1.0, vLaden);\n"
    "  vec3 c = mix(uSearching, uCarrying, vLaden);\n"
    "  // Light is added on a dark ground; on paper ink is multiplied in.\n"
    "  o = uDark > 0.5 ? vec4(c * a, 1.0) : vec4(mix(vec3(1.0), c, a), 1.0);\n"
    "}\n";

#define STATEMENT \
    "A path across a lawn is not drawn by anyone. It is what is left when many people, each " \
    "deciding only the next step, have decided slightly more often to put a foot where a foot " \
    "has been. Ants do this with scent, and what they make is better than a habit: because a " \
    "short way is walked more often in the same time, it is marked more strongly, and the " \
    "colony ends up on it without any ant having compared two ways. In 1991 Marco Dorigo " \
    "turned that observation into an algorithm, and it has been routing lorries and data " \
    "packets since. This piece gives the algorithm back to the ground it came from. The " \
    "walkers are almost invisible. What is seen is the memory they share: roads at white heat, " \
    "roads cooling because their food ran out, and under them the faint fan of everything that " \
    "was tried and led nowhere."

static const ParamDef PARAMS[] = {
    {"walkers", P_NUM, 24000},   {"alpha", P_NUM, 3},
    {"stray", P_NUM, 0.3},       {"halflife", P_NUM, 10},
    {"sources", P_NUM, 6},       {"abundance", P_NUM, 6000},
    {"stones", P_NUM, 36},       {"drift", P_NUM, 1},
    {"tempo", P_NUM, 1},         {"reading", P_STR, 0, "ground"},
    {"palette", P_STR, 0, "ember"}, {"footfall", P_NUM, 1},
    {"visible", P_NUM, 0.3},     {"exposure", P_NUM, 1},
};

static const RefDef REFS[] = {
    {281828, ""},
    {42, "stones=0 alpha=4 stray=0.2 sources=7 palette=rose"},
    {281828, "palette=ink alpha=2"},
    {281828, "reading=footfall palette=gilt alpha=1.5 stray=0.5"},
    {281828, "halflife=30 palette=glacier exposure=0.8"},
    {1618, "stones=40 drift=4 palette=aurora"},
};

/* ─────────────────────────────── exact helpers ──────────────────────────── */
static uint32_t mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static uint32_t hash3(uint32_t a, uint32_t b, uint32_t c) {
  return mix32(mix32(mix32(a ^ 0x9e3779b9u) ^ (b * 0x27d4eb2fu)) ^ (c * 0x165667b1u));
}

static double DIR_X[DIRS], DIR_Y[DIRS];
static int dirs_ready = 0;

static void sin_cos_small(double x, double *s_out, double *c_out) {
  double x2 = x * x, s = x, c = 1, ts = x, tc = 1;
  for (int n = 1; n <= 9; n++) {
    tc = (-tc * x2) / ((2.0 * n - 1) * (2.0 * n));
    ts = (-ts * x2) / ((2.0 * n) * (2.0 * n + 1));
    c += tc;
    s += ts;
  }
  *s_out = s;
  *c_out = c;
}

static void set_dir(int k, double x, double y) { DIR_X[k & 255] = x; DIR_Y[k & 255] = y; }

static void build_dirs(void) {
  if (dirs_ready) return;
  for (int i = 0; i <= 32; i++) {
    double s, c;
    if (i == 32) { s = 0.7071067811865476; c = 0.7071067811865476; }
    else sin_cos_small((6.283185307179586 * i) / DIRS, &s, &c);
    set_dir(i, c, s);
    set_dir(64 - i, s, c);
    set_dir(64 + i, -s, c);
    set_dir(128 - i, -c, s);
    set_dir(128 + i, -c, -s);
    set_dir(192 - i, -s, -c);
    set_dir(192 + i, s, -c);
    set_dir(256 - i, c, -s);
  }
  dirs_ready = 1;
}

static double sin_turns(double turns) {
  double f = (turns - floor(turns)) * DIRS;
  int i = (int)floor(f);
  double t = f - i;
  return DIR_Y[i & 255] + (DIR_Y[(i + 1) & 255] - DIR_Y[i & 255]) * t;
}

static double js_round(double x) { return floor(x + 0.5); }

/* ──────────────────────────────── colony ────────────────────────────────── */
typedef struct {
  double x, y, amount, capacity, born;
  uint32_t generation;
  int active;
} Food;

typedef struct {
  double ax, ay, rx, ry, px, py;
  double discs[9];
} Stone;

typedef struct {
  double alpha, evaporation, stray, sources, abundance, drift;
} ColonyOptions;

typedef struct {
  int count;
  uint32_t seed;
  float *tau, *scratch, *wear;
  uint8_t *open, *zone;
  double *x, *y;
  uint8_t *heading, *laden;
  uint16_t *length;
  uint8_t *path;
  uint16_t *stamina;
  double *weight;
  uint8_t *outward;
  int32_t *chain, *stamp_serial;
  uint16_t *stamp_index;
  int32_t serial;
  uint32_t *lives;
  double nest_x, nest_y;
  Food foods[MAX_FOODS];
  Stone stones[MAX_STONES];
  int nstones;
  double stone_phase[MAX_STONES * 2];
  ColonyOptions options;
  int twice_alpha;
  double keep;
  long step;
  long delivered, replaced, carrying;
} Colony;

#define MASK (SIZE - 1)
#define SHIFT 9

static int cell(double x, double y) {
  return (((int)floor(y) & MASK) << SHIFT) | ((int)floor(x) & MASK);
}

static double wrap_delta(double d) {
  const double h = SIZE / 2;
  return d > h ? d - SIZE : d < -h ? d + SIZE : d;
}

static void configure(Colony *c, const ColonyOptions *o) {
  c->options = *o;
  int ta = (int)js_round(o->alpha * 2);
  c->twice_alpha = ta < 0 ? 0 : ta > 12 ? 12 : ta;
  double e = o->evaporation;
  if (!(e > 0)) e = 0;
  if (e > 0.5) e = 0.5;
  c->keep = 1 - e;
}

static double unit_h(const Colony *c, uint32_t k, uint32_t salt) {
  return hash3(c->seed ^ 0x51ed270bu, k, salt) / 4294967296.0;
}

static void make_stones(Colony *c, int count) {
  const double n = SIZE;
  int made = 0;
  for (int attempt = 0; attempt < count * 40 && made < count; attempt++) {
    double big = unit_h(c, attempt, 0);
    double r = n * (0.016 + 0.034 * big * big);
    double rx = n * 0.05 * unit_h(c, attempt, 3);
    double ry = n * 0.05 * unit_h(c, attempt, 4);
    double ax = unit_h(c, attempt, 1) * n;
    double ay = unit_h(c, attempt, 2) * n;
    double dx = wrap_delta(ax - c->nest_x);
    double dy = wrap_delta(ay - c->nest_y);
    double reach = r * 2.2 + (rx > ry ? rx : ry) + NEST_RADIUS + 8;
    if (dx * dx + dy * dy < reach * reach) continue;
    Stone *s = &c->stones[c->nstones++];
    for (int d = 0; d < 3; d++) {
      int a = (int)floor(unit_h(c, attempt, 10 + d) * DIRS) & 255;
      double off = d == 0 ? 0 : r * (0.5 + 0.7 * unit_h(c, attempt, 20 + d));
      s->discs[d * 3] = off * DIR_X[a];
      s->discs[d * 3 + 1] = off * DIR_Y[a];
      s->discs[d * 3 + 2] = r * (d == 0 ? 1 : 0.55 + 0.4 * unit_h(c, attempt, 30 + d));
    }
    s->ax = ax;
    s->ay = ay;
    s->rx = rx;
    s->ry = ry;
    s->px = 9000 + 14000 * unit_h(c, attempt, 5);
    s->py = 9000 + 14000 * unit_h(c, attempt, 6);
    c->stone_phase[made * 2] = unit_h(c, attempt, 7);
    c->stone_phase[made * 2 + 1] = unit_h(c, attempt, 8);
    made++;
  }
}

static void draw_stones(Colony *c) {
  uint8_t *open = c->open;
  memset(open, 1, SIZE * SIZE);
  for (int s = 0; s < c->nstones; s++) {
    const Stone *st = &c->stones[s];
    double cx = st->ax + st->rx * sin_turns(c->stone_phase[s * 2]);
    double cy = st->ay + st->ry * sin_turns(c->stone_phase[s * 2 + 1]);
    for (int d = 0; d < 9; d += 3) {
      double x0 = cx + st->discs[d], y0 = cy + st->discs[d + 1], r = st->discs[d + 2];
      double r2 = r * r;
      int top = (int)floor(y0 - r), bottom = (int)ceil(y0 + r);
      int left = (int)floor(x0 - r), right = (int)ceil(x0 + r);
      for (int yy = top; yy <= bottom; yy++) {
        double ddy = yy + 0.5 - y0;
        int row = (yy & MASK) * SIZE;
        for (int xx = left; xx <= right; xx++) {
          double ddx = xx + 0.5 - x0;
          if (ddx * ddx + ddy * ddy <= r2) open[row + (xx & MASK)] = 0;
        }
      }
    }
  }
  float *tau = c->tau;
  for (int i = 0; i < SIZE * SIZE; i++)
    if (!open[i]) tau[i] = 0;
}

static void move_stones(Colony *c) {
  double drift = c->options.drift;
  if (!(drift > 0) || c->nstones == 0) return;
  for (int s = 0; s < c->nstones; s++) {
    const Stone *st = &c->stones[s];
    double a = c->stone_phase[s * 2] + (drift * STONE_INTERVAL) / st->px;
    double b = c->stone_phase[s * 2 + 1] + (drift * STONE_INTERVAL) / st->py;
    if (a >= 1) a -= 1;
    if (b >= 1) b -= 1;
    c->stone_phase[s * 2] = a;
    c->stone_phase[s * 2 + 1] = b;
  }
  draw_stones(c);
}

static void stamp(Colony *c, double x0, double y0, double r, uint8_t value) {
  for (int yy = (int)floor(y0 - r); yy <= (int)ceil(y0 + r); yy++) {
    double dy = yy + 0.5 - y0;
    for (int xx = (int)floor(x0 - r); xx <= (int)ceil(x0 + r); xx++) {
      double dx = xx + 0.5 - x0;
      if (dx * dx + dy * dy <= r * r) c->zone[(yy & MASK) * SIZE + (xx & MASK)] = value;
    }
  }
}

static void draw_zones(Colony *c) {
  memset(c->zone, 0, SIZE * SIZE);
  for (int k = 0; k < MAX_FOODS; k++) {
    const Food *f = &c->foods[k];
    if (f->active) stamp(c, f->x, f->y, FOOD_RADIUS, (uint8_t)(ZONE_FOOD + k));
  }
  stamp(c, c->nest_x, c->nest_y, NEST_RADIUS, ZONE_NEST);
}

static int clear_at(const Colony *c, double x, double y, double r) {
  for (int a = 0; a < DIRS; a += 32)
    if (!c->open[cell(x + r * DIR_X[a], y + r * DIR_Y[a])]) return 0;
  return c->open[cell(x, y)] == 1;
}

static void tend_foods(Colony *c) {
  const double n = SIZE;
  long wanted = (long)js_round(c->options.sources);
  if (wanted < 1) wanted = 1;
  if (wanted > GIFT_SLOT) wanted = GIFT_SLOT;
  int changed = 0;
  for (int slot = 0; slot < MAX_FOODS; slot++) {
    Food *f = &c->foods[slot];
    int gift = slot == GIFT_SLOT;
    if (f->active) {
      int too_old = c->step - f->born > f->capacity * 4 + 6000;
      if (f->amount <= 0 || too_old || (slot >= wanted && !gift) || !clear_at(c, f->x, f->y, 2)) {
        f->active = 0;
        f->amount = 0;
        f->born = (double)c->step + 240 + (hash3(c->seed ^ 0x2f0b4a13u, slot, f->generation) % 900);
        changed = 1;
      }
      continue;
    }
    if (gift || slot >= wanted || c->step < f->born) continue;
    int best = -1;
    double best_wear = INFINITY, best_x = 0, best_y = 0;
    uint32_t best_hash = 0;
    for (int attempt = 0; attempt < 24; attempt++) {
      uint32_t h = hash3(c->seed ^ 0x7a3c91e5u, (uint32_t)slot * 4099u + f->generation, attempt);
      int a = h & 255;
      double u = ((h >> 8) & 0xffff) / 65536.0;
      double lo = 0.14 * n, hi = 0.43 * n;
      double r = sqrt(lo * lo + (hi * hi - lo * lo) * u);
      double fx = c->nest_x + r * DIR_X[a];
      double fy = c->nest_y + r * DIR_Y[a];
      if (!clear_at(c, fx, fy, FOOD_RADIUS + 5)) continue;
      int crowded = 0;
      for (int o = 0; o < MAX_FOODS; o++) {
        const Food *other = &c->foods[o];
        if (!other->active) continue;
        double dx = wrap_delta(fx - other->x), dy = wrap_delta(fy - other->y);
        if (dx * dx + dy * dy < 0.012 * n * n) crowded = 1;
      }
      if (crowded) continue;
      double trodden = c->wear[cell(fx, fy)];
      for (int d = 0; d < DIRS; d += 32) trodden += c->wear[cell(fx + 5 * DIR_X[d], fy + 5 * DIR_Y[d])];
      if (trodden < best_wear) {
        best = attempt;
        best_wear = trodden;
        best_x = fx;
        best_y = fy;
        best_hash = h;
      }
    }
    if (best >= 0) {
      double size = 0.6 + 0.8 * (((best_hash >> 24) & 255) / 255.0);
      f->x = fmod(fmod(best_x, n) + n, n);
      f->y = fmod(fmod(best_y, n) + n, n);
      f->capacity = js_round(c->options.abundance * size);
      if (f->capacity < 1) f->capacity = 1;
      double used = c->step == 0 ? ((hash3(c->seed, slot, 77) & 255) / 255.0) * 0.5 : 0;
      f->amount = js_round(f->capacity * (1 - used));
      if (f->amount < 1) f->amount = 1;
      f->born = (double)c->step;
      f->generation++;
      f->active = 1;
      changed = 1;
    }
  }
  if (changed) draw_zones(c);
}

static void place(Colony *c, int i, int opening) {
  uint32_t h = hash3(c->seed ^ 0x3c6ef372u, (uint32_t)i, c->lives[i]);
  int a = h & 255;
  double u = ((h >> 8) & 0xfff) / 4096.0;
  size_t base = (size_t)i * MEMORY;
  double px = c->nest_x + NEST_RADIUS * 0.8 * u * DIR_X[a];
  double py = c->nest_y + NEST_RADIUS * 0.8 * u * DIR_Y[a];
  int steps = 0;
  int heading = (h >> 20) & 255;
  if (opening) {
    double reach = SIZE * 0.22 < 130 ? SIZE * 0.22 : 130;
    int want = (int)js_round(reach * u * u);
    px = c->nest_x;
    py = c->nest_y;
    while (steps < want) {
      double nx = px + SPEED * DIR_X[a], ny = py + SPEED * DIR_Y[a];
      if (!c->open[cell(nx, ny)]) break;
      px = nx;
      py = ny;
      c->path[base + steps] = (uint8_t)a;
      steps++;
    }
    heading = (a + (int)((h >> 20) & 31) - 16) & 255;
  }
  c->x[i] = px;
  c->y[i] = py;
  c->heading[i] = (uint8_t)heading;
  c->laden[i] = 0;
  c->length[i] = (uint16_t)steps;
  c->stamina[i] = (uint16_t)(MEMORY / 2 + ((h >> 12) % (MEMORY / 2)));
}

static int erase_loops(Colony *c, int i, double px, double py, int steps) {
  const double n = SIZE;
  size_t base = (size_t)i * MEMORY;
  uint8_t *path = c->path;
  int32_t *cells = c->chain, *serial_of = c->stamp_serial;
  uint16_t *index_of = c->stamp_index;
  if (++c->serial > 0x3fffffff) {
    memset(serial_of, 0, sizeof(int32_t) * SIZE * SIZE);
    c->serial = 1;
  }
  int32_t serial = c->serial;
  int m = 0;
  int32_t cc = (((int)py) << SHIFT) | (int)px;
  cells[m] = cc;
  serial_of[cc] = serial;
  index_of[cc] = (uint16_t)m;
  m++;
  for (int k = steps - 1; k >= 0; k--) {
    int h = path[base + k];
    px -= SPEED * DIR_X[h];
    py -= SPEED * DIR_Y[h];
    if (px < 0) px += n;
    else if (px >= n) px -= n;
    if (py < 0) py += n;
    else if (py >= n) py -= n;
    cc = (((int)py) << SHIFT) | (int)px;
    if (cc == cells[m - 1]) continue;
    if (serial_of[cc] == serial) {
      int j = index_of[cc];
      if (j < m && cells[j] == cc) {
        m = j + 1;
        continue;
      }
    }
    cells[m] = cc;
    serial_of[cc] = serial;
    index_of[cc] = (uint16_t)m;
    m++;
  }
  int moves = m - 1;
  for (int t = 1; t < m; t++) {
    int a = cells[t - 1], b = cells[t];
    int dx = (b & MASK) - (a & MASK);
    int dy = (b >> SHIFT) - (a >> SHIFT);
    if (dx > 1) dx -= SIZE;
    else if (dx < -1) dx += SIZE;
    if (dy > 1) dy -= SIZE;
    else if (dy < -1) dy += SIZE;
    path[base + moves - t] = (uint8_t)((dy + 1) * 3 + (dx + 1));
  }
  return moves;
}

static void walk(Colony *c) {
  const double n = SIZE;
  double *x = c->x, *y = c->y;
  uint8_t *heading = c->heading, *laden = c->laden, *path = c->path, *outward = c->outward;
  uint16_t *length = c->length, *stamina = c->stamina;
  double *weight = c->weight;
  const uint8_t *open = c->open, *zone = c->zone;
  float *tau = c->tau, *wear = c->wear;
  double tau0 = c->options.stray;
  int whole = c->twice_alpha >> 1, half = c->twice_alpha & 1;
  uint32_t key = hash3(c->seed, (uint32_t)c->step, 0x5bd1e995u);
  double w[5];
  long carrying = 0;

  for (int i = 0; i < c->count; i++) {
    double px = x[i], py = y[i];
    int idx = (((int)py) << SHIFT) | (int)px;
    if (!open[idx]) {
      c->lives[i]++;
      c->replaced++;
      place(c, i, 0);
      continue;
    }
    size_t base = (size_t)i * MEMORY;

    if (laden[i]) {
      int left = length[i] - 1;
      int code = path[base + left];
      int cx = ((int)px + (code % 3) - 1) & MASK;
      int cy = ((int)py + (code / 3) - 1) & MASK;
      idx = (cy << SHIFT) | cx;
      if (!open[idx]) {
        c->lives[i]++;
        c->replaced++;
        place(c, i, 0);
        continue;
      }
      x[i] = cx + 0.5;
      y[i] = cy + 0.5;
      length[i] = (uint16_t)left;
      tau[idx] = (float)(tau[idx] + weight[i]);
      wear[idx] = (float)(wear[idx] + 1.0);
      if (left == 0) {
        c->delivered++;
        laden[i] = 0;
        heading[i] = outward[i];
      } else {
        carrying++;
      }
      continue;
    }

    uint32_t r = mix32(key ^ ((uint32_t)(i + 1) * 0x9e3779b1u));
    int h = heading[i];
    int scout = i % SCOUTS == 0;
    double total = 0;
    for (int k = 0; k < 5; k++) {
      int d = (h + SENSE_OFFSETS[k]) & 255;
      double dx = DIR_X[d], dy = DIR_Y[d];
      int c_near = ((((int)(py + NEAR_RANGE * dy + n)) & MASK) << SHIFT) | (((int)(px + NEAR_RANGE * dx + n)) & MASK);
      int c_far = ((((int)(py + SENSE_RANGE * dy + n)) & MASK) << SHIFT) | (((int)(px + SENSE_RANGE * dx + n)) & MASK);
      double wk = 0;
      if (open[c_near] && open[c_far]) {
        if (scout) wk = ETA[k];
        else {
          double t = tau0 + (double)tau[c_far];
          double p = half ? sqrt(t) : 1;
          for (int mm = whole; mm > 0; mm--) p *= t;
          wk = p * ETA[k];
        }
      }
      w[k] = wk;
      total += wk;
    }

    int steps = length[i];
    if (total > 0) {
      double u = ((r >> 8) / 16777216.0) * total;
      int k = 0;
      double acc = w[0];
      while (k < 4 && u >= acc) {
        k++;
        acc += w[k];
      }
      int jitter = ((int)((r & 255) * (2 * HEADING_JITTER + 1)) >> 8) - HEADING_JITTER;
      h = (h + TURN_OFFSETS[k] + jitter) & 255;
      double nx = px + SPEED * DIR_X[h], ny = py + SPEED * DIR_Y[h];
      if (nx < 0) nx += n;
      else if (nx >= n) nx -= n;
      if (ny < 0) ny += n;
      else if (ny >= n) ny -= n;
      int next = (((int)ny) << SHIFT) | (int)nx;
      if (open[next]) {
        px = nx;
        py = ny;
        idx = next;
        if (steps == 0) outward[i] = (uint8_t)h;
        path[base + steps] = (uint8_t)h;
        steps++;
      } else {
        h = (h + ((r & 0x100) ? 64 : 192)) & 255;
      }
    } else {
      h = (h + 96 + (int)((r >> 8) & 63)) & 255;
    }

    int z = zone[idx];
    if (z == ZONE_NEST) {
      steps = 0;
    } else if (z >= ZONE_FOOD && steps > 0) {
      Food *source = &c->foods[z - ZONE_FOOD];
      if (source->amount > 0) {
        source->amount--;
        laden[i] = 1;
        carrying++;
        steps = erase_loops(c, i, px, py, steps);
        double q = (double)DEPOSIT_Q / steps;
        weight[i] = q > DEPOSIT_MAX ? DEPOSIT_MAX : q;
        px = (int)px + 0.5;
        py = (int)py + 0.5;
      }
    }
    if (steps >= stamina[i] && !laden[i]) {
      c->lives[i]++;
      c->replaced++;
      place(c, i, 0);
      continue;
    }
    x[i] = px;
    y[i] = py;
    heading[i] = (uint8_t)h;
    length[i] = (uint16_t)steps;
    wear[idx] = (float)(wear[idx] + 1.0);
  }
  c->carrying = carrying;
}

static void weather(Colony *c) {
  float *field = c->tau, *out = c->scratch;
  const uint8_t *open = c->open;
  double keep = 1;
  for (int k = 0; k < WEATHER_INTERVAL; k++) keep *= c->keep;
  const double d = DIFFUSION * WEATHER_INTERVAL;
  for (int yy = 0; yy < SIZE; yy++) {
    int row = yy * SIZE, up = ((yy - 1) & MASK) * SIZE, down = ((yy + 1) & MASK) * SIZE;
    for (int xx = 0; xx < SIZE; xx++) {
      int i = row + xx;
      if (!open[i]) {
        out[i] = 0;
        continue;
      }
      double cv = field[i];
      int l = row + ((xx - 1) & MASK), rr = row + ((xx + 1) & MASK), u = up + xx, dn = down + xx;
      double flow = open[l] * (field[l] - cv) + open[rr] * (field[rr] - cv) + open[u] * (field[u] - cv) +
                    open[dn] * (field[dn] - cv);
      double v = (cv + d * flow) * keep;
      out[i] = (float)(v > TAU_MAX ? TAU_MAX : v);
    }
  }
  c->scratch = field;
  c->tau = out;
}

static void advance(Colony *c) {
  if (c->step % STONE_INTERVAL == 0) {
    move_stones(c);
    tend_foods(c);
  }
  walk(c);
  if (c->step % WEATHER_INTERVAL == WEATHER_INTERVAL - 1) weather(c);
  if (c->step % WEAR_INTERVAL == 0) {
    float *wear = c->wear;
    const uint8_t *open = c->open;
    const double k = 1 - (double)WEAR_INTERVAL / WEAR_LIFE;
    for (int i = 0; i < SIZE * SIZE; i++) wear[i] = open[i] ? (float)(wear[i] * k) : 0.0f;
  }
  c->step++;
}

static void colony_free(Colony *c) {
  free(c->tau); free(c->scratch); free(c->wear); free(c->open); free(c->zone);
  free(c->x); free(c->y); free(c->heading); free(c->laden); free(c->length); free(c->path);
  free(c->stamina); free(c->weight); free(c->outward); free(c->chain); free(c->stamp_serial);
  free(c->stamp_index); free(c->lives);
  memset(c, 0, sizeof *c);
}

static void colony_init(Colony *c, uint32_t seed, const ColonyOptions *o, int ants, int stones) {
  build_dirs();
  memset(c, 0, sizeof *c);
  const size_t nn = (size_t)SIZE * SIZE;
  c->count = ants;
  c->seed = seed;
  c->tau = calloc(nn, sizeof(float));
  c->scratch = calloc(nn, sizeof(float));
  c->wear = calloc(nn, sizeof(float));
  c->open = malloc(nn);
  memset(c->open, 1, nn);
  c->zone = calloc(nn, 1);
  c->x = calloc(ants, sizeof(double));
  c->y = calloc(ants, sizeof(double));
  c->heading = calloc(ants, 1);
  c->laden = calloc(ants, 1);
  c->length = calloc(ants, sizeof(uint16_t));
  c->path = calloc((size_t)ants * MEMORY, 1);
  c->stamina = calloc(ants, sizeof(uint16_t));
  c->weight = calloc(ants, sizeof(double));
  c->outward = calloc(ants, 1);
  c->chain = calloc(MEMORY + 1, sizeof(int32_t));
  c->stamp_serial = calloc(nn, sizeof(int32_t));
  c->stamp_index = calloc(nn, sizeof(uint16_t));
  c->lives = calloc(ants, sizeof(uint32_t));
  c->nest_x = SIZE / 2;
  c->nest_y = SIZE / 2;
  configure(c, o);
  int ns = (int)js_round(stones);
  make_stones(c, ns < 0 ? 0 : ns > MAX_STONES ? MAX_STONES : ns);
  draw_stones(c);
  for (int slot = 0; slot < MAX_FOODS; slot++) {
    Food *f = &c->foods[slot];
    f->capacity = 1;
  }
  tend_foods(c);
  draw_zones(c);
  for (int i = 0; i < c->count; i++) place(c, i, 1);
}

/* ──────────────────────────────── artwork ───────────────────────────────── */
typedef struct {
  const ArtCtx *ctx;
  Colony colony;
  GLuint ground, walkers;
  GLuint tau_tex, wear_tex, glow_tex, halo_tex, open_tex, lut;
  GLuint walker_vao, walker_vbo;
  float *walker_data;
  float glow_data[GLOW * GLOW];
  float halo_data[HALO * HALO];
  float food_data[MAX_FOODS * 3];
  uint8_t *open_bytes;
  long owed;
  int stale;
  double orbit_phase;
  float background[3], searching[3], carrying[3];
  int dark, view;
} State;

static ColonyOptions options_of(const Params *p) {
  ColonyOptions o;
  o.alpha = P_num(p, "alpha");
  o.evaporation = LN2 / (P_num(p, "halflife") * 60);
  o.stray = P_num(p, "stray");
  o.sources = P_num(p, "sources");
  o.abundance = P_num(p, "abundance");
  o.drift = P_num(p, "drift");
  return o;
}

static GLuint field_tex(int size) {
  return ss_texture(size, size, GL_R32F, GL_RED, GL_FLOAT, GL_NEAREST, GL_REPEAT, NULL);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->ground = ss_program(SS_FULLSCREEN_VERTEX, GROUND);
  s->walkers = ss_program(WALKER_VERTEX, WALKER_FRAGMENT);
  s->tau_tex = field_tex(SIZE);
  s->wear_tex = field_tex(SIZE);
  s->glow_tex = field_tex(GLOW);
  s->halo_tex = field_tex(HALO);
  s->open_tex = ss_texture(SIZE, SIZE, GL_R8, GL_RED, GL_UNSIGNED_BYTE, GL_LINEAR, GL_REPEAT, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);

  const Palette *pal = ss_palette(P_str(p, "palette"));
  uint8_t lut[256 * 4];
  ss_ramp_texture(pal->stops, pal->nstops, 256, lut);
  s->lut = ss_texture(256, 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, lut);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  int si = (int)js_round((pal->dark ? 0.3 : 0.45) * 255) * 4;
  int ci = (int)js_round((pal->dark ? 0.85 : 1.0) * 255) * 4;
  for (int k = 0; k < 3; k++) {
    s->searching[k] = lut[si + k] / 255.0f;
    s->carrying[k] = lut[ci + k] / 255.0f;
  }
  s->view = P_is(p, "reading", "scent") ? 1 : P_is(p, "reading", "footfall") ? 2 : 0;

  int ants = (int)js_round(P_num(p, "walkers"));
  if (ants < 1) ants = 1;
  ColonyOptions o = options_of(p);
  colony_init(&s->colony, ctx->seed, &o, ants, (int)js_round(P_num(p, "stones")));
  for (int i = 0; i < WARM_STEPS; i++) advance(&s->colony);
  s->orbit_phase = (ctx->seed % 1024) / 1024.0;
  s->owed = 0;
  s->stale = 1;

  s->walker_data = calloc((size_t)ants * 3, sizeof(float));
  s->open_bytes = malloc((size_t)SIZE * SIZE);
  glGenVertexArrays(1, &s->walker_vao);
  glGenBuffers(1, &s->walker_vbo);
  glBindVertexArray(s->walker_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->walker_vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)ants * 3 * sizeof(float), NULL, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->owed += (long)js_round(P_num(&s->ctx->params, "tempo") * 1024);
  long steps = s->owed >> 10;
  s->owed -= steps << 10;
  for (long i = 0; i < steps; i++) advance(&s->colony);
  if (steps > 0) s->stale = 1;
}

static void upload(State *s) {
  Colony *c = &s->colony;
  const float *tau = c->tau;
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->tau_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIZE, SIZE, GL_RED, GL_FLOAT, tau);
  glBindTexture(GL_TEXTURE_2D, s->wear_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIZE, SIZE, GL_RED, GL_FLOAT, c->wear);

  float *glow = s->glow_data;
  for (int gy = 0; gy < GLOW; gy++)
    for (int gx = 0; gx < GLOW; gx++) {
      double sum = 0;
      for (int dy = 0; dy < 4; dy++) {
        int row = (gy * 4 + dy) * SIZE + gx * 4;
        sum += (double)tau[row] + tau[row + 1] + tau[row + 2] + tau[row + 3];
      }
      glow[gy * GLOW + gx] = (float)(sum / 16);
    }
  glBindTexture(GL_TEXTURE_2D, s->glow_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GLOW, GLOW, GL_RED, GL_FLOAT, glow);
  float *halo = s->halo_data;
  for (int hy = 0; hy < HALO; hy++)
    for (int hx = 0; hx < HALO; hx++) {
      double sum = 0;
      for (int dy = 0; dy < 4; dy++) {
        int row = (hy * 4 + dy) * GLOW + hx * 4;
        sum += (double)glow[row] + glow[row + 1] + glow[row + 2] + glow[row + 3];
      }
      halo[hy * HALO + hx] = (float)(sum / 16);
    }
  glBindTexture(GL_TEXTURE_2D, s->halo_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, HALO, HALO, GL_RED, GL_FLOAT, halo);

  for (int i = 0; i < SIZE * SIZE; i++) s->open_bytes[i] = c->open[i] ? 255 : 0;
  glBindTexture(GL_TEXTURE_2D, s->open_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, SIZE, SIZE, GL_RED, GL_UNSIGNED_BYTE, s->open_bytes);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);

  float *data = s->walker_data;
  for (int i = 0, o = 0; i < c->count; i++, o += 3) {
    double spread = c->laden[i] ? 1 : 0;
    uint32_t hh = (uint32_t)i * 40503u;
    data[o] = (float)(c->x[i] + spread * ((hh & 255) / 255.0 - 0.5));
    data[o + 1] = (float)(c->y[i] + spread * (((hh >> 8) & 255) / 255.0 - 0.5));
    data[o + 2] = c->laden[i];
  }
  glBindBuffer(GL_ARRAY_BUFFER, s->walker_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)c->count * 3 * sizeof(float), data);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  for (int k = 0; k < MAX_FOODS; k++) {
    const Food *f = &c->foods[k];
    s->food_data[k * 3] = (float)f->x;
    s->food_data[k * 3 + 1] = (float)f->y;
    double v = f->amount / f->capacity;
    v = v > 1 ? 1 : v;
    v = v < 0.02 ? 0.02 : v;
    s->food_data[k * 3 + 2] = f->active ? (float)v : 0.0f;
  }
  s->stale = 0;
}

static void span_of(const State *s, double out[2]) {
  double aspect = (double)s->ctx->w / s->ctx->h;
  double area = (VIEW_ROWS * VIEW_ROWS * 16.0) / 9.0;
  double rows = sqrt(area / aspect);
  if (rows > SIZE) rows = SIZE;
  if (rows > SIZE / aspect) rows = SIZE / aspect;
  out[0] = rows * aspect;
  out[1] = rows;
}

static void bind_tex(GLuint prog, int unit, GLuint tex, const char *name) {
  glActiveTexture(GL_TEXTURE0 + unit);
  glBindTexture(GL_TEXTURE_2D, tex);
  glUniform1i(glGetUniformLocation(prog, name), unit);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  Colony *c = &s->colony;
  if (s->stale) upload(s);
  double t = f->time + f->alpha * f->dt;
  double a = (s->orbit_phase + t / ORBIT_PERIOD) * M_PI * 2;
  float centre[2] = {(float)(c->nest_x + ORBIT_RADIUS * cos(a)), (float)(c->nest_y + ORBIT_RADIUS * 0.6 * sin(a))};
  double span[2];
  span_of(s, span);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, ctx->w, ctx->h);
  glDisable(GL_BLEND);
  GLuint g = s->ground;
  glUseProgram(g);
  bind_tex(g, 0, s->tau_tex, "uTau");
  bind_tex(g, 1, s->wear_tex, "uWear");
  bind_tex(g, 2, s->glow_tex, "uGlow");
  bind_tex(g, 3, s->open_tex, "uOpen");
  bind_tex(g, 4, s->lut, "uLut");
  bind_tex(g, 5, s->halo_tex, "uHalo");
#define UL(n) glGetUniformLocation(g, n)
  glUniform1f(UL("uSize"), SIZE);
  glUniform1f(UL("uTauMax"), TAU_MAX);
  glUniform2f(UL("uCentre"), centre[0], centre[1]);
  glUniform2f(UL("uSpan"), (float)span[0], (float)span[1]);
  glUniform3fv(UL("uBackground"), 1, s->background);
  glUniform1f(UL("uDark"), s->dark ? 1.0f : 0.0f);
  glUniform1f(UL("uExposure"), (float)P_num(p, "exposure"));
  glUniform1f(UL("uFootfall"), (float)P_num(p, "footfall"));
  glUniform1f(UL("uFrame"), (float)(f->frame % 61));
  glUniform1i(UL("uView"), s->view);
  glUniform1i(UL("uFine"), ctx->quality == Q_LOW ? 0 : 1);
  glUniform2f(UL("uNest"), (float)c->nest_x, (float)c->nest_y);
  glUniform3fv(UL("uFood[0]"), MAX_FOODS, s->food_data);
#undef UL
  ss_fullscreen();

  double visible = P_num(p, "visible");
  if (visible > 0) {
    GLuint w = s->walkers;
#define UW(n) glGetUniformLocation(w, n)
    glUseProgram(w);
    glEnable(GL_BLEND);
    glEnable(GL_PROGRAM_POINT_SIZE);
    if (s->dark) glBlendFunc(GL_ONE, GL_ONE);
    else glBlendFunc(GL_ZERO, GL_SRC_COLOR);
    glUniform1f(UW("uSize"), SIZE);
    glUniform2f(UW("uCentre"), centre[0], centre[1]);
    glUniform2f(UW("uSpan"), (float)span[0], (float)span[1]);
    double cellpx = ctx->h / span[1];
    double pt = cellpx * 0.5 < 3 * ctx->dpr ? cellpx * 0.5 : 3 * ctx->dpr;
    if (pt < 1.2 * ctx->dpr) pt = 1.2 * ctx->dpr;
    glUniform1f(UW("uPoint"), (float)pt);
    glUniform3fv(UW("uSearching"), 1, s->searching);
    glUniform3fv(UW("uCarrying"), 1, s->carrying);
    glUniform1f(UW("uAlpha"), (float)(visible * (s->dark ? 0.5 : 0.6)));
    glUniform1f(UW("uDark"), s->dark ? 1.0f : 0.0f);
#undef UW
    glBindVertexArray(s->walker_vao);
    glDrawArrays(GL_POINTS, 0, c->count);
    glDisable(GL_BLEND);
    glDisable(GL_PROGRAM_POINT_SIZE);
  }
  glBindVertexArray(0);
  for (int unit = 5; unit >= 0; unit--) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->ground);
  glDeleteProgram(s->walkers);
  GLuint tex[6] = {s->tau_tex, s->wear_tex, s->glow_tex, s->halo_tex, s->open_tex, s->lut};
  glDeleteTextures(6, tex);
  glDeleteVertexArrays(1, &s->walker_vao);
  glDeleteBuffers(1, &s->walker_vbo);
  free(s->walker_data);
  free(s->open_bytes);
  colony_free(&s->colony);
}

const ArtDesc ART = {
    .id = "028",
    .slug = "worn-paths",
    .title = "Worn Paths",
    .title_ko = "닳은 길",
    .statement = STATEMENT,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* view and quality are read every frame; the colony does not depend on size */
    .destroy = destroy,
};
