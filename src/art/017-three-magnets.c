/*
 * 017 Three Magnets — port of gallery/src/artworks/017-three-magnets.
 * Renderer: GPU basin map (one RK4-integrated bob per texel, float ping-pong
 * state), folded into a running-average history and cross-faded to screen.
 * The magnets' motion and the energy-landscape analysis run on the CPU in
 * double precision (magnets.ts).
 */
#include "../core/ss.h"

#include <string.h>

#define MAX_MAGNETS 6
#define MAX_WELLS 8
#define CHUNK_STEPS 24
#define MAP_FRAMES 24
#define BLEND 0.28
#define FLOW 0.08
#define PRIME 2
#define STEP_ETA 0.14
#define STEP_MAX 0.25
#define RIM_MARGIN 0.08
#define GRID 21
#define MERGE 1e-4
#define WANDER_REACH 0.32
#define IMBALANCE_REACH 0.45

static const double MAP_PIXELS[3] = {420000, 1000000, 2100000}; /* low, medium, high */

/* ─────────────────────────────── shaders ─────────────────────────────── */

#define PHYSICS \
    "uniform int uCount;\n" \
    "uniform vec3 uMagnet[6];   // x, y, strength\n" \
    "uniform float uSpring;\n" \
    "uniform float uFriction;\n" \
    "uniform float uH2;\n" \
    "uniform int uWells;\n" \
    "uniform vec4 uWell[8];       // x, y, floor, rim\n" \
    "uniform vec2 uOrigin;                   // plane position of the map's corner (jitter included)\n" \
    "uniform float uUnit;                    // plane units per texel\n" \
    "\n" \
    "// Force without friction, potential energy, and the local stiffness.\n" \
    "void probe(vec2 p, out vec2 f, out float u, out float stiff) {\n" \
    "  f = -uSpring * p;\n" \
    "  u = 0.5 * uSpring * dot(p, p);\n" \
    "  stiff = uSpring;\n" \
    "  for (int i = 0; i < 6; i++) {\n" \
    "    if (i >= uCount) break;\n" \
    "    vec2 d = uMagnet[i].xy - p;\n" \
    "    float inv = inversesqrt(dot(d, d) + uH2);\n" \
    "    float inv3 = uMagnet[i].z * inv * inv * inv;\n" \
    "    u -= uMagnet[i].z * inv;\n" \
    "    f += d * inv3;\n" \
    "    stiff += inv3;\n" \
    "  }\n" \
    "}\n" \
    "\n" \
    "int nearestWell(vec2 p) {\n" \
    "  int best = 0;\n" \
    "  float bestD = 1e30;\n" \
    "  for (int i = 0; i < 8; i++) {\n" \
    "    if (i >= uWells) break;\n" \
    "    vec2 d = uWell[i].xy - p;\n" \
    "    float dd = dot(d, d);\n" \
    "    if (dd < bestD) { bestD = dd; best = i; }\n" \
    "  }\n" \
    "  return best;\n" \
    "}\n" \
    "\n" \
    "// Fraction of a step at which the energy passed through 'level': the cubic\n" \
    "// through both ends with the known slopes dE/dt = -c v^2, by bisection.\n" \
    "float crossing(float e0, float e1, float d0, float d1, float level) {\n" \
    "  float lo = 0.0;\n" \
    "  float hi = 1.0;\n" \
    "  for (int i = 0; i < 16; i++) {\n" \
    "    float s = 0.5 * (lo + hi);\n" \
    "    float s2 = s * s;\n" \
    "    float s3 = s2 * s;\n" \
    "    float value = (2.0 * s3 - 3.0 * s2 + 1.0) * e0 + (s3 - 2.0 * s2 + s) * d0\n" \
    "                + (3.0 * s2 - 2.0 * s3) * e1 + (s3 - s2) * d1;\n" \
    "    if (value > level) lo = s; else hi = s;\n" \
    "  }\n" \
    "  return 0.5 * (lo + hi);\n" \
    "}\n" \
    "\n" \
    "// Advance one bob by at most 'steps' steps. 'meta' is (clock, -, well or -1, age).\n" \
    "void advance(inout vec4 s, inout vec4 meta, int steps) {\n" \
    "  vec2 p = s.xy;\n" \
    "  vec2 v = s.zw;\n" \
    "  float t = meta.x;\n" \
    "  vec2 f; float u; float stiff;\n" \
    "  probe(p, f, u, stiff);\n" \
    "  float e = 0.5 * dot(v, v) + u;\n" \
    "  if (t == 0.0) {\n" \
    "    // Let go inside a well already: record how deep.\n" \
    "    int w = nearestWell(p);\n" \
    "    float rim = uWell[w].w;\n" \
    "    if (e < rim) {\n" \
    "      meta = vec4(0.0, 0.0, float(w), -min(1.0, (rim - e) / max(1e-6, rim - uWell[w].z)));\n" \
    "      return;\n" \
    "    }\n" \
    "  }\n" \
    "  for (int n = 0; n < steps; n++) {\n" \
    "    float speed0 = dot(v, v);\n" \
    "    float dt = min(0.2500, 0.1400 * inversesqrt(stiff));\n" \
    "    float h = 0.5 * dt;\n" \
    "    vec2 a1 = f - uFriction * v;\n" \
    "    vec2 v2 = v + h * a1;\n" \
    "    probe(p + h * v, f, u, stiff);\n" \
    "    vec2 a2 = f - uFriction * v2;\n" \
    "    vec2 v3 = v + h * a2;\n" \
    "    probe(p + h * v2, f, u, stiff);\n" \
    "    vec2 a3 = f - uFriction * v3;\n" \
    "    vec2 v4 = v + dt * a3;\n" \
    "    probe(p + dt * v3, f, u, stiff);\n" \
    "    vec2 a4 = f - uFriction * v4;\n" \
    "    p += (dt / 6.0) * (v + 2.0 * v2 + 2.0 * v3 + v4);\n" \
    "    v += (dt / 6.0) * (a1 + 2.0 * a2 + 2.0 * a3 + a4);\n" \
    "\n" \
    "    probe(p, f, u, stiff);\n" \
    "    float speed1 = dot(v, v);\n" \
    "    float e1 = 0.5 * speed1 + u;\n" \
    "    int w = nearestWell(p);\n" \
    "    float rim = uWell[w].w;\n" \
    "    if (e1 < rim) {\n" \
    "      float part = crossing(e, e1, -uFriction * speed0 * dt, -uFriction * speed1 * dt, rim);\n" \
    "      meta = vec4(t + dt, 0.0, float(w), t + dt * part);\n" \
    "      s = vec4(p, v);\n" \
    "      return;\n" \
    "    }\n" \
    "    t += dt;\n" \
    "    e = e1;\n" \
    "  }\n" \
    "  s = vec4(p, v);\n" \
    "  meta = vec4(t, 0.0, -1.0, 0.0);\n" \
    "}\n" \
    "\n" \
    "vec2 release() {\n" \
    "  return uOrigin + gl_FragCoord.xy * uUnit;\n" \
    "}\n"

/* One chunk of every bob's motion (float targets). */
static const char *STEP_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    PHYSICS
    "uniform sampler2D uState;\n"
    "uniform sampler2D uMeta;\n"
    "uniform int uInit;\n"
    "layout(location = 0) out vec4 oState;\n"
    "layout(location = 1) out vec4 oMeta;\n"
    "void main() {\n"
    "  vec4 s;\n"
    "  vec4 meta;\n"
    "  if (uInit == 1) {\n"
    "    s = vec4(release(), 0.0, 0.0);\n"
    "    meta = vec4(0.0, 0.0, -1.0, 0.0);\n"
    "  } else {\n"
    "    ivec2 q = ivec2(gl_FragCoord.xy);\n"
    "    meta = texelFetch(uMeta, q, 0);\n"
    "    s = texelFetch(uState, q, 0);\n"
    "    if (meta.z >= 0.0) {\n"
    "      oState = s;\n"
    "      oMeta = meta;\n"
    "      return;\n"
    "    }\n"
    "  }\n"
    "  advance(s, meta, 24);\n"
    "  oState = s;\n"
    "  oMeta = meta;\n"
    "}";

/* Colour a finished map and fold it into the history (float-target variant). */
static const char *SHADE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uMeta;\n"
    "uniform sampler2D uHistory;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uSegment[8];   // where on the ramp each well's colours begin; < 0: none\n"
    "uniform float uTref;\n"
    "uniform float uBands;\n"
    "uniform float uRings;\n"
    "uniform float uFlow;\n"
    "uniform float uVein;\n"
    "uniform float uShade;\n"
    "uniform float uCore;\n"
    "uniform float uBlend;\n"
    "uniform float uDark;\n"
    "uniform vec3 uGround;\n"
    "uniform vec3 uCrest;\n"
    "uniform float uBandDepth;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "// (well, age) of a texel; well < 0: undecided.\n"
    "vec2 fate(ivec2 q) {\n"
    "  q = clamp(q, ivec2(0), textureSize(uMeta, 0) - 1);\n"
    "  vec4 m = texelFetch(uMeta, q, 0);\n"
    "  return m.zw;\n"
    "}\n"
    "\n"
    "// The colour of one texel of the map.\n"
    "vec3 tint(ivec2 q) {\n"
    "  vec2 here = fate(q);\n"
    "  vec2 n0 = fate(q + ivec2(1, 0));\n"
    "  vec2 n1 = fate(q + ivec2(-1, 0));\n"
    "  vec2 n2 = fate(q + ivec2(0, 1));\n"
    "  vec2 n3 = fate(q + ivec2(0, -1));\n"
    "\n"
    "  // How many neighbours were caught elsewhere, and how fast the age changes\n"
    "  // among those that were caught here.\n"
    "  float other = 0.0;\n"
    "  float slope = 0.0;\n"
    "  float same = 0.0;\n"
    "  if (n0.x != here.x) other += 1.0; else { slope = max(slope, abs(n0.y - here.y)); same += 1.0; }\n"
    "  if (n1.x != here.x) other += 1.0; else { slope = max(slope, abs(n1.y - here.y)); same += 1.0; }\n"
    "  if (n2.x != here.x) other += 1.0; else { slope = max(slope, abs(n2.y - here.y)); same += 1.0; }\n"
    "  if (n3.x != here.x) other += 1.0; else { slope = max(slope, abs(n3.y - here.y)); same += 1.0; }\n"
    "\n"
    "  vec3 c = uGround;\n"
    "  int w = int(here.x);\n"
    "  if (w >= 0) {\n"
    "    float tau = max(here.y, 0.0) / uTref;\n"
    "    float core = clamp(-here.y, 0.0, 1.0);\n"
    "\n"
    "    // Bands of equal settling time, like the growth rings of an agate. Where\n"
    "    // they become finer than the grid they fade to their mean.\n"
    "    // Inside the calm centre the rings continue, counted by depth.\n"
    "    // A whole number of them, so that the very centre is always a crest.\n"
    "    // The bands travel: towards the well outside its calm centre, and on down\n"
    "    // into it inside. (cos is even, so the two meet without a step at the rim.)\n"
    "    float turns = uBands * tau + uRings * core + (here.y > 0.0 ? uFlow : -uFlow);\n"
    "    float fine = same > 0.0 ? slope * (here.y > 0.0 ? uBands / uTref : uRings) : 1.0;\n"
    "    float band = 0.5 - 0.5 * cos(6.2831853 * turns);\n"
    "    band = mix(0.5, band, 1.0 - smoothstep(0.22, 0.6, fine));\n"
    "\n"
    "    // Each well has one ink: a place on the palette's ramp.\n"
    "    float seg = uSegment[w];\n"
    "    vec3 ink = seg >= 0.0\n"
    "      ? texture(uLut, vec2(mix(0.004, 0.996, seg), 0.5)).rgb\n"
    "      : mix(uGround, vec3(uDark > 0.5 ? 0.62 : 0.32), 0.6);\n"
    "    // The calm centre of a well: the ink at its most intense.\n"
    "    vec3 crest = uDark > 0.5 ? mix(ink, vec3(1.0), 0.4) : mix(ink, uCrest, 0.6);\n"
    "    float calm = core * core * uCore;\n"
    "    ink = mix(ink, crest, calm);\n"
    "\n"
    "    // The longer the bob wandered before it was caught, the deeper the tone.\n"
    "    float keep = mix(1.0, 0.2 + 0.8 * exp(-1.15 * tau), uShade);\n"
    "    keep *= 1.0 - uBandDepth * band * (1.0 - 0.7 * calm);\n"
    "    c = mix(uGround, ink, keep);\n"
    "    // Seams between wells.\n"
    "    c = mix(c, uGround, uVein * other * 0.25);\n"
    "  }\n"
    "  return c;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  // A small tent filter over the map: its edges are those of a set, and\n"
    "  // would otherwise be staircases.\n"
    "  ivec2 q = ivec2(gl_FragCoord.xy);\n"
    "  vec3 c = vec3(0.0);\n"
    "  for (int j = -1; j <= 1; j++) {\n"
    "    for (int i = -1; i <= 1; i++) {\n"
    "      float w = (i == 0 ? 2.0 : 1.0) * (j == 0 ? 2.0 : 1.0);\n"
    "      c += w * tint(q + ivec2(i, j));\n"
    "    }\n"
    "  }\n"
    "  c /= 16.0;\n"
    "\n"
    "  vec3 history = texture(uHistory, vUv).rgb;\n"
    "  o = vec4(mix(history, c, uBlend), 1.0);\n"
    "}";

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uPrevious;\n"
    "uniform sampler2D uCurrent;\n"
    "uniform float uPhase;\n"
    "uniform float uDark;\n"
    "uniform float uFrame;\n"
    "uniform vec2 uResolution;\n"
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
    "  vec3 c = mix(texture(uPrevious, vUv).rgb, texture(uCurrent, vUv).rgb, uPhase);\n"
    "  vec2 d = gl_FragCoord.xy / uResolution - 0.5;\n"
    "  c *= 1.0 - mix(0.07, 0.26, uDark) * smoothstep(0.18, 0.95, dot(d, d) * 2.0);\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}";

/* ────────────────────────────── parameters ───────────────────────────── */

static const ParamDef PARAMS[] = {
    {"magnets", P_NUM, 3},       {"friction", P_NUM, 0.15},  {"height", P_NUM, 0.25},
    {"spring", P_NUM, 0.5},      {"wander", P_NUM, 0.65},    {"imbalance", P_NUM, 0.3},
    {"turn", P_NUM, 2},          {"tempo", P_NUM, 2},        {"extent", P_NUM, 2.4},
    {"bands", P_NUM, 4},         {"contrast", P_NUM, 0.35},  {"shade", P_NUM, 0.8},
    {"core", P_NUM, 0.5},        {"vein", P_NUM, 0.5},       {"palette", P_STR, 0, "prism"},
};

static const RefDef REFS[] = {
    {173205, ""},
    {271828, "palette=rose friction=0.18"},
    {314159, "palette=vermilion extent=3.4 friction=0.13"},
    {141421, "palette=gilt magnets=4 friction=0.19"},
    {161803, "palette=ink magnets=2 friction=0.2 extent=2.8 bands=7"},
    {299792, "palette=glacier height=0.55 friction=0.2"},
};

/* ───────────────────────── magnets.ts (CPU, double) ──────────────────── */

typedef struct {
  int count;
  double mx[MAX_MAGNETS], my[MAX_MAGNETS], strength[MAX_MAGNETS];
  double spring, friction, height;
} Field;

typedef struct { double fx, fy, u, stiffness; } Probe;

typedef struct {
  int count;
  double x[MAX_WELLS], y[MAX_WELLS], floor_[MAX_WELLS], rim[MAX_WELLS];
  int magnet[MAX_WELLS];
  int saddles;
} Landscape;

typedef struct { double wa, wb, ws, pa, pb, ps, ea, eb; } Orbit;
typedef struct { double angle; Orbit orbits[MAX_MAGNETS]; } Tableau;

static double potential(const Field *f, double x, double y) {
  double u = 0.5 * f->spring * (x * x + y * y);
  double h2 = f->height * f->height;
  for (int i = 0; i < f->count; i++) {
    double dx = f->mx[i] - x, dy = f->my[i] - y;
    u -= f->strength[i] / sqrt(dx * dx + dy * dy + h2);
  }
  return u;
}

static void probe(const Field *f, double x, double y, Probe *out) {
  double h2 = f->height * f->height;
  double fx = -f->spring * x, fy = -f->spring * y;
  double u = 0.5 * f->spring * (x * x + y * y);
  double stiffness = f->spring;
  for (int i = 0; i < f->count; i++) {
    double dx = f->mx[i] - x, dy = f->my[i] - y;
    double inv = 1 / sqrt(dx * dx + dy * dy + h2);
    double s = f->strength[i];
    double inv3 = s * inv * inv * inv;
    u -= s * inv;
    fx += dx * inv3;
    fy += dy * inv3;
    stiffness += inv3;
  }
  out->fx = fx;
  out->fy = fy;
  out->u = u;
  out->stiffness = stiffness;
}

static void hessian(const Field *f, double x, double y, double *a, double *b, double *d) {
  double h2 = f->height * f->height;
  double uxx = f->spring, uyy = f->spring, uxy = 0;
  for (int i = 0; i < f->count; i++) {
    double dx = x - f->mx[i], dy = y - f->my[i];
    double d2 = dx * dx + dy * dy + h2;
    double inv = 1 / sqrt(d2);
    double inv3 = f->strength[i] * inv * inv * inv;
    double inv5 = (3 * inv3) / d2;
    uxx += inv3 - inv5 * dx * dx;
    uyy += inv3 - inv5 * dy * dy;
    uxy -= inv5 * dx * dy;
  }
  *a = uxx;
  *b = uxy;
  *d = uyy;
}

static int newton(const Field *f, double *px, double *py) {
  Probe pr;
  for (int i = 0; i < 40; i++) {
    probe(f, *px, *py, &pr);
    double a, b, d;
    hessian(f, *px, *py, &a, &b, &d);
    double det = a * d - b * b;
    if (fabs(det) < 1e-14) return 0;
    double sx = (d * pr.fx - b * pr.fy) / det;
    double sy = (a * pr.fy - b * pr.fx) / det;
    double len = hypot(sx, sy);
    if (len > 0.25) {
      sx *= 0.25 / len;
      sy *= 0.25 / len;
    }
    *px += sx;
    *py += sy;
    if (len < 1e-13) return 1;
    if (!(fabs(*px) < 50 && fabs(*py) < 50)) return 0;
  }
  probe(f, *px, *py, &pr);
  return hypot(pr.fx, pr.fy) < 1e-9;
}

static void descend(const Field *f, double x, double y, double *ox, double *oy) {
  Probe pr;
  for (int i = 0; i < 4000; i++) {
    probe(f, x, y, &pr);
    double g = hypot(pr.fx, pr.fy);
    if (g < 1e-7) break;
    double step = fmin(0.5 / pr.stiffness, 0.05 / g);
    x += step * pr.fx;
    y += step * pr.fy;
  }
  newton(f, &x, &y);
  *ox = x;
  *oy = y;
}

typedef struct { double x, y, u, rim; } Well;

static int well_at(const Field *f, Well *wells, int *nw, double x, double y) {
  for (int i = 0; i < *nw; i++)
    if (hypot(wells[i].x - x, wells[i].y - y) < MERGE) return i;
  double a, b, d;
  hessian(f, x, y, &a, &b, &d);
  if (!(a * d - b * b > 0 && a + d > 0)) return -1;
  if (*nw >= MAX_WELLS) return -1;
  wells[*nw] = (Well){x, y, potential(f, x, y), INFINITY};
  return (*nw)++;
}

static void analyse(const Field *f, Landscape *out) {
  Well wells[MAX_WELLS];
  int nw = 0;
  double x, y;
  for (int i = 0; i < f->count; i++) {
    descend(f, f->mx[i], f->my[i], &x, &y);
    well_at(f, wells, &nw, x, y);
  }

  double reach = 0;
  for (int i = 0; i < f->count; i++) reach = fmax(reach, hypot(f->mx[i], f->my[i]));
  reach = reach * 1.35 + 0.2;
  static double sx[GRID * GRID], sy[GRID * GRID];
  int ns = 0;
  for (int j = 0; j < GRID; j++) {
    for (int i = 0; i < GRID; i++) {
      double px = ((i + 0.5) / GRID - 0.5) * 2 * reach;
      double py = ((j + 0.5) / GRID - 0.5) * 2 * reach;
      if (!newton(f, &px, &py)) continue;
      double a, b, d;
      hessian(f, px, py, &a, &b, &d);
      if (a * d - b * b >= 0) continue;
      int dup = 0;
      for (int k = 0; k < ns && !dup; k++)
        if (hypot(sx[k] - px, sy[k] - py) < MERGE) dup = 1;
      if (dup) continue;
      sx[ns] = px;
      sy[ns] = py;
      ns++;
    }
  }

  for (int k = 0; k < ns; k++) {
    double a, b, d;
    hessian(f, sx[k], sy[k], &a, &b, &d);
    double lambda = 0.5 * (a + d) - sqrt(0.25 * (a - d) * (a - d) + b * b);
    double ex = b, ey = lambda - a;
    if (fabs(ex) + fabs(ey) < 1e-12) {
      ex = lambda - d;
      ey = b;
    }
    if (fabs(ex) + fabs(ey) < 1e-12) {
      ex = a < d ? 1 : 0;
      ey = a < d ? 0 : 1;
    }
    double n = hypot(ex, ey);
    ex /= n;
    ey /= n;
    double u = potential(f, sx[k], sy[k]);
    for (int sign = -1; sign <= 1; sign += 2) {
      descend(f, sx[k] + sign * 1e-3 * ex, sy[k] + sign * 1e-3 * ey, &x, &y);
      int w = well_at(f, wells, &nw, x, y);
      if (w >= 0) wells[w].rim = fmin(wells[w].rim, u);
    }
  }

  out->count = nw;
  out->saddles = ns;
  for (int i = 0; i < MAX_WELLS; i++) {
    if (i >= nw) {
      out->x[i] = out->y[i] = out->floor_[i] = out->rim[i] = 0;
      out->magnet[i] = -1;
      continue;
    }
    const Well *w = &wells[i];
    out->x[i] = w->x;
    out->y[i] = w->y;
    out->floor_[i] = w->u;
    double rim = isfinite(w->rim) ? w->rim : w->u + 1;
    out->rim[i] = rim - RIM_MARGIN * (rim - w->u);
    int best = -1;
    double bestD = INFINITY;
    for (int m = 0; m < f->count; m++) {
      double dd = hypot(f->mx[m] - w->x, f->my[m] - w->y);
      if (dd < bestD) {
        bestD = dd;
        best = m;
      }
    }
    out->magnet[i] = bestD < 0.5 ? best : -1;
  }
}

static double unit_hash(uint32_t seed, uint32_t salt) {
  return ss_hash32(seed ^ ((salt + 1u) * 0x9e3779b1u)) / 4294967296.0;
}

static void seed_tableau(Tableau *t, uint32_t seed) {
  for (int i = 0; i < MAX_MAGNETS; i++) {
    uint32_t b = (uint32_t)i * 16;
    Orbit *o = &t->orbits[i];
    o->wa = SS_TAU / (150 + 210 * unit_hash(seed, b + 0));
    o->wb = SS_TAU / (150 + 210 * unit_hash(seed, b + 1));
    o->ws = SS_TAU / (200 + 260 * unit_hash(seed, b + 2));
    o->pa = SS_TAU * unit_hash(seed, b + 3);
    o->pb = SS_TAU * unit_hash(seed, b + 4);
    o->ps = SS_TAU * unit_hash(seed, b + 5);
    o->ea = 0.55 + 0.45 * unit_hash(seed, b + 6);
    o->eb = 0.55 + 0.45 * unit_hash(seed, b + 7);
  }
  t->angle = SS_TAU * unit_hash(seed, 999);
}

static double phase_of(double omega, double t, double offset) {
  double turns = (omega * t) / SS_TAU;
  return (turns - floor(turns)) * SS_TAU + offset;
}

static void field_at(const Tableau *tb, const Params *p, double t, Field *out) {
  int n = (int)floor(P_num(p, "magnets") + 0.5);
  if (n > MAX_MAGNETS) n = MAX_MAGNETS;
  if (n < 2) n = 2;
  out->count = n;
  out->spring = P_num(p, "spring");
  out->friction = P_num(p, "friction");
  out->height = P_num(p, "height");
  double turn = phase_of((SS_TAU * P_num(p, "turn")) / 3600, t, tb->angle);
  double room = fmin(1, 2 * sin(M_PI / n) / 1.2);
  double reach = WANDER_REACH * P_num(p, "wander") * room;
  double imbalance = P_num(p, "imbalance");
  for (int i = 0; i < n; i++) {
    const Orbit *o = &tb->orbits[i];
    double a = turn + (SS_TAU * i) / n;
    double ca = cos(a), sa = sin(a);
    double radial = reach * o->ea * sin(phase_of(o->wa, t, o->pa));
    double tangential = reach * o->eb * sin(phase_of(o->wb, t, o->pb));
    out->mx[i] = (1 + radial) * ca - tangential * sa;
    out->my[i] = (1 + radial) * sa + tangential * ca;
    out->strength[i] = 1 + IMBALANCE_REACH * imbalance * sin(phase_of(o->ws, t, o->ps));
  }
  for (int i = n; i < MAX_MAGNETS; i++) out->mx[i] = out->my[i] = out->strength[i] = 0;
}

static double halton(int index, int base) {
  double f = 1, r = 0;
  int i = index;
  while (i > 0) {
    f /= base;
    r += f * (i % base);
    i /= base;
  }
  return r;
}

/* ─────────────────────────────── artwork ─────────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  GLuint step_prog, shade_prog, present_prog, lut;
  GLuint state_tex[4]; /* [pos/vel, meta] × 2 */
  GLuint state_fbo[2];
  GLuint hist_tex[2], hist_fbo[2];
  int map_w, map_h;
  int source, current, flat;
  Tableau tableau;
  Field field;
  Landscape land;
  float magnet_data[MAX_MAGNETS * 3], well_data[MAX_WELLS * 4], segment_data[MAX_WELLS];
  long tick;
  double clock;
  int maps, map_valid;
  float ground[3], crest[3];
  int dark;
  /* step uniforms */
  GLint s_count, s_magnet, s_spring, s_friction, s_h2, s_wells, s_well, s_origin, s_unit, s_state,
      s_meta, s_init;
  /* shade uniforms */
  GLint h_meta, h_history, h_lut, h_segment, h_tref, h_bands, h_rings, h_flow, h_vein, h_shade,
      h_core, h_blend, h_dark, h_ground, h_crest, h_band_depth;
  /* present uniforms */
  GLint p_previous, p_current, p_phase, p_dark, p_frame, p_res;
} State;

static void release(State *s) {
  glDeleteFramebuffers(2, s->state_fbo);
  glDeleteFramebuffers(2, s->hist_fbo);
  glDeleteTextures(4, s->state_tex);
  glDeleteTextures(2, s->hist_tex);
  memset(s->state_fbo, 0, sizeof s->state_fbo);
  memset(s->hist_fbo, 0, sizeof s->hist_fbo);
  memset(s->state_tex, 0, sizeof s->state_tex);
  memset(s->hist_tex, 0, sizeof s->hist_tex);
}

/* Size the map for the canvas and the quality. Returns 0 if nothing changed. */
static int allocate(State *s) {
  const ArtCtx *c = s->ctx;
  double cap = MAP_PIXELS[c->quality];
  double scale = fmin(1, sqrt(cap / ((double)c->w * c->h)));
  int width = (int)floor(c->w * scale + 0.5), height = (int)floor(c->h * scale + 0.5);
  if (width < 2) width = 2;
  if (height < 2) height = 2;
  if (width == s->map_w && height == s->map_h && s->hist_tex[0]) return 0;
  release(s);
  s->map_w = width;
  s->map_h = height;

  static const GLenum BUFS[2] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1};
  for (int i = 0; i < 2; i++) {
    GLuint st = ss_texture(width, height, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
    GLuint meta = ss_texture(width, height, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
    GLuint fbo;
    glGenFramebuffers(1, &fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, st, 0);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT1, GL_TEXTURE_2D, meta, 0);
    glDrawBuffers(2, BUFS);
    GLenum status = glCheckFramebufferStatus(GL_FRAMEBUFFER);
    if (status != GL_FRAMEBUFFER_COMPLETE) ss_log("017: state framebuffer incomplete 0x%x", status);
    s->state_tex[i * 2] = st;
    s->state_tex[i * 2 + 1] = meta;
    s->state_fbo[i] = fbo;
  }
  static const float ZERO[4] = {0, 0, 0, 0};
  for (int i = 0; i < 2; i++) {
    s->hist_tex[i] = ss_texture(width, height, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
    s->hist_fbo[i] = ss_fbo(s->hist_tex[i]);
    /* WebGL zero-fills new textures; GL may not. */
    glBindFramebuffer(GL_FRAMEBUFFER, s->hist_fbo[i]);
    glClearBufferfv(GL_COLOR, 0, ZERO);
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  return 1;
}

static void apply_palette(State *s) {
  const Palette *pal = ss_palette(P_str(&s->ctx->params, "palette"));
  ss_hex(pal->background, s->ground);
  s->dark = pal->dark;
  ss_hex(pal->stops[pal->nstops - 1], s->crest);
  if (s->lut) ss_update_ramp_lut(s->lut, pal->stops, pal->nstops);
  else s->lut = ss_ramp_lut(pal->stops, pal->nstops);
}

/* Fix the magnets where they are now and set every bob at rest on its texel. */
static void begin_map(State *s) {
  const Params *p = &s->ctx->params;
  field_at(&s->tableau, p, s->clock, &s->field);
  analyse(&s->field, &s->land);
  const Field *f = &s->field;
  const Landscape *land = &s->land;
  for (int i = 0; i < MAX_MAGNETS; i++) {
    s->magnet_data[i * 3] = (float)f->mx[i];
    s->magnet_data[i * 3 + 1] = (float)f->my[i];
    s->magnet_data[i * 3 + 2] = i < f->count ? (float)f->strength[i] : 0.0f;
  }
  int n = f->count;
  for (int i = 0; i < MAX_WELLS; i++) {
    s->well_data[i * 4] = (float)land->x[i];
    s->well_data[i * 4 + 1] = (float)land->y[i];
    s->well_data[i * 4 + 2] = (float)land->floor_[i];
    s->well_data[i * 4 + 3] = (float)land->rim[i];
    int m = i < land->count ? land->magnet[i] : -1;
    s->segment_data[i] = m >= 0 ? (float)(0.05 + (double)m / n) : -1.0f;
  }

  int index = s->maps++ % 16;
  double jx = halton(index + 1, 2) - 0.5, jy = halton(index + 1, 3) - 0.5;
  int short_side = s->map_w < s->map_h ? s->map_w : s->map_h;
  double unit = (2 * P_num(p, "extent")) / short_side;

  glUseProgram(s->step_prog);
  glUniform1i(s->s_count, n);
  glUniform3fv(s->s_magnet, MAX_MAGNETS, s->magnet_data);
  glUniform1f(s->s_spring, (float)f->spring);
  glUniform1f(s->s_friction, (float)f->friction);
  glUniform1f(s->s_h2, (float)(f->height * f->height));
  glUniform1i(s->s_wells, land->count > 1 ? land->count : 1);
  glUniform4fv(s->s_well, MAX_WELLS, s->well_data);
  glUniform2f(s->s_origin, (float)((jx - 0.5 * s->map_w) * unit), (float)((jy - 0.5 * s->map_h) * unit));
  glUniform1f(s->s_unit, (float)unit);
  s->map_valid = 1;
}

/* One pass over the map: CHUNK_STEPS steps for every bob still free. */
static void advance(State *s, int first) {
  glUseProgram(s->step_prog);
  glDisable(GL_BLEND);
  glViewport(0, 0, s->map_w, s->map_h);
  int target = 1 - s->source;
  glBindFramebuffer(GL_FRAMEBUFFER, s->state_fbo[target]);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->state_tex[s->source * 2]);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->state_tex[s->source * 2 + 1]);
  glUniform1i(s->s_state, 0);
  glUniform1i(s->s_meta, 1);
  glUniform1i(s->s_init, first ? 1 : 0);
  s->source = target;
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

/* Colour the finished map and fold it into the history with this weight. */
static void fold(State *s, double weight) {
  const Params *p = &s->ctx->params;
  int target = 1 - s->current;
  glUseProgram(s->shade_prog);
  glDisable(GL_BLEND);
  glViewport(0, 0, s->map_w, s->map_h);
  glBindFramebuffer(GL_FRAMEBUFFER, s->hist_fbo[target]);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->state_tex[s->source * 2 + 1]);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->hist_tex[s->current]);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->h_meta, 0);
  glUniform1i(s->h_history, 1);
  glUniform1i(s->h_lut, 2);
  glUniform1fv(s->h_segment, MAX_WELLS, s->segment_data);
  glUniform1f(s->h_band_depth, (float)P_num(p, "contrast"));
  glUniform3fv(s->h_crest, 1, s->crest);
  glUniform1f(s->h_tref, (float)(1.6 / s->field.friction));
  double bands = P_num(p, "bands");
  glUniform1f(s->h_bands, (float)bands);
  glUniform1f(s->h_flow, (float)fmod(s->clock * FLOW, 1.0));
  double rings = bands > 0 ? fmax(1, floor(bands / 2 + 0.5)) : 0;
  glUniform1f(s->h_rings, (float)rings);
  glUniform1f(s->h_vein, (float)P_num(p, "vein"));
  glUniform1f(s->h_shade, (float)P_num(p, "shade"));
  glUniform1f(s->h_core, (float)P_num(p, "core"));
  glUniform1f(s->h_blend, (float)weight);
  glUniform1f(s->h_dark, s->dark ? 1.0f : 0.0f);
  glUniform3fv(s->h_ground, 1, s->ground);
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  s->current = target;
  s->flat = 0;
}

static void whole_map(State *s) {
  begin_map(s);
  for (int i = 0; i < MAP_FRAMES; i++) advance(s, i == 0);
}

/* Fill the history with the picture as it stands at this instant. */
static void prime(State *s) {
  for (int i = 0; i < PRIME; i++) {
    whole_map(s);
    fold(s, 1.0 / (i + 1));
  }
  s->flat = 1;
  s->map_valid = 0;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->step_prog = ss_program(SS_FULLSCREEN_VERTEX, STEP_FRAGMENT);
  s->shade_prog = ss_program(SS_FULLSCREEN_VERTEX, SHADE_FRAGMENT);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
#define U(prog, name, str) s->name = glGetUniformLocation(s->prog, str)
  U(step_prog, s_count, "uCount"); U(step_prog, s_magnet, "uMagnet[0]");
  U(step_prog, s_spring, "uSpring"); U(step_prog, s_friction, "uFriction");
  U(step_prog, s_h2, "uH2"); U(step_prog, s_wells, "uWells"); U(step_prog, s_well, "uWell[0]");
  U(step_prog, s_origin, "uOrigin"); U(step_prog, s_unit, "uUnit");
  U(step_prog, s_state, "uState"); U(step_prog, s_meta, "uMeta"); U(step_prog, s_init, "uInit");
  U(shade_prog, h_meta, "uMeta"); U(shade_prog, h_history, "uHistory"); U(shade_prog, h_lut, "uLut");
  U(shade_prog, h_segment, "uSegment[0]"); U(shade_prog, h_tref, "uTref");
  U(shade_prog, h_bands, "uBands"); U(shade_prog, h_rings, "uRings"); U(shade_prog, h_flow, "uFlow");
  U(shade_prog, h_vein, "uVein"); U(shade_prog, h_shade, "uShade"); U(shade_prog, h_core, "uCore");
  U(shade_prog, h_blend, "uBlend"); U(shade_prog, h_dark, "uDark");
  U(shade_prog, h_ground, "uGround"); U(shade_prog, h_crest, "uCrest");
  U(shade_prog, h_band_depth, "uBandDepth");
  U(present_prog, p_previous, "uPrevious"); U(present_prog, p_current, "uCurrent");
  U(present_prog, p_phase, "uPhase"); U(present_prog, p_dark, "uDark");
  U(present_prog, p_frame, "uFrame"); U(present_prog, p_res, "uResolution");
#undef U
  apply_palette(s);
  s->flat = 1;
  allocate(s);

  /* reset() */
  seed_tableau(&s->tableau, ctx->seed);
  s->tick = 0;
  s->clock = 0;
  s->maps = 0;
  prime(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  int phase = (int)(s->tick % MAP_FRAMES);
  if (phase == 0) begin_map(s);
  if (s->map_valid) {
    advance(s, phase == 0);
    if (phase == MAP_FRAMES - 1) fold(s, BLEND);
  }
  s->tick++;
  s->clock += f->dt * P_num(&s->ctx->params, "tempo");
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->hist_tex[1 - s->current]);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->hist_tex[s->current]);
  glUniform1i(s->p_previous, 0);
  glUniform1i(s->p_current, 1);
  double phase = ((s->tick % MAP_FRAMES) + f->alpha) / MAP_FRAMES;
  glUniform1f(s->p_phase, s->flat ? 1.0f : (float)fmin(1, phase));
  glUniform1f(s->p_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->p_frame, (float)f->frame);
  glUniform2f(s->p_res, (float)c->w, (float)c->h);
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  if (allocate(s)) prime(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release(s);
  glDeleteProgram(s->step_prog);
  glDeleteProgram(s->shade_prog);
  glDeleteProgram(s->present_prog);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "017",
    .slug = "three-magnets",
    .title = "Three Magnets",
    .title_ko = "세 개의 자석",
    .statement =
        "Nothing here is random. A pendulum let go from the same place stops over the same magnet "
        "every time; the rule is three lines long and has no dice in it. And yet for most of the "
        "plane the question “which magnet?” cannot be answered by looking nearby, because next to "
        "every point that ends at one magnet there are points that end at each of the others. The "
        "picture is a map of that question, made by asking it of every pixel. Where the answer is "
        "certain the map is calm — an eye around each magnet. Everywhere else it is marbled paper: "
        "three inks that are never mixed and never separate. The magnets themselves move a little, "
        "slowly, and the whole map is drawn again a few times a second; what flows is not ink but "
        "the answer.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
