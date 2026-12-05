/*
 * 012 Collective Intelligence — port of gallery/src/artworks/012-collective-intelligence.
 * Renderer: boids simulated on the CPU in doubles (boids.ts, line for line);
 * instanced bird silhouettes and wakes summed into an RG16F density buffer,
 * then a sky/haze/ink present pass.
 */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF /* the flock is specified bit-exactly: no fused multiply-add */
#endif
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ─────────────────────────────── constants ─────────────────────────────── */

#define TEMPO 0.72
#define CAMERA_DISTANCE 7.5
#define ROOST_WANDER 0.6
#define HALF_HEIGHT 1.0
static const double FLOCK_HALF[2] = {1.2, 0.58};
static const double FOCUS_TRAVEL[2] = {1.7, 0.36};
#define DEPTH_FAR (-1.3)
#define DEPTH_NEAR 1.3
#define BODY_LENGTH 0.46
#define WING_SPAN 0.76
#define FLAP_HZ 4.2
#define FLAP_WRAP 64
#define FLOATS_PER_BIRD 9
#define TRAIL_SLOTS 64

/* boids.ts */
#define MAX_NEIGHBOURS 24
#define REFRESH 4
#define REFERENCE_SPACING 0.0375
#define REFERENCE_COUNT 5000
#define SEPARATION_RADIUS 1.3
#define CRUISE_SPEED 0.42
#define MIN_SPEED 0.6
#define MAX_SPEED 1.55
#define MAX_STEER 2.6
#define W_SEPARATION 2.0
#define W_ALIGNMENT 4.5
#define W_COHESION 0.55
#define W_SPEED 2.0
#define W_NOISE 0.6
#define NOISE_MEMORY 0.8
static const double ROOST_RADIUS[3] = {1.1, 0.6, 0.8};
static const double ROOST_TRAVEL[3] = {1.5, 0.3, 0.42};
#define ROOST_FREE 0.5
#define W_ROOST 1.15
#define W_GUST 0.9
#define GUST_K (1.0 / 1.7)
static const double HARD_BOUNDS[3] = {4.2, 2.4, 3.0};
#define PREDATOR_PERIOD 31
#define PREDATOR_SPEED 2.1
#define PREDATOR_TURN 1.1
#define PREDATOR_RADIUS 0.3
#define W_FLEE 6.5
static const double WORLD_UP[3] = {0, 0.9135, -0.4067};
#define FOCUS_RATE 1.4
#define BANK_GAIN 0.75
#define BANK_RATE 7
static const int GRID_MAX[3] = {96, 56, 80};
static const double PATH_PERIODS[6] = {37, 61, 29, 47, 43, 71};

/* ──────────────────────────────── shaders ──────────────────────────────── */

static const char *BIRD_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec3 aPos;\n"
    "layout(location = 1) in vec3 aVel;\n"
    "layout(location = 2) in vec3 aUp;\n"
    "uniform float uLead;\n"
    "uniform vec2 uSize;\n"
    "uniform float uFlap;\n"
    "uniform float uDpr;\n"
    "flat out vec2 vNose;\n"
    "flat out vec2 vTail;\n"
    "flat out vec2 vShoulder;\n"
    "flat out vec2 vRoot;\n"
    "flat out vec2 vTipL;\n"
    "flat out vec2 vTipR;\n"
    "flat out vec4 vShape; // body radius (px), body weight, left wing weight, right wing weight\n"
    "flat out vec2 vInk;   // weight, tone\n"
    "\n"
    "uniform vec2 uCam;\n"
    "uniform vec2 uProj;\n"
    "uniform float uDist;\n"
    "uniform vec2 uHalfRes;\n"
    "uniform vec2 uDepth;\n"
    "\n"
    "vec2 toPixels(vec3 p) {\n"
    "  float s = uDist / (uDist - p.z);\n"
    "  return ((p.xy - uCam) * s * uProj + 1.0) * uHalfRes;\n"
    "}\n"
    "\n"
    "// Far birds are paler: x = how much ink, y = nearness 0‥1.\n"
    "vec2 depthInk(float z) {\n"
    "  float near = clamp((z - uDepth.x) / (uDepth.y - uDepth.x), 0.0, 1.0);\n"
    "  return vec2(mix(0.42, 1.0, near), near);\n"
    "}\n"
    "\n"
    "// A shape thinner than a pixel is drawn one pixel soft; scale it back to its true area.\n"
    "float thin(float t) {\n"
    "  float a = 0.5 + 0.5 * min(t, 1.0);\n"
    "  return min(1.0, t / (a * a));\n"
    "}\n"
    "\n"
    "float hash(uint n) {\n"
    "  n = (n ^ 61u) ^ (n >> 16u); n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;\n"
    "  return float(n >> 8u) / 16777216.0;\n"
    "}\n"
    "\n"
    "float wingWeight(vec2 a, vec2 b, vec2 c) {\n"
    "  vec2 e0 = b - a;\n"
    "  vec2 e1 = c - a;\n"
    "  vec2 e2 = c - b;\n"
    "  float area = abs(e0.x * e1.y - e0.y * e1.x);\n"
    "  float longest = sqrt(max(dot(e0, e0), max(dot(e1, e1), dot(e2, e2))));\n"
    "  return thin(0.6 * area / max(longest, 1e-3));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  uint id = uint(gl_InstanceID);\n"
    "  float h0 = hash(id * 747796405u + 2891336453u);\n"
    "  float h1 = hash(id * 2654435761u + 97u);\n"
    "  float h2 = hash(id ^ 0x9e3779b9u);\n"
    "\n"
    "  vec3 p = aPos + aVel * uLead;\n"
    "  vec3 f = normalize(aVel);\n"
    "  vec3 up = aUp - f * dot(aUp, f);\n"
    "  float ul = length(up);\n"
    "  up = ul > 1e-4 ? up / ul : vec3(0.0, 1.0, 0.0);\n"
    "  vec3 right = cross(f, up);\n"
    "\n"
    "  float size = mix(0.86, 1.16, h0);\n"
    "  float len = uSize.x * size;\n"
    "  float span = uSize.y * size;\n"
    "  // Each bird beats at one of three rates so the flock never flaps in step.\n"
    "  float rate = 0.875 + 0.125 * floor(h1 * 3.0);\n"
    "  float beat = sin(6.2831853 * (uFlap * rate + h2));\n"
    "  float lift = 0.6 * beat + 0.1;\n"
    "  vec3 wing = right * cos(lift) * (0.5 * span);\n"
    "  vec3 rise = up * sin(lift) * (0.5 * span);\n"
    "\n"
    "  vec3 nose = p + f * (0.5 * len);\n"
    "  vec3 tail = p - f * (0.5 * len);\n"
    "  vec3 shoulder = p + f * (0.34 * len);\n"
    "  vec3 root = p - f * (0.1 * len);\n"
    "  vec3 sweep = p - f * (0.24 * len) + rise;\n"
    "\n"
    "  vNose = toPixels(nose);\n"
    "  vTail = toPixels(tail);\n"
    "  vShoulder = toPixels(shoulder);\n"
    "  vRoot = toPixels(root);\n"
    "  vTipL = toPixels(sweep - wing);\n"
    "  vTipR = toPixels(sweep + wing);\n"
    "\n"
    "  float s = uDist / (uDist - p.z);\n"
    "  float radius = 0.09 * len * s * uProj.y * uHalfRes.y;\n"
    "  float minRadius = 0.42 * uDpr;\n"
    "  vShape = vec4(\n"
    "    max(radius, minRadius),\n"
    "    min(1.0, radius / minRadius),\n"
    "    wingWeight(vShoulder, vTipL, vRoot),\n"
    "    wingWeight(vShoulder, vTipR, vRoot)\n"
    "  );\n"
    "  vInk = depthInk(p.z);\n"
    "\n"
    "  vec2 lo = min(min(vNose, vTail), min(vTipL, vTipR));\n"
    "  vec2 hi = max(max(vNose, vTail), max(vTipL, vTipR));\n"
    "  float pad = vShape.x + 1.5;\n"
    "  vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1));\n"
    "  vec2 pixel = mix(lo - pad, hi + pad, corner);\n"
    "  gl_Position = vec4(pixel / uHalfRes - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *BIRD_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "flat in vec2 vNose;\n"
    "flat in vec2 vTail;\n"
    "flat in vec2 vShoulder;\n"
    "flat in vec2 vRoot;\n"
    "flat in vec2 vTipL;\n"
    "flat in vec2 vTipR;\n"
    "flat in vec4 vShape;\n"
    "flat in vec2 vInk;\n"
    "uniform float uDeposit;\n"
    "out vec4 o;\n"
    "\n"
    "float segment(vec2 p, vec2 a, vec2 b) {\n"
    "  vec2 pa = p - a;\n"
    "  vec2 ba = b - a;\n"
    "  float t = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);\n"
    "  return length(pa - ba * t);\n"
    "}\n"
    "\n"
    "// Signed distance to a triangle (negative inside), any winding.\n"
    "float triangle(vec2 p, vec2 a, vec2 b, vec2 c) {\n"
    "  vec2 e0 = b - a;\n"
    "  vec2 e1 = c - b;\n"
    "  vec2 e2 = a - c;\n"
    "  vec2 v0 = p - a;\n"
    "  vec2 v1 = p - b;\n"
    "  vec2 v2 = p - c;\n"
    "  vec2 q0 = v0 - e0 * clamp(dot(v0, e0) / max(dot(e0, e0), 1e-6), 0.0, 1.0);\n"
    "  vec2 q1 = v1 - e1 * clamp(dot(v1, e1) / max(dot(e1, e1), 1e-6), 0.0, 1.0);\n"
    "  vec2 q2 = v2 - e2 * clamp(dot(v2, e2) / max(dot(e2, e2), 1e-6), 0.0, 1.0);\n"
    "  float s = e0.x * e2.y - e0.y * e2.x >= 0.0 ? 1.0 : -1.0;\n"
    "  vec2 d = min(\n"
    "    min(vec2(dot(q0, q0), s * (v0.x * e0.y - v0.y * e0.x)), vec2(dot(q1, q1), s * (v1.x * e1.y - v1.y * e1.x))),\n"
    "    vec2(dot(q2, q2), s * (v2.x * e2.y - v2.y * e2.x))\n"
    "  );\n"
    "  return -sqrt(d.x) * sign(d.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = gl_FragCoord.xy;\n"
    "  float body = clamp(0.5 + vShape.x - segment(p, vNose, vTail), 0.0, 1.0) * vShape.y;\n"
    "  float left = clamp(0.5 - triangle(p, vShoulder, vTipL, vRoot), 0.0, 1.0) * vShape.z;\n"
    "  float right = clamp(0.5 - triangle(p, vShoulder, vTipR, vRoot), 0.0, 1.0) * vShape.w;\n"
    "  float cover = max(body, max(left, right));\n"
    "  o = vec4(cover * vInk.x, cover * vInk.x * vInk.y, 0.0, 0.0) * uDeposit;\n"
    "}\n";

static const char *TRAIL_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec3 aOlder;\n"
    "layout(location = 1) in vec3 aNewer;\n"
    "uniform int uCount;\n"
    "uniform int uSlots;\n"
    "uniform int uHead;\n"
    "uniform int uLength;\n"
    "uniform float uWidth;\n"
    "uniform float uStrength;\n"
    "out vec2 vEdge;   // signed distance across (px), half width (px)\n"
    "out vec2 vWeight; // ink, ink × tone\n"
    "\n"
    "uniform vec2 uCam;\n"
    "uniform vec2 uProj;\n"
    "uniform float uDist;\n"
    "uniform vec2 uHalfRes;\n"
    "uniform vec2 uDepth;\n"
    "\n"
    "vec2 toPixels(vec3 p) {\n"
    "  float s = uDist / (uDist - p.z);\n"
    "  return ((p.xy - uCam) * s * uProj + 1.0) * uHalfRes;\n"
    "}\n"
    "\n"
    "// Far birds are paler: x = how much ink, y = nearness 0‥1.\n"
    "vec2 depthInk(float z) {\n"
    "  float near = clamp((z - uDepth.x) / (uDepth.y - uDepth.x), 0.0, 1.0);\n"
    "  return vec2(mix(0.42, 1.0, near), near);\n"
    "}\n"
    "\n"
    "// A shape thinner than a pixel is drawn one pixel soft; scale it back to its true area.\n"
    "float thin(float t) {\n"
    "  float a = 0.5 + 0.5 * min(t, 1.0);\n"
    "  return min(1.0, t / (a * a));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vEdge = vec2(0.0, 1.0);\n"
    "  vWeight = vec2(0.0);\n"
    "  gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "  int slot = gl_InstanceID / uCount;\n"
    "  // Steps between this segment's newer end and the present.\n"
    "  int age = (uHead - slot - 1 + 2 * uSlots) % uSlots;\n"
    "  if (slot == uHead || age >= uLength) return;\n"
    "\n"
    "  float along = float(gl_VertexID >> 1);\n"
    "  float side = float(gl_VertexID & 1) * 2.0 - 1.0;\n"
    "  vec2 a = toPixels(aOlder);\n"
    "  vec2 b = toPixels(aNewer);\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 dir = len > 1e-4 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 normal = vec2(-dir.y, dir.x);\n"
    "  // The wake thins and pales toward its old end.\n"
    "  float life = clamp(1.0 - (float(age) + 1.0 - along) / float(uLength), 0.0, 1.0);\n"
    "  float s = uDist / (uDist - aNewer.z);\n"
    "  float halfW = 0.5 * uWidth * s * (0.3 + 0.7 * life);\n"
    "  float reach = max(halfW, 0.5) + 1.0;\n"
    "  vec2 pixel = mix(a, b, along) + dir * (along * 2.0 - 1.0) * 0.5 + normal * side * reach;\n"
    "  gl_Position = vec4(pixel / uHalfRes - 1.0, 0.0, 1.0);\n"
    "  vEdge = vec2(side * reach, halfW);\n"
    "  vec2 ink = depthInk(aNewer.z);\n"
    "  float w = uStrength * life * sqrt(life) * ink.x;\n"
    "  vWeight = vec2(w, w * ink.y);\n"
    "}\n";

static const char *TRAIL_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vEdge;\n"
    "in vec2 vWeight;\n"
    "uniform float uDeposit;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float h = max(vEdge.y, 0.5);\n"
    "  float mask = min(1.0, vEdge.y * 2.0) * (1.0 - smoothstep(h - 0.5, h + 0.5, abs(vEdge.x)));\n"
    "  o = vec4(vWeight * mask, 0.0, 0.0) * uDeposit;\n"
    "}\n";

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uDensity;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uResolution;\n"
    "uniform vec3 uZenith;\n"
    "uniform vec3 uHorizon;\n"
    "uniform vec3 uGlow;\n"
    "uniform vec3 uSun;      // x, y in uv; z = strength\n"
    "uniform float uInk;\n"
    "uniform float uHaze;\n"
    "uniform vec2 uHazeLod;\n"
    "uniform float uGain;\n"
    "uniform float uDark;\n"
    "uniform uint uFrame;\n"
    "out vec4 o;\n"
    "\n"
    "float dither(uvec2 p, uint f) {\n"
    "  uint n = p.x * 1973u + p.y * 9277u + f * 26699u;\n"
    "  n = (n ^ 61u) ^ (n >> 16u); n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;\n"
    "  return float(n >> 8u) / 16777216.0 - 0.5;\n"
    "}\n"
    "\n"
    "// Four taps half a texel apart hide the grid of the mip level.\n"
    "float soft(vec2 uv, float lod) {\n"
    "  vec2 e = 0.5 * exp2(lod) / uResolution;\n"
    "  return 0.25 * (\n"
    "    textureLod(uDensity, uv + vec2(e.x, e.y), lod).r + textureLod(uDensity, uv + vec2(-e.x, e.y), lod).r +\n"
    "    textureLod(uDensity, uv + vec2(e.x, -e.y), lod).r + textureLod(uDensity, uv + vec2(-e.x, -e.y), lod).r);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / uResolution;\n"
    "  float aspect = uResolution.x / uResolution.y;\n"
    "\n"
    "  // The sky: lightest at the horizon, a wide glow where the sun went down.\n"
    "  float height = smoothstep(0.0, 1.0, uv.y);\n"
    "  vec3 sky = mix(uHorizon, uZenith, height * (0.55 + 0.45 * height));\n"
    "  vec2 q = vec2((uv.x - uSun.x) * min(aspect, 1.8), (uv.y - uSun.y) * 1.25);\n"
    "  float glow = exp(-dot(q, q) / 0.32);\n"
    "  sky = mix(sky, uGlow, uSun.z * glow);\n"
    "\n"
    "  vec2 here = texelFetch(uDensity, ivec2(gl_FragCoord.xy), 0).rg * uGain;\n"
    "  float tone = here.r > 1e-5 ? clamp(here.g / here.r, 0.0, 1.0) : 0.0;\n"
    "  float body = 1.0 - exp(-here.r * uInk);\n"
    "  // Haze: the flock seen out of focus. It can veil the sky but never blacken it.\n"
    "  float mist = uHaze > 0.0 ? 0.45 * soft(uv, uHazeLod.x) + 1.1 * soft(uv, uHazeLod.y) : 0.0;\n"
    "  float veil = uHaze * 0.6 * (1.0 - exp(-2.6 * mist * uGain));\n"
    "  float cover = 1.0 - (1.0 - body) * (1.0 - veil);\n"
    "  float t = clamp(0.1 + 0.52 * body * (0.5 + 0.5 * tone) + 0.38 * cover * cover, 0.0, 1.0);\n"
    "  vec3 ink = texture(uLut, vec2(mix(0.02, 0.98, t), 0.5)).rgb;\n"
    "  vec3 c = mix(sky, ink, cover);\n"
    "\n"
    "  vec2 d = uv - 0.5;\n"
    "  float vignette = smoothstep(0.25, 1.0, dot(d, d) * 2.0);\n"
    "  c *= 1.0 - mix(0.07, 0.3, uDark) * vignette;\n"
    "  c += dither(uvec2(gl_FragCoord.xy), uFrame) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

/* ─────────────────────────────── parameters ────────────────────────────── */

static const ParamDef PARAMS[] = {
    {"separation", P_NUM, 1},    {"alignment", P_NUM, 1}, {"cohesion", P_NUM, 1},
    {"neighbours", P_NUM, 7},    {"range", P_NUM, 1.4},   {"count", P_NUM, 5000},
    {"noise", P_NUM, 0.3},       {"speed", P_NUM, 1},     {"gust", P_NUM, 0.3},
    {"threat", P_NUM, 0.4},      {"palette", P_STR, 0, "ink"},
    {"size", P_NUM, 1},          {"trail", P_NUM, 0},     {"haze", P_NUM, 0.5},
};

static const RefDef REFS[] = {
    {198704, ""},
    {271828, "trail=1 size=0.6"},
    {577215, "threat=1 palette=vermilion"},
    {299792, "alignment=0 noise=0.6 palette=silver trail=0.3"},
    {662607, "palette=cyanotype trail=0.4 count=9000"},
    {602214, "count=12000 size=0.8 palette=ember gust=0.6"},
};

/* ────────────────────────────────── flock ──────────────────────────────── */

typedef struct {
  double separation, alignment, cohesion, range, neighbours, cruise, noise, wander, threat, roost, gust;
} FlockParams;

typedef struct {
  double cell;
  int nx, ny, nz;
  double minX, minY, minZ;
  int32_t *cellStart, *order, *cellOf;
  double *sx, *sy, *sz;
} Grid;

typedef struct {
  int count;
  double spacing;
  double *px, *py, *pz, *vx, *vy, *vz, *wx, *wy, *wz, *bx, *by, *bz;
  long steps;
  double time;
  double roost[3], predator[6];
  int hunting;
  double centroid[3], focus[6];
  double polarisation, meanNeighbours;
  long repaired;
  double pathFrequency[6], pathPhase[6], predatorPhase, gustPhase[3];
  uint32_t noiseState;
  double *ax, *ay, *az;
  int32_t *lists;
  uint8_t *listCount;
  int stale;
  Grid grid;
  double bestD2[MAX_NEIGHBOURS];
} Flock;

static double cbrt_exact(double a) {
  if (!(a > 0)) return 0;
  double x = a > 1 ? a : 1;
  for (int i = 0; i < 80; i++) {
    double next = (2 * x + a / (x * x)) / 3;
    if (next == x) break;
    x = next;
  }
  return x;
}

static double sin_turns(double turns) {
  double x = turns - floor(turns + 0.5);
  if (x > 0.25) x = 0.5 - x;
  else if (x < -0.25) x = -0.5 - x;
  double y = x * 6.283185307179586;
  double y2 = y * y;
  return y * (1 + y2 * (-1.0 / 6 + y2 * (1.0 / 120 + y2 * (-1.0 / 5040 + y2 * (1.0 / 362880 +
                                         y2 * (-1.0 / 39916800 + y2 / 6227020800))))));
}

static double spacing_for(int count) {
  return REFERENCE_SPACING * cbrt_exact((double)REFERENCE_COUNT / (count > 1 ? count : 1));
}

static void flock_free(Flock *f) {
  double **d[] = {&f->px, &f->py, &f->pz, &f->vx, &f->vy, &f->vz, &f->wx, &f->wy, &f->wz,
                  &f->bx, &f->by, &f->bz, &f->ax, &f->ay, &f->az, &f->grid.sx, &f->grid.sy, &f->grid.sz};
  for (size_t i = 0; i < sizeof d / sizeof d[0]; i++) { free(*d[i]); *d[i] = NULL; }
  free(f->lists); free(f->listCount);
  free(f->grid.cellStart); free(f->grid.order); free(f->grid.cellOf);
  f->lists = NULL; f->listCount = NULL;
  f->grid.cellStart = f->grid.order = f->grid.cellOf = NULL;
}

static void flock_alloc(Flock *f, int count) {
  int n = count > 1 ? count : 1;
  memset(f, 0, sizeof *f);
  f->count = n;
  f->spacing = spacing_for(n);
  double **d[] = {&f->px, &f->py, &f->pz, &f->vx, &f->vy, &f->vz, &f->wx, &f->wy, &f->wz,
                  &f->bx, &f->by, &f->bz, &f->ax, &f->ay, &f->az, &f->grid.sx, &f->grid.sy, &f->grid.sz};
  for (size_t i = 0; i < sizeof d / sizeof d[0]; i++) *d[i] = calloc((size_t)n, sizeof(double));
  f->lists = calloc((size_t)n * MAX_NEIGHBOURS, sizeof(int32_t));
  f->listCount = calloc((size_t)n, 1);
  size_t cells = (size_t)GRID_MAX[0] * GRID_MAX[1] * GRID_MAX[2];
  f->grid.cellStart = calloc(cells + 2, sizeof(int32_t));
  f->grid.order = calloc((size_t)n, sizeof(int32_t));
  f->grid.cellOf = calloc((size_t)n, sizeof(int32_t));
  f->grid.cell = 1;
  f->grid.nx = f->grid.ny = f->grid.nz = 1;
  f->noiseState = 0x2545f491u;
  f->stale = 1;
  for (int i = 0; i < n; i++) {
    f->vx[i] = CRUISE_SPEED;
    f->bx[i] = WORLD_UP[0];
    f->by[i] = WORLD_UP[1];
    f->bz[i] = WORLD_UP[2];
  }
  f->predator[0] = HARD_BOUNDS[0];
}

static void roost_at(const Flock *f, double t, double wander, double out[3]) {
  for (int a = 0; a < 3; a++) {
    double s = 0.62 * sin_turns(f->pathPhase[a * 2] + f->pathFrequency[a * 2] * t) +
               0.38 * sin_turns(f->pathPhase[a * 2 + 1] + f->pathFrequency[a * 2 + 1] * t);
    out[a] = ROOST_TRAVEL[a] * wander * s;
  }
}

static double hunting_share(double threat) {
  return threat <= 0 ? 0 : 0.12 + 0.55 * (threat < 1 ? threat : 1);
}

static void measure(Flock *f) {
  double cx = 0, cy = 0, cz = 0;
  for (int i = 0; i < f->count; i++) { cx += f->px[i]; cy += f->py[i]; cz += f->pz[i]; }
  f->centroid[0] = cx / f->count;
  f->centroid[1] = cy / f->count;
  f->centroid[2] = cz / f->count;
  double sx = 0, sy = 0, sz = 0;
  for (int i = 0; i < f->count; i++) {
    double x = f->vx[i], y = f->vy[i], z = f->vz[i];
    double l = sqrt(x * x + y * y + z * z);
    if (l > 0) { sx += x / l; sy += y / l; sz += z / l; }
  }
  double p = sqrt(sx * sx + sy * sy + sz * sz) / f->count;
  f->polarisation = p < 1 ? p : 1;
}

static void flock_create(Flock *f, int count, Rng *random, const FlockParams *params) {
  flock_alloc(f, count);
  int n = f->count;
  double d = f->spacing;
  double v0 = CRUISE_SPEED * params->cruise;

  for (int i = 0; i < 6; i++) {
    f->pathFrequency[i] = (1.0 / PATH_PERIODS[i]) * (0.88 + 0.24 * rng_next(random));
    f->pathPhase[i] = rng_next(random);
  }
  f->predatorPhase = rng_next(random);
  for (int i = 0; i < 3; i++) f->gustPhase[i] = rng_next(random);
  {
    uint32_t v = (uint32_t)(uint64_t)(rng_next(random) * 4294967296.0) ^ 0x9e3779b9u;
    f->noiseState = v ? v : 0x2545f491u;
  }
  roost_at(f, 0, params->wander, f->roost);

  int groups = 3 + (int)floor(rng_next(random) * 3);
  double share[5], total = 0;
  for (int g = 0; g < groups; g++) {
    share[g] = 0.5 + rng_next(random);
    total += share[g];
  }
  int placed = 0;
  for (int g = 0; g < groups; g++) {
    int members;
    if (g == groups - 1) members = n - placed;
    else {
      int r = (int)floor((n * share[g]) / total + 0.5);
      members = n - placed < r ? n - placed : r;
    }
    double radius = 0.66 * d * cbrt_exact(members) + d;
    double cx = f->roost[0] + (rng_next(random) * 2 - 1) * 0.62 * ROOST_RADIUS[0];
    double cy = f->roost[1] + (rng_next(random) * 2 - 1) * 0.5 * ROOST_RADIUS[1];
    double cz = f->roost[2] + (rng_next(random) * 2 - 1) * 0.6 * ROOST_RADIUS[2];
    double hx = rng_next(random) * 2 - 1;
    double hy = (rng_next(random) * 2 - 1) * 0.25;
    double hz = rng_next(random) * 2 - 1;
    hx += (f->roost[0] - cx) * 0.9;
    hz += (f->roost[2] - cz) * 0.9;
    double hl = sqrt(hx * hx + hy * hy + hz * hz);
    if (hl == 0) hl = 1;
    hx /= hl; hy /= hl; hz /= hl;
    for (int m = 0; m < members; m++) {
      int i = placed + m;
      double x = 0, y = 0, z = 0;
      for (int tries = 0; tries < 64; tries++) {
        x = rng_next(random) * 2 - 1;
        y = rng_next(random) * 2 - 1;
        z = rng_next(random) * 2 - 1;
        if (x * x + y * y + z * z <= 1) break;
      }
      f->px[i] = cx + x * radius * 1.45;
      f->py[i] = cy + y * radius * 0.62;
      f->pz[i] = cz + z * radius * 1.12;
      double jx = hx + (rng_next(random) * 2 - 1) * 0.16;
      double jy = hy + (rng_next(random) * 2 - 1) * 0.16;
      double jz = hz + (rng_next(random) * 2 - 1) * 0.16;
      double jl = sqrt(jx * jx + jy * jy + jz * jz);
      if (jl == 0) jl = 1;
      f->vx[i] = (jx / jl) * v0;
      f->vy[i] = (jy / jl) * v0;
      f->vz[i] = (jz / jl) * v0;
    }
    placed += members;
  }

  f->predator[0] = f->roost[0] + 2.2;
  f->predator[1] = f->roost[1] + 0.9;
  f->predator[2] = f->roost[2] - 0.6;
  f->predator[3] = -PREDATOR_SPEED * v0;
  measure(f);
  for (int a = 0; a < 3; a++) f->focus[a] = f->centroid[a];
}

static void step_predator(Flock *f, const FlockParams *p, double h) {
  double *q = f->predator;
  double v0 = CRUISE_SPEED * p->cruise;
  double speed = PREDATOR_SPEED * v0;
  double cycle = f->time / PREDATOR_PERIOD + f->predatorPhase;
  double turn = floor(cycle);
  int hunting = p->threat > 0 && cycle - turn < hunting_share(p->threat);
  f->hunting = hunting;
  double tx, ty, tz;
  if (hunting) {
    tx = f->centroid[0]; ty = f->centroid[1]; tz = f->centroid[2];
  } else {
    double side = fmod(turn, 2) == 0 ? 1 : -1;
    tx = f->roost[0] + side * 2.1;
    ty = f->roost[1] + 0.95;
    tz = f->roost[2] - 0.7;
  }
  double dx = tx - q[0], dy = ty - q[1], dz = tz - q[2];
  double dl = sqrt(dx * dx + dy * dy + dz * dz);
  if (dl > 1e-9) {
    dx = (dx / dl) * speed - q[3];
    dy = (dy / dl) * speed - q[4];
    dz = (dz / dl) * speed - q[5];
    double ax = dx * 4, ay = dy * 4, az = dz * 4;
    double al = sqrt(ax * ax + ay * ay + az * az);
    double limit = PREDATOR_TURN * p->cruise;
    if (al > limit) {
      double s = limit / al;
      ax *= s; ay *= s; az *= s;
    }
    q[3] += ax * h; q[4] += ay * h; q[5] += az * h;
  }
  double ul = sqrt(q[3] * q[3] + q[4] * q[4] + q[5] * q[5]);
  if (ul > 1e-9) {
    double s = speed / ul;
    q[3] *= s; q[4] *= s; q[5] *= s;
  } else {
    q[3] = speed; q[4] = 0; q[5] = 0;
  }
  for (int a = 0; a < 3; a++) {
    q[a] += q[a + 3] * h;
    double bound = HARD_BOUNDS[a];
    if (!(q[a] >= -bound && q[a] <= bound)) {
      q[a] = q[a] > 0 ? bound : -bound;
      q[a + 3] = -q[a + 3];
    }
  }
  double sum = q[0] + q[1] + q[2] + q[3] + q[4] + q[5];
  if (!(sum - sum == 0)) {
    q[0] = f->roost[0] + 2.1;
    q[1] = f->roost[1] + 0.95;
    q[2] = f->roost[2] - 0.7;
    q[3] = -speed; q[4] = 0; q[5] = 0;
  }
}

static void build_grid(Flock *f, double radius) {
  Grid *g = &f->grid;
  int n = f->count;
  const double *px = f->px, *py = f->py, *pz = f->pz;
  double minX = INFINITY, minY = INFINITY, minZ = INFINITY;
  double maxX = -INFINITY, maxY = -INFINITY, maxZ = -INFINITY;
  for (int i = 0; i < n; i++) {
    double x = px[i], y = py[i], z = pz[i];
    if (x < minX) minX = x;
    if (x > maxX) maxX = x;
    if (y < minY) minY = y;
    if (y > maxY) maxY = y;
    if (z < minZ) minZ = z;
    if (z > maxZ) maxZ = z;
  }
  double cell = radius > 1e-9 ? radius * 0.5 : 1e-9;
  double c1 = ((maxX - minX) / GRID_MAX[0]) * 1.0001;
  double c2 = ((maxY - minY) / GRID_MAX[1]) * 1.0001;
  double c3 = ((maxZ - minZ) / GRID_MAX[2]) * 1.0001;
  if (c1 > cell) cell = c1;
  if (c2 > cell) cell = c2;
  if (c3 > cell) cell = c3;
  double inv = 1 / cell;
#define CLAMPN(v, m) ((v) < 1 ? 1 : (v) > (m) ? (m) : (v))
  double fx = floor((maxX - minX) * inv) + 1, fy = floor((maxY - minY) * inv) + 1,
         fz = floor((maxZ - minZ) * inv) + 1;
  int nx = (int)CLAMPN(fx, GRID_MAX[0]);
  int ny = (int)CLAMPN(fy, GRID_MAX[1]);
  int nz = (int)CLAMPN(fz, GRID_MAX[2]);
#undef CLAMPN
  int cells = nx * ny * nz;
  g->cell = cell;
  g->nx = nx; g->ny = ny; g->nz = nz;
  g->minX = minX; g->minY = minY; g->minZ = minZ;

  int32_t *cellStart = g->cellStart, *cellOf = g->cellOf, *order = g->order;
  memset(cellStart, 0, sizeof(int32_t) * (size_t)(cells + 2));
  for (int i = 0; i < n; i++) {
    int cx = (int)floor((px[i] - minX) * inv);
    int cy = (int)floor((py[i] - minY) * inv);
    int cz = (int)floor((pz[i] - minZ) * inv);
    if (cx >= nx) cx = nx - 1;
    if (cy >= ny) cy = ny - 1;
    if (cz >= nz) cz = nz - 1;
    int c = cx + nx * (cy + ny * cz);
    cellOf[i] = c;
    cellStart[c + 2]++;
  }
  for (int c = 0; c < cells; c++) cellStart[c + 2] += cellStart[c + 1];
  for (int i = 0; i < n; i++) {
    int slot = cellStart[cellOf[i] + 1]++;
    order[slot] = i;
    g->sx[slot] = px[i];
    g->sy[slot] = py[i];
    g->sz[slot] = pz[i];
  }
}

static int nearest_neighbours(Flock *f, int i, double radius, int k, int32_t *out) {
  const Grid *g = &f->grid;
  int nx = g->nx, ny = g->ny, nz = g->nz;
  const int32_t *cellStart = g->cellStart, *order = g->order;
  const double *sx = g->sx, *sy = g->sy, *sz = g->sz;
  double *bestD2 = f->bestD2;
  int limit = k < 1 ? 1 : k > MAX_NEIGHBOURS ? MAX_NEIGHBOURS : k;
  double x = f->px[i], y = f->py[i], z = f->pz[i];
  double r2 = radius * radius;
  int c = g->cellOf[i];
  int cx = c % nx;
  int rest = (c - cx) / nx;
  int cy = rest % ny;
  int cz = (rest - cy) / ny;
  double rr = ceil(radius / g->cell);
  int reach = rr < 1 ? 1 : rr > 1e6 ? 1000000 : (int)rr;
  int x0 = cx > reach ? cx - reach : 0;
  int x1 = cx + reach < nx ? cx + reach : nx - 1;
  int y0 = cy > reach ? cy - reach : 0;
  int y1 = cy + reach < ny ? cy + reach : ny - 1;
  int z0 = cz > reach ? cz - reach : 0;
  int z1 = cz + reach < nz ? cz + reach : nz - 1;
  int found = 0;
  double worst = r2;
  for (int zz = z0; zz <= z1; zz++) {
    for (int yy = y0; yy <= y1; yy++) {
      int row = nx * (yy + ny * zz);
      int end = cellStart[row + x1 + 1];
      for (int s = cellStart[row + x0]; s < end; s++) {
        double dx = sx[s] - x, dy = sy[s] - y, dz = sz[s] - z;
        double d2 = dx * dx + dy * dy + dz * dz;
        if (d2 >= worst) continue;
        int j = order[s];
        if (j == i) continue;
        int m = found < limit ? found++ : limit - 1;
        while (m > 0 && bestD2[m - 1] > d2) {
          bestD2[m] = bestD2[m - 1];
          out[m] = out[m - 1];
          m--;
        }
        bestD2[m] = d2;
        out[m] = j;
        if (found == limit) worst = bestD2[limit - 1];
      }
    }
  }
  return found;
}

static inline uint32_t xorshift(uint32_t s) {
  s ^= s << 13;
  s ^= s >> 17;
  s ^= s << 5;
  return s;
}
#define SIGNED_UNIT(s) ((double)(int32_t)(s) / 2147483648.0)

static void flock_step(Flock *f, const FlockParams *p, double h) {
  int n = f->count;
  double *px = f->px, *py = f->py, *pz = f->pz, *vx = f->vx, *vy = f->vy, *vz = f->vz;
  double *ax = f->ax, *ay = f->ay, *az = f->az, *bx = f->bx, *by = f->by, *bz = f->bz;
  int32_t *lists = f->lists;
  uint8_t *listCount = f->listCount;
  double d = f->spacing;
  double radius = (p->range > 0.05 ? p->range : 0.05) * d;
  double kn = floor(p->neighbours);
  int k = (int)(kn < 1 ? 1 : kn > MAX_NEIGHBOURS ? MAX_NEIGHBOURS : kn);
  double sepRadius = SEPARATION_RADIUS * d;
  double sepRadius2 = sepRadius * sepRadius;
  double v0 = CRUISE_SPEED * p->cruise;
  double vMin = MIN_SPEED * v0, vMax = MAX_SPEED * v0;

  roost_at(f, f->time, p->wander, f->roost);
  double rx = f->roost[0], ry = f->roost[1], rz = f->roost[2];
  double qx = f->predator[0], qy = f->predator[1], qz = f->predator[2];
  int threatened = p->threat > 0;
  double fleeRadius2 = PREDATOR_RADIUS * PREDATOR_RADIUS;

  build_grid(f, radius);
  int phase = (int)(f->steps % REFRESH);
  if (f->stale) {
    for (int i = 0; i < n; i++)
      listCount[i] = (uint8_t)nearest_neighbours(f, i, radius, k, lists + i * MAX_NEIGHBOURS);
    f->stale = 0;
  } else {
    for (int i = phase; i < n; i += REFRESH)
      listCount[i] = (uint8_t)nearest_neighbours(f, i, radius, k, lists + i * MAX_NEIGHBOURS);
  }

  double wS = W_SEPARATION * p->separation;
  double wA = W_ALIGNMENT * p->alignment;
  double wC = (W_COHESION * p->cohesion) / d;
  double wN = W_NOISE * p->noise;
  double *wx = f->wx, *wy = f->wy, *wz = f->wz;
  double keep = 1 - h / NOISE_MEMORY;
  if (keep < 0) keep = 0;
  double hm = h / NOISE_MEMORY;
  double kick = 2.449489742783178 * sqrt(hm < 1 ? hm : 1);
  double wR = W_ROOST * p->roost;
  double wG = W_GUST * p->gust;
  double gp0 = f->gustPhase[0] + f->time / 16;
  double gp1 = f->gustPhase[1] - f->time / 21;
  double gp2 = f->gustPhase[2] + f->time / 29;
  double irx = 1 / ROOST_RADIUS[0], iry = 1 / ROOST_RADIUS[1], irz = 1 / ROOST_RADIUS[2];
  uint32_t noise = f->noiseState;
  double heeded = 0;

  for (int i = 0; i < n; i++) {
    double x = px[i], y = py[i], z = pz[i];
    double u = vx[i], v = vy[i], w = vz[i];
    int count = listCount[i];
    heeded += count;
    double fx = 0, fy = 0, fz = 0;
    if (count > 0) {
      double sepX = 0, sepY = 0, sepZ = 0, cenX = 0, cenY = 0, cenZ = 0, velX = 0, velY = 0, velZ = 0;
      const int32_t *list = lists + i * MAX_NEIGHBOURS;
      for (int m = 0; m < count; m++) {
        int j = list[m];
        double dx = px[j] - x, dy = py[j] - y, dz = pz[j] - z;
        cenX += dx; cenY += dy; cenZ += dz;
        velX += vx[j]; velY += vy[j]; velZ += vz[j];
        double d2 = dx * dx + dy * dy + dz * dz;
        if (d2 < sepRadius2) {
          if (d2 > 1e-24) {
            double dist = sqrt(d2);
            double push = (1 - dist / sepRadius) / dist;
            sepX -= dx * push;
            sepY -= dy * push;
            sepZ -= dz * push;
          } else {
            sepX += i < j ? -1 : 1;
          }
        }
      }
      double inv = 1.0 / count;
      fx = wS * sepX + wA * (velX * inv - u) + wC * cenX * inv;
      fy = wS * sepY + wA * (velY * inv - v) + wC * cenY * inv;
      fz = wS * sepZ + wA * (velZ * inv - w) + wC * cenZ * inv;
    }

    double speed = sqrt(u * u + v * v + w * w);
    if (speed > 1e-12) {
      double hold = (W_SPEED * (v0 - speed)) / speed;
      fx += u * hold; fy += v * hold; fz += w * hold;
    }

    if (wR > 0) {
      double ex = (x - rx) * irx, ey = (y - ry) * iry, ez = (z - rz) * irz;
      double rho2 = ex * ex + ey * ey + ez * ez;
      if (rho2 > ROOST_FREE * ROOST_FREE) {
        double rho = sqrt(rho2);
        double pull = (rho - ROOST_FREE) / (1 - ROOST_FREE);
        if (pull > 3) pull = 3;
        double gx = ex * irx, gy = ey * iry, gz = ez * irz;
        double gl = sqrt(gx * gx + gy * gy + gz * gz);
        double s = (-wR * pull) / gl;
        fx += gx * s; fy += gy * s; fz += gz * s;
      }
    }

    if (wG > 0) {
      double a = x * GUST_K + gp0, b = y * GUST_K + gp1, c = z * GUST_K + gp2;
      fx += wG * (sin_turns(c) + sin_turns(b + 0.25));
      fy += wG * 0.5 * (sin_turns(a) + sin_turns(c + 0.25));
      fz += wG * (sin_turns(b) + sin_turns(a + 0.25));
    }

    if (wN > 0) {
      noise = xorshift(noise);
      double a = (wx[i] = wx[i] * keep + kick * SIGNED_UNIT(noise));
      noise = xorshift(noise);
      double b = (wy[i] = wy[i] * keep + kick * SIGNED_UNIT(noise));
      noise = xorshift(noise);
      double c = (wz[i] = wz[i] * keep + kick * SIGNED_UNIT(noise));
      fx += wN * a; fy += wN * b; fz += wN * c;
    }

    double f2 = fx * fx + fy * fy + fz * fz;
    if (f2 > MAX_STEER * MAX_STEER) {
      double s = MAX_STEER / sqrt(f2);
      fx *= s; fy *= s; fz *= s;
    }

    if (threatened) {
      double dx = x - qx, dy = y - qy, dz = z - qz;
      double d2 = dx * dx + dy * dy + dz * dz;
      if (d2 < fleeRadius2 && d2 > 1e-18) {
        double dist = sqrt(d2);
        double closeness = 1 - dist / PREDATOR_RADIUS;
        double s = (W_FLEE * closeness) / dist;
        fx += dx * s; fy += dy * s; fz += dz * s;
      }
    }
    ax[i] = fx; ay[i] = fy; az[i] = fz;
  }
  f->noiseState = noise;
  f->meanNeighbours = heeded / n;

  double hbx = HARD_BOUNDS[0], hby = HARD_BOUNDS[1], hbz = HARD_BOUNDS[2];
  double upX = WORLD_UP[0], upY = WORLD_UP[1], upZ = WORLD_UP[2];
  double bank = BANK_RATE * h < 1 ? BANK_RATE * h : 1;
  double cx = 0, cy = 0, cz = 0, hx = 0, hy = 0, hz = 0;
  for (int i = 0; i < n; i++) {
    double fx = ax[i], fy = ay[i], fz = az[i];
    double u = vx[i] + fx * h, v = vy[i] + fy * h, w = vz[i] + fz * h;
    double speed = sqrt(u * u + v * v + w * w);
    if (speed < 1e-12) {
      u = vMin; v = 0; w = 0; speed = vMin;
    } else if (speed < vMin) {
      double s = vMin / speed;
      u *= s; v *= s; w *= s; speed = vMin;
    } else if (speed > vMax) {
      double s = vMax / speed;
      u *= s; v *= s; w *= s; speed = vMax;
    }
    double x = px[i] + u * h, y = py[i] + v * h, z = pz[i] + w * h;
    if (x > hbx) { x = hbx; if (u > 0) u = -u; }
    else if (x < -hbx) { x = -hbx; if (u < 0) u = -u; }
    if (y > hby) { y = hby; if (v > 0) v = -v; }
    else if (y < -hby) { y = -hby; if (v < 0) v = -v; }
    if (z > hbz) { z = hbz; if (w > 0) w = -w; }
    else if (z < -hbz) { z = -hbz; if (w < 0) w = -w; }

    double along = (fx * u + fy * v + fz * w) / (speed * speed);
    double tx = upX + BANK_GAIN * (fx - along * u);
    double ty = upY + BANK_GAIN * (fy - along * v);
    double tz = upZ + BANK_GAIN * (fz - along * w);
    tx = bx[i] + (tx - bx[i]) * bank;
    ty = by[i] + (ty - by[i]) * bank;
    tz = bz[i] + (tz - bz[i]) * bank;
    double tl = sqrt(tx * tx + ty * ty + tz * tz);
    if (tl > 1e-9) { tx /= tl; ty /= tl; tz /= tl; }
    else { tx = upX; ty = upY; tz = upZ; }

    double sum = x + y + z + u + v + w + tx + ty + tz;
    if (!(sum - sum == 0)) {
      noise = xorshift(noise);
      x = rx + 0.2 * SIGNED_UNIT(noise);
      noise = xorshift(noise);
      y = ry + 0.1 * SIGNED_UNIT(noise);
      noise = xorshift(noise);
      z = rz + 0.2 * SIGNED_UNIT(noise);
      u = v0; v = 0; w = 0; speed = v0;
      tx = upX; ty = upY; tz = upZ;
      f->repaired++;
    }
    px[i] = x; py[i] = y; pz[i] = z;
    vx[i] = u; vy[i] = v; vz[i] = w;
    bx[i] = tx; by[i] = ty; bz[i] = tz;
    cx += x; cy += y; cz += z;
    hx += u / speed; hy += v / speed; hz += w / speed;
  }
  f->noiseState = noise;
  f->centroid[0] = cx / n;
  f->centroid[1] = cy / n;
  f->centroid[2] = cz / n;
  double pol = sqrt(hx * hx + hy * hy + hz * hz) / n;
  f->polarisation = pol < 1 ? pol : 1;
  double follow = FOCUS_RATE * h < 1 ? FOCUS_RATE * h : 1;
  for (int a = 0; a < 3; a++) {
    double move = (f->centroid[a] - f->focus[a]) * follow;
    f->focus[a] += move;
    f->focus[a + 3] = h > 0 ? move / h : 0;
  }

  if (threatened) step_predator(f, p, h);
  else f->hunting = 0;
  f->steps++;
  f->time += h;
}

/* ──────────────────────────────── artwork ──────────────────────────────── */

typedef struct { GLint cam, proj, dist, halfRes, depth, deposit; } ProjU;

typedef struct {
  const ArtCtx *ctx;
  GLuint birdProg, trailProg, presentProg;
  GLuint birdVao, trailVao, instanceBuf, trailBuf, lut, densityTex, densityFbo;
  ProjU pb, pt;
  GLint b_lead, b_size, b_flap, b_dpr;
  GLint t_count, t_slots, t_head, t_length, t_width, t_strength;
  GLint p_density, p_lut, p_res, p_zenith, p_horizon, p_glow, p_sun, p_ink, p_haze, p_hazeLod, p_gain,
      p_dark, p_frame;

  Flock flock;
  FlockParams fp;
  float *instances;
  float *history;
  int capacity;
  int dirty;
  int head, recorded, pendingSlots;

  float zenith[3], horizon[3], glow[3];
  int dark;
  double sunX;
} State;

static void read_params(State *s) {
  const Params *p = &s->ctx->params;
  s->fp.separation = P_num(p, "separation");
  s->fp.alignment = P_num(p, "alignment");
  s->fp.cohesion = P_num(p, "cohesion");
  s->fp.range = P_num(p, "range");
  s->fp.neighbours = P_num(p, "neighbours");
  s->fp.cruise = 1;
  s->fp.noise = P_num(p, "noise");
  s->fp.wander = ROOST_WANDER;
  s->fp.threat = P_num(p, "threat");
  s->fp.roost = 1;
  s->fp.gust = P_num(p, "gust");
}

static void allocate_density(State *s) {
  if (s->densityFbo) glDeleteFramebuffers(1, &s->densityFbo);
  if (s->densityTex) glDeleteTextures(1, &s->densityTex);
  s->densityTex = ss_texture(s->ctx->w, s->ctx->h, GL_RG16F, GL_RG, GL_HALF_FLOAT, GL_LINEAR,
                             GL_CLAMP_TO_EDGE, NULL);
  s->densityFbo = ss_fbo(s->densityTex);
}

static void allocate_birds(State *s, int count) {
  free(s->instances);
  free(s->history);
  s->instances = calloc((size_t)count * FLOATS_PER_BIRD, sizeof(float));
  s->history = calloc((size_t)(TRAIL_SLOTS + 1) * count * 3, sizeof(float));
  glBindBuffer(GL_ARRAY_BUFFER, s->instanceBuf);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * FLOATS_PER_BIRD * 4, NULL, GL_DYNAMIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, s->trailBuf);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(TRAIL_SLOTS + 1) * count * 12, NULL, GL_DYNAMIC_DRAW);
  glBindVertexArray(s->trailVao);
  for (int i = 0; i < 2; i++) {
    glEnableVertexAttribArray((GLuint)i);
    glVertexAttribPointer((GLuint)i, 3, GL_FLOAT, GL_FALSE, 0, (const void *)((size_t)i * count * 12));
    glVertexAttribDivisor((GLuint)i, 1);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  s->capacity = count;
}

static void record(State *s) {
  const Flock *f = &s->flock;
  int n = f->count;
  float *history = s->history;
  s->head = (s->head + 1) % TRAIL_SLOTS;
  size_t o = (size_t)s->head * n * 3;
  for (int i = 0; i < n; i++, o += 3) {
    history[o] = (float)f->px[i];
    history[o + 1] = (float)f->py[i];
    history[o + 2] = (float)f->pz[i];
  }
  if (s->head == 0) memcpy(history + (size_t)TRAIL_SLOTS * n * 3, history, sizeof(float) * n * 3);
  s->recorded = s->recorded + 1 < TRAIL_SLOTS ? s->recorded + 1 : TRAIL_SLOTS;
  s->pendingSlots++;
}

static void mix3(const float a[3], const float b[3], float t, float out[3]) {
  for (int i = 0; i < 3; i++) out[i] = a[i] + (b[i] - a[i]) * t;
}

static void apply_palette(State *s) {
  const Palette *pal = ss_palette(P_str(&s->ctx->params, "palette"));
  float ground[3], first[3], second[3];
  static const float BLACK[3] = {0, 0, 0}, WHITE[3] = {1, 1, 1};
  ss_hex(pal->background, ground);
  ss_hex(pal->stops[0], first);
  ss_hex(pal->stops[1], second);
  s->dark = pal->dark;
  if (pal->dark) {
    mix3(ground, BLACK, 0.25f, s->zenith);
    mix3(ground, first, 0.3f, s->horizon);
    mix3(ground, second, 0.42f, s->glow);
  } else {
    mix3(ground, first, 0.42f, s->zenith);
    mix3(ground, WHITE, 0.2f, s->horizon);
    mix3(ground, WHITE, 0.75f, s->glow);
  }
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
}

static void locate_proj(GLuint prog, ProjU *u) {
  u->cam = glGetUniformLocation(prog, "uCam");
  u->proj = glGetUniformLocation(prog, "uProj");
  u->dist = glGetUniformLocation(prog, "uDist");
  u->halfRes = glGetUniformLocation(prog, "uHalfRes");
  u->depth = glGetUniformLocation(prog, "uDepth");
  u->deposit = glGetUniformLocation(prog, "uDeposit");
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->birdProg = ss_program(BIRD_VERTEX, BIRD_FRAGMENT);
  s->trailProg = ss_program(TRAIL_VERTEX, TRAIL_FRAGMENT);
  s->presentProg = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
  locate_proj(s->birdProg, &s->pb);
  locate_proj(s->trailProg, &s->pt);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(b_lead, birdProg, "uLead"); U(b_size, birdProg, "uSize"); U(b_flap, birdProg, "uFlap");
  U(b_dpr, birdProg, "uDpr");
  U(t_count, trailProg, "uCount"); U(t_slots, trailProg, "uSlots"); U(t_head, trailProg, "uHead");
  U(t_length, trailProg, "uLength"); U(t_width, trailProg, "uWidth"); U(t_strength, trailProg, "uStrength");
  U(p_density, presentProg, "uDensity"); U(p_lut, presentProg, "uLut"); U(p_res, presentProg, "uResolution");
  U(p_zenith, presentProg, "uZenith"); U(p_horizon, presentProg, "uHorizon"); U(p_glow, presentProg, "uGlow");
  U(p_sun, presentProg, "uSun"); U(p_ink, presentProg, "uInk"); U(p_haze, presentProg, "uHaze");
  U(p_hazeLod, presentProg, "uHazeLod"); U(p_gain, presentProg, "uGain"); U(p_dark, presentProg, "uDark");
  U(p_frame, presentProg, "uFrame");
#undef U

  glGenVertexArrays(1, &s->birdVao);
  glGenVertexArrays(1, &s->trailVao);
  glGenBuffers(1, &s->instanceBuf);
  glGenBuffers(1, &s->trailBuf);
  glBindVertexArray(s->birdVao);
  glBindBuffer(GL_ARRAY_BUFFER, s->instanceBuf);
  for (int i = 0; i < 3; i++) {
    glEnableVertexAttribArray((GLuint)i);
    glVertexAttribPointer((GLuint)i, 3, GL_FLOAT, GL_FALSE, FLOATS_PER_BIRD * 4, (const void *)((size_t)i * 12));
    glVertexAttribDivisor((GLuint)i, 1);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  apply_palette(s);
  allocate_density(s);

  /* reset() */
  Rng rng;
  rng_init(&rng, ctx->seed);
  read_params(s);
  int count = (int)floor(P_num(&ctx->params, "count") + 0.5);
  Rng fr = rng_fork_str(&rng, "flock");
  flock_create(&s->flock, count, &fr, &s->fp);
  Rng sky = rng_fork_str(&rng, "sky");
  s->sunX = 0.3 + 0.4 * rng_next(&sky);
  allocate_birds(s, s->flock.count);
  s->head = TRAIL_SLOTS - 1;
  s->recorded = 0;
  record(s);
  s->dirty = 1;
}

static double step_size(const State *s, const Frame *f) {
  return f->dt * TEMPO * P_num(&s->ctx->params, "speed");
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  flock_step(&s->flock, &s->fp, step_size(s, f));
  record(s);
  s->dirty = 1;
}

static void upload(State *s) {
  const Flock *f = &s->flock;
  float *out = s->instances;
  int n = f->count;
  for (int i = 0, o = 0; i < n; i++, o += FLOATS_PER_BIRD) {
    out[o] = (float)f->px[i]; out[o + 1] = (float)f->py[i]; out[o + 2] = (float)f->pz[i];
    out[o + 3] = (float)f->vx[i]; out[o + 4] = (float)f->vy[i]; out[o + 5] = (float)f->vz[i];
    out[o + 6] = (float)f->bx[i]; out[o + 7] = (float)f->by[i]; out[o + 8] = (float)f->bz[i];
  }
  glBindBuffer(GL_ARRAY_BUFFER, s->instanceBuf);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)n * FLOATS_PER_BIRD * 4, out);

  glBindBuffer(GL_ARRAY_BUFFER, s->trailBuf);
  size_t block = (size_t)n * 3;
  if (s->pendingSlots >= TRAIL_SLOTS / 2) {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)((TRAIL_SLOTS + 1) * block * 4), s->history);
  } else {
    for (int k = 0; k < s->pendingSlots; k++) {
      int slot = (s->head - k + TRAIL_SLOTS) % TRAIL_SLOTS;
      glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(slot * block * 4), (GLsizeiptr)(block * 4),
                      s->history + slot * block);
      if (slot == 0)
        glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(TRAIL_SLOTS * block * 4), (GLsizeiptr)(block * 4),
                        s->history);
    }
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  s->pendingSlots = 0;
  s->dirty = 0;
}

typedef struct { double camX, camY, halfHeight; } View;

static View frame_view(const State *s, double lead) {
  const double *focus = s->flock.focus;
  double aspect = (double)s->ctx->w / s->ctx->h;
  double windy = (s->fp.gust - 0.3 > 0 ? s->fp.gust - 0.3 : 0) / 0.7;
  double noisy = (s->fp.noise - 0.3 > 0 ? s->fp.noise - 0.3 : 0) / 0.7;
  double flockX = FLOCK_HALF[0] + 0.45 * windy;
  double flockY = FLOCK_HALF[1] + 0.2 * windy + 0.18 * noisy;
  double a = HALF_HEIGHT + 0.25 * (flockY - FLOCK_HALF[1]), b = flockX / (0.93 * aspect);
  double halfHeight = a > b ? a : b;
  double halfWidth = halfHeight * aspect;
  double lift = 0.1 * halfHeight;
#define FOLLOW(room, travel) fmin(1, fmax(0, 1 - (room) / (travel)))
  double followX = FOLLOW(0.93 * halfWidth - flockX, FOCUS_TRAVEL[0]);
  double followY = FOLLOW(0.88 * halfHeight - lift - flockY, FOCUS_TRAVEL[1]);
#undef FOLLOW
  View v = {(focus[0] + focus[3] * lead) * followX, (focus[1] + focus[4] * lead) * followY - lift,
            halfHeight};
  return v;
}

static void set_projection(const State *s, const ProjU *u, const View *v) {
  double aspect = (double)s->ctx->w / s->ctx->h;
  glUniform2f(u->cam, (float)v->camX, (float)v->camY);
  glUniform2f(u->proj, (float)(1 / (v->halfHeight * aspect)), (float)(1 / v->halfHeight));
  glUniform1f(u->dist, (float)CAMERA_DISTANCE);
  glUniform2f(u->halfRes, s->ctx->w / 2.0f, s->ctx->h / 2.0f);
  glUniform2f(u->depth, (float)DEPTH_FAR, (float)DEPTH_NEAR);
  glUniform1f(u->deposit, 1.0f);
}

static void render(void *vs, const Frame *fr) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->dirty) upload(s);
  int W = c->w, H = c->h;
  const Flock *f = &s->flock;
  double lead = fr->alpha * step_size(s, fr);
  View view = frame_view(s, lead);
  double size = P_num(p, "size") * f->spacing;
  double pixelsPerUnit = H / (2 * view.halfHeight);

  glBindFramebuffer(GL_FRAMEBUFFER, s->densityFbo);
  glViewport(0, 0, W, H);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ONE, GL_ONE);

  static const double QUALITY_TRAIL[3] = {0.5, 1, 1};
  int want = (int)floor(P_num(p, "trail") * (TRAIL_SLOTS - 1) * QUALITY_TRAIL[c->quality] + 0.5);
  int trail = s->recorded - 1 < want ? s->recorded - 1 : want;
  if (trail > 0) {
    glUseProgram(s->trailProg);
    set_projection(s, &s->pt, &view);
    glUniform1i(s->t_count, f->count);
    glUniform1i(s->t_slots, TRAIL_SLOTS);
    glUniform1i(s->t_head, s->head);
    glUniform1i(s->t_length, trail);
    double wdt = 0.16 * BODY_LENGTH * size * pixelsPerUnit;
    glUniform1f(s->t_width, (float)(0.8 * c->dpr > wdt ? 0.8 * c->dpr : wdt));
    glUniform1f(s->t_strength, 0.2f);
    glBindVertexArray(s->trailVao);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, TRAIL_SLOTS * f->count);
  }

  glUseProgram(s->birdProg);
  set_projection(s, &s->pb, &view);
  glUniform1f(s->b_lead, (float)lead);
  glUniform2f(s->b_size, (float)(BODY_LENGTH * size), (float)(WING_SPAN * size));
  glUniform1f(s->b_flap, (float)fmod((f->time + lead) * FLAP_HZ, FLAP_WRAP));
  glUniform1f(s->b_dpr, (float)c->dpr);
  glBindVertexArray(s->birdVao);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, f->count);
  glBindVertexArray(0);
  glDisable(GL_BLEND);

  double haze = c->quality == Q_LOW ? 0 : P_num(p, "haze");
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->densityTex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, haze > 0 ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR);
  if (haze > 0) glGenerateMipmap(GL_TEXTURE_2D);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glUseProgram(s->presentProg);
  glUniform1i(s->p_density, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->p_lut, 1);
  glUniform2f(s->p_res, (float)W, (float)H);
  glUniform3fv(s->p_zenith, 1, s->zenith);
  glUniform3fv(s->p_horizon, 1, s->horizon);
  glUniform3fv(s->p_glow, 1, s->glow);
  glUniform3f(s->p_sun, (float)s->sunX, 0.06f, s->dark ? 0.5f : 0.7f);
  glUniform1f(s->p_ink, 1.7f);
  glUniform1f(s->p_haze, (float)haze);
  glUniform2f(s->p_hazeLod, (float)fmax(0, log2(H * 0.0035)), (float)fmax(0, log2(H * 0.014)));
  glUniform1f(s->p_gain, 1.0f);
  glUniform1f(s->p_dark, s->dark ? 1.0f : 0.0f);
  glUniform1ui(s->p_frame, (GLuint)(fr->frame % 61));
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_density(s);
}

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->birdProg);
  glDeleteProgram(s->trailProg);
  glDeleteProgram(s->presentProg);
  glDeleteVertexArrays(1, &s->birdVao);
  glDeleteVertexArrays(1, &s->trailVao);
  glDeleteBuffers(1, &s->instanceBuf);
  glDeleteBuffers(1, &s->trailBuf);
  glDeleteTextures(1, &s->lut);
  glDeleteFramebuffers(1, &s->densityFbo);
  glDeleteTextures(1, &s->densityTex);
  free(s->instances);
  free(s->history);
  flock_free(&s->flock);
}

const ArtDesc ART = {
    .id = "012",
    .slug = "collective-intelligence",
    .title = "Collective Intelligence",
    .title_ko = "집단 지성",
    .statement =
        "On winter evenings starlings gather above their roost in tens of thousands and the whole mass "
        "moves like one animal: it pours, folds over itself, darkens where it turns. For a long time "
        "people looked for the leader. In 1987 Craig Reynolds showed that none is needed. Give every "
        "bird three rules about the few birds beside it and the flock appears on its own; take one rule "
        "away and it is gone. This work is that demonstration, drawn in ink on a paper sky. What you are "
        "watching is not a shape that was designed. It is what five thousand small agreements look like "
        "from far away.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* only the density buffer depends on the size */
    .destroy = destroy,
};
