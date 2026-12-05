/*
 * 003 The Living Pattern — port of gallery/src/artworks/003-the-living-pattern.
 * Gray–Scott on a fixed 768 × 384 torus (RG32F ping-pong), (F, k) from a CPU
 * lattice, gated sowing of empty blocks, bicubic relief present pass.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── grayscott.ts ───────────────────────────── */
#define GRID_WIDTH 768
#define GRID_HEIGHT 384
#define LATTICE_X 32
#define LATTICE_Y 16
#define BLOCK 32
#define SOW_EVERY 30
#define SOW_CANDIDATES 2
#define COLONY_GRACE 7200
#define MAX_DROPS 8
#define DRIFT_SPEED 0.55
#define FEED_MIN 0.022
#define FEED_MAX 0.062
#define JOURNEY_PERIOD 432000.0
#define TRAVEL_ALPHA 0.5
#define TRAVEL_BETA 0.45
#define SPREAD_ALPHA 0.4
#define SPREAD_BETA 0.55

static const double BAND[11][3] = {
    {0.022, 0.0005, 0.0076},  {0.026, -0.001, 0.0077},  {0.03, -0.0018, 0.0072},
    {0.034, -0.0014, 0.0062}, {0.038, -0.0009, 0.0052}, {0.042, -0.0009, 0.0043},
    {0.046, -0.0009, 0.0038}, {0.05, -0.0009, 0.0034},  {0.054, -0.0009, 0.003},
    {0.058, -0.0009, 0.0025}, {0.062, -0.0009, 0.0018},
};
static const int TURNS[6] = {2, 3, 1, -2, 2, -1};

typedef struct { double feed, kill, travel, spread; } Journey;

static double saddle_node(double f) { return sqrt(f) / 2 - f; }

static void band(double feed, double *lo, double *hi) {
  double f = fmin(FEED_MAX, fmax(FEED_MIN, feed));
  int i = 0;
  while (i < 11 - 2 && f > BAND[i + 1][0]) i++;
  const double *a = BAND[i], *b = BAND[i + 1];
  double t = (f - a[0]) / (b[0] - a[0]);
  double sn = saddle_node(f);
  *lo = sn + a[1] + (b[1] - a[1]) * t;
  *hi = sn + a[2] + (b[2] - a[2]) * t;
}

static void to_map(double feed, double kill, double *alpha, double *beta) {
  double f = fmin(FEED_MAX, fmax(FEED_MIN, feed)), lo, hi;
  band(f, &lo, &hi);
  *alpha = (f - FEED_MIN) / (FEED_MAX - FEED_MIN);
  *beta = fmin(1, fmax(0, (kill - lo) / (hi - lo)));
}

static void from_map(double alpha, double beta, double *feed, double *kill) {
  double lo, hi;
  *feed = FEED_MIN + (FEED_MAX - FEED_MIN) * fmin(1, fmax(0, alpha));
  band(*feed, &lo, &hi);
  *kill = lo + (hi - lo) * fmin(1, fmax(0, beta));
}

static double fold(double x) {
  double m = fmod(fmod(x, 2) + 2, 2);
  return m > 1 ? 2 - m : m;
}

static double phase_at(int index, const double *phases, double t) {
  double turn = (fmod(t, JOURNEY_PERIOD) / JOURNEY_PERIOD) * TURNS[index];
  return phases[index] + SS_TAU * turn;
}

static void params_at(const Journey *j, const double *ph, double t, double x, double y,
                      double *feed, double *kill) {
  double ha, hb;
  to_map(j->feed, j->kill, &ha, &hb);
  double px = SS_TAU * x, py = SS_TAU * y;
  double alpha = ha + j->travel * TRAVEL_ALPHA * sin(phase_at(0, ph, t)) +
                 j->spread * SPREAD_ALPHA *
                     (0.6 * sin(px + py + phase_at(2, ph, t)) +
                      0.4 * sin(2 * px - py + phase_at(3, ph, t)));
  double beta = hb + j->travel * TRAVEL_BETA * sin(phase_at(1, ph, t)) +
                j->spread * SPREAD_BETA *
                    (0.55 * sin(2 * px + phase_at(4, ph, t)) + 0.45 * sin(py + phase_at(5, ph, t)));
  from_map(fold(alpha), fold(beta), feed, kill);
}

static void fill_lattice(const Journey *j, const double *ph, double t, float *out) {
  int o = 0;
  for (int jj = 0; jj <= LATTICE_Y; jj++)
    for (int i = 0; i <= LATTICE_X; i++) {
      double f, k;
      params_at(j, ph, t, (double)i / LATTICE_X, (double)jj / LATTICE_Y, &f, &k);
      out[o++] = (float)f;
      out[o++] = (float)k;
    }
}

static double smooth(double a, double b, double x) {
  double t = fmin(1, fmax(0, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}

static int wrapi(int i, int n) { return ((i % n) + n) % n; }

static void seed_field(int width, int height, Rng *r, int colony, float *out) {
  float *weight = calloc((size_t)width * height, sizeof(float));
  if (colony) {
    double blobs[7][3];
    for (int i = 0; i < 7; i++) {
      double angle = rng_next(r) * SS_TAU;
      double reach = i == 0 ? 0 : 6 + rng_next(r) * 16;
      blobs[i][0] = width / 2.0 + reach * cos(angle);
      blobs[i][1] = height / 2.0 + reach * sin(angle);
      blobs[i][2] = 4 + rng_next(r) * 4;
    }
    for (int b = 0; b < 7; b++) {
      double cx = blobs[b][0], cy = blobs[b][1], rr = blobs[b][2];
      int x0 = (int)floor(cx - rr - 1), y0 = (int)floor(cy - rr - 1);
      for (int y = y0; y <= y0 + 2 * rr + 3; y++)
        for (int x = x0; x <= x0 + 2 * rr + 3; x++) {
          double d = hypot(x + 0.5 - cx, y + 0.5 - cy);
          int i = wrapi(y, height) * width + wrapi(x, width);
          weight[i] = (float)fmax((double)weight[i], 1 - smooth(rr - 1.5, rr, d));
        }
    }
  } else {
    enum { MODES = 22 };
    double *cosX = malloc(sizeof(double) * width), *sinX = malloc(sizeof(double) * width);
    double *land = calloc((size_t)width * height, sizeof(double));
    for (int m = 0; m < MODES; m++) {
      double angle = rng_next(r) * M_PI;
      double wavelength = 26 + rng_next(r) * 46;
      double kx = floor((width * cos(angle)) / wavelength + 0.5);
      double ky = floor((height * sin(angle)) / wavelength + 0.5);
      double offset = rng_next(r) * SS_TAU;
      for (int x = 0; x < width; x++) {
        double a = (SS_TAU * kx * x) / width + offset;
        cosX[x] = cos(a);
        sinX[x] = sin(a);
      }
      for (int y = 0; y < height; y++) {
        double b = (SS_TAU * ky * y) / height;
        double cy = cos(b), sy = sin(b);
        double *row = land + (size_t)y * width;
        for (int x = 0; x < width; x++) row[x] += cosX[x] * cy - sinX[x] * sy;
      }
    }
    double norm = 1 / sqrt(MODES / 2.0);
    for (int i = 0; i < width * height; i++) weight[i] = (float)smooth(0.35, 0.75, land[i] * norm);
    free(cosX);
    free(sinX);
    free(land);
  }
  for (int i = 0; i < width * height; i++) {
    double w = weight[i];
    double grain = rng_next(r);
    out[i * 2] = (float)(1 - 0.5 * w);
    out[i * 2 + 1] = (float)(w * (0.24 + 0.02 * grain));
  }
  free(weight);
}

/* ─────────────────────────────── shaders ──────────────────────────────── */
#define HEADER                 \
  "#version 300 es\n"          \
  "precision highp float;\n"   \
  "precision highp int;\n"     \
  "precision highp sampler2D;\n"

#define CODEC                                          \
  "vec2 decode(vec4 t) { return t.rg; }\n"             \
  "vec4 encode(vec2 s) { return vec4(clamp(s, 0.0, 1.0), 0.0, 1.0); }\n"

static const char *STEP_VERTEX =
    HEADER
    "layout(location = 0) in vec2 aPosition;\n"
    "layout(location = 1) in vec2 aFk;\n"
    "out vec2 vFk;\n"
    "void main() {\n"
    "  vFk = aFk;\n"
    "  gl_Position = vec4(aPosition, 0.0, 1.0);\n"
    "}\n";

static const char *STEP_FRAGMENT =
    HEADER
    "uniform sampler2D uState;\n"
    "uniform vec2 uTexel;\n"
    "in vec2 vFk;\n"
    "out vec4 o;\n"
    CODEC
    "vec2 at(float dx, float dy) {\n"
    "  return decode(texture(uState, (gl_FragCoord.xy + vec2(dx, dy)) * uTexel));\n"
    "}\n"
    "void main() {\n"
    "  vec2 c = at(0.0, 0.0);\n"
    "  vec2 c4 = 4.0 * c;\n"
    "  vec2 lap = 0.6666666666666666 * (at(-1.0, 0.0) + at(1.0, 0.0) + at(0.0, -1.0) + at(0.0, 1.0) - c4)\n"
    "    + 0.16666666666666666 * (at(-1.0, -1.0) + at(1.0, -1.0) + at(-1.0, 1.0) + at(1.0, 1.0) - c4);\n"
    "  float uvv = c.x * c.y * c.y;\n"
    "  vec2 next = c + 1.0 * vec2(\n"
    "    0.2097 * lap.x - uvv + vFk.x * (1.0 - c.x),\n"
    "    0.105 * lap.y + uvv - (vFk.x + vFk.y) * c.y);\n"
    "  // A value that is not a finite number must never spread: fall back to the\n"
    "  // trivial state. (NaN fails every comparison.) Finite values are clamped by encode().\n"
    "  if (!(abs(next.x) < 8.0) || !(abs(next.y) < 8.0)) next = vec2(1.0, 0.0);\n"
    "  o = encode(next);\n"
    "}\n";

static const char *OCCUPANCY_FRAGMENT =
    HEADER
    "uniform sampler2D uState;\n"
    "uniform vec2 uTexel;\n"
    "out vec4 o;\n"
    CODEC
    "void main() {\n"
    "  vec2 base = floor(gl_FragCoord.xy) * 32.0;\n"
    "  float n = 0.0;\n"
    "  for (int j = 0; j < 4; j++) {\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "      vec2 p = base + vec2(float(i), float(j)) * 8.0 + 4.5;\n"
    "      n += step(decode(texture(uState, p * uTexel)).x, 0.86);\n"
    "    }\n"
    "  }\n"
    "  o = vec4(n / 16.0, 0.0, 0.0, 1.0);\n"
    "}\n";

static const char *SOW_FRAGMENT =
    HEADER
    "uniform sampler2D uState;\n"
    "uniform sampler2D uOccupancy;\n"
    "uniform vec2 uGrid;\n"
    "uniform int uCount;\n"
    "uniform vec4 uDrop[8]; // x, y (cells), radius, gated\n"
    "out vec4 o;\n"
    CODEC
    "void main() {\n"
    "  vec2 s = decode(texture(uState, gl_FragCoord.xy / uGrid));\n"
    "  for (int i = 0; i < 8; i++) {\n"
    "    if (i >= uCount) break;\n"
    "    vec4 drop = uDrop[i];\n"
    "    float open = 1.0;\n"
    "    if (drop.w > 0.5) open = step(texture(uOccupancy, drop.xy / uGrid).r, 0.01);\n"
    "    vec2 d = abs(gl_FragCoord.xy - drop.xy);\n"
    "    d = min(d, uGrid - d);\n"
    "    float w = open * (1.0 - smoothstep(0.4 * drop.z * drop.z, drop.z * drop.z, dot(d, d)));\n"
    "    s.x = min(s.x, 1.0 - 0.5 * w);\n"
    "    s.y = max(s.y, 0.25 * w);\n"
    "  }\n"
    "  o = encode(s);\n"
    "}\n";

static const char *PRESENT_FRAGMENT =
    HEADER
    "uniform sampler2D uState;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uGrid;\n"
    "uniform vec2 uCentre;\n"
    "uniform vec2 uSpan;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uRelief;\n"
    "uniform float uPixel;\n"
    "uniform float uExposure;\n"
    "uniform int uMaterial;\n"
    "uniform int uShadows;\n"
    "uniform float uFrame;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    CODEC
    "\n"
    "vec2 cell(vec2 index) {\n"
    "  return decode(texture(uState, (index + 0.5) / uGrid));\n"
    "}\n"
    "\n"
    "// Cubic B-spline through the cell centres: value and gradient (per cell).\n"
    "void field(vec2 p, out vec2 value, out vec2 dx, out vec2 dy) {\n"
    "  vec2 q = p - 0.5;\n"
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
    "  value = vec2(0.0);\n"
    "  dx = vec2(0.0);\n"
    "  dy = vec2(0.0);\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      vec2 s = cell(i + vec2(float(a) - 1.0, float(b) - 1.0));\n"
    "      value += w[a].x * w[b].y * s;\n"
    "      dx += d[a].x * w[b].y * s;\n"
    "      dy += w[a].x * d[b].y * s;\n"
    "    }\n"
    "  }\n"
    "}\n"
    "\n"
    "// Bilinear read, for the cheap secondary samples.\n"
    "vec2 soft(vec2 p) {\n"
    "  vec2 q = p - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 f = q - i;\n"
    "  return mix(mix(cell(i), cell(i + vec2(1.0, 0.0)), f.x),\n"
    "             mix(cell(i + vec2(0.0, 1.0)), cell(i + vec2(1.0, 1.0)), f.x), f.y);\n"
    "}\n"
    "\n"
    "// Height of the surface: a rounded profile over the contour V = V0.\n"
    "const float V0 = 0.11;\n"
    "const float V1 = 0.42;\n"
    "float dome(float v) {\n"
    "  float t = clamp((v - V0) / (V1 - V0), 0.0, 1.0);\n"
    "  return sqrt(t * (2.0 - t) + 0.015) - 0.1225;\n"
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
    "void main() {\n"
    "  vec2 p = uCentre + (vUv - 0.5) * uSpan;\n"
    "  vec2 s, sx, sy;\n"
    "  field(p, s, sx, sy);\n"
    "\n"
    "  float swell = clamp((1.0 - s.x) / 0.72, 0.0, 1.0);\n"
    "  float ridge = clamp(s.y / 0.36, 0.0, 1.0);\n"
    "  vec2 gradV = vec2(sx.y, sy.y);\n"
    "  float t = clamp((s.y - V0) / (V1 - V0), 0.0, 1.0);\n"
    "  float h = dome(s.y);\n"
    "  vec2 slope = (1.0 - t) / (h + 0.1225) * gradV / (V1 - V0) * step(V0, s.y);\n"
    "  // The body is whatever lies inside the contour V = V0, with a one-pixel edge.\n"
    "  float body = clamp((s.y - V0) / (length(gradV) * uPixel * 1.4 + 1e-5) + 0.5, 0.0, 1.0);\n"
    "\n"
    "  float tone;\n"
    "  vec3 c;\n"
    "  if (uMaterial == 2) {\n"
    "    // Glow: no relief, the substance itself gives off light.\n"
    "    tone = 0.08 + 0.92 * pow(ridge, 0.85);\n"
    "    c = mix(uBackground, ramp(tone), clamp(0.9 * swell * swell + 0.75 * ridge, 0.0, 1.0));\n"
    "  } else {\n"
    "    vec3 light = normalize(vec3(-0.55, 0.65, 0.5));\n"
    "    vec3 n = normalize(vec3(-slope * (7.0 * uRelief), 1.0));\n"
    "    float lambert = dot(n, light);\n"
    "    float gleam = max(dot(n, normalize(light + vec3(0.0, 0.0, 1.0))), 0.0);\n"
    "    float lit = pow(smoothstep(-0.25, 1.0, lambert), 1.6);\n"
    "\n"
    "    // Soft cast shadow: how much higher the surface stands towards the light.\n"
    "    float shade = 0.0;\n"
    "    if (uShadows > 0) {\n"
    "      vec2 toLight = normalize(light.xy);\n"
    "      float rise = max(dome(soft(p + toLight * 2.0).y) - h, 0.0)\n"
    "        + 0.8 * max(dome(soft(p + toLight * 4.5).y) - h - 0.1, 0.0);\n"
    "      shade = clamp(rise * 1.3 * uRelief, 0.0, 1.0);\n"
    "    }\n"
    "\n"
    "    float glossy = uMaterial == 1 ? 1.0 : 0.0;\n"
    "    float shine = mix(0.2 * pow(gleam, 12.0), 0.55 * pow(gleam, 60.0), glossy);\n"
    "    float halo = smoothstep(0.0, 0.6, swell);\n"
    "    // The second substance colours the first: where U is most consumed the body is deepest.\n"
    "    float depth = smoothstep(0.5, 0.95, swell);\n"
    "    if (uDark > 0.5) {\n"
    "      // Light chooses the tone: what turns away stays deep and saturated,\n"
    "      // only what faces the light reaches the pale end of the ramp.\n"
    "      tone = (0.13 + 0.62 * lit) * (1.0 - 0.4 * shade) * (1.18 - 0.42 * depth) + shine;\n"
    "      vec3 flesh = ramp(tone) + glossy * 0.3 * pow(gleam, 200.0);\n"
    "      vec3 ground = mix(uBackground, ramp(0.1), 0.85 * halo) * (1.0 - 0.45 * shade);\n"
    "      c = mix(ground, flesh, body);\n"
    "    } else {\n"
    "      // Paper grounds: the body is ink, and light takes ink away.\n"
    "      tone = 0.3 + 0.62 * (1.0 - lit) - 0.6 * shine;\n"
    "      vec3 ground = mix(uBackground, ramp(0.0), 0.35 * halo + 0.5 * shade);\n"
    "      c = mix(ground, ramp(tone), body);\n"
    "    }\n"
    "  }\n"
    "\n"
    "  c = mix(uBackground, c, uExposure);\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.18, 0.95, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.08, 0.3, uDark) * vignette;\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

/* ──────────────────────────────── meta ────────────────────────────────── */
static const ParamDef PARAMS[] = {
    {"feed", P_NUM, 0.036},          {"kill", P_NUM, 0.061},
    {"journey", P_NUM, 0.5},         {"spread", P_NUM, 0.6},
    {"sowing", P_STR, 0, "field"},   {"speed", P_NUM, 12},
    {"drift", P_NUM, 1},             {"scale", P_NUM, 2},
    {"material", P_STR, 0, "tissue"}, {"relief", P_NUM, 1},
    {"palette", P_STR, 0, "rose"},   {"exposure", P_NUM, 1},
};

static const RefDef REFS[] = {
    {195203, ""},
    {367649, "sowing=colony feed=0.0365 kill=0.0645 journey=0 spread=0 material=glaze"},
    {545062, "sowing=colony feed=0.055 kill=0.062 journey=0 spread=0 palette=glacier scale=1.3"},
    {460625, "feed=0.046 kill=0.0625 journey=0.15 spread=0.2 scale=1.5 palette=vermilion"},
    {240580, "feed=0.024 kill=0.058 journey=0.2 spread=0.5 scale=1.4 material=glow palette=aurora"},
    {199307, "scale=1 spread=1 journey=1 palette=ember"},
};

/* ──────────────────────────────── state ───────────────────────────────── */
typedef struct {
  const ArtCtx *ctx;
  GLuint step_prog, occ_prog, sow_prog, present_prog;
  GLuint state_tex[2], state_fbo[2], occ_tex, occ_fbo, lut;
  GLuint lattice_vao, pos_buf, fk_buf, idx_buf;
  float lattice[(LATTICE_X + 1) * (LATTICE_Y + 1) * 2];
  float drops[MAX_DROPS * 4];
  int source;
  double steps;
  double phases[6];
  double drift_angle;
  uint32_t sow_seed;
  float background[3];
  int dark, material, colony;
  Journey journey;
  GLint us_state, us_texel;
  GLint uo_state, uo_texel;
  GLint uw_state, uw_occ, uw_grid, uw_count, uw_drop;
  GLint up_state, up_lut, up_grid, up_centre, up_span, up_bg, up_dark, up_relief, up_pixel,
      up_exposure, up_material, up_shadows, up_frame;
} State;

static void build_lattice(State *s) {
  enum { COLS = LATTICE_X + 1 };
  static float positions[COLS * (LATTICE_Y + 1) * 2];
  static uint16_t indices[LATTICE_X * LATTICE_Y * 6];
  for (int j = 0; j <= LATTICE_Y; j++)
    for (int i = 0; i <= LATTICE_X; i++) {
      int o = (j * COLS + i) * 2;
      positions[o] = ((float)i / LATTICE_X) * 2 - 1;
      positions[o + 1] = ((float)j / LATTICE_Y) * 2 - 1;
    }
  int n = 0;
  for (int j = 0; j < LATTICE_Y; j++)
    for (int i = 0; i < LATTICE_X; i++) {
      uint16_t a = (uint16_t)(j * COLS + i);
      indices[n++] = a;
      indices[n++] = (uint16_t)(a + 1);
      indices[n++] = (uint16_t)(a + COLS);
      indices[n++] = (uint16_t)(a + 1);
      indices[n++] = (uint16_t)(a + COLS + 1);
      indices[n++] = (uint16_t)(a + COLS);
    }
  glGenVertexArrays(1, &s->lattice_vao);
  glBindVertexArray(s->lattice_vao);
  glGenBuffers(1, &s->pos_buf);
  glBindBuffer(GL_ARRAY_BUFFER, s->pos_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof positions, positions, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, (const void *)0);
  glGenBuffers(1, &s->fk_buf);
  glBindBuffer(GL_ARRAY_BUFFER, s->fk_buf);
  glBufferData(GL_ARRAY_BUFFER, sizeof s->lattice, NULL, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 0, (const void *)0);
  glGenBuffers(1, &s->idx_buf);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->idx_buf);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof indices, indices, GL_STATIC_DRAW);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  for (int i = 0; i < 2; i++) {
    s->state_tex[i] = ss_texture(GRID_WIDTH, GRID_HEIGHT, GL_RG32F, GL_RG, GL_FLOAT, GL_NEAREST,
                                 GL_REPEAT, NULL);
    s->state_fbo[i] = ss_fbo(s->state_tex[i]);
  }
  s->step_prog = ss_program(STEP_VERTEX, STEP_FRAGMENT);
  s->occ_prog = ss_program(SS_FULLSCREEN_VERTEX, OCCUPANCY_FRAGMENT);
  s->sow_prog = ss_program(SS_FULLSCREEN_VERTEX, SOW_FRAGMENT);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(us_state, step_prog, "uState"); U(us_texel, step_prog, "uTexel");
  U(uo_state, occ_prog, "uState"); U(uo_texel, occ_prog, "uTexel");
  U(uw_state, sow_prog, "uState"); U(uw_occ, sow_prog, "uOccupancy");
  U(uw_grid, sow_prog, "uGrid"); U(uw_count, sow_prog, "uCount"); U(uw_drop, sow_prog, "uDrop[0]");
  U(up_state, present_prog, "uState"); U(up_lut, present_prog, "uLut");
  U(up_grid, present_prog, "uGrid"); U(up_centre, present_prog, "uCentre");
  U(up_span, present_prog, "uSpan"); U(up_bg, present_prog, "uBackground");
  U(up_dark, present_prog, "uDark"); U(up_relief, present_prog, "uRelief");
  U(up_pixel, present_prog, "uPixel"); U(up_exposure, present_prog, "uExposure");
  U(up_material, present_prog, "uMaterial"); U(up_shadows, present_prog, "uShadows");
  U(up_frame, present_prog, "uFrame");
#undef U

  s->occ_tex = ss_texture(GRID_WIDTH / BLOCK, GRID_HEIGHT / BLOCK, GL_RGBA8, GL_RGBA,
                          GL_UNSIGNED_BYTE, GL_NEAREST, GL_REPEAT, NULL);
  s->occ_fbo = ss_fbo(s->occ_tex);

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  build_lattice(s);

  static const char *MATERIALS[] = {"tissue", "glaze", "glow"};
  s->material = 0;
  for (int i = 0; i < 3; i++)
    if (P_is(p, "material", MATERIALS[i])) s->material = i;
  s->colony = P_is(p, "sowing", "colony");
  s->journey.feed = P_num(p, "feed");
  s->journey.kill = P_num(p, "kill");
  s->journey.travel = P_num(p, "journey");
  s->journey.spread = P_num(p, "spread");

  /* reset() */
  Rng rng;
  rng_init(&rng, ctx->seed);
  Rng jr = rng_fork_str(&rng, "journey");
  for (int i = 0; i < 6; i++) s->phases[i] = rng_next(&jr) * SS_TAU;
  s->drift_angle = rng_range(&rng, 0, M_PI * 2);
  s->sow_seed = (uint32_t)(rng_next(&rng) * 4294967296.0);
  Rng fr = rng_fork_str(&rng, "field");
  float *field = malloc(sizeof(float) * GRID_WIDTH * GRID_HEIGHT * 2);
  seed_field(GRID_WIDTH, GRID_HEIGHT, &fr, s->colony, field);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  for (int i = 0; i < 2; i++) {
    glBindTexture(GL_TEXTURE_2D, s->state_tex[i]);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_WIDTH, GRID_HEIGHT, GL_RG, GL_FLOAT, field);
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  free(field);
  s->source = 0;
  s->steps = 0;
}

static void sow(State *s, long event) {
  int count = 0;
  for (int i = 0; i < SOW_CANDIDATES; i++) {
    uint32_t h = ss_hash32(s->sow_seed ^ (uint32_t)((uint32_t)(event * SOW_CANDIDATES + i + 1) *
                                                    0x9e3779b1u));
    uint32_t g = ss_hash32(h ^ 0x68bc21ebu);
    float *d = s->drops + count++ * 4;
    d[0] = (float)((h >> 8) % GRID_WIDTH) + 0.5f;
    d[1] = (float)((g >> 8) % GRID_HEIGHT) + 0.5f;
    d[2] = (float)(4.5 + 2.5 * ((g & 255) / 255.0));
    d[3] = 1;
  }
  glViewport(0, 0, GRID_WIDTH / BLOCK, GRID_HEIGHT / BLOCK);
  glBindFramebuffer(GL_FRAMEBUFFER, s->occ_fbo);
  glUseProgram(s->occ_prog);
  glBindTexture(GL_TEXTURE_2D, s->state_tex[s->source]);
  glUniform1i(s->uo_state, 0);
  glUniform2f(s->uo_texel, 1.0f / GRID_WIDTH, 1.0f / GRID_HEIGHT);
  ss_fullscreen();

  glViewport(0, 0, GRID_WIDTH, GRID_HEIGHT);
  glBindFramebuffer(GL_FRAMEBUFFER, s->state_fbo[1 - s->source]);
  glUseProgram(s->sow_prog);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->occ_tex);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->state_tex[s->source]);
  glUniform1i(s->uw_state, 0);
  glUniform1i(s->uw_occ, 1);
  glUniform2f(s->uw_grid, GRID_WIDTH, GRID_HEIGHT);
  glUniform1i(s->uw_count, count);
  glUniform4fv(s->uw_drop, MAX_DROPS, s->drops);
  ss_fullscreen();
  s->source = 1 - s->source;
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  const Params *p = &s->ctx->params;
  int spf = (int)floor(P_num(p, "speed") + 0.5);
  if (spf < 1) spf = 1;

  fill_lattice(&s->journey, s->phases, s->steps, s->lattice);
  glBindBuffer(GL_ARRAY_BUFFER, s->fk_buf);
  glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof s->lattice, s->lattice);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  glDisable(GL_BLEND);
  glViewport(0, 0, GRID_WIDTH, GRID_HEIGHT);
  glActiveTexture(GL_TEXTURE0);
  glUseProgram(s->step_prog);
  glUniform1i(s->us_state, 0);
  glUniform2f(s->us_texel, 1.0f / GRID_WIDTH, 1.0f / GRID_HEIGHT);
  glBindVertexArray(s->lattice_vao);
  for (int i = 0; i < spf; i++) {
    glBindFramebuffer(GL_FRAMEBUFFER, s->state_fbo[1 - s->source]);
    glBindTexture(GL_TEXTURE_2D, s->state_tex[s->source]);
    glDrawElements(GL_TRIANGLES, LATTICE_X * LATTICE_Y * 6, GL_UNSIGNED_SHORT, (const void *)0);
    s->source = 1 - s->source;
  }
  s->steps += spf;

  int sowing = f->frame % SOW_EVERY == SOW_EVERY - 1 && (!s->colony || f->frame >= COLONY_GRACE);
  if (sowing) sow(s, f->frame / SOW_EVERY);

  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double aspect = (double)c->w / c->h;

  /* span() */
  double portrait = sqrt(fmax(1, 0.75 / aspect));
  double rows = fmin(fmin((GRID_HEIGHT / P_num(p, "scale")) * portrait, GRID_HEIGHT),
                     GRID_WIDTH / aspect);
  double span[2] = {rows * aspect, rows};

  /* centre() */
  double seconds = f->time + f->alpha * f->dt;
  double distance = seconds * DRIFT_SPEED * P_num(p, "drift");
  double cx = fmod(fmod(GRID_WIDTH / 2.0 + distance * cos(s->drift_angle), GRID_WIDTH) + GRID_WIDTH,
                   GRID_WIDTH);
  double cy = fmod(fmod(GRID_HEIGHT / 2.0 + distance * sin(s->drift_angle), GRID_HEIGHT) + GRID_HEIGHT,
                   GRID_HEIGHT);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->state_tex[s->source]);
  glUniform1i(s->up_state, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->up_lut, 1);
  glUniform2f(s->up_grid, GRID_WIDTH, GRID_HEIGHT);
  glUniform2f(s->up_centre, (float)cx, (float)cy);
  glUniform2f(s->up_span, (float)span[0], (float)span[1]);
  glUniform3fv(s->up_bg, 1, s->background);
  glUniform1f(s->up_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->up_relief, (float)P_num(p, "relief"));
  glUniform1f(s->up_pixel, (float)(span[1] / c->h));
  glUniform1f(s->up_exposure, (float)P_num(p, "exposure"));
  glUniform1i(s->up_material, s->material);
  glUniform1i(s->up_shadows, c->quality == Q_LOW ? 0 : 1);
  glUniform1f(s->up_frame, (float)(f->frame % 61));
  ss_fullscreen();
  glBindVertexArray(0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->step_prog);
  glDeleteProgram(s->occ_prog);
  glDeleteProgram(s->sow_prog);
  glDeleteProgram(s->present_prog);
  glDeleteFramebuffers(2, s->state_fbo);
  glDeleteTextures(2, s->state_tex);
  glDeleteFramebuffers(1, &s->occ_fbo);
  glDeleteTextures(1, &s->occ_tex);
  glDeleteTextures(1, &s->lut);
  glDeleteBuffers(1, &s->pos_buf);
  glDeleteBuffers(1, &s->fk_buf);
  glDeleteBuffers(1, &s->idx_buf);
  glDeleteVertexArrays(1, &s->lattice_vao);
}

const ArtDesc ART = {
    .id = "003",
    .slug = "the-living-pattern",
    .title = "The Living Pattern",
    .title_ko = "살아 있는 무늬",
    .statement =
        "In 1952 Alan Turing proposed that the spots and stripes of living things need no blueprint. "
        "Let two substances react with each other and spread at different speeds, and a uniform "
        "surface will break into pattern by itself. This work computes one of the simplest systems "
        "of that kind, and nothing else. Its whole character is decided by two numbers \xe2\x80\x94 how "
        "fast one substance is fed in, how fast the other is removed \xe2\x80\x94 and the piece spends its "
        "life travelling slowly across the map those two numbers draw. Spots lengthen into stripes, "
        "stripes close into labyrinths, cells divide; where two regimes meet a border forms, and "
        "wanders. What looks like tissue is arithmetic, repeated.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* fixed grid; the view reads ctx->w/h every frame */
    .destroy = destroy,
};
