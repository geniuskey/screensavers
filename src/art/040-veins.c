/*
 * 040 Veins — port of gallery/src/artworks/040-veins (v1.0.0).
 * Runions et al. (2005) space colonisation on the CPU (venation.ts), drawn as
 * a blade mask, instanced vein lines (MAX blending) and a backlit composite.
 */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF /* keep the leaf bit-exact with the JS doubles */
#endif
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

static const char *BLADE_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec2 aPos;\n"
    "uniform vec2 uResolution;\n"
    "uniform vec2 uBase;\n"
    "uniform vec2 uTurn;     // cos, sin\n"
    "uniform float uSize;    // pixels per blade height × fraction grown\n"
    "void main() {\n"
    "  vec2 p = aPos * uSize;\n"
    "  vec2 r = uBase + vec2(p.x * uTurn.x + p.y * uTurn.y, -p.x * uTurn.y + p.y * uTurn.x);\n"
    "  gl_Position = vec4(r / uResolution * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *BLADE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "out vec4 o;\n"
    "void main() { o = vec4(1.0); }\n";

static const char *LINE_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aEnds;    // x0 y0 x1 y1, blade heights\n"
    "layout(location = 1) in vec4 aStyle;   // radius (blade heights), value, channel, soft\n"
    "uniform vec2 uResolution;\n"
    "uniform vec2 uBase;\n"
    "uniform vec2 uTurn;\n"
    "uniform float uSize;     // pixels per blade height\n"
    "uniform float uStretch;  // positions are multiplied by this (uniform growth, between steps)\n"
    "uniform float uFade;\n"
    "flat out vec2 vA;\n"
    "flat out vec2 vB;\n"
    "flat out vec3 vShape;   // radius px, strength, soft\n"
    "flat out vec4 vChannel;\n"
    "\n"
    "vec2 place(vec2 p) {\n"
    "  p *= uStretch * uSize;\n"
    "  return uBase + vec2(p.x * uTurn.x + p.y * uTurn.y, -p.x * uTurn.y + p.y * uTurn.x);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 a = place(aEnds.xy);\n"
    "  vec2 b = place(aEnds.zw);\n"
    "  float r = aStyle.x * uSize;\n"
    "  float strength = aStyle.y * uFade;\n"
    "  float soft = aStyle.w;\n"
    "  // A line thinner than a pixel is drawn a pixel wide and that much fainter.\n"
    "  if (soft < 0.5 && r < 0.5) {\n"
    "    strength *= mix(0.55, 1.0, r / 0.5);\n"
    "    r = 0.5;\n"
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
    "  vShape = vec3(r, strength, soft);\n"
    "  int c = int(aStyle.z + 0.5);\n"
    "  vChannel = vec4(c == 0, c == 1, c == 2, c == 3);\n"
    "  gl_Position = vec4(p / uResolution * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *LINE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "flat in vec2 vA;\n"
    "flat in vec2 vB;\n"
    "flat in vec3 vShape;\n"
    "flat in vec4 vChannel;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 d = vB - vA;\n"
    "  float h = clamp(dot(gl_FragCoord.xy - vA, d) / max(dot(d, d), 1e-8), 0.0, 1.0);\n"
    "  float dist = length(gl_FragCoord.xy - vA - d * h);\n"
    "  float cover;\n"
    "  if (vShape.z > 0.5) {\n"
    "    float q = dist / vShape.x;\n"
    "    cover = exp(-3.2 * q * q) * smoothstep(1.0, 0.7, q);\n"
    "  } else {\n"
    "    cover = clamp(vShape.x + 0.5 - dist, 0.0, 1.0);\n"
    "  }\n"
    "  o = vChannel * (vShape.y * cover);\n"
    "}\n";

static const char *LIGHT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uMask;    // r: this blade, g: the blade before\n"
    "uniform sampler2D uVeins;   // r: veins, g: new growth, b: veins of the leaf before, a: sources\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uResolution;\n"
    "uniform vec3 uBackground;\n"
    "uniform vec3 uThirst;\n"
    "uniform vec3 uLush;\n"
    "uniform vec3 uLushDeep;\n"
    "uniform float uLod;\n"
    "uniform float uEmerge;\n"
    "uniform vec3 uFresh;\n"
    "uniform vec3 uSource;\n"
    "uniform vec3 uAutumnA;\n"
    "uniform vec3 uAutumnB;\n"
    "uniform vec3 uAutumnVein;\n"
    "uniform vec3 uOldA;\n"
    "uniform vec3 uOldB;\n"
    "uniform vec3 uOldVein;\n"
    "uniform float uAutumn;\n"
    "uniform float uOldLamina;\n"
    "uniform float uOldVeins;\n"
    "uniform float uBloom;\n"
    "uniform float uAuxin;\n"
    "uniform float uFrame;\n"
    "uniform vec4 uLeaf;      // base x, base y, cos, sin: to find the place on the blade\n"
    "uniform float uLeafSize;\n"
    "uniform vec4 uOld;\n"
    "uniform float uOldSize;\n"
    "uniform vec3 uLight;     // x, y, radius\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float lattice(ivec2 p) {\n"
    "  return float(pcg(uint(p.x) * 1664525u + pcg(uint(p.y) + 1013904223u)) >> 8u) / 16777216.0;\n"
    "}\n"
    "float grain(vec2 p) {\n"
    "  ivec2 i = ivec2(floor(p));\n"
    "  vec2 f = fract(p);\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(lattice(i), lattice(i + ivec2(1, 0)), f.x), mix(lattice(i + ivec2(0, 1)), lattice(i + ivec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "vec2 onBlade(vec4 leaf, float size) {\n"
    "  vec2 q = gl_FragCoord.xy - leaf.xy;\n"
    "  return vec2(q.x * leaf.z - q.y * leaf.w, q.x * leaf.w + q.y * leaf.z) / size;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec4 m0 = texture(uMask, vUv);\n"
    "  vec4 m1 = textureLod(uMask, vUv, 1.5);\n"
    "  vec4 mNear = textureLod(uMask, vUv, uLod - 0.6);\n"
    "  vec4 mFar = textureLod(uMask, vUv, uLod + 2.2);\n"
    "  float blade = mix(m0.r, m1.r, 0.5) * uEmerge;\n"
    "  float before = mix(m0.g, m1.g, 0.5);\n"
    "\n"
    "  vec4 v0 = texture(uVeins, vUv);\n"
    "  vec4 v2 = textureLod(uVeins, vUv, 2.0);\n"
    "  vec4 v4 = textureLod(uVeins, vUv, 4.0);\n"
    "  vec4 vNear = textureLod(uVeins, vUv, uLod);\n"
    "  vec4 vFar = textureLod(uVeins, vUv, uLod + 2.0);\n"
    "\n"
    "  vec2 b = onBlade(uLeaf, uLeafSize);\n"
    "  float fine = grain(b * 210.0);\n"
    "  float coarse = grain(b * 13.0 + 7.3);\n"
    "  float patchy = grain(b * 41.0 + 3.1);\n"
    "  float tissue = 0.9 + 0.2 * fine;\n"
    "\n"
    "  // The light it is held against.\n"
    "  vec2 ld = (gl_FragCoord.xy - uLight.xy) / uLight.z;\n"
    "  float lit = exp(-dot(ld, ld));\n"
    "  float through = 0.62 + 0.6 * lit;\n"
    "\n"
    "  // Lamina: dim and blue where no vein has come yet, green where it is supplied.\n"
    "  float supply = smoothstep(0.002, 0.026, 0.45 * vNear.r + 0.55 * textureLod(uVeins, vUv, uLod + 1.0).r);\n"
    "  supply = max(supply, 0.82 * smoothstep(0.004, 0.022, vFar.r));\n"
    "  float trunk = smoothstep(0.03, 0.2, vFar.r);\n"
    "  vec3 lamina = mix(uThirst, mix(uLush, uLushDeep, 0.5 * trunk), supply) * (0.86 + 0.14 * smoothstep(0.0, 0.05, vNear.r));\n"
    "  float rim = 1.0 - smoothstep(0.5, 0.9, mNear.r);\n"
    "  lamina += uLush * 0.5 * rim;\n"
    "\n"
    "  // Autumn comes from the margin and from between the veins; the midrib is last.\n"
    "  float inward = smoothstep(0.55, 1.0, mFar.r);\n"
    "  float hold = clamp(0.45 * trunk + 0.3 * coarse + 0.25 * inward, 0.0, 1.0);\n"
    "  float turn = smoothstep(hold * 0.7, hold * 0.7 + 0.3, uAutumn) * step(0.0005, uAutumn) * (1.0 - 0.3 * trunk * (1.0 - rim));\n"
    "  float pale = clamp(-0.12 + 0.62 * coarse + 0.3 * patchy + 0.3 * trunk + 0.3 * inward - 0.3 * rim, 0.0, 1.0);\n"
    "  vec3 fall = mix(uAutumnA, uAutumnB, pale) + uAutumnB * 0.25 * rim;\n"
    "  lamina = mix(lamina, fall, turn) * tissue * through;\n"
    "\n"
    "  // Veins.\n"
    "  vec3 tone = texture(uLut, vec2(v0.r, 0.5)).rgb;\n"
    "  vec3 veins = mix(tone, uAutumnVein, 0.85 * turn) * v0.r;\n"
    "  vec3 haze = mix(texture(uLut, vec2(0.45, 0.5)).rgb, uAutumnB, turn) * (0.5 * v2.r + 0.45 * v4.r + 0.3 * vFar.r);\n"
    "  vec3 growth = uFresh * (v0.g + 0.7 * v2.g + 0.5 * v4.g);\n"
    "  vec3 asking = uSource * uAuxin * (v0.a + 0.35 * v2.a) * (1.0 - turn);\n"
    "\n"
    "  // The leaf before.\n"
    "  vec2 bo = onBlade(uOld, uOldSize);\n"
    "  float oc = grain(bo * 13.0 + 7.3);\n"
    "  float orim = 1.0 - smoothstep(0.5, 0.9, mNear.g);\n"
    "  float otrunk = smoothstep(0.03, 0.2, vFar.b);\n"
    "  float opale = clamp(-0.12 + 0.62 * oc + 0.3 * grain(bo * 41.0 + 3.1) + 0.3 * otrunk + 0.3 * smoothstep(0.55, 1.0, mFar.g) - 0.3 * orim, 0.0, 1.0);\n"
    "  vec3 oldLamina = (mix(uOldA, uOldB, opale) + uOldB * 0.25 * orim) * (0.9 + 0.2 * grain(bo * 210.0)) * through;\n"
    "  vec3 oldVeins = uOldVein * v0.b + uOldB * uBloom * (0.5 * v2.b + 0.45 * v4.b);\n"
    "\n"
    "  vec3 light = vec3(0.0);\n"
    "  light += before * uOldLamina * oldLamina * (1.0 - 0.75 * blade);\n"
    "  light += uOldVeins * oldVeins * (1.0 - 0.6 * blade);\n"
    "  light += blade * lamina;\n"
    "  light += uEmerge * (veins + uBloom * haze + growth + asking);\n"
    "\n"
    "  vec2 d = vUv - 0.5;\n"
    "  float edge = smoothstep(0.2, 1.0, dot(d, d) * 2.0);\n"
    "  vec3 ground = uBackground * (1.0 + 1.8 * lit) + uLush * 0.07 * lit;\n"
    "  ground *= 1.0 - 0.4 * edge;\n"
    "\n"
    "  vec3 room = max(vec3(1.0) - ground, vec3(1e-3));\n"
    "  vec3 c = vec3(1.0) - room * exp(-light / room);\n"
    "  float n = float(pcg(uint(gl_FragCoord.x) + pcg(uint(gl_FragCoord.y) + pcg(uint(uFrame)))) >> 8u) / 16777216.0;\n"
    "  c += (n - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

#define STATEMENT \
    "Nobody draws the veins of a leaf. There is no plan of them in the seed, and two leaves on " \
    "one twig never have the same ones. In 2005 Adam Runions, Przemysław Prusinkiewicz and " \
    "their colleagues showed how little is needed instead. A growing blade makes a hormone, " \
    "auxin, wherever it is not yet drained; a vein is the drain, and it grows towards whatever " \
    "undrained places are nearest; a place that has been reached stops asking. Nothing in this " \
    "says midrib, or branch, or loop. Yet a leaf that widens as it grows gets a midrib with " \
    "side veins, because the widening opens room beside the vein that is already there; a leaf " \
    "that stretches gets veins at right angles between its veins; and a leaf whose thirsty " \
    "places may call from both sides gets a net. This piece runs that procedure, as it was " \
    "published, on one leaf at a time, and shows it the way you would look at a real one: held " \
    "up, with the light behind. The pale points are the places still asking. The blade is dim " \
    "where nothing has come and green where it is fed. The thickness of every vein follows from " \
    "the number of ends beyond it, by the law Cecil Murray wrote for arteries in 1926. Then the " \
    "leaf is finished, which for a leaf means there is nowhere left to go, and it turns and is " \
    "let go. The shape of the venation is the record of where the leaf was thirsty, in the " \
    "order in which it was."

/* ─────────────────────────────── venation.ts ─────────────────────────────── */

#define D 0.005
#define G0 0.08
#define MAX_NODES 60000
#define MAX_SRC 8192
#define MAX_LOOPS 8192
#define CROWD (0.5 * D)
#define SPLIT (1.5 * D)
#define QUIET 16
#define SPARE 400

#define CELL 0.02
#define GX0 (-0.9)
#define GY0 (-0.5)
#define GW 90
#define GH 86
#define SQRT3 1.7320508075688772

enum { SH_OVATE, SH_CORDATE, SH_LANCEOLATE, SH_ROUND, SH_FAN, SH_LOBED };
enum { VN_OPEN, VN_CLOSED };
enum { GR_MARGINAL, GR_UNIFORM };

typedef struct { int shape, venation, growth; } Kind;

typedef struct {
  Kind k;
  double bs, bv, dk, darts, sigma;
} Settings;

static uint32_t v_hash32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static uint32_t v_key(uint32_t seed, int index, int strm) {
  return v_hash32(v_hash32(seed ^ 0x9e3779b9u) ^ v_hash32((uint32_t)index + 0x7f4a7c15u) ^
                  ((uint32_t)(strm + 1) * 0x632be5abu));
}

typedef struct { uint32_t a; } Stream;

static double v_next(Stream *s) {
  s->a += 0x6d2b79f5u;
  uint32_t a = s->a;
  uint32_t t = (a ^ (a >> 15)) * (1u | a);
  t = (t + (t ^ (t >> 7)) * (61u | t)) ^ t;
  return (double)(t ^ (t >> 14)) / 4294967296.0;
}

#define BLADE_MAX 192
typedef struct {
  int id;
  double px[BLADE_MAX], py[BLADE_MAX];
  int n;
  double minX, maxX, minY, maxY, kernelX, kernelY, area, stalk;
} Blade;

static const double H_OVATE[][3] = {{0, 0, 1},     {0.13, 0.045, 0}, {0.3, 0.19, 0}, {0.33, 0.42, 0},
                                    {0.23, 0.7, 0}, {0.09, 0.91, 0},  {0, 1, 1}};
static const double H_CORDATE[][3] = {{0, 0, 1},       {0.1, -0.085, 0}, {0.27, -0.1, 0},
                                      {0.42, 0.03, 0}, {0.46, 0.25, 0},  {0.36, 0.52, 0},
                                      {0.18, 0.8, 0},  {0, 1, 1}};
static const double H_LANCE[][3] = {{0, 0, 1},         {0.075, 0.12, 0}, {0.15, 0.34, 0},
                                    {0.155, 0.55, 0}, {0.1, 0.79, 0},   {0, 1, 1}};
static const double H_ROUND[][3] = {{0, -0.44, 0},           {0.19134, -0.40194, 0},
                                    {0.35355, -0.29355, 0},  {0.46194, -0.13134, 0},
                                    {0.5, 0.06, 0},          {0.46194, 0.25134, 0},
                                    {0.35355, 0.41355, 0},   {0.19134, 0.52194, 0},
                                    {0, 0.56, 0}};
static const double H_FAN[][3] = {{0, 0, 1},       {0.24, 0.19, 0},  {0.46, 0.43, 0},
                                  {0.59, 0.67, 0}, {0.52, 0.83, 0},  {0.35, 0.93, 0},
                                  {0.17, 0.975, 0}, {0.055, 0.94, 0}, {0, 0.72, 1}};
static const double H_LOBED[][3] = {{0, 0, 1},        {0.1, -0.045, 0}, {0.27, -0.06, 0}, {0.42, -0.02, 1},
                                    {0.36, 0.07, 0},  {0.25, 0.13, 0},  {0.44, 0.31, 0},  {0.66, 0.52, 1},
                                    {0.5, 0.56, 0},   {0.35, 0.58, 0},  {0.25, 0.58, 0},  {0.21, 0.73, 0},
                                    {0.16, 0.85, 0},  {0, 1, 1}};

typedef struct {
  const double (*half)[3];
  int m;
  double kernel, stalk, widen;
} OutlineDef;

static const OutlineDef OUTLINES[6] = {
    {H_OVATE, SS_COUNT(H_OVATE), 0, 0.16, 0.14},     {H_CORDATE, SS_COUNT(H_CORDATE), 0, 0.18, 0.1},
    {H_LANCE, SS_COUNT(H_LANCE), 0, 0.12, 0.16},     {H_ROUND, SS_COUNT(H_ROUND), 0.06, 0, 0.05},
    {H_FAN, SS_COUNT(H_FAN), 0, 0.2, 0.1},           {H_LOBED, SS_COUNT(H_LOBED), 0, 0.2, 0.08},
};

#define SPANS 6

static void make_blade(Blade *b, int id, Stream *rs) {
  const OutlineDef *def = &OUTLINES[id];
  const double(*half)[3] = def->half;
  int m = def->m;
  double widen = 1 + def->widen * (2 * v_next(rs) - 1);
  double cx[32], cy[32];
  int corner[32], k = 0;
  const double wobble = 0.008;
  for (int i = 0; i < m; i++) {
    double hx = half[i][0], hy = half[i][1];
    int onAxis = hx == 0;
    cx[k] = onAxis ? 0 : hx * widen + wobble * (2 * v_next(rs) - 1);
    cy[k] = onAxis ? hy : hy + wobble * (2 * v_next(rs) - 1);
    corner[k] = (int)half[i][2];
    k++;
  }
  double lean = 1 + 0.05 * (2 * v_next(rs) - 1);
  for (int i = m - 2; i >= 1; i--) {
    double hx = half[i][0], hy = half[i][1];
    cx[k] = -(hx * widen * lean + wobble * (2 * v_next(rs) - 1));
    cy[k] = hy + wobble * (2 * v_next(rs) - 1);
    corner[k] = (int)half[i][2];
    k++;
  }
  int n = k * SPANS, o = 0;
  for (int i = 0; i < k; i++) {
    int i1 = (i + 1) % k;
    int i0 = corner[i] ? i : (i + k - 1) % k;
    int i2 = corner[i1] ? i1 : (i + 2) % k;
    for (int s = 0; s < SPANS; s++) {
      double t = (double)s / SPANS;
      double t2 = t * t, t3 = t2 * t;
      double a = -0.5 * t3 + t2 - 0.5 * t;
      double bb = 1.5 * t3 - 2.5 * t2 + 1;
      double c = -1.5 * t3 + 2 * t2 + 0.5 * t;
      double d = 0.5 * t3 - 0.5 * t2;
      if ((cx[i] == 0 && cy[i] == 0) || (cx[i1] == 0 && cy[i1] == 0)) {
        b->px[o] = cx[i] + (cx[i1] - cx[i]) * t;
        b->py[o] = cy[i] + (cy[i1] - cy[i]) * t;
      } else {
        b->px[o] = a * cx[i0] + bb * cx[i] + c * cx[i1] + d * cx[i2];
        b->py[o] = a * cy[i0] + bb * cy[i] + c * cy[i1] + d * cy[i2];
      }
      o++;
    }
  }
  double minX = INFINITY, maxX = -INFINITY, minY = INFINITY, maxY = -INFINITY, twice = 0;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    twice += b->px[i] * b->py[j] - b->px[j] * b->py[i];
    if (b->px[i] < minX) minX = b->px[i];
    if (b->px[i] > maxX) maxX = b->px[i];
    if (b->py[i] < minY) minY = b->py[i];
    if (b->py[i] > maxY) maxY = b->py[i];
  }
  b->id = id;
  b->n = n;
  b->minX = minX; b->maxX = maxX; b->minY = minY; b->maxY = maxY;
  b->kernelX = 0;
  b->kernelY = def->kernel;
  b->area = fabs(twice) / 2;
  b->stalk = def->stalk;
}

static int blade_inside(const Blade *b, double x, double y, double g) {
  double u = x / g, v = y / g;
  if (u < b->minX || u > b->maxX || v < b->minY || v > b->maxY) return 0;
  int odd = 0;
  for (int i = 0, j = b->n - 1; i < b->n; j = i++) {
    double yi = b->py[i], yj = b->py[j];
    if ((yi > v) != (yj > v) && u < ((b->px[j] - b->px[i]) * (v - yi)) / (yj - yi) + b->px[i]) odd = !odd;
  }
  return odd;
}

static const Kind KINDS[7] = {
    {SH_OVATE, VN_CLOSED, GR_UNIFORM},  {SH_FAN, VN_OPEN, GR_MARGINAL},   {SH_CORDATE, VN_CLOSED, GR_MARGINAL},
    {SH_LANCEOLATE, VN_OPEN, GR_UNIFORM}, {SH_ROUND, VN_CLOSED, GR_MARGINAL}, {SH_LOBED, VN_OPEN, GR_MARGINAL},
    {SH_OVATE, VN_OPEN, GR_MARGINAL},
};

/* choice: −1 = any */
static Kind kind_of(uint32_t seed, int index, Kind choice) {
  uint32_t h = v_key(seed, 0, 7);
  int len = 7;
  int stride = 1 + (int)(h % (uint32_t)(len - 1));
  int at = ((((int)((h >> 8) % (uint32_t)len) + index * stride) % len) + len) % len;
  Kind k = KINDS[at];
  if (choice.shape >= 0) k.shape = choice.shape;
  if (choice.venation >= 0) k.venation = choice.venation;
  if (choice.growth >= 0) k.growth = choice.growth;
  return k;
}

static int sector_of(double dx, double dy) {
  return (dy >= 0 ? 4 : 0) | (SQRT3 * dx - dy >= 0 ? 2 : 0) | (SQRT3 * dx + dy >= 0 ? 1 : 0);
}

typedef struct Leaf Leaf;
typedef void (*ReachFn)(void *user, double x, double y);

struct Leaf {
  Settings settings;
  Blade blade;
  int growSteps;
  double g;
  int steps, done, quiet;

  int n;
  double x[MAX_NODES], y[MAX_NODES];
  int parent[MAX_NODES], kids[MAX_NODES], tips[MAX_NODES], born[MAX_NODES];

  int ns;
  double sx[MAX_SRC], sy[MAX_SRC];
  int sBorn[MAX_SRC];
  int placed, reached;

  int nl;
  int la[MAX_LOOPS], lb[MAX_LOOPS];

  ReachFn onReach;
  void *user;

  Stream rand;
  int head[GW * GH], next[MAX_NODES], sHead[GW * GH], sNext[MAX_SRC];
  int c0, c1, r0, r1;
  double dartCarry;
  double accX[MAX_NODES], accY[MAX_NODES], accD[MAX_NODES], accBX[MAX_NODES], accBY[MAX_NODES];
  int accN[MAX_NODES], touched[MAX_NODES];
  int nTouched;
  int nb[8];
  double nbD[8];
};

static double leaf_bbox_area(const Leaf *L) {
  return (L->blade.maxX - L->blade.minX) * (L->blade.maxY - L->blade.minY);
}

static int leaf_cell_of(double x, double y) {
  int c = (int)floor((x - GX0) / CELL);
  int r = (int)floor((y - GY0) / CELL);
  if (c < 0) c = 0;
  else if (c >= GW) c = GW - 1;
  if (r < 0) r = 0;
  else if (r >= GH) r = GH - 1;
  return r * GW + c;
}

static void leaf_insert(Leaf *L, int i) {
  int cell = leaf_cell_of(L->x[i], L->y[i]);
  L->next[i] = L->head[cell];
  L->head[cell] = i;
  int c = cell % GW, r = cell / GW;
  if (c < L->c0) L->c0 = c;
  if (c > L->c1) L->c1 = c;
  if (r < L->r0) L->r0 = r;
  if (r > L->r1) L->r1 = r;
}

static void leaf_rebuild(Leaf *L) {
  for (int i = 0; i < GW * GH; i++) L->head[i] = -1;
  L->c0 = GW; L->c1 = -1; L->r0 = GH; L->r1 = -1;
  for (int i = 0; i < L->n; i++) leaf_insert(L, i);
}

static int leaf_add_node(Leaf *L, double x, double y, int parent) {
  int i = L->n++;
  L->x[i] = x;
  L->y[i] = y;
  L->parent[i] = parent;
  L->kids[i] = 0;
  L->tips[i] = 1;
  L->born[i] = L->steps;
  L->accN[i] = 0;
  if (parent >= 0) {
    if (L->kids[parent]++ > 0)
      for (int v = parent; v >= 0; v = L->parent[v]) L->tips[v]++;
  }
  leaf_insert(L, i);
  return i;
}

static int imax(int a, int b) { return a > b ? a : b; }
static int imin(int a, int b) { return a < b ? a : b; }

static int leaf_crowded(const Leaf *L, double x, double y, double r2) {
  double r = sqrt(r2);
  int c0 = imax(L->c0, (int)floor((x - r - GX0) / CELL));
  int c1 = imin(L->c1, (int)floor((x + r - GX0) / CELL));
  int r0 = imax(L->r0, (int)floor((y - r - GY0) / CELL));
  int r1 = imin(L->r1, (int)floor((y + r - GY0) / CELL));
  for (int row = r0; row <= r1; row++)
    for (int col = c0; col <= c1; col++)
      for (int i = L->head[row * GW + col]; i >= 0; i = L->next[i]) {
        double dx = L->x[i] - x, dy = L->y[i] - y;
        if (dx * dx + dy * dy < r2) return 1;
      }
  return 0;
}

static int leaf_nearest(Leaf *L, double x, double y) {
  int pc = imin(GW - 1, imax(0, (int)floor((x - GX0) / CELL)));
  int pr = imin(GH - 1, imax(0, (int)floor((y - GY0) / CELL)));
  int best = -1;
  double bd = INFINITY;
  int reach = imax(imax(pc - L->c0, L->c1 - pc), imax(pr - L->r0, L->r1 - pr));
  for (int ring = 0; ring <= reach; ring++) {
    int rr0 = pr - ring, rr1 = pr + ring, cc0 = pc - ring, cc1 = pc + ring;
    for (int row = imax(rr0, L->r0); row <= imin(rr1, L->r1); row++) {
      int edge = row == rr0 || row == rr1;
      int stepCol = edge ? 1 : cc1 - cc0;
      for (int col = cc0; col <= cc1; col += stepCol > 0 ? stepCol : 1) {
        if (col < L->c0 || col > L->c1) continue;
        for (int i = L->head[row * GW + col]; i >= 0; i = L->next[i]) {
          double dx = L->x[i] - x, dy = L->y[i] - y;
          double d2 = dx * dx + dy * dy;
          if (d2 < bd || (d2 == bd && i < best)) {
            bd = d2;
            best = i;
          }
        }
      }
    }
    if (best >= 0 && bd <= ring * CELL * (ring * CELL)) break;
  }
  L->nbD[0] = bd;
  return best;
}

static int leaf_lune_occupied(const Leaf *L, double x, double y, int v, double d2) {
  double d = sqrt(d2);
  double vx = L->x[v], vy = L->y[v];
  int c0 = imax(L->c0, (int)floor((fmax(x, vx) - d - GX0) / CELL));
  int c1 = imin(L->c1, (int)floor((fmin(x, vx) + d - GX0) / CELL));
  int r0 = imax(L->r0, (int)floor((fmax(y, vy) - d - GY0) / CELL));
  int r1 = imin(L->r1, (int)floor((fmin(y, vy) + d - GY0) / CELL));
  for (int row = r0; row <= r1; row++)
    for (int col = c0; col <= c1; col++)
      for (int u = L->head[row * GW + col]; u >= 0; u = L->next[u]) {
        if (u == v) continue;
        double ax = L->x[u] - x, ay = L->y[u] - y;
        if (ax * ax + ay * ay > d2) continue;
        double bx = L->x[u] - vx, by = L->y[u] - vy;
        if (bx * bx + by * by <= d2) return 1;
      }
  return 0;
}

static int leaf_neighbours(Leaf *L, double x, double y) {
  int pc = imin(GW - 1, imax(0, (int)floor((x - GX0) / CELL)));
  int pr = imin(GH - 1, imax(0, (int)floor((y - GY0) / CELL)));
  int best[8];
  double bd[8];
  for (int s = 0; s < 8; s++) {
    best[s] = -1;
    bd[s] = INFINITY;
  }
  int reach = imax(imax(pc - L->c0, L->c1 - pc), imax(pr - L->r0, L->r1 - pr));
  for (int ring = 0; ring <= reach; ring++) {
    int rr0 = pr - ring, rr1 = pr + ring, cc0 = pc - ring, cc1 = pc + ring;
    for (int row = imax(rr0, L->r0); row <= imin(rr1, L->r1); row++) {
      int edge = row == rr0 || row == rr1;
      int stepCol = edge ? 1 : cc1 - cc0;
      for (int col = cc0; col <= cc1; col += stepCol > 0 ? stepCol : 1) {
        if (col < L->c0 || col > L->c1) continue;
        for (int i = L->head[row * GW + col]; i >= 0; i = L->next[i]) {
          double dx = L->x[i] - x, dy = L->y[i] - y;
          double d2 = dx * dx + dy * dy;
          int s = sector_of(dx, dy);
          if (d2 < bd[s] || (d2 == bd[s] && i < best[s])) {
            bd[s] = d2;
            best[s] = i;
          }
        }
      }
    }
    double limit = ring * CELL * (ring * CELL);
    int open = 0;
    for (int s = 0; s < 8; s++) {
      if (s == 1 || s == 6) continue;
      if (bd[s] > limit) {
        open = 1;
        break;
      }
    }
    if (!open) break;
  }
  int count = 0;
  for (int s = 0; s < 8; s++) {
    int v = best[s];
    if (v < 0) continue;
    double d2 = bd[s];
    int shut = 0;
    for (int t = 0; t < 8 && !shut; t++) {
      int u = best[t];
      if (u < 0 || u == v || bd[t] > d2) continue;
      double dx = L->x[u] - L->x[v], dy = L->y[u] - L->y[v];
      if (dx * dx + dy * dy <= d2) shut = 1;
    }
    if (!shut) shut = leaf_lune_occupied(L, x, y, v, d2);
    if (shut) continue;
    int at = count++;
    while (at > 0 && (L->nbD[at - 1] > d2 || (L->nbD[at - 1] == d2 && L->nb[at - 1] > v))) {
      L->nb[at] = L->nb[at - 1];
      L->nbD[at] = L->nbD[at - 1];
      at--;
    }
    L->nb[at] = v;
    L->nbD[at] = d2;
  }
  return count;
}

static void leaf_throw_darts(Leaf *L, long count) {
  const Blade *blade = &L->blade;
  double bs = L->settings.bs, bv = L->settings.bv, g = L->g;
  double bs2 = bs * bs, bv2 = bv * bv;
  double w = (blade->maxX - blade->minX) * g;
  double h = (blade->maxY - blade->minY) * g;
  double x0 = blade->minX * g, y0 = blade->minY * g;
  for (int i = 0; i < GW * GH; i++) L->sHead[i] = -1;
  for (int j = 0; j < L->ns; j++) {
    int cell = leaf_cell_of(L->sx[j], L->sy[j]);
    L->sNext[j] = L->sHead[cell];
    L->sHead[cell] = j;
  }
  for (long k = 0; k < count; k++) {
    double x = x0 + w * v_next(&L->rand);
    double y = y0 + h * v_next(&L->rand);
    if (L->ns >= MAX_SRC) continue;
    if (leaf_crowded(L, x, y, bv2)) continue;
    if (!blade_inside(blade, x, y, g)) continue;
    int c0 = imax(0, (int)floor((x - bs - GX0) / CELL));
    int c1 = imin(GW - 1, (int)floor((x + bs - GX0) / CELL));
    int r0 = imax(0, (int)floor((y - bs - GY0) / CELL));
    int r1 = imin(GH - 1, (int)floor((y + bs - GY0) / CELL));
    int reject = 0;
    for (int row = r0; row <= r1 && !reject; row++)
      for (int col = c0; col <= c1 && !reject; col++)
        for (int j = L->sHead[row * GW + col]; j >= 0; j = L->sNext[j]) {
          double dx = L->sx[j] - x, dy = L->sy[j] - y;
          if (dx * dx + dy * dy < bs2) {
            reject = 1;
            break;
          }
        }
    if (reject) continue;
    int j = L->ns++;
    L->sx[j] = x;
    L->sy[j] = y;
    L->sBorn[j] = L->steps;
    L->placed++;
    int cell = leaf_cell_of(x, y);
    L->sNext[j] = L->sHead[cell];
    L->sHead[cell] = j;
  }
}

static void leaf_remove_source(Leaf *L, int j) {
  if (L->onReach) L->onReach(L->user, L->sx[j], L->sy[j]);
  int last = --L->ns;
  L->sx[j] = L->sx[last];
  L->sy[j] = L->sy[last];
  L->sBorn[j] = L->sBorn[last];
  L->reached++;
}

static void leaf_pull(Leaf *L, int v, double x, double y, double d2) {
  double d = sqrt(d2);
  if (d <= 0) return;
  double ux = (x - L->x[v]) / d, uy = (y - L->y[v]) / d;
  if (L->accN[v] == 0) {
    L->touched[L->nTouched++] = v;
    L->accX[v] = ux;
    L->accY[v] = uy;
    L->accD[v] = d2;
    L->accBX[v] = ux;
    L->accBY[v] = uy;
  } else {
    L->accX[v] += ux;
    L->accY[v] += uy;
    if (d2 < L->accD[v]) {
      L->accD[v] = d2;
      L->accBX[v] = ux;
      L->accBY[v] = uy;
    }
  }
  L->accN[v]++;
}

static int leaf_akin(const Leaf *L, int a, int b) {
  int u = a;
  for (int i = 0; i <= 3 && u >= 0; i++, u = L->parent[u]) {
    int w = b;
    for (int j = 0; i + j <= 3 && w >= 0; j++, w = L->parent[w])
      if (u == w) return 1;
  }
  return 0;
}

static void leaf_stretch(Leaf *L, double f) {
  for (int i = 0; i < L->n; i++) {
    L->x[i] *= f;
    L->y[i] *= f;
  }
  for (int j = 0; j < L->ns; j++) {
    L->sx[j] *= f;
    L->sy[j] *= f;
  }
  double split2 = SPLIT * SPLIT;
  int n0 = L->n;
  for (int i = 1; i < n0 && L->n < MAX_NODES - 2; i++) {
    int p = L->parent[i];
    double dx = L->x[i] - L->x[p], dy = L->y[i] - L->y[p];
    if (dx * dx + dy * dy <= split2) continue;
    int m = L->n++;
    L->x[m] = 0.5 * (L->x[i] + L->x[p]);
    L->y[m] = 0.5 * (L->y[i] + L->y[p]);
    L->parent[m] = p;
    L->parent[i] = m;
    L->kids[m] = 1;
    L->tips[m] = L->tips[i];
    L->born[m] = L->born[i];
    L->accN[m] = 0;
  }
  leaf_rebuild(L);
}

static void leaf_step(Leaf *L) {
  if (L->done) return;
  const Settings *st = &L->settings;
  double dk2 = st->dk * st->dk;
  L->steps++;

  L->dartCarry += st->darts * leaf_bbox_area(L) * L->g * L->g;
  double count = floor(L->dartCarry);
  L->dartCarry -= count;
  leaf_throw_darts(L, (long)count);

  L->nTouched = 0;
  if (st->k.venation == VN_OPEN) {
    for (int j = L->ns - 1; j >= 0; j--) {
      int v = leaf_nearest(L, L->sx[j], L->sy[j]);
      if (v < 0) continue;
      if (L->nbD[0] <= dk2) leaf_remove_source(L, j);
      else leaf_pull(L, v, L->sx[j], L->sy[j], L->nbD[0]);
    }
  } else {
    for (int j = L->ns - 1; j >= 0; j--) {
      double x = L->sx[j], y = L->sy[j];
      int k = leaf_neighbours(L, x, y);
      if (k == 0) continue;
      int arrived = 0;
      for (int i = 0; i < k; i++)
        if (L->nbD[i] <= dk2) arrived++;
      if (arrived < k) {
        for (int i = 0; i < k; i++)
          if (L->nbD[i] > dk2) leaf_pull(L, L->nb[i], x, y, L->nbD[i]);
        continue;
      }
      int first = L->nb[0];
      int joined = -1;
      for (int i = 1; i < k; i++) {
        int v = L->nb[i];
        int apart = !leaf_akin(L, first, v);
        for (int h = 1; h < i && apart; h++)
          if (leaf_akin(L, L->nb[h], v)) apart = 0;
        if (!apart || L->n >= MAX_NODES - 2 || L->nl >= MAX_LOOPS) continue;
        if (joined < 0) joined = leaf_add_node(L, x, y, first);
        L->la[L->nl] = v;
        L->lb[L->nl] = joined;
        L->nl++;
      }
      leaf_remove_source(L, j);
    }
  }

  int before = L->n;
  double crowd2 = CROWD * CROWD;
  for (int t = 0; t < L->nTouched; t++) {
    int v = L->touched[t];
    L->accN[v] = 0;
    if (L->n >= MAX_NODES - 2) continue;
    double ax = L->accX[v], ay = L->accY[v];
    double len = sqrt(ax * ax + ay * ay);
    double px = 0, py = 0;
    int ok = 0;
    if (len > 1e-9) {
      px = L->x[v] + (D * ax) / len;
      py = L->y[v] + (D * ay) / len;
      ok = !leaf_crowded(L, px, py, crowd2) && blade_inside(&L->blade, px, py, L->g);
    }
    if (!ok) {
      px = L->x[v] + D * L->accBX[v];
      py = L->y[v] + D * L->accBY[v];
      ok = !leaf_crowded(L, px, py, crowd2) && blade_inside(&L->blade, px, py, L->g);
    }
    if (ok) leaf_add_node(L, px, py, v);
  }
  int grew = L->n > before;

  if (L->g < 1) {
    double g = fmin(1, G0 + (L->steps * (1 - G0)) / L->growSteps);
    if (st->k.growth == GR_UNIFORM) leaf_stretch(L, g / L->g);
    L->g = g;
  } else {
    L->quiet = grew ? 0 : L->quiet + 1;
    if (L->quiet >= QUIET) L->done = 1;
  }
  if (L->steps >= L->growSteps + SPARE || L->n >= MAX_NODES - 2) L->done = 1;
}

static void leaf_finish(Leaf *L) {
  while (!L->done) leaf_step(L);
}

/* Reinitialise a (large, reused) leaf: `new Leaf(seed, index, settings)`. */
static void leaf_init(Leaf *L, uint32_t seed, int index, const Settings *st) {
  L->settings = *st;
  Stream bs = {v_key(seed, index, 1)};
  make_blade(&L->blade, st->k.shape, &bs);
  L->rand.a = v_key(seed, index, 2);
  L->growSteps = imax(1, (int)ceil((1 - G0) / (st->sigma * D)));
  L->g = G0;
  L->steps = 0;
  L->done = 0;
  L->quiet = 0;
  L->n = 0;
  L->ns = 0;
  L->placed = L->reached = 0;
  L->nl = 0;
  L->onReach = NULL;
  L->user = NULL;
  for (int i = 0; i < GW * GH; i++) L->head[i] = -1;
  L->c0 = GW; L->c1 = -1; L->r0 = GH; L->r1 = -1;
  L->dartCarry = 0;
  L->nTouched = 0;
  leaf_add_node(L, 0, 0, -1);
  leaf_throw_darts(L, (long)fmax(24, ceil(st->darts * leaf_bbox_area(L) * G0 * G0 * 8)));
}

/* ─────────────────────────────── artwork.ts ──────────────────────────────── */

#define LEAST_STEPS 300
#define FALL 18.0
#define RISE 3
#define GLINT 40
#define GLINTS 1024
#define COOL 90.0
#define TIP_RADIUS 0.00062
#define PIVOT 300.0
#define SOURCE_RADIUS 0.0036
#define BLOOM 0.55
#define EMERGE 7.0
#define ZOOM 0.5

static const char *AUTUMNS[4][3] = {
    {"#a8590a", "#f6bc1c", "#fff3c2"},
    {"#8e1a0e", "#f0561e", "#ffe0b4"},
    {"#a04c08", "#f4a222", "#ffecc0"},
    {"#b03c08", "#f88a18", "#fff0bc"},
};

static const ParamDef PARAMS[] = {
    {"shape", P_STR, 0, "any"},   {"venation", P_STR, 0, "any"}, {"growth", P_STR, 0, "any"},
    {"bs", P_NUM, 0.8},           {"bv", P_NUM, 3},              {"dk", P_NUM, 3},
    {"darts", P_NUM, 5000},       {"sigma", P_NUM, 0.6},         {"murray", P_NUM, 3},
    {"growing", P_NUM, 70},       {"rest", P_NUM, 20},           {"weight", P_NUM, 1},
    {"auxin", P_NUM, 0.6},        {"palette", P_STR, 0, "aurora"},
};

static const RefDef REFS[] = {
    {200507, ""},
    {200507, "shape=round venation=closed growth=marginal"},
    {200507, "shape=ovate venation=closed growth=uniform"},
    {200507, "shape=fan venation=open growth=marginal sigma=3 palette=glacier"},
    {200507, "shape=cordate venation=closed growth=marginal bs=0.6 bv=1.5 dk=0.5 darts=8000 palette=rose"},
    {5, ""},
};

typedef struct { double x, y, cos, sin, size; } Pose;

typedef struct {
  int have;
  Blade blade;
  double lean;
  int autumn, count, fanCount;
  long since;
} Past;

typedef struct {
  const ArtCtx *ctx;
  Leaf *leaf;
  Kind kind;
  int index;
  long tick;
  double stride, clock;
  int *stepTick;
  int stepTickLen;
  double gBefore;
  long restAt;
  long restFrames;
  double lean;
  int autumn;
  Past past;
  float glintAt[GLINTS * 2];
  long glintTick[GLINTS];
  int glintHead;

  GLuint bladeProg, lineProg, lightProg, lut;
  GLuint lineVao[2], lineBuf[2], fanVao[2], fanBuf[2];
  long lineSize[2];
  int fanCount, fanDirty, pastDirty;
  float *pastLines;
  long pastLinesCap;
  float pastFan[2 * (BLADE_MAX + 2)];
  float *lines;
  long linesCap;
  float *radii;
  long radiiCap;
  GLuint maskTex, maskFbo, veinTex, veinFbo;
  float background[3], thirst[3], lush[3], lushDeep[3], fresh[3];

  GLint b_res, b_base, b_turn, b_size;
  GLint l_res, l_base, l_turn, l_size, l_stretch, l_fade;
  GLint u_mask, u_veins, u_lut, u_res, u_bg, u_thirst, u_lush, u_lushDeep, u_lod, u_emerge, u_fresh,
      u_source, u_autA, u_autB, u_autVein, u_oldA, u_oldB, u_oldVein, u_autumn, u_oldLamina, u_oldVeins,
      u_bloom, u_auxin, u_frame, u_leaf, u_leafSize, u_old, u_oldSize, u_light;
} State;

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }
static double smooth(double v) {
  double t = clamp01(v);
  return t * t * (3 - 2 * t);
}

static void release_targets(State *s) {
  if (s->maskFbo) glDeleteFramebuffers(1, &s->maskFbo);
  if (s->maskTex) glDeleteTextures(1, &s->maskTex);
  if (s->veinFbo) glDeleteFramebuffers(1, &s->veinFbo);
  if (s->veinTex) glDeleteTextures(1, &s->veinTex);
  s->maskFbo = s->veinFbo = s->maskTex = s->veinTex = 0;
}

static void allocate_targets(State *s) {
  release_targets(s);
  int w = s->ctx->w > 1 ? s->ctx->w : 1, h = s->ctx->h > 1 ? s->ctx->h : 1;
  s->maskTex = ss_texture(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  s->maskFbo = ss_fbo(s->maskTex);
  s->veinTex = ss_texture(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  s->veinFbo = ss_fbo(s->veinTex);
}

static void scale3(float o[3], const float c[3], double k) {
  for (int i = 0; i < 3; i++) o[i] = (float)(c[i] * k);
}

static void apply_palette(State *s) {
  const Palette *pal = ss_palette(P_str(&s->ctx->params, "palette"));
  const char *const *stops = pal->stops;
  int n = pal->nstops;
  float c0[3], c[3];
  ss_hex(pal->background, s->background);
  ss_sample_ramp(stops, n, 0.0, c0);
  for (int i = 0; i < 3; i++) c[i] = (float)(c0[i] + (s->background[i] - c0[i]) * 0.35);
  scale3(s->thirst, c, 0.55);
  ss_sample_ramp(stops, n, 0.68, c);
  scale3(s->lush, c, 0.5);
  ss_sample_ramp(stops, n, 0.5, c);
  scale3(s->lushDeep, c, 0.56);
  ss_sample_ramp(stops, n, 1, c);
  scale3(s->fresh, c, 0.9);
  uint8_t data[256 * 4];
  for (int i = 0; i < 256; i++) {
    ss_sample_ramp(stops, n, 0.34 + 0.66 * (i / 255.0), c);
    for (int k = 0; k < 3; k++) data[4 * i + k] = (uint8_t)floor(255 * c[k] + 0.5);
    data[4 * i + 3] = 255;
  }
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, data);
}

static int pick(const Params *p, const char *key, const char *const *names, int n) {
  for (int i = 0; i < n; i++)
    if (P_is(p, key, names[i])) return i;
  return -1;
}

static Kind choice_of(const Params *p) {
  static const char *SH[] = {"ovate", "cordate", "lanceolate", "round", "fan", "lobed"};
  static const char *VN[] = {"open", "closed"};
  static const char *GR[] = {"marginal", "uniform"};
  Kind k = {pick(p, "shape", SH, 6), pick(p, "venation", VN, 2), pick(p, "growth", GR, 2)};
  return k;
}

static void on_reach(void *user, double x, double y) {
  State *s = user;
  s->glintAt[2 * s->glintHead] = (float)x;
  s->glintAt[2 * s->glintHead + 1] = (float)y;
  s->glintTick[s->glintHead] = s->tick;
  s->glintHead = (s->glintHead + 1) % GLINTS;
}

static void sprout(State *s, int index) {
  const Params *p = &s->ctx->params;
  double ts = s->ctx->timestep;
  s->index = index;
  s->kind = kind_of(s->ctx->seed, index, choice_of(p));
  Settings st = {s->kind, P_num(p, "bs") / 100, P_num(p, "bv") / 100, P_num(p, "dk") / 100,
                 P_num(p, "darts"), P_num(p, "sigma")};
  Leaf *L = s->leaf;
  leaf_init(L, s->ctx->seed, index, &st);
  Stream look = {v_key(s->ctx->seed, index, 3)};
  s->lean = 2 * v_next(&look) - 1;
  s->autumn = (int)floor(v_next(&look) * 4) % 4;
  s->clock = 0;
  s->restAt = -1;
  long growFrames = (long)fmax(60, floor(P_num(p, "growing") / ts + 0.5));
  s->restFrames = (long)fmax(60, floor(P_num(p, "rest") / ts + 0.5));
  s->stride = fmax(1, growFrames / fmax(LEAST_STEPS, 1.4 * L->growSteps));
  int len = L->growSteps + 512;
  if (len > s->stepTickLen) {
    free(s->stepTick);
    s->stepTick = malloc(sizeof(int) * len);
  }
  s->stepTickLen = len;
  memset(s->stepTick, 0, sizeof(int) * len);
  s->stepTick[0] = (int)s->tick;
  s->gBefore = L->g;
  s->fanDirty = 1;
  if (index >= 0) {
    L->onReach = on_reach;
    L->user = s;
  }
}

static void fan_of(const Blade *b, float *out) {
  out[0] = (float)b->kernelX;
  out[1] = (float)b->kernelY;
  for (int i = 0; i <= b->n; i++) {
    out[2 + 2 * i] = (float)b->px[i % b->n];
    out[3 + 2 * i] = (float)b->py[i % b->n];
  }
}

static Pose pose_of(const State *s, const Blade *blade, double lean, double sway, double g) {
  double w = s->ctx->w, h = s->ctx->h;
  double over = fmin(1.36, fmax(0, (w / h - 0.85) * 0.62));
  double angle = (lean >= 0 ? 1 : -1) * over + 0.1 * lean;
  double c = cos(angle), sn = sin(angle);
  double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
#define SEE(X, Y)                                  \
  do {                                             \
    double rx = (X) * c + (Y) * sn;                \
    double ry = -(X) * sn + (Y) * c;               \
    if (rx < x0) x0 = rx;                          \
    if (rx > x1) x1 = rx;                          \
    if (ry < y0) y0 = ry;                          \
    if (ry > y1) y1 = ry;                          \
  } while (0)
  for (int i = 0; i < blade->n; i++) SEE(blade->px[i], blade->py[i]);
  SEE(0.0, -blade->stalk);
#undef SEE
  double size = fmin((0.88 * w) / (x1 - x0), (0.88 * h) / (y1 - y0)) * pow(g, -ZOOM);
  double a = angle + sway;
  Pose ps = {0.5 * w - 0.5 * (x0 + x1) * size * g, 0.5 * h - 0.5 * (y0 + y1) * size * g, cos(a), sin(a), size};
  return ps;
}

static int fill_veins(State *s, float *out, const Leaf *L, double now, int channel) {
  const Params *p = &s->ctx->params;
  int n = L->n;
  double exponent = P_num(p, "murray");
  double tip = TIP_RADIUS * P_num(p, "weight") * pow(PIVOT, 1.0 / 3 - 1 / exponent);
  int most = L->tips[0];
  if (s->radiiCap < most + 1) {
    free(s->radii);
    s->radiiCap = 2 * most + 16;
    s->radii = malloc(sizeof(float) * s->radiiCap);
  }
  float *radii = s->radii;
  for (int t = 1; t <= most; t++) radii[t] = (float)(tip * pow(t, 1 / exponent));
  double logMost = log(fmax(2, most));
  double stride = s->stride;
  int growing = now < 1e8;
  long o = 0;
  for (int i = 1; i < n; i++) {
    int pi = L->parent[i];
    double age = growing ? now - s->stepTick[L->born[i]] : 1e9;
    double run = age >= stride ? 1 : age <= 0 ? 0 : age / stride;
    double px = L->x[pi], py = L->y[pi];
    double order = log(L->tips[i]) / logMost;
    double warm = age < 4 * COOL ? exp(-age / COOL) : 0;
    out[o] = (float)px;
    out[o + 1] = (float)py;
    out[o + 2] = (float)(px + (L->x[i] - px) * run);
    out[o + 3] = (float)(py + (L->y[i] - py) * run);
    out[o + 4] = radii[L->tips[i]];
    out[o + 5] = (float)fmin(1, 0.36 + 0.64 * pow(order, 0.8) + 0.35 * warm);
    out[o + 6] = (float)channel;
    out[o + 7] = 0;
    o += 8;
  }
  for (int k = 0; k < L->nl; k++) {
    int a = L->la[k], b = L->lb[k];
    double age = growing ? now - s->stepTick[L->born[b]] : 1e9;
    double run = age >= stride ? 1 : age <= 0 ? 0 : age / stride;
    out[o] = (float)L->x[a];
    out[o + 1] = (float)L->y[a];
    out[o + 2] = (float)(L->x[a] + (L->x[b] - L->x[a]) * run);
    out[o + 3] = (float)(L->y[a] + (L->y[b] - L->y[a]) * run);
    out[o + 4] = fminf(radii[L->tips[a]], radii[L->tips[b]]);
    out[o + 5] = 0.36f;
    out[o + 6] = (float)channel;
    out[o + 7] = 0;
    o += 8;
  }
  if (L->blade.stalk > 0) {
    out[o] = 0;
    out[o + 1] = 0;
    out[o + 2] = 0;
    out[o + 3] = (float)(-L->blade.stalk * L->g);
    out[o + 4] = (float)(radii[most] * 1.08);
    out[o + 5] = 1;
    out[o + 6] = (float)channel;
    out[o + 7] = 0;
    o += 8;
  }
  return (int)(o / 8);
}

static void upload(State *s, int k, const float *data, long len, int count) {
  glBindBuffer(GL_ARRAY_BUFFER, s->lineBuf[k]);
  if (s->lineSize[k] < len) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(len * sizeof(float)), NULL, GL_DYNAMIC_DRAW);
    s->lineSize[k] = len;
  }
  if (count > 0) glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(8 * count * sizeof(float)), data);
}

static void keep(State *s) {
  const Leaf *L = s->leaf;
  long cap = 8L * (L->n + L->nl + 4);
  if (s->pastLinesCap < cap) {
    free(s->pastLines);
    s->pastLines = malloc(sizeof(float) * cap);
    s->pastLinesCap = cap;
  }
  int count = fill_veins(s, s->pastLines, L, 1e9, 2);
  fan_of(&L->blade, s->pastFan);
  s->past.have = 1;
  s->past.blade = L->blade;
  s->past.lean = s->lean;
  s->past.autumn = s->autumn;
  s->past.count = count;
  s->past.fanCount = L->blade.n + 2;
  s->past.since = s->tick;
  s->pastDirty = 1;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->leaf = malloc(sizeof(Leaf));

  s->bladeProg = ss_program(BLADE_VERTEX, BLADE_FRAGMENT);
  s->lineProg = ss_program(LINE_VERTEX, LINE_FRAGMENT);
  s->lightProg = ss_program(SS_FULLSCREEN_VERTEX, LIGHT_FRAGMENT);
#define U(prog, name, str) s->name = glGetUniformLocation(s->prog, str)
  U(bladeProg, b_res, "uResolution"); U(bladeProg, b_base, "uBase"); U(bladeProg, b_turn, "uTurn");
  U(bladeProg, b_size, "uSize");
  U(lineProg, l_res, "uResolution"); U(lineProg, l_base, "uBase"); U(lineProg, l_turn, "uTurn");
  U(lineProg, l_size, "uSize"); U(lineProg, l_stretch, "uStretch"); U(lineProg, l_fade, "uFade");
  U(lightProg, u_mask, "uMask"); U(lightProg, u_veins, "uVeins"); U(lightProg, u_lut, "uLut");
  U(lightProg, u_res, "uResolution"); U(lightProg, u_bg, "uBackground"); U(lightProg, u_thirst, "uThirst");
  U(lightProg, u_lush, "uLush"); U(lightProg, u_lushDeep, "uLushDeep"); U(lightProg, u_lod, "uLod");
  U(lightProg, u_emerge, "uEmerge"); U(lightProg, u_fresh, "uFresh"); U(lightProg, u_source, "uSource");
  U(lightProg, u_autA, "uAutumnA"); U(lightProg, u_autB, "uAutumnB"); U(lightProg, u_autVein, "uAutumnVein");
  U(lightProg, u_oldA, "uOldA"); U(lightProg, u_oldB, "uOldB"); U(lightProg, u_oldVein, "uOldVein");
  U(lightProg, u_autumn, "uAutumn"); U(lightProg, u_oldLamina, "uOldLamina");
  U(lightProg, u_oldVeins, "uOldVeins"); U(lightProg, u_bloom, "uBloom"); U(lightProg, u_auxin, "uAuxin");
  U(lightProg, u_frame, "uFrame"); U(lightProg, u_leaf, "uLeaf"); U(lightProg, u_leafSize, "uLeafSize");
  U(lightProg, u_old, "uOld"); U(lightProg, u_oldSize, "uOldSize"); U(lightProg, u_light, "uLight");
#undef U
  s->lut = ss_texture(256, 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);

  glGenVertexArrays(2, s->lineVao);
  glGenBuffers(2, s->lineBuf);
  glGenVertexArrays(2, s->fanVao);
  glGenBuffers(2, s->fanBuf);
  for (int k = 0; k < 2; k++) {
    glBindVertexArray(s->lineVao[k]);
    glBindBuffer(GL_ARRAY_BUFFER, s->lineBuf[k]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 32, (const void *)0);
    glVertexAttribDivisor(0, 1);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 32, (const void *)16);
    glVertexAttribDivisor(1, 1);
    glBindVertexArray(s->fanVao[k]);
    glBindBuffer(GL_ARRAY_BUFFER, s->fanBuf[k]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 8, (const void *)0);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  apply_palette(s);
  allocate_targets(s);

  s->linesCap = 8 * 4096;
  s->lines = malloc(sizeof(float) * s->linesCap);

  /* reset() */
  s->tick = 0;
  for (int k = 0; k < GLINTS; k++) s->glintTick[k] = -1000000000L;
  s->glintHead = 0;
  sprout(s, -1);
  leaf_finish(s->leaf);
  keep(s);
  sprout(s, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  Leaf *L = s->leaf;
  (void)f;
  s->tick++;
  if (s->restAt < 0) {
    s->clock++;
    for (int k = 0; k < 4 && s->clock >= s->stride && !L->done; k++) {
      s->clock -= s->stride;
      s->gBefore = L->g;
      leaf_step(L);
      if (L->steps < s->stepTickLen) s->stepTick[L->steps] = (int)s->tick;
    }
    if (L->done) s->restAt = s->tick;
  } else if (s->tick - s->restAt >= s->restFrames) {
    keep(s);
    sprout(s, s->index + 1);
  }
}

static void set3(GLint loc, const float c[3]) { glUniform3f(loc, c[0], c[1], c[2]); }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  Leaf *L = s->leaf;
  int W = c->w, H = c->h;
  double ts = c->timestep;
  double now = s->tick + f->alpha;
  double seconds = now * ts;
  int low = c->quality == Q_LOW;
  int resting = s->restAt >= 0;

  double sinceStep = resting ? 1 : clamp01((now - s->stepTick[imin(L->steps, s->stepTickLen - 1)]) / s->stride);
  double g = s->gBefore + (L->g - s->gBefore) * sinceStep;
  int uniform = L->settings.k.growth == GR_UNIFORM;
  double stretch = uniform ? g / L->g : 1;

  double sway = 0.014 * sin(SS_TAU * fmod(seconds / 47, 1)) + 0.006 * sin(SS_TAU * fmod(seconds / 19, 1));
  Pose pose = pose_of(s, &L->blade, s->lean, sway, g);
  pose.x += 0.006 * pose.size * sin(SS_TAU * fmod(seconds / 61, 1));
  pose.y += 0.005 * pose.size * sin(SS_TAU * fmod(seconds / 83, 1));

  /* 1 — this leaf: veins, new growth, sources. */
  long capacity = 8L * (2 * L->n + L->nl + L->ns + GLINTS + 8);
  if (s->linesCap < capacity) {
    free(s->lines);
    s->linesCap = capacity + 8 * 4096;
    s->lines = malloc(sizeof(float) * s->linesCap);
  }
  float *lines = s->lines;
  int count = fill_veins(s, lines, L, resting ? 1e9 : now, 0);
#define DOT(X, Y, R, V, CH)            \
  do {                                 \
    long o_ = 8L * count++;            \
    lines[o_] = (float)(X);            \
    lines[o_ + 1] = (float)(Y);        \
    lines[o_ + 2] = (float)(X);        \
    lines[o_ + 3] = (float)(Y);        \
    lines[o_ + 4] = (float)(R);        \
    lines[o_ + 5] = (float)(V);        \
    lines[o_ + 6] = (float)(CH);       \
    lines[o_ + 7] = 1;                 \
  } while (0)
  if (!resting) {
    int inOrder = L->settings.k.growth == GR_MARGINAL;
    int edges = L->n - 1;
    for (int e = edges - 1; e >= 0; e--) {
      double age = now - s->stepTick[L->born[e + 1]];
      if (age > 2.5 * COOL) {
        if (inOrder) break;
        continue;
      }
      long k = 8L * e;
      long o = 8L * count++;
      lines[o] = lines[k];
      lines[o + 1] = lines[k + 1];
      lines[o + 2] = lines[k + 2];
      lines[o + 3] = lines[k + 3];
      lines[o + 4] = lines[k + 4] + 0.0035f;
      lines[o + 5] = (float)(0.55 * exp(-fmax(0, age) / COOL));
      lines[o + 6] = 1;
      lines[o + 7] = 1;
    }
  }
  double auxin = P_num(p, "auxin");
  if (auxin > 0) {
    double leaving = resting ? 1 - smooth((now - s->restAt) / (0.25 * s->restFrames)) : 1;
    for (int j = 0; j < L->ns; j++) {
      double age = (now - s->stepTick[imin(L->sBorn[j], s->stepTickLen - 1)]) / (RISE * s->stride);
      DOT(L->sx[j], L->sy[j], SOURCE_RADIUS, clamp01(age) * leaving, 3);
    }
    for (int k = 0; k < GLINTS; k++) {
      double age = now - s->glintTick[k];
      if (age >= GLINT || age < 0) continue;
      double left = 1 - age / GLINT;
      DOT(s->glintAt[2 * k], s->glintAt[2 * k + 1], SOURCE_RADIUS * (1 + 1.6 * (1 - left)), 0.7 * left * left, 1);
    }
  }
#undef DOT
  upload(s, 0, lines, s->linesCap, count);

  /* 2 — the leaf before. */
  Past *past = &s->past;
  Pose oldPose = pose;
  int haveOld = 0;
  double oldLamina = 0, oldVeins = 0;
  if (past->have) {
    double t = (now - past->since) / (FALL / ts);
    if (t < 1) {
      double side = past->lean >= 0 ? 1 : -1;
      oldPose = pose_of(s, &past->blade, past->lean, sway * (1 - t) + side * 0.16 * t * t, 1);
      oldPose.y -= 0.16 * oldPose.size * t * t;
      oldPose.x += side * 0.03 * oldPose.size * t * t;
      haveOld = 1;
      oldLamina = 1 - smooth(t / 0.6);
      oldVeins = 1 - smooth((t - 0.25) / 0.75);
      if (s->pastDirty) {
        upload(s, 1, s->pastLines, s->pastLinesCap, past->count);
        glBindBuffer(GL_ARRAY_BUFFER, s->fanBuf[1]);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 2 * past->fanCount), s->pastFan,
                     GL_STATIC_DRAW);
        s->pastDirty = 0;
      }
    }
  }
  if (s->fanDirty) {
    float fan[2 * (BLADE_MAX + 2)];
    fan_of(&L->blade, fan);
    s->fanCount = L->blade.n + 2;
    glBindBuffer(GL_ARRAY_BUFFER, s->fanBuf[0]);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 2 * s->fanCount), fan, GL_STATIC_DRAW);
    s->fanDirty = 0;
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  /* 3 — the blades. */
  glDisable(GL_BLEND);
  glBindFramebuffer(GL_FRAMEBUFFER, s->maskFbo);
  glViewport(0, 0, W, H);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glUseProgram(s->bladeProg);
  glUniform2f(s->b_res, (float)W, (float)H);
  if (haveOld) {
    glColorMask(GL_FALSE, GL_TRUE, GL_FALSE, GL_FALSE);
    glUniform2f(s->b_base, (float)oldPose.x, (float)oldPose.y);
    glUniform2f(s->b_turn, (float)oldPose.cos, (float)oldPose.sin);
    glUniform1f(s->b_size, (float)oldPose.size);
    glBindVertexArray(s->fanVao[1]);
    glDrawArrays(GL_TRIANGLE_FAN, 0, past->fanCount);
  }
  glColorMask(GL_TRUE, GL_FALSE, GL_FALSE, GL_FALSE);
  glUniform2f(s->b_base, (float)pose.x, (float)pose.y);
  glUniform2f(s->b_turn, (float)pose.cos, (float)pose.sin);
  glUniform1f(s->b_size, (float)(pose.size * g));
  glBindVertexArray(s->fanVao[0]);
  glDrawArrays(GL_TRIANGLE_FAN, 0, s->fanCount);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

  /* 4 — the veins. Lines never add up: where two cross, the lighter is seen. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->veinFbo);
  glClear(GL_COLOR_BUFFER_BIT);
  glUseProgram(s->lineProg);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  glBlendEquation(GL_MAX);
  glUniform2f(s->l_res, (float)W, (float)H);
  if (haveOld && oldVeins > 0) {
    glUniform2f(s->l_base, (float)oldPose.x, (float)oldPose.y);
    glUniform2f(s->l_turn, (float)oldPose.cos, (float)oldPose.sin);
    glUniform1f(s->l_size, (float)oldPose.size);
    glUniform1f(s->l_stretch, 1);
    glUniform1f(s->l_fade, 1);
    glBindVertexArray(s->lineVao[1]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, past->count);
  }
  glUniform2f(s->l_base, (float)pose.x, (float)pose.y);
  glUniform2f(s->l_turn, (float)pose.cos, (float)pose.sin);
  glUniform1f(s->l_size, (float)pose.size);
  glUniform1f(s->l_stretch, (float)stretch);
  glUniform1f(s->l_fade, 1);
  glBindVertexArray(s->lineVao[0]);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);
  glBindVertexArray(0);
  glBlendEquation(GL_FUNC_ADD);
  glDisable(GL_BLEND);

  /* 5 — the light through it. */
  double turning = resting ? smooth(((now - s->restAt) / (double)s->restFrames - 0.12) / 0.7) : 0;
  const char *const *autumn = AUTUMNS[s->autumn];
  const char *const *old = AUTUMNS[past->have ? past->autumn : 0];
  double span = W < H ? W : H;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glUseProgram(s->lightProg);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->maskTex);
  glGenerateMipmap(GL_TEXTURE_2D);
  glUniform1i(s->u_mask, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->veinTex);
  glGenerateMipmap(GL_TEXTURE_2D);
  glUniform1i(s->u_veins, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->u_lut, 2);
  glUniform2f(s->u_res, (float)W, (float)H);
  set3(s->u_bg, s->background);
  set3(s->u_thirst, s->thirst);
  set3(s->u_lush, s->lush);
  set3(s->u_lushDeep, s->lushDeep);
  glUniform1f(s->u_lod, (float)log2(fmax(2, 0.022 * pose.size)));
  glUniform1f(s->u_emerge, (float)smooth((now - s->stepTick[0]) / (EMERGE / ts)));
  set3(s->u_fresh, s->fresh);
  float src[3] = {(float)(s->fresh[0] + (1 - s->fresh[0]) * 0.5), (float)(s->fresh[1] + (0.9 - s->fresh[1]) * 0.5),
                  (float)(s->fresh[2] + (0.7 - s->fresh[2]) * 0.5)};
  set3(s->u_source, src);
  float col[3], sc[3];
  ss_hex(autumn[0], col); scale3(sc, col, 0.72); set3(s->u_autA, sc);
  ss_hex(autumn[1], col); scale3(sc, col, 0.82); set3(s->u_autB, sc);
  ss_hex(autumn[2], col); set3(s->u_autVein, col);
  ss_hex(old[0], col); scale3(sc, col, 0.72); set3(s->u_oldA, sc);
  ss_hex(old[1], col); scale3(sc, col, 0.82); set3(s->u_oldB, sc);
  ss_hex(old[2], col); set3(s->u_oldVein, col);
  glUniform1f(s->u_autumn, (float)turning);
  glUniform1f(s->u_oldLamina, (float)oldLamina);
  glUniform1f(s->u_oldVeins, (float)oldVeins);
  glUniform1f(s->u_bloom, low ? 0.0f : (float)BLOOM);
  glUniform1f(s->u_auxin, (float)auxin);
  glUniform1f(s->u_frame, (float)(f->frame % 251));
  glUniform4f(s->u_leaf, (float)pose.x, (float)pose.y, (float)pose.cos, (float)pose.sin);
  glUniform1f(s->u_leafSize, (float)(pose.size * (uniform ? g : 1)));
  glUniform4f(s->u_old, (float)oldPose.x, (float)oldPose.y, (float)oldPose.cos, (float)oldPose.sin);
  glUniform1f(s->u_oldSize, (float)oldPose.size);
  glUniform3f(s->u_light, (float)(0.5 * W), (float)(0.54 * H), (float)(0.62 * span));
  ss_fullscreen();
  glBindVertexArray(0);
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_targets(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release_targets(s);
  glDeleteProgram(s->bladeProg);
  glDeleteProgram(s->lineProg);
  glDeleteProgram(s->lightProg);
  glDeleteTextures(1, &s->lut);
  glDeleteVertexArrays(2, s->lineVao);
  glDeleteVertexArrays(2, s->fanVao);
  glDeleteBuffers(2, s->lineBuf);
  glDeleteBuffers(2, s->fanBuf);
  free(s->leaf);
  free(s->stepTick);
  free(s->pastLines);
  free(s->lines);
  free(s->radii);
}

const ArtDesc ART = {
    .id = "040",
    .slug = "veins",
    .title = "Veins",
    .title_ko = "잎맥",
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
