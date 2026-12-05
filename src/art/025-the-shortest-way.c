/*
 * 025 The Shortest Way — port of gallery/src/artworks/025-the-shortest-way (v1.0.0).
 * Renderer: fast marching (eikonal) + steepest-descent tracing on the CPU, in
 * 64-bit arithmetic exactly as eikonal.ts; the ways are drawn as instanced
 * capsules into a MAX-blended mask, then one sheet shader draws everything.
 */
#include "../core/ss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_SOURCES 7
#define CELLS 200000
#define SOURCE_RADIUS 3
#define TRACE_STEP 0.7
#define MERGE_CELLS 3
#define MERGE_AHEAD 20
#define SAME_WAY 0.8
#define SWELL_RATE 1.1
#define DRIFT_SPAN 1.25
#define ROAD_HALF_WIDTH 0.02
#define ROAD_SHOULDER 0.16
#define FADE_SECONDS 6.0

static const char *WAY_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aEnds;    // x0 y0 x1 y1, world\n"
    "layout(location = 1) in vec4 aCarry;   // flow0 flow1 time0 time1\n"
    "layout(location = 2) in vec2 aLatest;  // latest arrival upstream of each end\n"
    "uniform vec2 uResolution;\n"
    "uniform float uAspect;\n"
    "uniform float uPx;\n"
    "uniform float uHair;      // width of a way that carries one place, design pixels\n"
    "uniform float uTrunk;     // width added for a way that carries a third of the sheet\n"
    "uniform float uFront;     // arrival time the front has reached\n"
    "uniform float uTip;       // time over which a way swells behind the front\n"
    "flat out vec2 vA;\n"
    "flat out vec2 vB;\n"
    "flat out vec2 vRadius;\n"
    "flat out vec2 vTime;\n"
    "flat out vec2 vTone;\n"
    "\n"
    "// A way that carries one place is all but invisible, as a stream is at its\n"
    "// spring; one that carries a fiftieth of the sheet is black.\n"
    "float toneOf(float flow) {\n"
    "  return smoothstep(0.14, 1.0, sqrt(50.0 * flow));\n"
    "}\n"
    "\n"
    "// While the front is still out, a way carries only the places it has reached:\n"
    "// roughly the square of how far it has gone beyond this point, out of how far\n"
    "// it will go.\n"
    "float gathered(float flow, float time, float latest) {\n"
    "  float gone = clamp((uFront - time) / max(latest - time, 1e-4), 0.0, 1.0);\n"
    "  return flow * gone * gone;\n"
    "}\n"
    "\n"
    "float radiusOf(float flow, float time) {\n"
    "  float w = uHair + uTrunk * sqrt(min(1.0, 3.0 * flow));\n"
    "  return 0.5 * uPx * w * smoothstep(0.0, 1.0, (uFront - time) / uTip);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 scale = 0.5 * uResolution * vec2(1.0 / uAspect, 1.0);\n"
    "  vec2 a = (aEnds.xy + vec2(uAspect, 1.0)) * scale;\n"
    "  vec2 b = (aEnds.zw + vec2(uAspect, 1.0)) * scale;\n"
    "  float fa = gathered(aCarry.x, aCarry.z, aLatest.x);\n"
    "  float fb = gathered(aCarry.y, aCarry.w, aLatest.y);\n"
    "  float ra = radiusOf(fa, aCarry.z);\n"
    "  float rb = radiusOf(fb, aCarry.w);\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 along = len > 1e-6 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 across = vec2(-along.y, along.x);\n"
    "  float reach = max(ra, rb) + 1.0;\n"
    "  float u = float(gl_VertexID & 1);\n"
    "  float v = float(gl_VertexID >> 1) * 2.0 - 1.0;\n"
    "  vec2 p = mix(a, b, u) + along * (u * 2.0 - 1.0) * reach + across * v * reach;\n"
    "  // Nothing of a segment the front has not reached is drawn.\n"
    "  if (min(aCarry.z, aCarry.w) >= uFront) p = vec2(-10.0);\n"
    "  vA = a;\n"
    "  vB = b;\n"
    "  vRadius = vec2(ra, rb);\n"
    "  vTime = aCarry.zw;\n"
    "  vTone = vec2(toneOf(fa), toneOf(fb));\n"
    "  gl_Position = vec4(p / uResolution * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *WAY_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "flat in vec2 vA;\n"
    "flat in vec2 vB;\n"
    "flat in vec2 vRadius;\n"
    "flat in vec2 vTime;\n"
    "flat in vec2 vTone;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 d = vB - vA;\n"
    "  float h = clamp(dot(gl_FragCoord.xy - vA, d) / max(dot(d, d), 1e-8), 0.0, 1.0);\n"
    "  float dist = length(gl_FragCoord.xy - vA - d * h);\n"
    "  float r = mix(vRadius.x, vRadius.y, h);\n"
    "  float ink = clamp(0.5 + r - dist, 0.0, 1.0) - clamp(0.5 - r - dist, 0.0, 1.0);\n"
    "  o = vec4(ink * mix(vTone.x, vTone.y, h));\n"
    "}\n";

static const char *SHEET_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform vec2 uResolution;\n"
    "uniform sampler2D uTimeA;      // the survey being drawn\n"
    "uniform sampler2D uTimeB;      // the one before it\n"
    "uniform sampler2D uWays;       // r: ways of A, g: ways of B\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uSourcesA[7];\n"
    "uniform vec2 uSourcesB[7];\n"
    "uniform int uCountA;\n"
    "uniform int uCountB;\n"
    "uniform float uAspect;\n"
    "uniform float uPx;\n"
    "uniform float uFront;       // arrival time the front of A has reached\n"
    "uniform float uFrontOn;     // 1 while the front is still on the sheet\n"
    "uniform float uOld;         // how much of its ink B keeps\n"
    "uniform float uInterval;    // time between isochrones\n"
    "uniform float uWeight;\n"
    "uniform float uRelief;\n"
    "uniform float uSeams;\n"
    "uniform float uDark;\n"
    "uniform float uFrame;\n"
    "uniform vec3 uBackground;\n"
    "out vec4 o;\n"
    "\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "\n"
    "// Fraction of a pixel covered by a strip of width w whose centre is d away.\n"
    "float strip(float d, float w) {\n"
    "  return clamp(0.5 + 0.5 * w - d, 0.0, 1.0) - clamp(0.5 - 0.5 * w - d, 0.0, 1.0);\n"
    "}\n"
    "\n"
    "struct Reading {\n"
    "  float t;      // arrival time\n"
    "  vec2 g;       // its gradient, per pixel\n"
    "  float fold;   // how sharply the surface is creased here, 0 on smooth ground\n"
    "};\n"
    "\n"
    "// T between the cells: a cubic B-spline through the sixteen nearest, which\n"
    "// gives the gradient and the curvature along with the value.\n"
    "Reading read(sampler2D tex) {\n"
    "  ivec2 size = textureSize(tex, 0);\n"
    "  vec2 q = gl_FragCoord.xy / uResolution * vec2(size) - 0.5;\n"
    "  vec2 base = floor(q);\n"
    "  vec2 f = q - base;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  vec2 dw[4];\n"
    "  vec2 ddw[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (3.0 * f3 - 6.0 * f2 + 4.0) / 6.0;\n"
    "  w[2] = (-3.0 * f3 + 3.0 * f2 + 3.0 * f + 1.0) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  dw[0] = -0.5 * (1.0 - f) * (1.0 - f);\n"
    "  dw[1] = 1.5 * f2 - 2.0 * f;\n"
    "  dw[2] = -1.5 * f2 + f + 0.5;\n"
    "  dw[3] = 0.5 * f2;\n"
    "  ddw[0] = 1.0 - f;\n"
    "  ddw[1] = 3.0 * f - 2.0;\n"
    "  ddw[2] = 1.0 - 3.0 * f;\n"
    "  ddw[3] = f;\n"
    "  ivec2 corner = ivec2(base) - 1;\n"
    "  ivec2 last = size - 1;\n"
    "  float t = 0.0;\n"
    "  vec2 g = vec2(0.0);\n"
    "  float lap = 0.0;\n"
    "  for (int j = 0; j < 4; j++) {\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "      float v = texelFetch(tex, clamp(corner + ivec2(i, j), ivec2(0), last), 0).r;\n"
    "      t += w[i].x * w[j].y * v;\n"
    "      g += vec2(dw[i].x * w[j].y, w[i].x * dw[j].y) * v;\n"
    "      lap += (ddw[i].x * w[j].y + w[i].x * ddw[j].y) * v;\n"
    "    }\n"
    "  }\n"
    "  Reading r;\n"
    "  r.t = t;\n"
    "  // (The sheet's edge is not a fold.)\n"
    "  vec2 margin = min(q, vec2(last) - q);\n"
    "  r.fold = max(0.0, -lap) / max(length(g), 1e-9) * step(2.0, min(margin.x, margin.y));\n"
    "  r.g = g * vec2(size) / uResolution;\n"
    "  return r;\n"
    "}\n"
    "\n"
    "// What one survey lays on the sheet at this pixel: x isochrones, y the heavier\n"
    "// index lines among them, z the relief wash, w the seam.\n"
    "vec4 chart(Reading r) {\n"
    "  float slope = max(length(r.g), 1e-9);\n"
    "  float level = r.t / uInterval;\n"
    "  float pitch = uInterval / slope;                 // pixels between isochrones\n"
    "  float w = 0.85 * uPx * uWeight;\n"
    "  float fine = strip(abs(fract(level + 0.5) - 0.5) * pitch, w);\n"
    "  float heavy = strip(abs(fract(level / 5.0 + 0.5) - 0.5) * pitch * 5.0, 1.6 * w);\n"
    "  // Where the lines stand closer than they can be drawn, lay their tone.\n"
    "  float crowd = smoothstep(1.5 * uPx, 3.2 * uPx, pitch);\n"
    "  fine = mix(min(0.8, w / pitch), fine, crowd);\n"
    "  heavy *= smoothstep(1.5 * uPx, 3.2 * uPx, pitch * 5.0);\n"
    "\n"
    "  // Relief: T as a landscape lit from the upper left. Slow ground is steep.\n"
    "  vec2 gw = r.g * 0.5 * uResolution.y;             // per sheet half-height: |gw| = 1/c\n"
    "  vec3 n = normalize(vec3(-0.85 * gw, 1.0));\n"
    "  vec3 light = normalize(vec3(-0.56, 0.62, 0.55));\n"
    "  float shade = light.z - dot(n, light);           // > 0 on slopes turned away\n"
    "  float wash = clamp(0.62 * shade + 0.1 * (1.0 - n.z), 0.0, 1.0);\n"
    "\n"
    "  // The seam is stitched: a dash in each gap between two isochrones.\n"
    "  float gap = abs(fract(level + 0.5) - 0.5);\n"
    "  float seam = smoothstep(0.34, 0.56, r.fold) * smoothstep(0.16, 0.22, gap);\n"
    "  return vec4(fine, heavy, wash, seam);\n"
    "}\n"
    "\n"
    "float mark(vec2 p, vec2 source) {\n"
    "  vec2 c = (source + vec2(uAspect, 1.0)) * 0.5 * uResolution * vec2(1.0 / uAspect, 1.0);\n"
    "  float d = length(p - c);\n"
    "  float dot_ = clamp(1.7 * uPx - d + 0.5, 0.0, 1.0);\n"
    "  float ring = strip(abs(d - 5.2 * uPx), 0.9 * uPx);\n"
    "  return max(dot_, ring);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = gl_FragCoord.xy;\n"
    "  Reading a = read(uTimeA);\n"
    "  float slopeA = max(length(a.g), 1e-9);\n"
    "  float behind = (uFront - a.t) / slopeA;          // pixels behind the front\n"
    "  float inside = clamp(behind + 0.5, 0.0, 1.0);\n"
    "\n"
    "  vec4 A = chart(a);\n"
    "  vec4 B = vec4(0.0);\n"
    "  if (inside < 1.0) B = chart(read(uTimeB));\n"
    "\n"
    "  vec2 ways = texture(uWays, p / uResolution).rg;\n"
    "  float old = (1.0 - inside) * uOld;\n"
    "\n"
    "  // Ink is fresh just behind the front and dries to its lasting tone.\n"
    "  float fresh = uFrontOn * exp(-max(0.0, uFront - a.t) / (2.5 * uInterval));\n"
    "\n"
    "  float marksA = 0.0;\n"
    "  float marksB = 0.0;\n"
    "  for (int i = 0; i < 7; i++) {\n"
    "    if (i < uCountA) marksA = max(marksA, mark(p, uSourcesA[i]));\n"
    "    if (i < uCountB) marksB = max(marksB, mark(p, uSourcesB[i]));\n"
    "  }\n"
    "\n"
    "  // The ground: a sheet with a little tooth, darker towards its edges.\n"
    "  vec2 d = p / uResolution - 0.5;\n"
    "  float tooth = hash(floor(p / max(1.0, floor(uPx + 0.5)))) - 0.5;\n"
    "  vec3 c = uBackground * (1.0 + mix(0.014, 0.04, uDark) * tooth);\n"
    "  c *= 1.0 - mix(0.1, 0.3, uDark) * smoothstep(0.2, 0.95, dot(d, d) * 2.0);\n"
    "\n"
    "  vec3 washInk = texture(uLut, vec2(mix(0.3, 0.12, uDark), 0.5)).rgb;\n"
    "  vec3 lineInk = texture(uLut, vec2(mix(0.3, 0.62, fresh), 0.5)).rgb;\n"
    "  vec3 oldInk = texture(uLut, vec2(0.3, 0.5)).rgb;\n"
    "  vec3 heavyInk = texture(uLut, vec2(0.5, 0.5)).rgb;\n"
    "  vec3 wayInk = texture(uLut, vec2(0.97, 0.5)).rgb;\n"
    "\n"
    "  // Washes first, then lines, then the ways over everything.\n"
    "  float wash = uRelief * (A.z * inside + B.z * old);\n"
    "  c = mix(c, washInk, mix(0.42, 0.3, uDark) * wash);\n"
    "  c = mix(c, heavyInk, 0.9 * uSeams * (A.w * inside + B.w * old));\n"
    "  c = mix(c, oldInk, 0.82 * B.x * old);\n"
    "  c = mix(c, heavyInk, 0.9 * B.y * old);\n"
    "  c = mix(c, lineInk, 0.82 * A.x * inside);\n"
    "  c = mix(c, heavyInk, 0.9 * A.y * inside);\n"
    "  c = mix(c, wayInk, 0.95 * max(ways.g, marksB) * old);\n"
    "  // The front itself: a wet edge.\n"
    "  float edge = uFrontOn * strip(abs(behind), 1.5 * uPx * uWeight);\n"
    "  c = mix(c, wayInk, 0.75 * edge);\n"
    "  c = mix(c, wayInk, 0.95 * max(ways.r, marksA * inside));\n"
    "\n"
    "  c += (hash(p + uFrame * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"sources", P_NUM, 1},          {"ground", P_STR, 0, "rolling"},
    {"contrast", P_NUM, 8},         {"scale", P_NUM, 0.6},
    {"drift", P_NUM, 0.25},         {"interval", P_NUM, 0.03},
    {"ways", P_NUM, 3000},          {"swell", P_NUM, 1},
    {"relief", P_NUM, 0.6},         {"seams", P_NUM, 0.5},
    {"ghost", P_NUM, 0.3},          {"palette", P_STR, 0, "ink"},
    {"duration", P_NUM, 50},        {"rest", P_NUM, 14},
};

static const RefDef REFS[] = {
    {195912, ""},
    {161803, "sources=2"},
    {299792, "ground=veined palette=vermilion"},
    {141421, "ground=even sources=7 swell=0 palette=cyanotype"},
    {314159, "ground=strata palette=gilt"},
    {173205, "sources=3 palette=glacier"},
};

/* JS Math.round */
static double jround(double v) { return floor(v + 0.5); }

/* ─────────────────────────────── the land ───────────────────────────────── */

enum { G_ROLLING, G_VEINED, G_STRATA, G_EVEN };

typedef struct {
  int sources, ground;
  double contrast, scale, drift, ways, duration, rest;
} Settings;

typedef struct {
  int ground;
  double a, frequency, ox, oy, oz, ux, uy;
  uint32_t salt;
} Land;

static double corner(uint32_t h, double x, double y, double z) {
  switch (h % 12) {
    case 0: return x + y;
    case 1: return -x + y;
    case 2: return x - y;
    case 3: return -x - y;
    case 4: return x + z;
    case 5: return -x + z;
    case 6: return x - z;
    case 7: return -x - z;
    case 8: return y + z;
    case 9: return -y + z;
    case 10: return y - z;
    default: return -y - z;
  }
}

static double fadef(double t) { return t * t * t * (t * (t * 6 - 15) + 10); }

static double noise3(double x, double y, double z, uint32_t salt) {
  double fix = floor(x), fiy = floor(y), fiz = floor(z);
  uint32_t ix = (uint32_t)(int32_t)fix, iy = (uint32_t)(int32_t)fiy, iz = (uint32_t)(int32_t)fiz;
  double fx = x - fix, fy = y - fiy, fz = z - fiz;
  double u = fadef(fx), v = fadef(fy), w = fadef(fz);
  uint32_t hx0 = ix * 0x27d4eb2du, hx1 = (ix + 1) * 0x27d4eb2du;
  uint32_t hy0 = iy * 0x165667b1u, hy1 = (iy + 1) * 0x165667b1u;
  uint32_t hz0 = (iz * 0x3c6ef372u) ^ salt, hz1 = ((iz + 1) * 0x3c6ef372u) ^ salt;
  double g000 = corner(ss_hash32(hx0 ^ hy0 ^ hz0), fx, fy, fz);
  double g100 = corner(ss_hash32(hx1 ^ hy0 ^ hz0), fx - 1, fy, fz);
  double g010 = corner(ss_hash32(hx0 ^ hy1 ^ hz0), fx, fy - 1, fz);
  double g110 = corner(ss_hash32(hx1 ^ hy1 ^ hz0), fx - 1, fy - 1, fz);
  double g001 = corner(ss_hash32(hx0 ^ hy0 ^ hz1), fx, fy, fz - 1);
  double g101 = corner(ss_hash32(hx1 ^ hy0 ^ hz1), fx - 1, fy, fz - 1);
  double g011 = corner(ss_hash32(hx0 ^ hy1 ^ hz1), fx, fy - 1, fz - 1);
  double g111 = corner(ss_hash32(hx1 ^ hy1 ^ hz1), fx - 1, fy - 1, fz - 1);
  double x00 = g000 + u * (g100 - g000);
  double x10 = g010 + u * (g110 - g010);
  double x01 = g001 + u * (g101 - g001);
  double x11 = g011 + u * (g111 - g011);
  double y0 = x00 + v * (x10 - x00);
  double y1 = x01 + v * (x11 - x01);
  return y0 + w * (y1 - y0);
}

static Land land_of(uint32_t seed, int index, const Settings *st) {
  Rng base, rng;
  rng_init(&base, seed);
  rng = rng_fork_str(&base, "land");
  double root = sqrt(st->contrast > 1 ? st->contrast : 1);
  double ux = 1, uy = 0;
  for (int i = 0; i < 16; i++) {
    double a = rng_range(&rng, -1, 1);
    double b = rng_range(&rng, -1, 1);
    double r2 = a * a + b * b;
    if (r2 > 0.05 && r2 <= 1) {
      double r = sqrt(r2);
      ux = a / r;
      uy = b / r;
      break;
    }
  }
  Land l;
  l.ground = st->ground;
  l.a = st->ground == G_EVEN ? 0 : (root - 1) / (root + 1);
  l.frequency = 1 / st->scale;
  l.ox = rng_range(&rng, 0, 512);
  l.oy = rng_range(&rng, 0, 512);
  l.oz = rng_range(&rng, 0, 512) + index * st->drift * DRIFT_SPAN;
  l.ux = ux;
  l.uy = uy;
  l.salt = ss_hash32(seed ^ 0x51ed270bu);
  return l;
}

static double clamp1(double v) { return v < -1 ? -1 : v > 1 ? 1 : v; }

static double terrain_at(const Land *land, double x, double y) {
  double f = land->frequency;
  switch (land->ground) {
    case G_EVEN: return 0;
    case G_STRATA: {
      double along = (x * land->ux + y * land->uy) * f * 0.2;
      double across = (-x * land->uy + y * land->ux) * f * 1.35;
      double v = noise3(land->ox + along, land->oy + across, land->oz, land->salt) +
                 0.3 * noise3(land->ox + 2.3 * along + 40, land->oy + 2.3 * across, land->oz + 9, land->salt);
      return clamp1(1.9 * v);
    }
    case G_VEINED: {
      double v = noise3(land->ox + x * f * 0.8, land->oy + y * f * 0.8, land->oz, land->salt);
      double slope = 1.2 * f;
      double t = fmin(1, fmax(0, (fabs(v) - ROAD_HALF_WIDTH * slope) / (ROAD_SHOULDER * slope)));
      return 1 - 2 * t * t * (3 - 2 * t);
    }
    default: {
      double v = noise3(land->ox + x * f, land->oy + y * f, land->oz, land->salt) +
                 0.4 * noise3(land->ox + 2.1 * x * f + 17, land->oy + 2.1 * y * f + 31, land->oz + 5, land->salt);
      return clamp1(1.7 * v);
    }
  }
}

static double speed_at(const Land *land, double x, double y) {
  double n = terrain_at(land, x, y);
  return (1 + land->a * n) / (1 - land->a * n);
}

/* ─────────────────────────────── the grid ───────────────────────────────── */

typedef struct { int nx, ny; double hx, hy, x0, y0; } Grid;

static int clampi(int v, int lo, int hi) { return v < lo ? lo : v > hi ? hi : v; }

static Grid grid_for(double aspect) {
  Grid g;
  g.ny = clampi((int)jround(sqrt(CELLS / aspect)), 8, 2048);
  g.nx = clampi((int)jround(g.ny * aspect), 8, 2048);
  g.hx = (2 * aspect) / g.nx;
  g.hy = 2.0 / g.ny;
  g.x0 = -aspect;
  g.y0 = -1;
  return g;
}

/* ───────────────────────────── fast marching ────────────────────────────── */

#define TRIAL 1
#define KNOWN 2

typedef struct {
  Grid grid;
  double *time;       /* nx*ny */
  double src[2 * MAX_SOURCES];
  int count;
  double tmax;
} Solution;

typedef struct {
  const Grid *g;
  const double *slow;
  double *T;
  uint8_t *state;
  int *heap, *where;
  int size;
  double ax1, ay1, ax2, ay2;
} March;

static int fm_less(const March *m, int a, int b) {
  return m->T[a] < m->T[b] || (m->T[a] == m->T[b] && a < b);
}

static void fm_up(March *m, int k) {
  int c = m->heap[k];
  while (k > 0) {
    int parent = (k - 1) >> 1;
    int p = m->heap[parent];
    if (!fm_less(m, c, p)) break;
    m->heap[k] = p;
    m->where[p] = k;
    k = parent;
  }
  m->heap[k] = c;
  m->where[c] = k;
}

static void fm_down(March *m, int k) {
  int c = m->heap[k];
  for (;;) {
    int child = 2 * k + 1;
    if (child >= m->size) break;
    if (child + 1 < m->size && fm_less(m, m->heap[child + 1], m->heap[child])) child++;
    int q = m->heap[child];
    if (!fm_less(m, q, c)) break;
    m->heap[k] = q;
    m->where[q] = k;
    k = child;
  }
  m->heap[k] = c;
  m->where[c] = k;
}

static void fm_relax(March *m, int c, double floor_) {
  const int nx = m->g->nx, ny = m->g->ny;
  const double hx = m->g->hx, hy = m->g->hy;
  const double *T = m->T;
  const uint8_t *state = m->state;
  int i = c % nx;
  int j = (c - i) / nx;
  double s = m->slow[c];

  double tx = INFINITY, tx2 = 0;
  int hx2 = 0, cx = -1;
  if (i > 0 && state[c - 1] == KNOWN) {
    tx = T[c - 1];
    cx = c - 1;
    if (i > 1 && state[c - 2] == KNOWN && T[c - 2] <= tx) { tx2 = T[c - 2]; hx2 = 1; }
  }
  if (i < nx - 1 && state[c + 1] == KNOWN && T[c + 1] < tx) {
    tx = T[c + 1];
    cx = c + 1;
    hx2 = 0;
    if (i < nx - 2 && state[c + 2] == KNOWN && T[c + 2] <= tx) { tx2 = T[c + 2]; hx2 = 1; }
  }
  double ty = INFINITY, ty2 = 0;
  int hy2 = 0, cy = -1;
  if (j > 0 && state[c - nx] == KNOWN) {
    ty = T[c - nx];
    cy = c - nx;
    if (j > 1 && state[c - 2 * nx] == KNOWN && T[c - 2 * nx] <= ty) { ty2 = T[c - 2 * nx]; hy2 = 1; }
  }
  if (j < ny - 1 && state[c + nx] == KNOWN && T[c + nx] < ty) {
    ty = T[c + nx];
    cy = c + nx;
    hy2 = 0;
    if (j < ny - 2 && state[c + 2 * nx] == KNOWN && T[c + 2 * nx] <= ty) { ty2 = T[c + 2 * nx]; hy2 = 1; }
  }

  double t = INFINITY;
  if (cx >= 0 && cy >= 0) {
    double later = tx > ty ? tx : ty;
    if (hx2 || hy2) {
      double a = hx2 ? m->ax2 : m->ax1;
      double b = hy2 ? m->ay2 : m->ay1;
      double u = hx2 ? (4 * tx - tx2) / 3 : tx;
      double v = hy2 ? (4 * ty - ty2) / 3 : ty;
      double disc = (a + b) * s * s - a * b * (u - v) * (u - v);
      if (disc >= 0) {
        double r = (a * u + b * v + sqrt(disc)) / (a + b);
        if (r >= later) t = r;
      }
    }
    if (t == INFINITY) {
      double disc = (m->ax1 + m->ay1) * s * s - m->ax1 * m->ay1 * (tx - ty) * (tx - ty);
      if (disc >= 0) {
        double r = (m->ax1 * tx + m->ay1 * ty + sqrt(disc)) / (m->ax1 + m->ay1);
        if (r >= later) t = r;
      }
    }
    if (t == INFINITY) {
      double a = hx2 ? (4 * tx - tx2 + 2 * hx * s) / 3 : tx + hx * s;
      double b = hy2 ? (4 * ty - ty2 + 2 * hy * s) / 3 : ty + hy * s;
      t = a < b ? a : b;
    }
  } else if (cx >= 0) {
    t = hx2 ? (4 * tx - tx2 + 2 * hx * s) / 3 : tx + hx * s;
  } else if (cy >= 0) {
    t = hy2 ? (4 * ty - ty2 + 2 * hy * s) / 3 : ty + hy * s;
  } else {
    return;
  }

  if (t < floor_) t = floor_;
  if (t < m->T[c]) {
    m->T[c] = t;
    if (m->state[c] == TRIAL) {
      fm_up(m, m->where[c]);
    } else {
      m->state[c] = TRIAL;
      m->heap[m->size] = c;
      m->where[c] = m->size;
      m->size++;
      fm_up(m, m->size - 1);
    }
  }
}

static void fm_visit(March *m, int c) {
  const int nx = m->g->nx, n = nx * m->g->ny;
  int i = c % nx;
  double t = m->T[c];
  if (i > 0 && m->state[c - 1] != KNOWN) fm_relax(m, c - 1, t);
  if (i < nx - 1 && m->state[c + 1] != KNOWN) fm_relax(m, c + 1, t);
  if (c >= nx && m->state[c - nx] != KNOWN) fm_relax(m, c - nx, t);
  if (c < n - nx && m->state[c + nx] != KNOWN) fm_relax(m, c + nx, t);
}

/* Fills sol->time (allocated by caller, nx*ny) from slowness and sources. */
static void march(Solution *sol, const double *slow, const double *sources, int nsrc) {
  const Grid *g = &sol->grid;
  const int nx = g->nx, ny = g->ny, n = nx * ny;
  const double hx = g->hx, hy = g->hy, x0 = g->x0, y0 = g->y0;
  int count = nsrc < MAX_SOURCES ? nsrc : MAX_SOURCES;
  March m;
  m.g = g;
  m.slow = slow;
  m.T = sol->time;
  for (int c = 0; c < n; c++) m.T[c] = INFINITY;
  m.state = calloc((size_t)n, 1);
  m.heap = malloc(sizeof(int) * (size_t)n);
  m.where = malloc(sizeof(int) * (size_t)n);
  for (int c = 0; c < n; c++) m.where[c] = -1;
  m.size = 0;
  m.ax1 = 1 / (hx * hx);
  m.ay1 = 1 / (hy * hy);
  m.ax2 = 2.25 * m.ax1;
  m.ay2 = 2.25 * m.ay1;

  int *first = malloc(sizeof(int) * (size_t)n);
  int nfirst = 0;
  for (int k = 0; k < count; k++) {
    double sx = fmin(-x0 - hx, fmax(x0 + hx, sources[2 * k]));
    double sy = fmin(-y0 - hy, fmax(y0 + hy, sources[2 * k + 1]));
    sol->src[2 * k] = sx;
    sol->src[2 * k + 1] = sy;
    double gx = (sx - x0) / hx - 0.5;
    double gy = (sy - y0) / hy - 0.5;
    double here = slow[(int)jround(gy) * nx + (int)jround(gx)];
    double reach = SOURCE_RADIUS * fmin(hx, hy);
    int i0 = (int)fmax(0, floor(gx - SOURCE_RADIUS - 1));
    int i1 = (int)fmin(nx - 1, ceil(gx + SOURCE_RADIUS + 1));
    int j0 = (int)fmax(0, floor(gy - SOURCE_RADIUS - 1));
    int j1 = (int)fmin(ny - 1, ceil(gy + SOURCE_RADIUS + 1));
    for (int j = j0; j <= j1; j++) {
      for (int i = i0; i <= i1; i++) {
        double dx = (i - gx) * hx;
        double dy = (j - gy) * hy;
        double d = sqrt(dx * dx + dy * dy);
        if (d > reach) continue;
        int c = j * nx + i;
        double t = d * 0.5 * (here + slow[c]);
        if (m.state[c] != KNOWN) first[nfirst++] = c;
        if (t < m.T[c]) m.T[c] = t;
        m.state[c] = KNOWN;
      }
    }
  }
  sol->count = count;
  /* (The gallery sorts `first` before visiting; the result of visiting does not
     depend on the order, since nothing is settled meanwhile.) */
  for (int q = 0; q < nfirst; q++) fm_visit(&m, first[q]);

  double tmax = 0;
  while (m.size > 0) {
    int c = m.heap[0];
    m.size--;
    if (m.size > 0) {
      m.heap[0] = m.heap[m.size];
      m.where[m.heap[0]] = 0;
      fm_down(&m, 0);
    }
    m.where[c] = -1;
    m.state[c] = KNOWN;
    if (m.T[c] > tmax) tmax = m.T[c];
    fm_visit(&m, c);
  }
  for (int q = 0; q < nfirst; q++)
    if (m.T[first[q]] > tmax) tmax = m.T[first[q]];
  sol->tmax = tmax;
  free(first);
  free(m.state);
  free(m.heap);
  free(m.where);
}

static double time_at(const Solution *s, double x, double y) {
  const Grid *g = &s->grid;
  const int nx = g->nx, ny = g->ny;
  const double *T = s->time;
  double gx = fmin(nx - 1, fmax(0, (x - g->x0) / g->hx - 0.5));
  double gy = fmin(ny - 1, fmax(0, (y - g->y0) / g->hy - 0.5));
  int i = (int)fmin(nx - 2, floor(gx));
  int j = (int)fmin(ny - 2, floor(gy));
  double fx = gx - i, fy = gy - j;
  int c = j * nx + i;
  double a = T[c] + fx * (T[c + 1] - T[c]);
  double b = T[c + nx] + fx * (T[c + nx + 1] - T[c + nx]);
  return a + fy * (b - a);
}

/* ─────────────────────────── the shortest ways ──────────────────────────── */

typedef struct {
  int count;
  float *x, *y, *time, *breadth, *latest;
  int *next;
} Ways;

static double *places_of(uint32_t seed, int index, double aspect, double wanted, int *total) {
  Rng base, rng;
  char label[32];
  rng_init(&base, seed);
  snprintf(label, sizeof label, "places%d", index);
  rng = rng_fork_str(&base, label);
  int rows = (int)fmax(2, jround(sqrt(wanted / (aspect * 1.1547))));
  int cols = (int)fmax(2, jround(wanted / rows));
  double *out = malloc(sizeof(double) * 2 * (size_t)rows * (size_t)cols);
  int k = 0;
  for (int r = 0; r < rows; r++) {
    for (int c = 0; c < cols; c++, k += 2) {
      double u = (c + ((r & 1) ? 0.75 : 0.25) + rng_range(&rng, -0.42, 0.42)) / cols;
      double v = (r + 0.5 + rng_range(&rng, -0.42, 0.42)) / rows;
      out[k] = aspect * (2 * fmin(1, fmax(0, u)) - 1);
      out[k + 1] = 2 * fmin(1, fmax(0, v)) - 1;
    }
  }
  *total = rows * cols;
  return out;
}

typedef struct {
  const Solution *sol;
  const double *T;
  int nx, ny;
  double hx, hy, x0, y0;
  double dirX, dirY;
  int capacity, count;
  float *x, *y, *time;
  int *next;
  double *weight;
} Tracer;

static int tr_push(Tracer *t, double px, double py, double tm) {
  if (t->count == t->capacity) {
    t->capacity *= 2;
    t->x = realloc(t->x, sizeof(float) * (size_t)t->capacity);
    t->y = realloc(t->y, sizeof(float) * (size_t)t->capacity);
    t->time = realloc(t->time, sizeof(float) * (size_t)t->capacity);
    t->next = realloc(t->next, sizeof(int) * (size_t)t->capacity);
    t->weight = realloc(t->weight, sizeof(double) * (size_t)t->capacity);
  }
  t->x[t->count] = (float)px;
  t->y[t->count] = (float)py;
  t->time[t->count] = (float)tm;
  t->next[t->count] = -1;
  t->weight[t->count] = 0;
  return t->count++;
}

static double tr_gradx(const Tracer *t, int c, int i) {
  double tc = t->T[c];
  double l = i > 0 ? t->T[c - 1] : INFINITY;
  double r = i < t->nx - 1 ? t->T[c + 1] : INFINITY;
  if (l <= r) return l < tc ? (tc - l) / t->hx : 0;
  return r < tc ? (r - tc) / t->hx : 0;
}

static double tr_grady(const Tracer *t, int c, int j) {
  double tc = t->T[c];
  double d = j > 0 ? t->T[c - t->nx] : INFINITY;
  double u = j < t->ny - 1 ? t->T[c + t->nx] : INFINITY;
  if (d <= u) return d < tc ? (tc - d) / t->hy : 0;
  return u < tc ? (u - tc) / t->hy : 0;
}

static int tr_descent(Tracer *t, double px, double py) {
  const int nx = t->nx, ny = t->ny;
  double gx = fmin(nx - 1, fmax(0, (px - t->x0) / t->hx - 0.5));
  double gy = fmin(ny - 1, fmax(0, (py - t->y0) / t->hy - 0.5));
  int i = (int)fmin(nx - 2, floor(gx));
  int j = (int)fmin(ny - 2, floor(gy));
  double fx = gx - i, fy = gy - j;
  int c = j * nx + i;
  double w00 = (1 - fx) * (1 - fy), w10 = fx * (1 - fy), w01 = (1 - fx) * fy, w11 = fx * fy;
  double ax = w00 * tr_gradx(t, c, i) + w10 * tr_gradx(t, c + 1, i + 1) + w01 * tr_gradx(t, c + nx, i) +
              w11 * tr_gradx(t, c + nx + 1, i + 1);
  double ay = w00 * tr_grady(t, c, j) + w10 * tr_grady(t, c + 1, j) + w01 * tr_grady(t, c + nx, j + 1) +
              w11 * tr_grady(t, c + nx + 1, j + 1);
  double m = sqrt(ax * ax + ay * ay);
  if (!(m > 1e-12)) return 0;
  t->dirX = -ax / m;
  t->dirY = -ay / m;
  return 1;
}

static int tr_same_way(Tracer *t, int v, double px, double py) {
  int to = t->next[v];
  if (to < 0 || !tr_descent(t, px, py)) return 0;
  double ex = (double)t->x[to] - t->x[v];
  double ey = (double)t->y[to] - t->y[v];
  double el = sqrt(ex * ex + ey * ey);
  return el > 0 && (ex * t->dirX + ey * t->dirY) / el > SAME_WAY;
}

static const double *g_far;
static int cmp_far(const void *pa, const void *pb) {
  int a = *(const int *)pa, b = *(const int *)pb;
  double d = g_far[b] - g_far[a];
  if (d < 0) return -1;
  if (d > 0) return 1;
  return a - b; /* also when d is NaN (∞ − ∞), as `||` does */
}

static void trace(const Solution *sol, const double *places, int total, Ways *out) {
  const Grid *g = &sol->grid;
  Tracer t;
  memset(&t, 0, sizeof t);
  t.sol = sol;
  t.T = sol->time;
  t.nx = g->nx; t.ny = g->ny; t.hx = g->hx; t.hy = g->hy; t.x0 = g->x0; t.y0 = g->y0;
  t.capacity = 1 << 15;
  t.x = malloc(sizeof(float) * (size_t)t.capacity);
  t.y = malloc(sizeof(float) * (size_t)t.capacity);
  t.time = malloc(sizeof(float) * (size_t)t.capacity);
  t.next = malloc(sizeof(int) * (size_t)t.capacity);
  t.weight = malloc(sizeof(double) * (size_t)t.capacity);
  const int nx = g->nx, ny = g->ny;
  const double hx = g->hx, hy = g->hy, x0 = g->x0, y0 = g->y0;
  const int sourceCount = sol->count;
  const double *sources = sol->src;

  int sourceVertex[MAX_SOURCES];
  for (int k = 0; k < sourceCount; k++) sourceVertex[k] = tr_push(&t, sources[2 * k], sources[2 * k + 1], 0);

  const int mx = (int)ceil((double)nx / MERGE_CELLS);
  const int my = (int)ceil((double)ny / MERGE_CELLS);
#define CELL_OF(px, py) \
  (clampi((int)floor(((py) - y0) / hy), 0, ny - 1) * nx + clampi((int)floor(((px) - x0) / hx), 0, nx - 1))
#define PATCH_OF(px, py)                                                        \
  (clampi((int)floor(((py) - y0) / (hy * MERGE_CELLS)), 0, my - 1) * mx +       \
   clampi((int)floor(((px) - x0) / (hx * MERGE_CELLS)), 0, mx - 1))

  int *index = malloc(sizeof(int) * (size_t)total);
  double *far = malloc(sizeof(double) * (size_t)total);
  for (int k = 0; k < total; k++) {
    index[k] = k;
    far[k] = sol->time[CELL_OF(places[2 * k], places[2 * k + 1])];
  }
  g_far = far;
  qsort(index, (size_t)total, sizeof(int), cmp_far);

  int *occupant = malloc(sizeof(int) * (size_t)(mx * my));
  for (int i = 0; i < mx * my; i++) occupant[i] = -1;
  const double step = TRACE_STEP * fmin(hx, hy);
  const double capture = (SOURCE_RADIUS - 1) * fmin(hx, hy);
  const int limit = (int)ceil((8.0 * (nx + ny)) / TRACE_STEP);
  const double xmin = x0 + 0.5 * hx, xmax = -x0 - 0.5 * hx;
  const double ymin = y0 + 0.5 * hy, ymax = -y0 - 0.5 * hy;

  for (int q = 0; q < total; q++) {
    int k = index[q];
    double px = fmin(xmax, fmax(xmin, places[2 * k]));
    double py = fmin(ymax, fmax(ymin, places[2 * k + 1]));
    int cell = PATCH_OF(px, py);
    if (occupant[cell] >= 0 && tr_same_way(&t, occupant[cell], px, py)) {
      t.weight[occupant[cell]] += 1;
      continue;
    }
    int start = t.count;
    int last = tr_push(&t, px, py, time_at(sol, px, py));
    t.weight[last] = 1;
    if (occupant[cell] < 0) occupant[cell] = last;
    double before = t.time[last];
    int rising = 0;

    for (int n = 0;; n++) {
      int arrived = -1;
      for (int s = 0; s < sourceCount; s++) {
        double dx = px - sources[2 * s];
        double dy = py - sources[2 * s + 1];
        if (dx * dx + dy * dy < capture * capture) arrived = s;
      }
      if (arrived >= 0) {
        t.next[last] = sourceVertex[arrived];
        break;
      }
      if (n >= limit || !tr_descent(&t, px, py)) break;
      if (!tr_descent(&t, px + 0.5 * step * t.dirX, py + 0.5 * step * t.dirY)) break;
      px = fmin(xmax, fmax(xmin, px + step * t.dirX));
      py = fmin(ymax, fmax(ymin, py + step * t.dirY));
      double tm = time_at(sol, px, py);
      rising = tm >= before ? rising + 1 : 0;
      if (rising > 6) break;
      before = tm;
      cell = PATCH_OF(px, py);
      int there = occupant[cell];
      if (there >= 0 && there < start && tr_same_way(&t, there, px, py)) {
        double offX = (double)t.x[last] - t.x[there];
        double offY = (double)t.y[last] - t.y[there];
        double offT = (double)t.time[last] - t.time[there];
        int join = there;
        for (int a = 1; a <= MERGE_AHEAD; a++) {
          int onward = t.next[join];
          if (onward < 0) break;
          join = onward;
          if (a == MERGE_AHEAD || t.next[join] < 0) break;
          double u = (double)a / MERGE_AHEAD;
          double apart = 1 - u * u * (3 - 2 * u);
          int v = tr_push(&t, fmin(xmax, fmax(xmin, t.x[join] + apart * offX)),
                          fmin(ymax, fmax(ymin, t.y[join] + apart * offY)), t.time[join] + apart * offT);
          t.next[last] = v;
          last = v;
        }
        t.next[last] = join;
        break;
      }
      int v = tr_push(&t, px, py, tm);
      t.next[last] = v;
      last = v;
      if (there < 0) occupant[cell] = v;
    }
  }
#undef CELL_OF
#undef PATCH_OF

  const int count = t.count;
  int *waiting = calloc((size_t)count, sizeof(int));
  for (int v = 0; v < count; v++)
    if (t.next[v] >= 0) waiting[t.next[v]]++;
  int *queue = malloc(sizeof(int) * (size_t)count);
  int head = 0, tail = 0;
  for (int v = 0; v < count; v++)
    if (waiting[v] == 0) queue[tail++] = v;
  double *breadth = calloc((size_t)count, sizeof(double));
  double *above = calloc((size_t)count, sizeof(double));
  float *latest = malloc(sizeof(float) * (size_t)count);
  memcpy(latest, t.time, sizeof(float) * (size_t)count);
  while (head < tail) {
    int v = queue[head++];
    breadth[v] = above[v] > 0 ? fmin(t.weight[v], SWELL_RATE * above[v] + 0.25) : t.weight[v];
    int to = t.next[v];
    if (to < 0) continue;
    t.weight[to] += t.weight[v];
    if (latest[v] > latest[to]) latest[to] = latest[v];
    if (breadth[v] > above[to]) above[to] = breadth[v];
    if (--waiting[to] == 0) queue[tail++] = to;
  }
  float *drawn = malloc(sizeof(float) * (size_t)count);
  double scale = total > 0 ? 1.0 / total : 0;
  for (int v = 0; v < count; v++) drawn[v] = (float)(breadth[v] * scale);

  out->count = count;
  out->x = t.x;
  out->y = t.y;
  out->time = t.time;
  out->next = t.next;
  out->breadth = drawn;
  out->latest = latest;
  free(t.weight);
  free(waiting);
  free(queue);
  free(breadth);
  free(above);
  free(index);
  free(far);
  free(occupant);
}

/* ─────────────────────────────── a survey ───────────────────────────────── */

static int sources_of(uint32_t seed, int index, int count, double aspect, double *out) {
  Rng base, rng;
  char label[32];
  rng_init(&base, seed);
  snprintf(label, sizeof label, "sources%d", index);
  rng = rng_fork_str(&base, label);
  int n = clampi(count, 1, MAX_SOURCES);
  double reachX = (n == 1 ? 0.5 : 0.8) * aspect;
  double reachY = n == 1 ? 0.5 : 0.8;
  for (int k = 0; k < n; k++) {
    double bestX = 0, bestY = 0, best = -1;
    int tries = k == 0 ? 1 : 12;
    for (int tt = 0; tt < tries; tt++) {
      double cx = rng_range(&rng, -reachX, reachX);
      double cy = rng_range(&rng, -reachY, reachY);
      double nearest = INFINITY;
      for (int m = 0; m < k; m++) {
        double dx = cx - out[2 * m], dy = cy - out[2 * m + 1];
        nearest = fmin(nearest, dx * dx + dy * dy);
      }
      if (nearest > best) {
        best = nearest;
        bestX = cx;
        bestY = cy;
      }
    }
    out[2 * k] = bestX;
    out[2 * k + 1] = bestY;
  }
  return n;
}

/* ──────────────────────────────── the clock ─────────────────────────────── */

typedef struct { int index; double elapsed, reach, fading; } Moment;

static Moment moment_at(long steps, double dt, double duration, double rest) {
  long spread = (long)fmax(1, jround(duration / dt));
  long period = spread + (long)fmax(0, jround(rest / dt));
  Moment m;
  m.index = (int)(steps / period);
  long within = steps - (long)m.index * period;
  m.elapsed = within * dt;
  double f = fmin(1, m.elapsed / FADE_SECONDS);
  m.reach = fmin(1, (double)within / spread);
  m.fading = 1 - f * f * (3 - 2 * f);
  return m;
}

/* ───────────────────────────────── state ────────────────────────────────── */

typedef struct {
  int valid, index;
  double aspect;
  double tmax;
  int nsources;
  float sources[2 * MAX_SOURCES];
  GLuint timeTexture, vao, ends, carry, latest;
  int segments;
} Layer;

typedef struct {
  const ArtCtx *ctx;
  GLuint wayProg, sheetProg, lut, waysTex, waysFbo;
  int waysW, waysH;
  Layer layers[2];
  float background[3];
  int dark;
  long steps;
  Settings settings;
} State;

static Layer *layer_of(State *s, int index, int keep) {
  const ArtCtx *c = s->ctx;
  double aspect = (double)c->w / c->h;
  for (int i = 0; i < 2; i++)
    if (s->layers[i].valid && s->layers[i].index == index && s->layers[i].aspect == aspect) return &s->layers[i];
  Layer *layer = &s->layers[0];
  for (int i = 0; i < 2; i++) {
    Layer *l = &s->layers[i];
    if (!l->valid || l->index != keep || l->aspect != aspect) {
      layer = l;
      break;
    }
  }

  /* surveyOf */
  const Settings *st = &s->settings;
  Land land = land_of(c->seed, index, st);
  Solution sol;
  sol.grid = grid_for(aspect);
  const Grid *g = &sol.grid;
  const int n = g->nx * g->ny;
  double *slow = malloc(sizeof(double) * (size_t)n);
  for (int j = 0, k = 0; j < g->ny; j++) {
    double y = g->y0 + (j + 0.5) * g->hy;
    for (int i = 0; i < g->nx; i++, k++) slow[k] = 1 / speed_at(&land, g->x0 + (i + 0.5) * g->hx, y);
  }
  double src[2 * MAX_SOURCES];
  int nsrc = sources_of(c->seed, index, (int)jround(st->sources), aspect, src);
  sol.time = malloc(sizeof(double) * (size_t)n);
  march(&sol, slow, src, nsrc);
  free(slow);
  int total = 0;
  double *places = places_of(c->seed, index, aspect, st->ways, &total);
  Ways w;
  trace(&sol, places, total, &w);
  free(places);

  float *tf = malloc(sizeof(float) * (size_t)n);
  for (int k = 0; k < n; k++) tf[k] = (float)sol.time[k];
  glBindTexture(GL_TEXTURE_2D, layer->timeTexture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_R32F, g->nx, g->ny, 0, GL_RED, GL_FLOAT, tf);
  free(tf);
  free(sol.time);

  int segments = 0;
  for (int v = 0; v < w.count; v++)
    if (w.next[v] >= 0) segments++;
  float *ends = malloc(sizeof(float) * 4 * (size_t)(segments + 1));
  float *carry = malloc(sizeof(float) * 4 * (size_t)(segments + 1));
  float *upstream = malloc(sizeof(float) * 2 * (size_t)(segments + 1));
  for (int v = 0, k = 0; v < w.count; v++) {
    int to = w.next[v];
    if (to < 0) continue;
    ends[k] = w.x[v];
    ends[k + 1] = w.y[v];
    ends[k + 2] = w.x[to];
    ends[k + 3] = w.y[to];
    double bv = w.breadth[v], bt = w.breadth[to];
    carry[k] = w.breadth[v];
    carry[k + 1] = (float)fmax(bv, fmin(bt, SWELL_RATE * bv + 1e-4));
    carry[k + 2] = w.time[v];
    carry[k + 3] = w.time[to];
    upstream[k >> 1] = w.latest[v];
    upstream[(k >> 1) + 1] = w.latest[to];
    k += 4;
  }
  glBindBuffer(GL_ARRAY_BUFFER, layer->ends);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 4 * (size_t)segments), ends, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, layer->carry);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 4 * (size_t)segments), carry, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, layer->latest);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(sizeof(float) * 2 * (size_t)segments), upstream, GL_STATIC_DRAW);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  free(ends);
  free(carry);
  free(upstream);
  free(w.x);
  free(w.y);
  free(w.time);
  free(w.next);
  free(w.breadth);
  free(w.latest);

  layer->segments = segments;
  memset(layer->sources, 0, sizeof layer->sources);
  for (int k = 0; k < 2 * sol.count; k++) layer->sources[k] = (float)sol.src[k];
  layer->nsources = sol.count;
  layer->tmax = sol.tmax;
  layer->index = index;
  layer->aspect = aspect;
  layer->valid = 1;
  return layer;
}

static void allocate_ways(State *s) {
  const ArtCtx *c = s->ctx;
  if (s->waysFbo) glDeleteFramebuffers(1, &s->waysFbo);
  if (s->waysTex) glDeleteTextures(1, &s->waysTex);
  s->waysW = c->w > 1 ? c->w : 1;
  s->waysH = c->h > 1 ? c->h : 1;
  s->waysTex = ss_texture(s->waysW, s->waysH, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
  s->waysFbo = ss_fbo(s->waysTex);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  s->wayProg = ss_program(WAY_VERTEX, WAY_FRAGMENT);
  s->sheetProg = ss_program(SS_FULLSCREEN_VERTEX, SHEET_FRAGMENT);

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  for (int i = 0; i < 2; i++) {
    Layer *l = &s->layers[i];
    glGenTextures(1, &l->timeTexture);
    glBindTexture(GL_TEXTURE_2D, l->timeTexture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glGenVertexArrays(1, &l->vao);
    glGenBuffers(1, &l->ends);
    glGenBuffers(1, &l->carry);
    glGenBuffers(1, &l->latest);
    glBindVertexArray(l->vao);
    glBindBuffer(GL_ARRAY_BUFFER, l->ends);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glVertexAttribDivisor(0, 1);
    glBindBuffer(GL_ARRAY_BUFFER, l->carry);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glVertexAttribDivisor(1, 1);
    glBindBuffer(GL_ARRAY_BUFFER, l->latest);
    glEnableVertexAttribArray(2);
    glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 0, 0);
    glVertexAttribDivisor(2, 1);
    glBindVertexArray(0);
    l->valid = 0;
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  allocate_ways(s);

  Settings *st = &s->settings;
  st->sources = (int)jround(P_num(p, "sources"));
  st->ground = P_is(p, "ground", "veined")   ? G_VEINED
               : P_is(p, "ground", "strata") ? G_STRATA
               : P_is(p, "ground", "even")   ? G_EVEN
                                             : G_ROLLING;
  st->contrast = P_num(p, "contrast");
  st->scale = P_num(p, "scale");
  st->drift = P_num(p, "drift");
  st->ways = P_num(p, "ways");
  st->duration = P_num(p, "duration");
  st->rest = P_num(p, "rest");
  s->steps = 0;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->steps++;
}

static double design_pixel(const ArtCtx *c) {
  return fmin(4, fmax(0.5, sqrt((double)c->w * c->h) / 1000));
}

static void draw_ways(State *s, Layer *layer, int channel, double front) {
  glColorMask(channel == 0, channel == 1, GL_FALSE, GL_FALSE);
  glClear(GL_COLOR_BUFFER_BIT);
  glUniform1f(glGetUniformLocation(s->wayProg, "uFront"), (float)front);
  glBindVertexArray(layer->vao);
  if (layer->segments > 0) glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, layer->segments);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  const int W = c->w, H = c->h;
  const double aspect = (double)W / H;
  if (s->waysW != (W > 1 ? W : 1) || s->waysH != (H > 1 ? H : 1)) allocate_ways(s);

  Moment m = moment_at(s->steps, c->timestep, P_num(p, "duration"), P_num(p, "rest"));
  int moving = m.reach < 1;
  Layer *current = layer_of(s, m.index, m.index - 1);
  Layer *previous = moving ? layer_of(s, m.index - 1, m.index) : current;
  if (!moving) {
    layer_of(s, m.index + 1, m.index);
    current = layer_of(s, m.index, m.index + 1);
    previous = current;
  }
  double tmax = current->tmax;
  double spreadSteps = fmax(1, jround(P_num(p, "duration") / c->timestep));
  double reach = moving ? fmin(1, m.reach + f->alpha / spreadSteps) : 1;
  double front = moving ? reach * tmax * 1.02 : 1e9;
  double px = design_pixel(c);
  double interval = P_num(p, "interval");
  const double weight = 1;

  /* 1 — the ways of both surveys, each into its own channel. (Redrawn every
     frame; the gallery caches them, with the same result.) */
  GLint u;
  glBindFramebuffer(GL_FRAMEBUFFER, s->waysFbo);
  glViewport(0, 0, W, H);
  glClearColor(0, 0, 0, 0);
  glEnable(GL_BLEND);
  glBlendEquation(GL_MAX);
  glBlendFunc(GL_ONE, GL_ONE);
  glUseProgram(s->wayProg);
#define UW(name) glGetUniformLocation(s->wayProg, name)
  glUniform2f(UW("uResolution"), (float)W, (float)H);
  glUniform1f(UW("uAspect"), (float)aspect);
  glUniform1f(UW("uPx"), (float)px);
  glUniform1f(UW("uHair"), (float)(0.8 * weight));
  glUniform1f(UW("uTrunk"), (float)(6 * P_num(p, "swell") * weight));
  glUniform1f(UW("uTip"), (float)(2 * interval));
#undef UW
  if (moving) draw_ways(s, previous, 1, 1e9);
  draw_ways(s, current, 0, front);
  glBindVertexArray(0);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glBlendEquation(GL_FUNC_ADD);
  glDisable(GL_BLEND);

  /* 2 — the sheet. */
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glUseProgram(s->sheetProg);
#define US(name) (u = glGetUniformLocation(s->sheetProg, name))
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, current->timeTexture);
  glUniform1i(US("uTimeA"), 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, previous->timeTexture);
  glUniform1i(US("uTimeB"), 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->waysTex);
  glUniform1i(US("uWays"), 2);
  glActiveTexture(GL_TEXTURE3);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(US("uLut"), 3);
  glUniform2f(US("uResolution"), (float)W, (float)H);
  glUniform2fv(US("uSourcesA[0]"), MAX_SOURCES, current->sources);
  glUniform2fv(US("uSourcesB[0]"), MAX_SOURCES, previous->sources);
  glUniform1i(US("uCountA"), current->nsources);
  glUniform1i(US("uCountB"), previous->nsources);
  glUniform1f(US("uAspect"), (float)aspect);
  glUniform1f(US("uPx"), (float)px);
  glUniform1f(US("uFront"), (float)front);
  glUniform1f(US("uFrontOn"), moving ? 1.0f : 0.0f);
  double ghost = P_num(p, "ghost");
  glUniform1f(US("uOld"), (float)(ghost + (1 - ghost) * m.fading));
  glUniform1f(US("uInterval"), (float)interval);
  glUniform1f(US("uWeight"), (float)weight);
  glUniform1f(US("uRelief"), (float)P_num(p, "relief"));
  glUniform1f(US("uSeams"), (float)P_num(p, "seams"));
  glUniform1f(US("uDark"), s->dark ? 1.0f : 0.0f);
  glUniform1f(US("uFrame"), (float)(f->frame % 61));
  glUniform3fv(US("uBackground"), 1, s->background);
#undef US
  (void)u;
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_ways(s); /* surveys are keyed by aspect and remade on demand */
}

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->wayProg);
  glDeleteProgram(s->sheetProg);
  glDeleteTextures(1, &s->lut);
  if (s->waysFbo) glDeleteFramebuffers(1, &s->waysFbo);
  if (s->waysTex) glDeleteTextures(1, &s->waysTex);
  for (int i = 0; i < 2; i++) {
    Layer *l = &s->layers[i];
    glDeleteTextures(1, &l->timeTexture);
    glDeleteVertexArrays(1, &l->vao);
    glDeleteBuffers(1, &l->ends);
    glDeleteBuffers(1, &l->carry);
    glDeleteBuffers(1, &l->latest);
  }
}

const ArtDesc ART = {
    .id = "025",
    .slug = "the-shortest-way",
    .title = "The Shortest Way",
    .title_ko = "가장 짧은 길",
    .statement =
        "In 1956 Edsger Dijkstra, tired from shopping in Amsterdam, sat down at a café and in twenty "
        "minutes worked out how to find the shortest route between two cities. He used no paper. The rule "
        "he found fits in a sentence: of everything not yet settled, settle whatever is nearest. Nothing "
        "chosen that way ever has to be reconsidered, because whatever might still improve on it is already "
        "further off. This sheet is that rule carried to its limit, where the cities have become every "
        "point of a plane and the roads have become the ground itself. Nothing on it was placed by hand. "
        "The contours are where the front stood; the dark strokes are what every place would do if asked "
        "the way home; and the seams are the places that could not answer, having two.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
