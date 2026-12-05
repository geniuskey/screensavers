/*
 * 059 The Wave Enters Glass — port of gallery/src/artworks/059-the-wave-enters-glass (v1.0.0).
 * Renderer: Yee FDTD (TM_z, split-field PML) stepped on the GPU, one fragment pass per step into
 * two float render targets (state, paper); a present pass prints the blueprint. Scenes (signed
 * distance + source) are built on the CPU from the seed, exactly as scenes.ts does.
 * The CPU fallback of the original (no float render targets) is not ported: GL 3.3 always has them.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* yee.ts */
#define COURANT 0.5
#define PML_CELLS 24
#define TAU 6.283185307179586
/* scenes.ts */
#define GRID_W 960
#define GRID_H 640
#define ROD_EPSILON 8.9
#define CRYSTAL_A_OVER_LAMBDA 0.38
#define ROD_RADIUS 0.2
#define CRYSTAL_WAVELENGTH 2.1
#define FLOOD_LEVEL 0.6
#define DISTANCE_RANGE 16.0
#define RISE_PERIODS 8
#define PRELUDE_STEPS 1600
#define FADE_STEPS 360
#define FADE_DAMP 0.985
#define RING_STEPS 2600
/* artwork.ts */
#define ROWS_PER_FRAME 16
#define MARGIN (PML_CELLS + 2)
#define MIN_ALONG 700.0
#define MIN_ACROSS 400.0

static const char *STEP_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform sampler2D uState;\n"
    "uniform sampler2D uPaper;\n"
    "uniform sampler2D uMaterial;\n"
    "uniform ivec2 uSize;\n"
    "uniform vec4 uSource;     // column, centre row, half-width, power\n"
    "uniform vec4 uDrive;      // a sin wt, a cos wt, tilt (rad per cell), amplitude\n"
    "uniform float uDamp;\n"
    "uniform vec3 uEnvelope;   // weights of the envelope, share taken into the average\n"
    "layout(location = 0) out vec4 oState;\n"
    "layout(location = 1) out vec4 oPaper;\n"
    "\n"
    "const float DT = 0.5;\n"
    "const float LAYER = 24.0;\n"
    "const float PEAK = 1.34317463757986;\n"
    "\n"
    "// (1 - sDt/2)/(1 + sDt/2) and Dt/(1 + sDt/2) at coordinate x of an axis of 'size' points.\n"
    "vec2 coefficients(float x, float size) {\n"
    "  float depth = max(max(LAYER - x, x - (size - 1.0 - LAYER)), 0.0) / LAYER;\n"
    "  float s = PEAK * depth * depth * depth;\n"
    "  float d = 1.0 / (1.0 + 0.5 * s * DT);\n"
    "  return vec2((1.0 - 0.5 * s * DT) * d, DT * d);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  ivec2 hi = uSize - 1;\n"
    "  vec4 C = texelFetch(uState, c, 0);\n"
    "  vec4 L = texelFetch(uState, ivec2(max(c.x - 1, 0), c.y), 0);\n"
    "  vec4 R = texelFetch(uState, ivec2(min(c.x + 1, hi.x), c.y), 0);\n"
    "  vec4 D = texelFetch(uState, ivec2(c.x, max(c.y - 1, 0)), 0);\n"
    "  vec4 U = texelFetch(uState, ivec2(c.x, min(c.y + 1, hi.y)), 0);\n"
    "  float eC = C.r + C.g;\n"
    "  float x = float(c.x);\n"
    "  float y = float(c.y);\n"
    "  float w = float(uSize.x);\n"
    "  float h = float(uSize.y);\n"
    "\n"
    "  vec2 kx = coefficients(x + 0.5, w);\n"
    "  vec2 kxm = coefficients(x - 0.5, w);\n"
    "  vec2 ky = coefficients(y + 0.5, h);\n"
    "  vec2 kym = coefficients(y - 0.5, h);\n"
    "  float hyC = c.x < hi.x ? kx.x * C.a + kx.y * (R.r + R.g - eC) : C.a;\n"
    "  float hyL = kxm.x * L.a + kxm.y * (eC - L.r - L.g);\n"
    "  float hxC = c.y < hi.y ? ky.x * C.b - ky.y * (U.r + U.g - eC) : C.b;\n"
    "  float hxD = kym.x * D.b - kym.y * (eC - D.r - D.g);\n"
    "\n"
    "  float ezx = 0.0;\n"
    "  float ezy = 0.0;\n"
    "  if (c.x > 0 && c.y > 0 && c.x < hi.x && c.y < hi.y) {\n"
    "    float ie = texelFetch(uMaterial, c, 0).r;\n"
    "    vec2 ex = coefficients(x, w);\n"
    "    vec2 ey = coefficients(y, h);\n"
    "    ezx = ex.x * C.r + ex.y * ie * (hyC - hyL);\n"
    "    ezy = ey.x * C.g - ey.y * ie * (hxC - hxD);\n"
    "    if (c.x == int(uSource.x)) {\n"
    "      float d = y - uSource.y;\n"
    "      float g = exp(-pow(abs(d) / uSource.z, uSource.w));\n"
    "      if (g >= 1e-7) {\n"
    "        float phase = uDrive.z * d;\n"
    "        ezx += uDrive.w * g * (uDrive.x * cos(phase) - uDrive.y * sin(phase));\n"
    "      }\n"
    "    }\n"
    "  }\n"
    "  vec4 state = uDamp * vec4(ezx, ezy, hxC, hyC);\n"
    "  vec2 paper = texelFetch(uPaper, c, 0).rg;\n"
    "  float now = state.r + state.g;\n"
    "  float mid = uEnvelope.x * (now + eC);\n"
    "  float diff = uEnvelope.y * (now - eC);\n"
    "  float env = mid * mid + diff * diff;\n"
    "  float avg = uDamp * (paper.g + uEnvelope.z * (env - paper.g));\n"
    "  // What is not a finite, sane number must never spread.\n"
    "  if (!(dot(state, state) < 1e12) || !(env < 1e12) || !(avg < 1e12)) {\n"
    "    state = vec4(0.0);\n"
    "    env = 0.0;\n"
    "    avg = 0.0;\n"
    "  }\n"
    "  oState = state;\n"
    "  oPaper = vec4(env, avg, 0.0, 1.0);\n"
    "}\n";

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform sampler2D uState;\n"
    "uniform sampler2D uPaper;\n"
    "uniform sampler2D uMaterial;\n"
    "uniform vec2 uSize;         // lattice points along x and y\n"
    "uniform vec2 uResolution;\n"
    "uniform float uScale;       // pixels per cell\n"
    "uniform float uTurned;      // 1: the lattice's x runs down the screen\n"
    "uniform float uUnit;        // cells of this lattice per cell of the full one\n"
    "uniform float uGain;\n"
    "uniform float uFronts;\n"
    "uniform float uGlass;\n"
    "uniform float uDensity;   // (n - 1) / 0.5\n"
    "uniform float uGrain;\n"
    "uniform float uDpr;\n"
    "uniform int uOctaves;\n"
    "out vec4 o;\n"
    "\n"
    "uint mixBits(uint x) {\n"
    "  x = (x ^ (x >> 16)) * 0x85ebca6bu;\n"
    "  x = (x ^ (x >> 13)) * 0xc2b2ae35u;\n"
    "  return x ^ (x >> 16);\n"
    "}\n"
    "float hash(ivec2 p, uint salt) {\n"
    "  return float(mixBits(uint(p.x) * 0x9e3779b1u ^ mixBits(uint(p.y) ^ salt)) >> 8) / 16777216.0;\n"
    "}\n"
    "float cloud(vec2 p, uint salt) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  ivec2 c = ivec2(i);\n"
    "  return mix(mix(hash(c, salt), hash(c + ivec2(1, 0), salt), f.x),\n"
    "             mix(hash(c + ivec2(0, 1), salt), hash(c + ivec2(1, 1), salt), f.x), f.y);\n"
    "}\n"
    "\n"
    "// Bilinear reading of the three textures at lattice coordinate p.\n"
    "void read(vec2 p, out float ez, out vec2 paper, out vec2 material) {\n"
    "  vec2 q = clamp(p, vec2(0.0), uSize - 1.001);\n"
    "  ivec2 i = ivec2(floor(q));\n"
    "  vec2 f = q - vec2(i);\n"
    "  vec4 wgt = vec4((1.0 - f.x) * (1.0 - f.y), f.x * (1.0 - f.y), (1.0 - f.x) * f.y, f.x * f.y);\n"
    "  ez = 0.0;\n"
    "  paper = vec2(0.0);\n"
    "  material = vec2(0.0);\n"
    "  for (int k = 0; k < 4; k++) {\n"
    "    ivec2 c = i + ivec2(k & 1, k >> 1);\n"
    "    vec4 s = texelFetch(uState, c, 0);\n"
    "    ez += wgt[k] * (s.r + s.g);\n"
    "    paper += wgt[k] * texelFetch(uPaper, c, 0).rg;\n"
    "    material += wgt[k] * texelFetch(uMaterial, c, 0).rg;\n"
    "  }\n"
    "}\n"
    "\n"
    "// Prussian blue to bare paper.\n"
    "vec3 ramp(float t) {\n"
    "  const vec3 c0 = vec3(0.020, 0.075, 0.170);\n"
    "  const vec3 c1 = vec3(0.039, 0.145, 0.300);\n"
    "  const vec3 c2 = vec3(0.080, 0.290, 0.530);\n"
    "  const vec3 c3 = vec3(0.330, 0.560, 0.770);\n"
    "  const vec3 c4 = vec3(0.730, 0.840, 0.920);\n"
    "  const vec3 c5 = vec3(0.965, 0.968, 0.950);\n"
    "  t = clamp(t, 0.0, 1.0);\n"
    "  if (t < 0.12) return mix(c0, c1, t / 0.12);\n"
    "  if (t < 0.36) return mix(c1, c2, (t - 0.12) / 0.24);\n"
    "  if (t < 0.60) return mix(c2, c3, (t - 0.36) / 0.24);\n"
    "  if (t < 0.82) return mix(c3, c4, (t - 0.60) / 0.22);\n"
    "  return mix(c4, c5, (t - 0.82) / 0.18);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 s = (gl_FragCoord.xy - 0.5 * uResolution) / uScale;\n"
    "  vec2 p = 0.5 * (uSize - 1.0) + (uTurned > 0.5 ? vec2(-s.y, s.x) : s);\n"
    "\n"
    "  float ez;\n"
    "  vec2 paper;\n"
    "  vec2 material;\n"
    "  read(p, ez, paper, material);\n"
    "\n"
    "  // The sheet was sensitised a little short of its edges; nothing prints there.\n"
    "  vec2 e2 = min(p, uSize - 1.0 - p);\n"
    "  float edge = min(e2.x, e2.y) / uUnit;\n"
    "  float within = smoothstep(16.0, 54.0, edge);\n"
    "\n"
    "  // What the light has done to the paper so far: the slow average of |E|^2 bleaches it.\n"
    "  float x = uGain * max(paper.g, 0.0) * within;\n"
    "  float bleach = x / (1.0 + x);\n"
    "  // And what it is doing now: the crests of the wave, as fine lines.\n"
    "  float amp = sqrt(max(paper.r, 0.0));\n"
    "  float phase = clamp(ez / max(amp, 1e-4), -1.0, 1.0);\n"
    "  float lit = uGain * max(paper.r, 0.0) * within;\n"
    "  float seen = lit / (0.35 + lit);\n"
    "  float crest = smoothstep(0.35, 1.0, phase) - 0.5 * smoothstep(0.35, 1.0, -phase);\n"
    "\n"
    "  // The glass: a breath of tone and a thin outline.\n"
    "  float sd = material.g / uUnit;\n"
    "  float inside = smoothstep(0.6, -0.6, sd);\n"
    "  float lw = max(0.55, 0.75 / (uScale * uUnit));\n"
    "  float line = 1.0 - smoothstep(lw, lw + max(0.5, 1.0 / (uScale * uUnit)), abs(sd));\n"
    "  float glassHere = uGlass * smoothstep(10.0, 40.0, edge);\n"
    "\n"
    "  float tone = 0.115;\n"
    "  tone += glassHere * (0.04 * uDensity * inside + 0.13 * line);\n"
    "  tone += (1.0 - tone) * bleach * 0.93;\n"
    "  tone += uFronts * 0.2 * seen * crest * (1.0 - 0.75 * bleach);\n"
    "\n"
    "  // Paper: fibres, and the unevenness of a coat put on with a brush.\n"
    "  vec2 px = gl_FragCoord.xy / uDpr;\n"
    "  float fibre = 0.0;\n"
    "  float weight = 0.5;\n"
    "  vec2 fp = px * 0.55;\n"
    "  for (int k = 0; k < uOctaves; k++) {\n"
    "    fibre += weight * (cloud(fp * vec2(1.0, 2.6), uint(k) + 7u) - 0.5);\n"
    "    fp *= 2.1;\n"
    "    weight *= 0.55;\n"
    "  }\n"
    "  float coat = cloud(px * vec2(0.004, 0.035), 91u) - 0.5 + 0.5 * (cloud(px * vec2(0.012, 0.0016), 57u) - 0.5);\n"
    "  tone *= 1.0 + uGrain * (0.16 * fibre + 0.22 * coat * (1.0 - tone));\n"
    "  tone += uGrain * 0.012 * fibre;\n"
    "\n"
    "  vec2 v = gl_FragCoord.xy / uResolution - 0.5;\n"
    "  tone *= 1.0 - 0.22 * smoothstep(0.1, 0.9, dot(v, v) * 2.0);\n"
    "\n"
    "  vec3 c = ramp(tone);\n"
    "  c += (hash(ivec2(gl_FragCoord.xy), 3u) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";


static const ParamDef PARAMS[] = {
    {"scene", P_STR, 0, "tour"}, {"wavelength", P_NUM, 20}, {"index", P_NUM, 1.5},
    {"pace", P_NUM, 4},          {"dwell", P_NUM, 60},      {"memory", P_NUM, 8},
    {"exposure", P_NUM, 1},      {"fronts", P_NUM, 1},      {"glass", P_NUM, 1},
    {"grain", P_NUM, 1},
};

static const RefDef REFS[] = {
    {590031, ""},
    {590031, "scene=crystal"},
    {590031, "scene=bead"},
    {590031, "scene=guide"},
    {590031, "scene=tunnel"},
    {11, "scene=gallery"},
};

/* ─────────────────────────────── yee.ts ─────────────────────────────── */

typedef struct {
  double x, y0, half_width, power, tilt, amplitude;
} Source;

static double lattice_k(double omega) {
  double v = (1.0 / COURANT) * sin((omega * COURANT) / 2);
  return 2 * asin(v < 1 ? v : 1);
}
static double sheet_gain(double omega) { return 2 * COURANT * cos(lattice_k(omega) / 2); }

static void envelope_weights(double omega, double out[2]) {
  out[0] = 0.5 / cos(0.5 * omega * COURANT);
  out[1] = 0.5 / sin(0.5 * omega * COURANT);
}

static double envelope_at(double step, double rise, double off) {
  double up = step <= 0 ? 0 : step >= rise ? 1 : 0.5 - 0.5 * cos((M_PI * step) / rise);
  double down = step <= off ? 1 : step >= off + rise ? 0 : 0.5 + 0.5 * cos((M_PI * (step - off)) / rise);
  return up * down;
}

/* JS Math.round */
static double jround(double x) { return floor(x + 0.5); }

/* ────────────────────────────── scenes.ts ───────────────────────────── */

enum { K_LENS, K_PRISM, K_SLAB, K_GUIDE, K_CRYSTAL, K_GALLERY, K_BEAD, K_TUNNEL, K_COUNT };
static const char *KINDS[K_COUNT] = {"lens", "prism", "slab", "guide", "crystal", "gallery", "bead", "tunnel"};

static uint32_t hash32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}
static double unit_(uint32_t seed, uint32_t salt) {
  return (double)(hash32(seed ^ ((salt + 1u) * 0x9e3779b1u)) >> 8) / 16777216.0;
}
static uint32_t scene_seed(uint32_t seed, uint32_t index) {
  return hash32(seed ^ hash32(index + 0x6d2b79f5u));
}

static void tour_order(uint32_t seed, uint32_t round, int list[K_COUNT]) {
  for (int k = 0; k < K_COUNT; k++) list[k] = k;
  uint32_t s = hash32(seed ^ hash32(round + 0x51ed270bu));
  for (int k = K_COUNT - 1; k > 0; k--) {
    int pick = (int)floor(unit_(s, (uint32_t)k) * (k + 1));
    int t = list[k]; list[k] = list[pick]; list[pick] = t;
  }
}
static int tour_kind(uint32_t seed, int index) {
  int round = index / K_COUNT, list[K_COUNT], before[K_COUNT];
  tour_order(seed, (uint32_t)round, list);
  if (round > 0) {
    tour_order(seed, (uint32_t)(round - 1), before);
    if (list[0] == before[K_COUNT - 1]) { int t = list[0]; list[0] = list[1]; list[1] = t; }
  }
  return list[index % K_COUNT];
}

static double disc(double x, double y, double cx, double cy, double r) { return hypot(x - cx, y - cy) - r; }

static double box(double x, double y, double cx, double cy, double ux, double uy, double a, double b) {
  double dx = x - cx, dy = y - cy;
  double p = fabs(dx * ux + dy * uy) - a;
  double q = fabs(-dx * uy + dy * ux) - b;
  return hypot(fmax(p, 0), fmax(q, 0)) + fmin(fmax(p, q), 0);
}

static double segment(double x, double y, double ax, double ay, double bx, double by) {
  double ex = bx - ax, ey = by - ay;
  double t = fmax(0, fmin(1, ((x - ax) * ex + (y - ay) * ey) / (ex * ex + ey * ey)));
  return hypot(x - ax - t * ex, y - ay - t * ey);
}

static double arc(double x, double y, double cx, double cy, double r, double a0, double sweep) {
  double lo = sweep >= 0 ? a0 : a0 + sweep;
  double span = fabs(sweep);
  double a = atan2(y - cy, x - cx) - lo;
  a -= TAU * floor(a / TAU);
  if (a <= span) return fabs(hypot(x - cx, y - cy) - r);
  double e0 = hypot(x - cx - r * cos(lo), y - cy - r * sin(lo));
  double e1 = hypot(x - cx - r * cos(lo + span), y - cy - r * sin(lo + span));
  return fmin(e0, e1);
}

static double single_mode_width(double lambda, double n) { return (0.48 * lambda) / sqrt(n * n - 1); }

#define DEG (M_PI / 180)

typedef struct {
  int kind;
  double lambda, omega, index;
  Source source;
  double v[24];  /* the shape's numbers, per kind (see scene_distance) */
  int nx, ny, flag, w;
} Scene;

static int crystal_rod_at(const Scene *s, int i, int j) {
  int nx = s->nx, ny = s->ny;
  int rowIn = (int)s->v[3], rowOut = (int)s->v[4], turn = (int)s->v[5];
  int lo = rowIn < rowOut ? rowIn : rowOut, hi = rowIn < rowOut ? rowOut : rowIn;
  int removed = (j == rowIn && i <= turn) || (i == turn && j >= lo && j <= hi) || (j == rowOut && i >= turn);
  return i >= 0 && i < nx && j >= 0 && j < ny && !removed;
}

static double scene_distance(const Scene *s, double x, double y) {
  const double *v = s->v;
  switch (s->kind) {
  case K_LENS: /* c1, c2, y0, r1, r2, half */
    return fmax(fmax(disc(x, y, v[0], v[2], v[3]), disc(x, y, v[1], v[2], v[4])), fabs(y - v[2]) - v[5]);
  case K_PRISM: { /* three edges: (x, y, nx, ny) */
    double d = -INFINITY;
    for (int e = 0; e < 3; e++) d = fmax(d, (x - v[4 * e]) * v[4 * e + 2] + (y - v[4 * e + 1]) * v[4 * e + 3]);
    return d;
  }
  case K_SLAB: /* bx, by, ax, ay, long, thick */
    return box(x, y, v[0], v[1], v[2], v[3], v[4], v[5]);
  case K_GUIDE: { /* y1 x1 c1x c1y radius start sweep1 p1x p1y p2x p2y c2x c2y back sweep2 x2 y2 half */
    double d = segment(x, y, -60, v[0], v[1], v[0]);
    d = fmin(d, arc(x, y, v[2], v[3], v[4], v[5], v[6]));
    d = fmin(d, segment(x, y, v[7], v[8], v[9], v[10]));
    d = fmin(d, arc(x, y, v[11], v[12], v[4], v[13], v[14]));
    d = fmin(d, segment(x, y, v[15], v[16], s->w + 60, v[16]));
    return d - v[17];
  }
  case K_CRYSTAL: { /* x0 y0 a rowIn rowOut turn rod */
    double x0 = v[0], y0 = v[1], a = v[2], rod = v[6];
    int i = (int)jround((x - x0) / a), j = (int)jround((y - y0) / a);
    double d = DISTANCE_RANGE * 2;
    for (int q = j - 1; q <= j + 1; q++)
      for (int p = i - 1; p <= i + 1; p++)
        if (crystal_rod_at(s, p, q)) d = fmin(d, disc(x, y, x0 + p * a, y0 + q * a, rod));
    return d;
  }
  case K_GALLERY: { /* gx cy radius busY width band; flag = ring */
    double d = disc(x, y, v[0], v[1], v[2]);
    return fmin(fabs(y - v[3]) - v[4] / 2, s->flag ? fmax(d, -d - v[5]) : d);
  }
  case K_BEAD: { /* bx by radius sx sy r2; flag = second */
    double d = disc(x, y, v[0], v[1], v[2]);
    return s->flag ? fmin(d, disc(x, y, v[3], v[4], v[5])) : d;
  }
  default: /* K_TUNNEL: tx cy half nx ny gap */
    return fmax(box(x, y, v[0], v[1], 1, 0, v[2], v[2]), v[5] / 2 - fabs((x - v[0]) * v[3] + (y - v[1]) * v[4]));
  }
}

static Source beam(double omega, double y0, double half_width, double power, double angle, double level) {
  Source s = {PML_CELLS + 6, jround(y0), half_width, power, omega * sin(angle), level * sheet_gain(omega)};
  return s;
}

static Scene make_scene(int kind, uint32_t seed, double lambda, double n, int w, int h) {
  Scene S;
  memset(&S, 0, sizeof S);
  double *v = S.v;
  double u = fmin((double)w / GRID_W, (double)h / GRID_H);
  double cx = w / 2.0, cy = h / 2.0;
#define r(salt) unit_(seed, salt)
  double flip = r(90) < 0.5 ? -1 : 1;
  double omega = TAU / lambda;
  double wide = 250 * u;
  S.kind = kind;
  S.lambda = lambda;
  S.index = n;
  S.w = w;

  switch (kind) {
  case K_LENS: {
    double half = (150 + 30 * r(1)) * u;
    double r1 = (250 + 190 * r(2)) * u;
    double r2 = (250 + 300 * r(3)) * u;
    double x0 = cx - (190 - 40 * r(4)) * u;
    double y0 = cy + (r(5) - 0.5) * 40 * u;
    double rim = 5 * u;
    double sag1 = r1 - sqrt(r1 * r1 - half * half);
    double sag2 = r2 - sqrt(r2 * r2 - half * half);
    double angle = (r(6) - 0.5) * 10 * DEG;
    v[0] = x0 - rim - sag1 + r1;
    v[1] = x0 + rim + sag2 - r2;
    v[2] = y0; v[3] = r1; v[4] = r2; v[5] = half;
    S.source = beam(omega, cy, wide, 8, angle, FLOOD_LEVEL);
    break;
  }
  case K_PRISM: {
    double rho = (175 + 25 * r(1)) * u;
    double apex = (60 + (r(2) - 0.5) * 16) * DEG;
    double least = asin(fmin(0.999, n * sin(apex / 2)));
    double turn = apex / 2 - least + (r(3) - 0.5) * 12 * DEG;
    double px = cx - 40 * u;
    double py = cy + flip * 10 * u;
    double angles[3] = {90 * DEG, 90 * DEG + (M_PI - apex), 90 * DEG - (M_PI - apex)};
    double vx[3], vy[3];
    for (int k = 0; k < 3; k++) {
      vx[k] = px + rho * cos(angles[k] + turn);
      vy[k] = py + flip * rho * sin(angles[k] + turn);
    }
    int order[3] = {0, flip > 0 ? 1 : 2, flip > 0 ? 2 : 1};
    for (int k = 0; k < 3; k++) {
      int a = order[k], b = order[(k + 1) % 3];
      double ex = vx[b] - vx[a], ey = vy[b] - vy[a];
      double len = hypot(ex, ey);
      v[4 * k] = vx[a]; v[4 * k + 1] = vy[a]; v[4 * k + 2] = ey / len; v[4 * k + 3] = -ex / len;
    }
    double hitY = 0.5 * (vy[0] + vy[1]) + flip * 0.08 * rho;
    S.source = beam(omega, hitY, 55 * u, 2, 0, 1);
    break;
  }
  case K_SLAB: {
    double theta = (36 + 24 * r(1)) * DEG;
    double thick = (1.6 + 2.4 * r(2)) * lambda * fmax(u, 0.6);
    double ax = sin(theta), ay = flip * cos(theta);
    double nx = cos(theta), ny = -flip * sin(theta);
    double hitX = cx - 150 * u;
    double hitY = cy - flip * 70 * u;
    v[0] = hitX + ax * 150 * u + nx * thick;
    v[1] = hitY + ay * 150 * u + ny * thick;
    v[2] = ax; v[3] = ay; v[4] = 215 * u; v[5] = thick;
    S.source = beam(omega, hitY, 48 * u, 2, 0, 1);
    break;
  }
  case K_GUIDE: {
    int single = r(1) < 0.45;
    double width = single_mode_width(lambda, n) * (single ? 1 : 3 + 2.5 * r(2));
    double radius = (4.5 + 5 * r(3)) * lambda * fmax(u, 0.6);
    double theta = (38 + 30 * r(4)) * DEG;
    double rise = 2 * radius * (1 - cos(theta));
    double straight = fmax(20 * u, fmin((60 + 100 * r(5)) * u, (340 * u - rise) / sin(theta)));
    double x1 = 150 * u;
    double total = rise + straight * sin(theta);
    double y1 = cy - (flip * total) / 2;
    double c1x = x1, c1y = y1 + flip * radius;
    double p1x = c1x + radius * sin(theta), p1y = c1y - flip * radius * cos(theta);
    double p2x = p1x + straight * cos(theta), p2y = p1y + flip * straight * sin(theta);
    double c2x = p2x + radius * sin(theta), c2y = p2y - flip * radius * cos(theta);
    double x2 = c2x, y2 = c2y + flip * radius;
    double start = flip > 0 ? -90 * DEG : 90 * DEG;
    double back = flip > 0 ? 90 * DEG + theta : -90 * DEG - theta;
    double vals[18] = {y1, x1, c1x, c1y, radius, start, flip * theta, p1x, p1y, p2x, p2y,
                       c2x, c2y, back, -flip * theta, x2, y2, width / 2};
    memcpy(v, vals, sizeof vals);
    S.source = beam(omega, y1 + (single ? 0 : 0.18 * width), single ? 0.38 * lambda : 0.3 * width, 2, 0, 1);
    break;
  }
  case K_CRYSTAL: {
    double a = fmax(8, jround(CRYSTAL_A_OVER_LAMBDA * CRYSTAL_WAVELENGTH * lambda));
    double lam = a / CRYSTAL_A_OVER_LAMBDA;
    omega = TAU / lam;
    int nx = (int)floor((480 * u) / a) | 1, ny = (int)floor((512 * u) / a) | 1;
    if (nx < 9) nx = 9;
    if (ny < 9) ny = 9;
    double x0 = jround(cx + 10 * u - ((nx - 1) / 2.0) * a);
    double y0 = jround(cy - ((ny - 1) / 2.0) * a);
    double mid = (ny - 1) / 2.0;
    double span = fmax(2, floor(ny / 2.0) - 4);
    double rowIn = mid - flip * jround((0.25 + 0.3 * r(1)) * span);
    double rowOut = mid + flip * jround((0.3 + 0.5 * r(2)) * span);
    double turn = jround(nx * (0.3 + 0.35 * r(3)));
    S.nx = nx; S.ny = ny;
    v[0] = x0; v[1] = y0; v[2] = a; v[3] = rowIn; v[4] = rowOut; v[5] = turn; v[6] = ROD_RADIUS * a;
    S.lambda = lam;
    S.index = sqrt(ROD_EPSILON);
    S.source = beam(omega, y0 + rowIn * a, 2.2 * a, 2, 0, 1);
    S.source.tilt = 0;
    S.source.amplitude = sheet_gain(omega);
    break;
  }
  case K_GALLERY: {
    int ring = r(1) < 0.7;
    double radius = (3.4 + 1.8 * r(2)) * lambda * fmax(u, 0.6);
    double width = single_mode_width(lambda, n);
    double gap = (0.05 + 0.08 * r(3)) * lambda;
    double gx = cx + (r(4) - 0.5) * 120 * u;
    double busY = jround(cy - flip * (radius + gap + width / 2));
    v[0] = gx; v[1] = cy; v[2] = radius; v[3] = busY; v[4] = width; v[5] = 1.5 * width;
    S.flag = ring;
    S.source = beam(omega, busY, 0.38 * lambda, 2, 0, 1);
    break;
  }
  case K_BEAD: {
    double radius = (110 + 55 * r(1)) * u;
    double bx = cx - (110 - 50 * r(2)) * u;
    double by = cy + (r(3) - 0.5) * 60 * u;
    int second = r(4) < 0.5;
    double r2 = (40 + 35 * r(5)) * u;
    double sx = bx + radius + (30 + 60 * r(6)) * u + r2;
    double sy = by + (r(7) - 0.5) * radius * 0.9;
    v[0] = bx; v[1] = by; v[2] = radius; v[3] = sx; v[4] = sy; v[5] = r2;
    S.flag = second;
    S.source = beam(omega, cy, wide, 8, 0, FLOOD_LEVEL);
    break;
  }
  default: { /* K_TUNNEL */
    double theta = fmax(45 * DEG, asin(1 / n) + 7 * DEG) + 5 * DEG * r(1);
    double gap = lambda * exp(log(0.1) + r(2) * (log(0.8) - log(0.1)));
    v[0] = cx + 10 * u; v[1] = cy; v[2] = 165 * u; v[3] = cos(theta); v[4] = flip * sin(theta); v[5] = gap;
    S.source = beam(omega, cy, 55 * u, 2, 0, 1);
    break;
  }
  }
#undef r
  S.omega = omega;
  return S;
}

static void rasterize_rows(const Scene *s, float *out, int w, int j0, int j1) {
  double contrast = s->index * s->index - 1;
  for (int j = j0; j < j1; j++) {
    for (int i = 0; i < w; i++) {
      double d = scene_distance(s, i, j);
      double cover = fmax(0, fmin(1, 0.5 - d));
      size_t k = 2 * ((size_t)j * w + i);
      out[k] = (float)(1 / (1 + contrast * cover));
      out[k + 1] = (float)fmax(-DISTANCE_RANGE, fmin(DISTANCE_RANGE, d));
    }
  }
}

typedef struct { int total, rise, off, fade; } Timeline;

static Timeline make_timeline(int total, double omega) {
  Timeline t;
  int rise = (int)jround((RISE_PERIODS * TAU) / (omega * COURANT));
  int ring = (int)jround(0.35 * total);
  if (ring > RING_STEPS) ring = RING_STEPS;
  t.total = total;
  t.rise = rise;
  t.off = total - ring - rise;
  t.fade = total - FADE_STEPS;
  return t;
}

static int steps_in_frame(long frame, double rate) {
  return (int)(floor(frame * rate + 1e-9) - floor((frame - 1) * rate + 1e-9));
}

/* ────────────────────────────── artwork.ts ──────────────────────────── */

typedef struct {
  int index, kind;
  Scene scene;
  Timeline time;
} Stage;

typedef struct {
  const ArtCtx *ctx;
  GLuint step_prog, present_prog;
  GLuint state_tex[2], paper_tex[2], fbos[2], material_tex;
  int cur;
  Stage stage, coming;
  float *coming_data;
  int coming_rows;
  long step, local;
  double rate;
  GLint s_state, s_paper, s_material, s_size, s_source, s_drive, s_damp, s_envelope;
  GLint p_state, p_paper, p_material, p_size, p_res, p_scale, p_turned, p_unit, p_gain, p_fronts,
      p_glass, p_density, p_grain, p_dpr, p_octaves;
} State;

static Stage make_stage(State *s, int index) {
  const Params *p = &s->ctx->params;
  Stage st;
  st.index = index;
  st.kind = -1;
  for (int k = 0; k < K_COUNT; k++)
    if (P_is(p, "scene", KINDS[k])) st.kind = k;
  if (st.kind < 0) st.kind = tour_kind(s->ctx->seed, index);
  st.scene = make_scene(st.kind, scene_seed(s->ctx->seed, (uint32_t)index), P_num(p, "wavelength"),
                        P_num(p, "index"), GRID_W, GRID_H);
  int total = (int)jround(P_num(p, "dwell") * 60 * s->rate);
  st.time = make_timeline(total, st.scene.omega);
  return st;
}

static void prepare(State *s) {
  s->coming = make_stage(s, s->stage.index + 1);
  s->coming_rows = 0;
}

static void sample(State *s, int rows) {
  int end = s->coming_rows + rows;
  if (end > GRID_H) end = GRID_H;
  if (end <= s->coming_rows) return;
  rasterize_rows(&s->coming.scene, s->coming_data, GRID_W, s->coming_rows, end);
  s->coming_rows = end;
}

/* Put a material on the lattice and empty the fields. */
static void lay(State *s, const float *material) {
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->material_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_W, GRID_H, GL_RG, GL_FLOAT, material);
  glBindTexture(GL_TEXTURE_2D, 0);
  glClearColor(0, 0, 0, 0);
  for (int k = 0; k < 2; k++) {
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbos[k]);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  s->cur = 0;
}

static void next_stage(State *s) {
  sample(s, GRID_H);
  s->stage = s->coming;
  lay(s, s->coming_data);
  prepare(s);
  s->step = 0;
  s->local = 0;
}

/* Take `count` steps of the model in the present arrangement. */
static void run(State *s, long count) {
  if (count <= 0) return;
  const Scene *scene = &s->stage.scene;
  const Timeline *time = &s->stage.time;
  const Source *src = &scene->source;
  double phase_step = scene->omega * COURANT;
  double rate = 1 / (P_num(&s->ctx->params, "memory") * (TAU / phase_step));
  double ew[2];
  envelope_weights(scene->omega, ew);
  glDisable(GL_BLEND);
  glBindVertexArray(ss_empty_vao);
  glViewport(0, 0, GRID_W, GRID_H);
  glUseProgram(s->step_prog);
  glUniform1i(s->s_state, 0);
  glUniform1i(s->s_paper, 1);
  glUniform1i(s->s_material, 2);
  glUniform2i(s->s_size, GRID_W, GRID_H);
  glUniform4f(s->s_source, (float)src->x, (float)src->y0, (float)src->half_width, (float)src->power);
  glUniform3f(s->s_envelope, (float)ew[0], (float)ew[1], (float)rate);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->material_tex);
  for (long k = 0; k < count; k++) {
    double a = envelope_at((double)s->step, time->rise, time->off);
    double phase = fmod(phase_step * s->step, TAU);
    double damp = s->step >= time->fade ? FADE_DAMP : 1;
    glUniform4f(s->s_drive, (float)(a * sin(phase)), (float)(a * cos(phase)), (float)src->tilt,
                (float)src->amplitude);
    glUniform1f(s->s_damp, (float)damp);
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbos[1 - s->cur]);
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, s->state_tex[s->cur]);
    glActiveTexture(GL_TEXTURE1);
    glBindTexture(GL_TEXTURE_2D, s->paper_tex[s->cur]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    s->cur = 1 - s->cur;
    s->step++;
  }
  for (int unit = 2; unit >= 0; unit--) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
  s->step_prog = ss_program(SS_FULLSCREEN_VERTEX, STEP_FRAGMENT);
  for (int k = 0; k < 2; k++) {
    s->state_tex[k] = ss_texture(GRID_W, GRID_H, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
    s->paper_tex[k] = ss_texture(GRID_W, GRID_H, GL_RG32F, GL_RG, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
    glGenFramebuffers(1, &s->fbos[k]);
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbos[k]);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, s->state_tex[k], 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, s->paper_tex[k], 0);
    static const GLenum bufs[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
    glDrawBuffers(2, bufs);
    GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (st != GL_FRAMEBUFFER_COMPLETE) ss_log("059: framebuffer incomplete: 0x%x", st);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  s->material_tex = ss_texture(GRID_W, GRID_H, GL_RG32F, GL_RG, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);

#define U(name, prog, str) s->name = glGetUniformLocation(s->prog, str)
  U(s_state, step_prog, "uState"); U(s_paper, step_prog, "uPaper"); U(s_material, step_prog, "uMaterial");
  U(s_size, step_prog, "uSize"); U(s_source, step_prog, "uSource"); U(s_drive, step_prog, "uDrive");
  U(s_damp, step_prog, "uDamp"); U(s_envelope, step_prog, "uEnvelope");
  U(p_state, present_prog, "uState"); U(p_paper, present_prog, "uPaper");
  U(p_material, present_prog, "uMaterial"); U(p_size, present_prog, "uSize");
  U(p_res, present_prog, "uResolution"); U(p_scale, present_prog, "uScale");
  U(p_turned, present_prog, "uTurned"); U(p_unit, present_prog, "uUnit"); U(p_gain, present_prog, "uGain");
  U(p_fronts, present_prog, "uFronts"); U(p_glass, present_prog, "uGlass");
  U(p_density, present_prog, "uDensity"); U(p_grain, present_prog, "uGrain"); U(p_dpr, present_prog, "uDpr");
  U(p_octaves, present_prog, "uOctaves");
#undef U

  s->coming_data = calloc((size_t)GRID_W * GRID_H * 2, sizeof(float));

  /* reset() */
  s->rate = P_num(p, "pace");
  s->stage = make_stage(s, 0);
  float *first = malloc((size_t)GRID_W * GRID_H * 2 * sizeof(float));
  rasterize_rows(&s->stage.scene, first, GRID_W, 0, GRID_H);
  lay(s, first);
  free(first);
  prepare(s);
  s->step = 0;
  s->local = 0;
  /* The wave is already in the glass when the piece opens. */
  run(s, PRELUDE_STEPS);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->local++;
  sample(s, ROWS_PER_FRAME);
  long left = s->stage.time.total - s->step;
  long n = steps_in_frame(s->local, s->rate);
  run(s, left < n ? left : n);
  if (s->step >= s->stage.time.total) next_stage(s);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  (void)f;
  double pw = c->w, ph = c->h;
  double unit = 1.0; /* gridW / GRID_W: always the full lattice here */
  int turned = ph > pw;
  double along = turned ? ph : pw, across = turned ? pw : ph;
  double scale = fmax(along / (GRID_W - 2 * MARGIN), across / (GRID_H - 2 * MARGIN));
  scale = fmin(scale, fmin(along / MIN_ALONG, across / MIN_ACROSS));

  const Timeline *time = &s->stage.time;
  double t = fmax(0, fmin(1, fmin((double)s->step / FADE_STEPS, (double)(time->total - s->step) / FADE_STEPS)));
  double glass = t * t * (3 - 2 * t);
  static const int OCTAVES[3] = {2, 3, 4};

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->state_tex[s->cur]);
  glUniform1i(s->p_state, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->paper_tex[s->cur]);
  glUniform1i(s->p_paper, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->material_tex);
  glUniform1i(s->p_material, 2);
  glUniform2f(s->p_size, GRID_W, GRID_H);
  glUniform2f(s->p_res, (float)pw, (float)ph);
  glUniform1f(s->p_scale, (float)(scale / unit));
  glUniform1f(s->p_turned, turned ? 1.0f : 0.0f);
  glUniform1f(s->p_unit, (float)unit);
  glUniform1f(s->p_gain, (float)P_num(p, "exposure"));
  glUniform1f(s->p_fronts, (float)P_num(p, "fronts"));
  glUniform1f(s->p_glass, (float)(P_num(p, "glass") * glass));
  glUniform1f(s->p_density, (float)((s->stage.scene.index - 1) / 0.5));
  glUniform1f(s->p_grain, (float)P_num(p, "grain"));
  glUniform1f(s->p_dpr, (float)c->dpr);
  glUniform1i(s->p_octaves, OCTAVES[c->quality]);
  ss_fullscreen();
  for (int k = 2; k >= 0; k--) {
    glActiveTexture(GL_TEXTURE0 + k);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->step_prog);
  glDeleteProgram(s->present_prog);
  glDeleteFramebuffers(2, s->fbos);
  glDeleteTextures(2, s->state_tex);
  glDeleteTextures(2, s->paper_tex);
  glDeleteTextures(1, &s->material_tex);
  free(s->coming_data);
}

const ArtDesc ART = {
    .id = "059",
    .slug = "the-wave-enters-glass",
    .title = "The Wave Enters Glass",
    .title_ko = "유리에 든 파동",
    .statement =
        "Light itself cannot be seen from the side. What is seen is what it does to something. Here the "
        "something is a sheet of paper that pales where light has rested, and pieces of glass laid on it. "
        "In 1865 Maxwell wrote down how the electric and the magnetic field make each other in turn, and in "
        "glass the only thing that changes in his equations is one number: the wave is slower there. "
        "Snell’s law, the focus of a lens, the reflection in a window pane, the light that stays inside a "
        "fibre, the colours a crystal refuses: none of these is put into this work. The equations are "
        "stepped forward on a lattice, the glass is a region where the number is larger, and the bending, "
        "the gathering, the turning back and the trapping come out. The sheet is a blueprint because a "
        "blueprint is a drawing made by light and not by a hand.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the lattice is fixed; the present pass reads ctx->w/h/dpr/quality */
    .destroy = destroy,
};
