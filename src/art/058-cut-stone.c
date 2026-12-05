/*
 * 058 Cut Stone — port of gallery/src/artworks/058-cut-stone (v1.0.0).
 * Renderer: spectral rays traced on the CPU (optics.ts, lamp.ts, spectrum.ts),
 * drawn as instanced additive lines into a half-float sheet, accumulated with
 * exponential persistence, a two-level blurred halo, and a present pass that
 * lays the light on velvet with the stone's section as a hairline.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#define DEG (M_PI / 180.0)
#define TAU_D (2.0 * M_PI)

/* Frames of history kept, so that any recent frame can be traced again. */
#define RING 640
/* When this many frames are missing from the picture it is rebuilt rather than caught up. */
#define GAP 6
/* Fewest rays given to an old frame when the picture is rebuilt. */
#define FLOOR_RAYS 96
/* Where the tenure clock starts: a quarter of the way into the first stone. */
#define START 0.25
#define MAX_VERTICES 16
/* Light inside the stone crosses itself many times; drawn at this fraction. */
#define INSIDE_GAIN 0.4

#define LAMBDA_MIN 380.0
#define LAMBDA_MAX 730.0
#define BINS 256

#define K_INCIDENT 0
#define K_GLANCE 1
#define K_INSIDE 2
#define K_EXIT 3
#define SEGMENT 6
#define TRACE_CUTOFF 0.004
#define TRACE_BOUNCES 24
#define SEG_CAPACITY (2 + 2 * TRACE_BOUNCES)
#define RECORD 8
#define RAYS_HIGH 1500

#define LAMP_PERIOD 240.0
#define SECOND_RATE 2.618033988749895
#define TILT (5 * DEG)
#define SHIFT_PERIOD 300.0
#define FADE_S 3.5

static const int RAYS[3] = {600, 1000, 1500};
static const double UNIT = 1.0 / 4294967296.0;

/* ─────────────────────────────── shaders ─────────────────────────────── */

static const char *LINE_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aSegment;   // x0, y0, x1, y1 in stone widths\n"
    "layout(location = 1) in vec4 aColour;    // linear rgb (signed), fall-off per stone width\n"
    "uniform vec2 uRes;\n"
    "uniform vec2 uCentre;\n"
    "uniform float uScale;\n"
    "uniform float uHalf;\n"
    "out float vSide;\n"
    "out float vAlong;\n"
    "out vec4 vColour;\n"
    "void main() {\n"
    "  float end = float(gl_VertexID >> 1);\n"
    "  float side = float(gl_VertexID & 1) * 2.0 - 1.0;\n"
    "  vec2 a = uCentre + uScale * aSegment.xy;\n"
    "  vec2 b = uCentre + uScale * aSegment.zw;\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 t = len > 0.0 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 p = mix(a, b, end) + vec2(-t.y, t.x) * side * uHalf;\n"
    "  vSide = side * uHalf;\n"
    "  vAlong = end * len / uScale;\n"
    "  vColour = aColour;\n"
    "  gl_Position = vec4(p / uRes * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static const char *LINE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform float uHalf;\n"
    "uniform float uGain;\n"
    "in float vSide;\n"
    "in float vAlong;\n"
    "in vec4 vColour;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float cover = clamp(uHalf - abs(vSide), 0.0, 1.0);\n"
    "  o = vec4(vColour.rgb * (cover * uGain * exp(-vColour.a * vAlong)), 1.0);\n"
    "}\n";

static const char *COPY =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uSource;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  o = vec4(texelFetch(uSource, ivec2(gl_FragCoord.xy), 0).rgb, 1.0);\n"
    "}\n";

static const char *SHRINK =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uSource;\n"
    "uniform vec2 uTexel;       // one source texel, in uv\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec3 c = texture(uSource, vUv + uTexel * vec2(-1.0, -1.0)).rgb\n"
    "         + texture(uSource, vUv + uTexel * vec2(1.0, -1.0)).rgb\n"
    "         + texture(uSource, vUv + uTexel * vec2(-1.0, 1.0)).rgb\n"
    "         + texture(uSource, vUv + uTexel * vec2(1.0, 1.0)).rgb;\n"
    "  o = vec4(0.25 * c, 1.0);\n"
    "}\n";

static const char *BLUR =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uSource;\n"
    "uniform vec2 uStep;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec3 c = 0.2270270 * texture(uSource, vUv).rgb\n"
    "         + 0.3162162 * (texture(uSource, vUv + 1.3846154 * uStep).rgb + texture(uSource, vUv - 1.3846154 * uStep).rgb)\n"
    "         + 0.0702703 * (texture(uSource, vUv + 3.2307692 * uStep).rgb + texture(uSource, vUv - 3.2307692 * uStep).rgb);\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uLight;\n"
    "uniform sampler2D uNear;\n"
    "uniform sampler2D uWide;\n"
    "uniform vec2 uRes;\n"
    "uniform vec2 uCentre;\n"
    "uniform float uScale;\n"
    "uniform vec2 uTurn;                       // cos, sin of the stone's tilt\n"
    "uniform vec2 uVertex[16];\n"
    "uniform vec2 uNormal[16];\n"
    "uniform int uCount;\n"
    "uniform float uStone;                     // how present the stone is, 0..1\n"
    "uniform vec3 uTint;\n"
    "uniform float uExposure;\n"
    "uniform float uGlow;\n"
    "uniform float uDpr;\n"
    "uniform float uFrame;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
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
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  ivec2 c = ivec2(i);\n"
    "  return mix(mix(hash(c), hash(c + ivec2(1, 0)), f.x),\n"
    "             mix(hash(c + ivec2(0, 1)), hash(c + ivec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 frag = gl_FragCoord.xy;\n"
    "\n"
    "  // Where this pixel is in the stone's own frame.\n"
    "  vec2 w = (frag - uCentre) / uScale;\n"
    "  vec2 p = vec2(uTurn.x * w.x + uTurn.y * w.y, -uTurn.y * w.x + uTurn.x * w.y);\n"
    "  float d = -1e9;\n"
    "  for (int i = 0; i < 16; i++) {\n"
    "    if (i >= uCount) break;\n"
    "    d = max(d, dot(p - uVertex[i], uNormal[i]));\n"
    "  }\n"
    "  float px = d * uScale;\n"
    "  float inside = clamp(0.5 - px, 0.0, 1.0) * uStone;\n"
    "  float rim = clamp(1.0 - abs(px) / (0.8 * uDpr), 0.0, 1.0) * uStone;\n"
    "\n"
    "  // The pile of the cloth: short fibres lying one way, in slow patches.\n"
    "  vec2 q = frag / uDpr;\n"
    "  vec2 along = vec2(0.82 * q.x + 0.57 * q.y, -0.57 * q.x + 0.82 * q.y);\n"
    "  float fibre = noise(along * vec2(0.22, 0.85)) * 0.6 + noise(along * vec2(0.5, 1.9) + 31.0) * 0.4;\n"
    "  float patch_ = noise(q / 110.0 + 7.0) * 0.6 + noise(q / 37.0 + 19.0) * 0.4;\n"
    "  float nap = mix(0.5, 1.3, fibre) * (0.8 + 0.4 * patch_);\n"
    "\n"
    "  vec3 light = texelFetch(uLight, ivec2(frag), 0).rgb;\n"
    "  vec3 halo = 0.6 * texture(uNear, vUv).rgb + 0.4 * texture(uWide, vUv).rgb;\n"
    "  light = light * mix(nap, 1.0, inside) + uGlow * halo * mix(0.75 + 0.25 * nap, 1.0, inside);\n"
    "  light *= uExposure;\n"
    "\n"
    "  // A single wavelength lies outside the screen's colours: bring it in towards its own grey.\n"
    "  float lum = dot(light, vec3(0.2126, 0.7152, 0.0722));\n"
    "  float low = min(light.r, min(light.g, light.b));\n"
    "  if (low < 0.0) light = lum > 0.0 ? lum + (light - lum) * (lum / (lum - low)) : vec3(0.0);\n"
    "  light = max(light, 0.0);\n"
    "  vec3 col = 1.0 - exp(-light);\n"
    "\n"
    "  // The cloth itself, barely there, and the body and edge of the stone.\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float fall = 1.0 - 0.55 * smoothstep(0.1, 0.9, dot(v, v) * 2.4);\n"
    "  vec3 cloth = vec3(0.0034, 0.0029, 0.0042) * (0.35 + 1.3 * fibre * (0.6 + 0.8 * patch_)) * fall;\n"
    "  col += cloth * (1.0 - inside);\n"
    "  col += uTint * (0.0045 * inside + 0.05 * rim);\n"
    "\n"
    "  col = mix(12.92 * col, 1.055 * pow(max(col, 1e-6), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, col));\n"
    "  col += (hash(ivec2(frag) + ivec2(int(uFrame) * 17, int(uFrame) * 5)) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

/* ─────────────────────────────── params ──────────────────────────────── */

static const ParamDef PARAMS[] = {
    {"cut", P_STR, 0, "auto"},    {"material", P_STR, 0, "auto"}, {"dwell", P_NUM, 100},
    {"kelvin", P_NUM, 6000},      {"arc", P_NUM, 40},             {"speed", P_NUM, 1},
    {"pencils", P_NUM, 40},       {"breadth", P_NUM, 0.003},      {"spread", P_NUM, 0.2},
    {"incident", P_NUM, 0.08},    {"reach", P_NUM, 2.2},          {"persistence", P_NUM, 0.3},
    {"exposure", P_NUM, 1},       {"glow", P_NUM, 0.3},
};

static const RefDef REFS[] = {
    {191900, ""},
    {166600, "cut=prism material=flint pencils=10 reach=4"},
    {191901, "cut=shallow material=diamond"},
    {177200, "cut=octahedron material=diamond pencils=32"},
    {181500, "cut=emerald material=sapphire kelvin=3000"},
    {191900, "cut=brilliant material=diamond pencils=1 breadth=0.012 spread=0.5 incident=0.3 reach=3.5"},
};

/* ────────────────────────────── materials ────────────────────────────── */

typedef struct {
  const char *id;
  double a;
  double terms[6];
  int nterms;
  float tint[3];
} Material;

static const Material MATERIALS[] = {
    {"diamond", 1, {0.3306, 0.175 * 0.175, 4.3356, 0.106 * 0.106}, 4, {0.86f, 0.93f, 1.0f}},
    {"sapphire", 1,
     {1.4313493, 0.0726631 * 0.0726631, 0.65054713, 0.1193242 * 0.1193242, 5.3414021, 18.028251 * 18.028251},
     6, {0.62f, 0.74f, 1.0f}},
    {"flint", 1, {1.73759695, 0.013188707, 0.313747346, 0.0623068142, 1.89878101, 155.23629}, 6,
     {1.0f, 0.95f, 0.8f}},
    {"quartz", 1.28604141, {1.07044083, 1.00585997e-2, 1.10202242, 100}, 4, {0.95f, 0.94f, 1.0f}},
    {"crown", 1, {1.03961212, 0.00600069867, 0.231792344, 0.0200179144, 1.01046945, 103.560653}, 6,
     {0.8f, 1.0f, 0.93f}},
};

static const Material *get_material(const char *id) {
  for (int i = 0; i < SS_COUNT(MATERIALS); i++)
    if (strcmp(MATERIALS[i].id, id) == 0) return &MATERIALS[i];
  return &MATERIALS[0];
}

static double refractive_index(const Material *m, double nm) {
  double l = nm * 1e-3, l2 = l * l;
  double n2 = m->a;
  for (int i = 0; i < m->nterms; i += 2) n2 += (m->terms[i] * l2) / (l2 - m->terms[i + 1]);
  return sqrt(n2);
}

/* ─────────────────────────────── stones ──────────────────────────────── */

typedef struct {
  int count;
  double x[MAX_VERTICES], y[MAX_VERTICES], nx[MAX_VERTICES], ny[MAX_VERTICES];
} Stone;

static void make_stone(Stone *s, const double *pts, int count) {
  s->count = count;
  for (int i = 0; i < count; i++) {
    s->x[i] = pts[2 * i];
    s->y[i] = pts[2 * i + 1];
  }
  for (int i = 0; i < count; i++) {
    int j = (i + 1) % count;
    double ex = s->x[j] - s->x[i], ey = s->y[j] - s->y[i];
    double len = hypot(ex, ey);
    s->nx[i] = ey / len;
    s->ny[i] = -ex / len;
  }
}

static void normalised(Stone *s, const double *pts, int count) {
  double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
  for (int i = 0; i < count; i++) {
    x0 = fmin(x0, pts[2 * i]);
    x1 = fmax(x1, pts[2 * i]);
    y0 = fmin(y0, pts[2 * i + 1]);
    y1 = fmax(y1, pts[2 * i + 1]);
  }
  double k = 1 / (x1 - x0);
  double out[2 * MAX_VERTICES];
  for (int i = 0; i < count; i++) {
    out[2 * i] = (pts[2 * i] - 0.5 * (x0 + x1)) * k;
    out[2 * i + 1] = (pts[2 * i + 1] - 0.5 * (y0 + y1)) * k;
  }
  make_stone(s, out, count);
}

static void cut_brilliant(Stone *s, double table, double crown_deg, double pav_deg, double girdle) {
  double g = girdle / 2;
  double crown = 0.5 * (1 - table) * tan(crown_deg * DEG);
  double depth = 0.5 * tan(pav_deg * DEG);
  double t = table / 2;
  double p[] = {-t, g + crown, -0.5, g, -0.5, -g, 0, -g - depth, 0.5, -g, 0.5, g, t, g + crown};
  normalised(s, p, 7);
}

static void cut_emerald(Stone *s) {
  double half[16];
  int n = 0;
  double x = 0, y = 0;
  half[n++] = x;
  half[n++] = y;
  static const double down[3][2] = {{0.2, 33}, {0.17, 44}, {0.13, 57}};
  for (int i = 0; i < 3; i++) {
    x += down[i][0];
    y += down[i][0] * tan(down[i][1] * DEG);
    half[n++] = x;
    half[n++] = y;
  }
  y += 0.02;
  half[n++] = x;
  half[n++] = y;
  static const double up[2][2] = {{0.07, 48}, {0.11, 30}};
  for (int i = 0; i < 2; i++) {
    x -= up[i][0];
    y += up[i][0] * tan(up[i][1] * DEG);
    half[n++] = x;
    half[n++] = y;
  }
  double pts[2 * MAX_VERTICES];
  int m = 0;
  for (int i = 0; i < n; i++) pts[m++] = half[i];
  for (int i = n - 2; i >= 2; i -= 2) {
    pts[m++] = -half[i];
    pts[m++] = half[i + 1];
  }
  normalised(s, pts, m / 2);
}

static void cut_prism(Stone *s, double apex) {
  double h = 0.5 / tan(0.5 * apex * DEG);
  double p[] = {0, h, -0.5, 0, 0.5, 0};
  normalised(s, p, 3);
}

static void cut_octahedron(Stone *s) {
  double h = 0.5 * 1.41421356237309504880;
  double p[] = {0, h, -0.5, 0, 0, -h, 0.5, 0};
  normalised(s, p, 4);
}

static void make_cut(Stone *s, const char *id) {
  if (strcmp(id, "shallow") == 0) cut_brilliant(s, 0.6, 27, 33, 0.015);
  else if (strcmp(id, "deep") == 0) cut_brilliant(s, 0.53, 38, 50, 0.015);
  else if (strcmp(id, "emerald") == 0) cut_emerald(s);
  else if (strcmp(id, "prism") == 0) cut_prism(s, 60);
  else if (strcmp(id, "octahedron") == 0) cut_octahedron(s);
  else cut_brilliant(s, 0.53, 34.5, 40.75, 0.015);
}

/* ─────────────────────────────── tracing ─────────────────────────────── */

/* Unpolarised Fresnel reflectance; returns cosT, sets *r (1 and total when beyond critical). */
static int cs_fresnel(double n1, double n2, double cosI, double *r, double *cosT) {
  double eta = n1 / n2;
  double sin2T = eta * eta * (1 - cosI * cosI);
  if (sin2T >= 1) {
    *r = 1;
    *cosT = 0;
    return 1;
  }
  double ct = sqrt(1 - sin2T);
  double s = (n1 * cosI - n2 * ct) / (n1 * cosI + n2 * ct);
  double p = (n2 * cosI - n1 * ct) / (n2 * cosI + n1 * ct);
  *r = 0.5 * (s * s + p * p);
  *cosT = ct;
  return 0;
}

static int trace_ray(const Stone *st, double n, double ox, double oy, double dx, double dy, double *out,
                     int *hit) {
  const int count = st->count;
  const double *x = st->x, *y = st->y, *nx = st->nx, *ny = st->ny;
  *hit = 0;

  double tIn = -INFINITY, tOut = INFINITY;
  int face = -1;
  for (int i = 0; i < count; i++) {
    double denom = dx * nx[i] + dy * ny[i];
    double dist = (x[i] - ox) * nx[i] + (y[i] - oy) * ny[i];
    if (denom < -1e-14) {
      double t = dist / denom;
      if (t > tIn) {
        tIn = t;
        face = i;
      }
    } else if (denom > 1e-14) {
      double t = dist / denom;
      if (t < tOut) tOut = t;
    } else if (dist < 0) {
      return 0;
    }
  }
  if (face < 0 || tIn >= tOut) return 0;

  int segments = 0;
#define PUSH(X0, Y0, X1, Y1, E, KIND)                                                              \
  do {                                                                                             \
    double *o_ = out + segments * SEGMENT;                                                         \
    o_[0] = (X0); o_[1] = (Y0); o_[2] = (X1); o_[3] = (Y1); o_[4] = (E); o_[5] = (KIND);           \
    segments++;                                                                                    \
  } while (0)

  *hit = 1;
  double px = ox + tIn * dx, py = oy + tIn * dy;
  PUSH(px, py, px - dx, py - dy, 1, K_INCIDENT);

  double cosI = -(dx * nx[face] + dy * ny[face]);
  double R, cosT;
  cs_fresnel(1, n, cosI, &R, &cosT);
  if (R > 0) {
    double rx = dx + 2 * cosI * nx[face], ry = dy + 2 * cosI * ny[face];
    PUSH(px, py, px + rx, py + ry, R, K_GLANCE);
  }
  double energy = 1 - R;
  {
    double k = cosI / n - cosT;
    dx = dx / n + k * nx[face];
    dy = dy / n + k * ny[face];
  }

  for (int pass = 0; pass < TRACE_BOUNCES; pass++) {
    if (energy < TRACE_CUTOFF) break;
    double t = INFINITY;
    int next = -1;
    for (int i = 0; i < count; i++) {
      if (i == face) continue;
      double denom = dx * nx[i] + dy * ny[i];
      if (denom > 1e-14) {
        double ti = ((x[i] - px) * nx[i] + (y[i] - py) * ny[i]) / denom;
        if (ti < t) {
          t = ti;
          next = i;
        }
      }
    }
    if (next < 0) break;
    if (t < 0) t = 0;
    double qx = px + t * dx, qy = py + t * dy;
    PUSH(px, py, qx, qy, energy, K_INSIDE);
    face = next;
    cosI = dx * nx[face] + dy * ny[face];
    int total = cs_fresnel(n, 1, cosI, &R, &cosT);
    if (!total) {
      double part = energy * (1 - R);
      double k = n * cosI - cosT;
      double ex = n * dx - k * nx[face], ey = n * dy - k * ny[face];
      PUSH(qx, qy, qx + ex, qy + ey, part, K_EXIT);
      energy *= R;
    }
    dx -= 2 * cosI * nx[face];
    dy -= 2 * cosI * ny[face];
    double norm = 1 / hypot(dx, dy);
    dx *= norm;
    dy *= norm;
    px = qx;
    py = qy;
  }
#undef PUSH
  return segments;
}

/* ─────────────────────────────── hashing ─────────────────────────────── */

static uint32_t cs_hash32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static uint32_t cs_hash3(uint32_t a, uint32_t b, uint32_t c) {
  return cs_hash32(cs_hash32(cs_hash32(a) ^ (b * 0x9e3779b1u)) ^ (c * 0x7f4a7c15u));
}

/* ────────────────────────────── programme ────────────────────────────── */

typedef struct {
  const char *cut;
  const char *material;
} Pairing;

static const Pairing PROGRAMME[] = {
    {"brilliant", "diamond"}, {"prism", "flint"},        {"shallow", "diamond"}, {"emerald", "sapphire"},
    {"brilliant", "quartz"},  {"octahedron", "diamond"}, {"deep", "diamond"},    {"emerald", "crown"},
};
static const char *CUT_ORDER[] = {"brilliant", "emerald", "prism", "shallow", "octahedron", "deep"};
static const char *MATERIAL_ORDER[] = {"diamond", "flint", "quartz", "sapphire", "crown"};
static const char *CUT_IDS[] = {"brilliant", "shallow", "deep", "emerald", "prism", "octahedron"};

static int order_at(long epoch, uint32_t seed, int length) {
  long round = (long)floor((double)epoch / length);
  long place = epoch - round * length;
  if (place == 0) return 0;
  int order[16];
  for (int i = 1; i < length; i++) order[i - 1] = i;
  for (int i = length - 2; i > 0; i--) {
    int j = (int)(cs_hash3(seed, (uint32_t)(int32_t)round, (uint32_t)i) % (uint32_t)(i + 1));
    int t = order[i];
    order[i] = order[j];
    order[j] = t;
  }
  return order[place - 1];
}

static Pairing pairing_at(long epoch, uint32_t seed, const char *cut, const char *mat) {
  int ca = strcmp(cut, "auto") == 0, ma = strcmp(mat, "auto") == 0;
  if (ca && ma) return PROGRAMME[order_at(epoch, seed, SS_COUNT(PROGRAMME))];
  Pairing p;
  p.cut = ca ? CUT_ORDER[order_at(epoch, seed, SS_COUNT(CUT_ORDER))] : cut;
  p.material = ma ? MATERIAL_ORDER[order_at(epoch, seed, SS_COUNT(MATERIAL_ORDER))] : mat;
  return p;
}

static int same_pairing(Pairing a, Pairing b) {
  return strcmp(a.cut, b.cut) == 0 && strcmp(a.material, b.material) == 0;
}

/* ─────────────────────────────── motion ──────────────────────────────── */

typedef struct {
  double a, b, tilt, drift, shift;
} Phases;

static Phases phases_of(uint32_t seed) {
  Phases p;
  p.a = TAU_D * cs_hash3(seed, 0x51ab, 1) * UNIT;
  p.b = TAU_D * cs_hash3(seed, 0x51ab, 2) * UNIT;
  p.tilt = TAU_D * cs_hash3(seed, 0x51ab, 3) * UNIT;
  p.drift = TAU_D * cs_hash3(seed, 0x51ab, 4) * UNIT;
  p.shift = cs_hash3(seed, 0x51ab, 5) * UNIT;
  return p;
}

static double lamp_angle(double s, double arc, const Phases *p) {
  double w = TAU_D / LAMP_PERIOD;
  return arc * (0.8 * sin(w * s + p->a) + 0.2 * sin(w * SECOND_RATE * s + p->b));
}

static double tilt_at(double s, const Phases *p) { return TILT * sin((TAU_D / 233) * s + p->tilt); }

static double shift_at(double s, const Phases *p) {
  double v = s / SHIFT_PERIOD + p->shift;
  return v - floor(v);
}

static double ramp01(double t, double edge) {
  double x = fmin(1, fmax(0, t / edge));
  return x * x * (3 - 2 * x);
}

static double tenure_gain(double v, double dwell, int fade_in, int fade_out) {
  double edge = FADE_S / dwell;
  return (fade_in ? ramp01(v, edge) : 1) * (fade_out ? ramp01(1 - v, edge) : 1);
}

static double edge_window(double u) {
  double e = 0.06;
  double t = fmin(1, fmin(u, 1 - u) / e);
  return t * t * (3 - 2 * t);
}

/* ────────────────────────────── spectrum ─────────────────────────────── */

static double lobe(double nm, double mu, double s1, double s2) {
  double t = (nm - mu) / (nm < mu ? s1 : s2);
  return exp(-0.5 * t * t);
}

static void lamp_table(double kelvin, float *rgb) {
  double raw[BINS * 3];
  double luminance = 0;
  for (int i = 0; i < BINS; i++) {
    double nm = LAMBDA_MIN + ((i + 0.5) / BINS) * (LAMBDA_MAX - LAMBDA_MIN);
    double c2 = 1.438776877e7, l = nm / 1000;
    double p = 1 / (l * l * l * l * l * expm1(c2 / (nm * kelvin)));
    double cx = 1.056 * lobe(nm, 599.8, 37.9, 31.0) + 0.362 * lobe(nm, 442.0, 16.0, 26.7) -
                0.065 * lobe(nm, 501.1, 20.4, 26.2);
    double cy = 0.821 * lobe(nm, 568.8, 46.9, 40.5) + 0.286 * lobe(nm, 530.9, 16.3, 31.1);
    double cz = 1.217 * lobe(nm, 437.0, 11.8, 36.0) + 0.681 * lobe(nm, 459.0, 26.0, 13.8);
    luminance += p * cy;
    double X = p * cx, Y = p * cy, Z = p * cz;
    raw[3 * i] = 3.2404542 * X - 1.5371385 * Y - 0.4985314 * Z;
    raw[3 * i + 1] = -0.969266 * X + 1.8760108 * Y + 0.041556 * Z;
    raw[3 * i + 2] = 0.0556434 * X - 0.2040259 * Y + 1.0572252 * Z;
  }
  double k = BINS / luminance;
  for (int i = 0; i < BINS * 3; i++) rgb[i] = (float)(raw[i] * k);
}

/* ─────────────────────────────── state ───────────────────────────────── */

typedef struct {
  int w, h;
  GLuint tex, fbo;
} Target;

typedef struct {
  Pairing pairing;
  const Stone *stone;
  const Material *material;
  double gain, angle, tilt, ox, oy, shift;
} Moment;

typedef struct {
  const ArtCtx *ctx;
  GLuint line_prog, copy_prog, shrink_prog, blur_prog, present_prog;
  GLuint line_vao, instances;
  GLint ul_res, ul_centre, ul_scale, ul_half, ul_gain;
  GLint uc_source;
  GLint us_source, us_texel;
  GLint ub_source, ub_step;
  GLint up_light, up_near, up_wide, up_res, up_centre, up_scale, up_turn, up_vertex, up_normal,
      up_count, up_stone, up_tint, up_exposure, up_glow, up_dpr, up_frame;

  Target sheet, light, halo[4];
  int have_targets;

  float *records;
  double scratch[SEG_CAPACITY * SEGMENT];
  Stone stones[6];
  float table[BINS * 3];

  int pcount;
  double *pbase, *pweight;
  Phases phases;

  long steps, drawn;
  double clock[RING], tenure[RING];
} State;

static const Stone *stone_for(State *s, const char *cut) {
  for (int i = 0; i < 6; i++)
    if (strcmp(CUT_IDS[i], cut) == 0) return &s->stones[i];
  return &s->stones[0];
}

static void make_pencils(State *s, int count) {
  uint32_t seed = s->ctx->seed;
  if (count < 1) count = 1;
  s->pcount = count;
  s->pbase = calloc((size_t)count, sizeof(double));
  s->pweight = calloc((size_t)count, sizeof(double));
  for (int k = 0; k < count; k++) {
    double u = cs_hash3(seed, 0x9e11, (uint32_t)k) * UNIT;
    double v = cs_hash3(seed, 0x77c3, (uint32_t)k) * UNIT;
    s->pbase[k] = (k + 0.1 + 0.8 * u) / count;
    s->pweight[k] = 0.3 + 0.7 * v * v;
  }
}

/* ──────────────────────────────── one frame ──────────────────────────── */

typedef struct {
  const Stone *stone;
  const Material *material;
  double angle, shift, width, spread;
} FrameSetup;

typedef struct {
  double cos, sin, ox, oy;
  double length[4], gain[4], fade[4];
} Layout;

static int trace_frame(State *s, const FrameSetup *setup, int rays, float *out, int capacity,
                       const Layout *layout) {
  const Stone *stone = setup->stone;
  const int K = s->pcount;
  const uint32_t seed = s->ctx->seed;
  double dx = sin(setup->angle), dy = -cos(setup->angle);
  double ax = -dy, ay = dx;
  double lo = INFINITY, hi = -INFINITY;
  for (int i = 0; i < stone->count; i++) {
    double v = stone->x[i] * ax + stone->y[i] * ay;
    if (v < lo) lo = v;
    if (v > hi) hi = v;
  }
  double span = hi - lo;
  double margin = 1e-7 * span;

  int whole = rays / K;
  int extra = rays - whole * K;
  double norm = 0;
  for (int k = 0; k < K; k++) {
    if (whole + (k < extra ? 1 : 0) == 0) continue;
    double u = s->pbase[k] + setup->shift;
    norm += s->pweight[k] * edge_window(u - floor(u));
  }
  if (!(norm > 0) || rays <= 0) return 0;

  int written = 0;
  for (int i = 0; i < rays; i++) {
    int k = i % K;
    int m = (i - k) / K;
    int count = whole + (k < extra ? 1 : 0);
    double u = s->pbase[k] + setup->shift;
    u -= floor(u);
    double energy = (s->pweight[k] * edge_window(u)) / (norm * count);
    if (energy <= 0) continue;

    uint32_t h1 = cs_hash3(seed, 0x7001, (uint32_t)i);
    uint32_t h2 = cs_hash3(seed, 0x7002, (uint32_t)i);
    double radius = sqrt(-2 * log((h1 + 1.0) * UNIT));
    double g = radius * cos(TAU_D * h2 * UNIT);
    double sp = lo + u * span + setup->width * g;
    if (sp < lo + margin) sp = fmin(hi - margin, 2 * (lo + margin) - sp);
    if (sp > hi - margin) sp = fmax(lo + margin, 2 * (hi - margin) - sp);

    double w = m * 0.6180339887498949 + cs_hash3(seed, 0x7003, (uint32_t)k) * UNIT;
    w -= floor(w);
    double nm = LAMBDA_MIN + w * (LAMBDA_MAX - LAMBDA_MIN);
    double n = refractive_index(setup->material, nm);
    int bin = (int)fmin(BINS - 1, floor(w * BINS)) * 3;
    double r = s->table[bin] * energy;
    double gr = s->table[bin + 1] * energy;
    double b = s->table[bin + 2] * energy;

    double rx = dx, ry = dy;
    if (setup->spread > 0) {
      double a = setup->angle + setup->spread * radius * sin(TAU_D * h2 * UNIT);
      rx = sin(a);
      ry = -cos(a);
    }
    int hit;
    int segments = trace_ray(stone, n, sp * ax, sp * ay, rx, ry, s->scratch, &hit);
    if (!hit) continue;
    for (int q = 0; q < segments && written < capacity; q++) {
      const double *sc = s->scratch + q * SEGMENT;
      int kind = (int)sc[5];
      double e = sc[4] * layout->gain[kind];
      if (e <= 0) continue;
      double x0 = sc[0], y0 = sc[1], x1 = sc[2], y1 = sc[3];
      if (kind != K_INSIDE) {
        double len = layout->length[kind];
        x1 = x0 + (x1 - x0) * len;
        y1 = y0 + (y1 - y0) * len;
      }
      float *o = out + (size_t)written * RECORD;
      o[0] = (float)(layout->ox + layout->cos * x0 - layout->sin * y0);
      o[1] = (float)(layout->oy + layout->sin * x0 + layout->cos * y0);
      o[2] = (float)(layout->ox + layout->cos * x1 - layout->sin * y1);
      o[3] = (float)(layout->oy + layout->sin * x1 + layout->cos * y1);
      o[4] = (float)(r * e);
      o[5] = (float)(gr * e);
      o[6] = (float)(b * e);
      o[7] = (float)layout->fade[kind];
      written++;
    }
  }
  return written;
}

/* ─────────────────────────────── targets ─────────────────────────────── */

static Target make_target(int w, int h) {
  Target t;
  t.w = w;
  t.h = h;
  t.tex = ss_texture(w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glBindTexture(GL_TEXTURE_2D, 0);
  t.fbo = ss_fbo(t.tex);
  return t;
}

static void free_target(Target *t) {
  glDeleteFramebuffers(1, &t->fbo);
  glDeleteTextures(1, &t->tex);
  t->fbo = t->tex = 0;
}

static void release(State *s) {
  if (!s->have_targets) return;
  free_target(&s->sheet);
  free_target(&s->light);
  for (int i = 0; i < 4; i++) free_target(&s->halo[i]);
  s->have_targets = 0;
}

static void allocate(State *s) {
  int w = s->ctx->w, h = s->ctx->h;
  if (s->have_targets && s->sheet.w == w && s->sheet.h == h) return;
  release(s);
  s->sheet = make_target(w, h);
  s->light = make_target(w, h);
  int w4 = (int)fmax(1, floor(w / 4.0 + 0.5)), h4 = (int)fmax(1, floor(h / 4.0 + 0.5));
  int w16 = (int)fmax(1, floor(w / 16.0 + 0.5)), h16 = (int)fmax(1, floor(h / 16.0 + 0.5));
  s->halo[0] = make_target(w4, h4);
  s->halo[1] = make_target(w4, h4);
  s->halo[2] = make_target(w16, h16);
  s->halo[3] = make_target(w16, h16);
  s->have_targets = 1;
  s->drawn = -1;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

/* ──────────────────────────────── time ───────────────────────────────── */

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->line_prog = ss_program(LINE_VERTEX, LINE_FRAGMENT);
  s->copy_prog = ss_program(SS_FULLSCREEN_VERTEX, COPY);
  s->shrink_prog = ss_program(SS_FULLSCREEN_VERTEX, SHRINK);
  s->blur_prog = ss_program(SS_FULLSCREEN_VERTEX, BLUR);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(ul_res, line_prog, "uRes"); U(ul_centre, line_prog, "uCentre"); U(ul_scale, line_prog, "uScale");
  U(ul_half, line_prog, "uHalf"); U(ul_gain, line_prog, "uGain");
  U(uc_source, copy_prog, "uSource");
  U(us_source, shrink_prog, "uSource"); U(us_texel, shrink_prog, "uTexel");
  U(ub_source, blur_prog, "uSource"); U(ub_step, blur_prog, "uStep");
  U(up_light, present_prog, "uLight"); U(up_near, present_prog, "uNear"); U(up_wide, present_prog, "uWide");
  U(up_res, present_prog, "uRes"); U(up_centre, present_prog, "uCentre"); U(up_scale, present_prog, "uScale");
  U(up_turn, present_prog, "uTurn"); U(up_vertex, present_prog, "uVertex[0]");
  U(up_normal, present_prog, "uNormal[0]"); U(up_count, present_prog, "uCount");
  U(up_stone, present_prog, "uStone"); U(up_tint, present_prog, "uTint");
  U(up_exposure, present_prog, "uExposure"); U(up_glow, present_prog, "uGlow");
  U(up_dpr, present_prog, "uDpr"); U(up_frame, present_prog, "uFrame");
#undef U

  size_t floats = (size_t)RAYS_HIGH * SEG_CAPACITY * RECORD;
  s->records = calloc(floats, sizeof(float));
  glGenBuffers(1, &s->instances);
  glGenVertexArrays(1, &s->line_vao);
  glBindVertexArray(s->line_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->instances);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(floats * sizeof(float)), NULL, GL_DYNAMIC_DRAW);
  for (int i = 0; i < 2; i++) {
    glEnableVertexAttribArray((GLuint)i);
    glVertexAttribPointer((GLuint)i, 4, GL_FLOAT, GL_FALSE, RECORD * 4, (const void *)(size_t)(i * 16));
    glVertexAttribDivisor((GLuint)i, 1);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  for (int i = 0; i < 6; i++) make_cut(&s->stones[i], CUT_IDS[i]);
  lamp_table(P_num(p, "kelvin"), s->table);

  /* reset() */
  s->phases = phases_of(ctx->seed);
  make_pencils(s, (int)floor(P_num(p, "pencils") + 0.5));
  s->steps = 0;
  double ds = ctx->timestep * P_num(p, "speed");
  double du = ctx->timestep / P_num(p, "dwell");
  for (int j = 0; j < RING; j++) {
    int at = (RING - j) % RING;
    s->clock[at] = -j * ds;
    s->tenure[at] = START - j * du;
  }
  s->drawn = -1;
  allocate(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  const Params *p = &s->ctx->params;
  int from = (int)(s->steps % RING);
  s->steps++;
  int to = (int)(s->steps % RING);
  s->clock[to] = s->clock[from] + f->dt * P_num(p, "speed");
  s->tenure[to] = s->tenure[from] + f->dt / P_num(p, "dwell");
}

static Moment moment(State *s, long k) {
  const Params *p = &s->ctx->params;
  uint32_t seed = s->ctx->seed;
  int at = (int)(((k % RING) + RING) % RING);
  double c = s->clock[at];
  double u = s->tenure[at];
  long epoch = (long)floor(u);
  const char *cut = P_str(p, "cut"), *mat = P_str(p, "material");
  Pairing pairing = pairing_at(epoch, seed, cut, mat);
  Pairing before = pairing_at(epoch - 1, seed, cut, mat);
  Pairing after = pairing_at(epoch + 1, seed, cut, mat);
  Moment m;
  m.pairing = pairing;
  m.stone = stone_for(s, pairing.cut);
  m.material = get_material(pairing.material);
  m.gain = tenure_gain(u - epoch, P_num(p, "dwell"), !same_pairing(before, pairing), !same_pairing(after, pairing));
  m.tilt = tilt_at(c, &s->phases);
  m.ox = 0.03 * sin((TAU_D / 197) * c + s->phases.drift);
  m.oy = 0.022 * sin((TAU_D / 163) * c + 2 * s->phases.drift + 1);
  m.angle = lamp_angle(c, P_num(p, "arc") * DEG, &s->phases) - m.tilt;
  m.shift = shift_at(c, &s->phases);
  return m;
}

/* ─────────────────────────────── drawing ─────────────────────────────── */

static void placing(const State *s, double *scale, double *cx, double *cy) {
  double w = s->ctx->w, h = s->ctx->h;
  *scale = fmin(0.52 * w, 0.3 * h);
  *cx = 0.5 * w;
  *cy = 0.47 * h;
}

static double decay_of(const State *s) {
  return exp(-s->ctx->timestep / P_num(&s->ctx->params, "persistence"));
}

static void lay(State *s, long k, int rays, double weight) {
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  Moment m = moment(s, k);
  if (!(m.gain * weight > 0)) return;
  int w = c->w, h = c->h;
  double dpr = c->dpr;
  double scale, cx, cy;
  placing(s, &scale, &cx, &cy);
  double reach = P_num(p, "reach");
  double farv = fmin(hypot(w, h) / scale, 7 * reach);
  FrameSetup setup = {m.stone, m.material, m.angle, m.shift, P_num(p, "breadth"), P_num(p, "spread") * DEG};
  Layout layout = {cos(m.tilt), sin(m.tilt), m.ox, m.oy,
                   {farv, farv, 1, farv},
                   {P_num(p, "incident"), 1, INSIDE_GAIN, 1},
                   {2 / reach, 1 / reach, 0, 1 / reach}};
  int capacity = RAYS_HIGH * SEG_CAPACITY;
  if (rays > RAYS_HIGH) rays = RAYS_HIGH;
  int count = trace_frame(s, &setup, rays, s->records, capacity, &layout);
  if (count == 0) return;

  double width = fmax(1, 1.1 * dpr);
  double peak = 1 / (s->pcount * P_num(p, "breadth") * 2.5066);
  double level = 2.0 / (1 + peak);
  glBindBuffer(GL_ARRAY_BUFFER, s->instances);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)((size_t)count * RECORD * sizeof(float)), s->records);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glUseProgram(s->line_prog);
  glUniform2f(s->ul_res, (float)w, (float)h);
  glUniform2f(s->ul_centre, (float)cx, (float)cy);
  glUniform1f(s->ul_scale, (float)scale);
  glUniform1f(s->ul_half, (float)(0.5 * width + 0.5));
  glUniform1f(s->ul_gain, (float)((m.gain * weight * level * scale) / width));
  glBindVertexArray(s->line_vao);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);
  glBindVertexArray(0);
}

static void pour(State *s, double keep_old) {
  glBindFramebuffer(GL_FRAMEBUFFER, s->light.fbo);
  glBlendColor(0, 0, 0, (float)keep_old);
  glBlendFunc(GL_ONE, GL_CONSTANT_ALPHA);
  glUseProgram(s->copy_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->sheet.tex);
  glUniform1i(s->uc_source, 0);
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void open_sheet(State *s) {
  glBindFramebuffer(GL_FRAMEBUFFER, s->sheet.fbo);
  glClear(GL_COLOR_BUFFER_BIT);
  glBlendFunc(GL_ONE, GL_ONE);
}

static void develop(State *s) {
  const ArtCtx *c = s->ctx;
  double decay = decay_of(s);
  int rays = RAYS[c->quality];
  long behind = s->steps - s->drawn;
  if (s->drawn >= 0 && behind == 0) return;

  glViewport(0, 0, c->w, c->h);
  glEnable(GL_BLEND);
  glClearColor(0, 0, 0, 1);
  if (s->drawn < 0 || behind < 0 || behind > GAP) {
    int span = (int)fmin(RING - 1, ceil(4.6 / (1 - decay)));
    open_sheet(s);
    for (int j = span - 1; j >= 0; j--) {
      double weight = pow(decay, j);
      int r = (int)floor(rays * weight + 0.5);
      if (r < FLOOR_RAYS) r = FLOOR_RAYS;
      if (r < s->pcount) r = s->pcount;
      lay(s, s->steps - j, r, (1 - decay) * weight);
    }
    pour(s, 0);
  } else {
    for (long k = s->drawn + 1; k <= s->steps; k++) {
      open_sheet(s);
      lay(s, k, rays, 1 - decay);
      pour(s, decay);
    }
  }
  glDisable(GL_BLEND);
  s->drawn = s->steps;
}

static void pass(GLuint program, const Target *to, GLuint from) {
  glBindFramebuffer(GL_FRAMEBUFFER, to->fbo);
  glViewport(0, 0, to->w, to->h);
  glUseProgram(program);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, from);
  ss_fullscreen();
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (!s->have_targets) return;
  develop(s);
  int w = c->w, h = c->h;
  Target *a0 = &s->halo[0], *a1 = &s->halo[1], *c0 = &s->halo[2], *c1 = &s->halo[3];
  glDisable(GL_BLEND);

  glUseProgram(s->shrink_prog);
  glUniform1i(s->us_source, 0);
  glUniform2f(s->us_texel, 1.0f / w, 1.0f / h);
  pass(s->shrink_prog, a0, s->light.tex);
  glUseProgram(s->blur_prog);
  glUniform1i(s->ub_source, 0);
  glUniform2f(s->ub_step, 1.0f / a0->w, 0);
  pass(s->blur_prog, a1, a0->tex);
  glUniform2f(s->ub_step, 0, 1.0f / a0->h);
  pass(s->blur_prog, a0, a1->tex);
  glUseProgram(s->shrink_prog);
  glUniform2f(s->us_texel, 1.0f / a0->w, 1.0f / a0->h);
  pass(s->shrink_prog, c0, a0->tex);
  glUseProgram(s->blur_prog);
  glUniform2f(s->ub_step, 1.0f / c0->w, 0);
  pass(s->blur_prog, c1, c0->tex);
  glUniform2f(s->ub_step, 0, 1.0f / c0->h);
  pass(s->blur_prog, c0, c1->tex);

  Moment m = moment(s, s->steps);
  double scale, cx, cy;
  placing(s, &scale, &cx, &cy);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, w, h);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->light.tex);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, a0->tex);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, c0->tex);
  glUniform1i(s->up_light, 0);
  glUniform1i(s->up_near, 1);
  glUniform1i(s->up_wide, 2);
  glUniform2f(s->up_res, (float)w, (float)h);
  glUniform2f(s->up_centre, (float)(cx + scale * m.ox), (float)(cy + scale * m.oy));
  glUniform1f(s->up_scale, (float)scale);
  glUniform2f(s->up_turn, (float)cos(m.tilt), (float)sin(m.tilt));
  float vdata[MAX_VERTICES * 2] = {0}, ndata[MAX_VERTICES * 2] = {0};
  int n = m.stone->count < MAX_VERTICES ? m.stone->count : MAX_VERTICES;
  for (int i = 0; i < n; i++) {
    vdata[2 * i] = (float)m.stone->x[i];
    vdata[2 * i + 1] = (float)m.stone->y[i];
    ndata[2 * i] = (float)m.stone->nx[i];
    ndata[2 * i + 1] = (float)m.stone->ny[i];
  }
  glUniform2fv(s->up_vertex, MAX_VERTICES, vdata);
  glUniform2fv(s->up_normal, MAX_VERTICES, ndata);
  glUniform1i(s->up_count, n);
  glUniform1f(s->up_stone, (float)m.gain);
  glUniform3fv(s->up_tint, 1, m.material->tint);
  glUniform1f(s->up_exposure, (float)P_num(p, "exposure"));
  glUniform1f(s->up_glow, (float)P_num(p, "glow"));
  glUniform1f(s->up_dpr, (float)c->dpr);
  glUniform1f(s->up_frame, (float)(f->frame % 61));
  ss_fullscreen();
  for (int unit = 2; unit >= 0; unit--) {
    glActiveTexture((GLenum)(GL_TEXTURE0 + unit));
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate(s);
  s->drawn = -1; /* quality may have changed too */
}

static void destroy(void *vs) {
  State *s = vs;
  release(s);
  glDeleteProgram(s->line_prog);
  glDeleteProgram(s->copy_prog);
  glDeleteProgram(s->shrink_prog);
  glDeleteProgram(s->blur_prog);
  glDeleteProgram(s->present_prog);
  glDeleteVertexArrays(1, &s->line_vao);
  glDeleteBuffers(1, &s->instances);
  free(s->records);
  free(s->pbase);
  free(s->pweight);
}

const ArtDesc ART = {
    .id = "058",
    .slug = "cut-stone",
    .title = "Cut Stone",
    .title_ko = "깎은 돌",
    .statement =
        "A rough diamond is a dull thing. It takes light in at the top and lets most of it out at the bottom, "
        "like a window. Everything a cutter does is geometry: the stone is given faces at such angles that light "
        "which has entered meets the lower faces too obliquely to leave, is turned back whole, crosses the stone, "
        "is turned back again, and can only come out where it went in. On the way it has been inside a material "
        "in which violet travels more slowly than red, so the colours no longer lie on top of one another. Here "
        "the stone is shown as its section and the light as threads on black velvet. The lamp moves, and a thread "
        "that was held a moment ago finds an angle at which it can leave. Nothing in the picture is light in "
        "flight. It is what the cloth receives after glass has decided, face by face, what to keep.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
