/*
 * 043 Colony — port of gallery/src/artworks/043-colony (v1.0.0).
 * Renderer: Kawasaki et al. (1997) bacteria/nutrient reaction-diffusion on a
 * 1024² RG32F lattice (ping-pong), presented as a photographed Petri dish.
 * The CPU fallback of the original (no float render targets) is not needed:
 * desktop GL 3.3 always renders to RG32F.
 */
#include "../core/ss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRID 1024
#define CELL 0.5
#define WALL_MARGIN 2
#define STEP_NUMBER 0.3
#define FRONT_PRODUCT 0.4
#define SPEED_A 0.28
#define SPEED_B 0.04
#define SPEED_C 0.11
#define SIGMA_MIN 0.5
#define MAX_RATE 16
#define GROWTH_MARGIN 1.1
#define PRELUDE_SHARE 0.14
#define PRELUDE_WINDOW 448
#define FADE_FRAMES 300
#define DISH_RADIUS 0.44

static const char *LAY_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "const int N = 1024;\n"
    "const float HALF = 512.0;\n"
    "const float R2 = 260100.0;\n"
    "bool inside(ivec2 c) {\n"
    "  vec2 d = vec2(c) + 0.5 - HALF;\n"
    "  return dot(d, d) < R2;\n"
    "}\n"
    "uint mixBits(uint x) {\n"
    "  x = (x ^ (x >> 16)) * 0x85ebca6bu;\n"
    "  x = (x ^ (x >> 13)) * 0xc2b2ae35u;\n"
    "  return x ^ (x >> 16);\n"
    "}\n"
    "\n"
    "uniform float uN0;\n"
    "uniform vec2 uDrop;      // centre of the inoculum, in cells\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  if (!inside(c)) { o = vec4(0.0); return; }\n"
    "  vec2 d = (vec2(c) + 0.5 - uDrop) * 0.5;\n"
    "  float b = 0.71 * exp(-dot(d, d) / 6.25);\n"
    "  o = vec4(b, uN0, 0.0, 1.0);\n"
    "}\n";

static const char *STEP_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "const int N = 1024;\n"
    "const float HALF = 512.0;\n"
    "const float R2 = 260100.0;\n"
    "bool inside(ivec2 c) {\n"
    "  vec2 d = vec2(c) + 0.5 - HALF;\n"
    "  return dot(d, d) < R2;\n"
    "}\n"
    "uint mixBits(uint x) {\n"
    "  x = (x ^ (x >> 16)) * 0x85ebca6bu;\n"
    "  x = (x ^ (x >> 13)) * 0xc2b2ae35u;\n"
    "  return x ^ (x >> 16);\n"
    "}\n"
    "\n"
    "uniform sampler2D uState;\n"
    "uniform float uDt;\n"
    "uniform float uSigma;\n"
    "uniform float uNoise;\n"
    "uniform float uN0;\n"
    "uniform uvec2 uSalt;\n"
    "uniform vec3 uTouch;     // x, y in cells; z > 0 while a drop is being placed\n"
    "out vec4 o;\n"
    "\n"
    "float sigma(ivec2 c) {\n"
    "  uint k = uint(c.y * N + c.x);\n"
    "  float a = float(mixBits(k ^ uSalt.x) >> 8);\n"
    "  float b = float(mixBits(k ^ uSalt.y) >> 8);\n"
    "  return uSigma * (1.0 + uNoise * ((a + b) / 16777216.0 - 1.0));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  if (!inside(c)) { o = vec4(0.0); return; }\n"
    "  vec2 s = texelFetch(uState, c, 0).rg;\n"
    "  float dc = sigma(c) * s.g * s.r;\n"
    "  float fb = 0.0;\n"
    "  float fn = 0.0;\n"
    "  for (int q = 0; q < 8; q++) {\n"
    "    int m = q < 4 ? q : q + 1;\n"
    "    ivec2 e = ivec2(m % 3 - 1, m / 3 - 1);\n"
    "    ivec2 p = c + e;\n"
    "    if (!inside(p)) continue;\n"
    "    vec2 t = texelFetch(uState, p, 0).rg;\n"
    "    float w = (e.x == 0 || e.y == 0) ? 0.6666666666666666 : 0.16666666666666666;\n"
    "    fb += w * 0.5 * (dc + sigma(p) * t.g * t.r) * (t.r - s.r);\n"
    "    fn += w * (t.g - s.g);\n"
    "  }\n"
    "  float eaten = s.g * s.r;\n"
    "  float b = s.r + uDt * (4.0 * fb + eaten);\n"
    "  float n = s.g + uDt * (4.0 * fn - eaten);\n"
    "  if (uTouch.z > 0.0) {\n"
    "    vec2 d = (vec2(c) + 0.5 - uTouch.xy) * 0.5;\n"
    "    b = max(b, 0.71 * exp(-dot(d, d) / 6.25));\n"
    "  }\n"
    "  // What is not a finite, sane number must never spread.\n"
    "  if (!(b >= 0.0 && b < 64.0)) b = 0.0;\n"
    "  if (!(n >= 0.0 && n <= 2.0 * uN0)) n = 0.0;\n"
    "  o = vec4(b, n, 0.0, 1.0);\n"
    "}\n";

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform sampler2D uNow;\n"
    "uniform sampler2D uBefore;\n"
    "uniform sampler2D uLut;\n"
    "uniform int uGrid;          // cells along a side of the lattice\n"
    "uniform float uCells;       // radius of the dish in cells\n"
    "uniform float uRadius;      // radius of the dish in pixels\n"
    "uniform vec2 uResolution;\n"
    "uniform vec4 uNowPlace;     // centre (pixels), cos, sin of the dish's turn\n"
    "uniform vec4 uBeforePlace;\n"
    "uniform vec2 uN0;           // of the dish now, of the dish before\n"
    "uniform float uFade;        // 0: the dish before, 1: the dish now\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uGain;\n"
    "uniform float uRelief;\n"
    "uniform float uHalo;\n"
    "uniform float uGrain;\n"
    "out vec4 o;\n"
    "\n"
    "vec2 cell(sampler2D tex, ivec2 c) {\n"
    "  return texelFetch(tex, clamp(c, ivec2(0), ivec2(uGrid - 1)), 0).rg;\n"
    "}\n"
    "\n"
    "// b and n through a cubic B-spline over the cell centres, with the gradient of b per cell.\n"
    "vec2 field(sampler2D tex, vec2 p, out vec2 grad) {\n"
    "  vec2 q = p - 0.5;\n"
    "  vec2 i0 = floor(q);\n"
    "  vec2 f = q - i0;\n"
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
    "  vec2 value = vec2(0.0);\n"
    "  grad = vec2(0.0);\n"
    "  ivec2 base = ivec2(i0);\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      vec2 t = cell(tex, base + ivec2(a - 1, b - 1));\n"
    "      value += w[a].x * w[b].y * t;\n"
    "      grad += vec2(d[a].x * w[b].y, w[a].x * d[b].y) * t.r;\n"
    "    }\n"
    "  }\n"
    "  return value;\n"
    "}\n"
    "\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "\n"
    "// Soft value noise for the unevenness of the light on the agar.\n"
    "float cloud(vec2 p) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x), mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);\n"
    "}\n"
    "\n"
    "// Brightness of one dish as the camera sees it, 0 … 1.\n"
    "float plate(sampler2D tex, vec4 place, float n0) {\n"
    "  vec2 d = (gl_FragCoord.xy - place.xy) / uRadius;\n"
    "  float r = length(d);\n"
    "  float aa = 1.2 / uRadius;\n"
    "  float wall = 0.036;\n"
    "  // Light that the dish spills on the table.\n"
    "  float tone = 0.035 * exp(-max(r - 1.0 - wall, 0.0) * 7.0);\n"
    "  if (r > 1.0 + wall + 0.5) return tone;\n"
    "  float phi = atan(d.y, d.x);\n"
    "  float key = pow(max(0.0, cos(phi - 2.15)), 5.0);\n"
    "  float fill = pow(max(0.0, cos(phi + 0.85)), 9.0);\n"
    "\n"
    "  if (r < 1.0 + aa) {\n"
    "    vec2 turned = vec2(place.z * d.x - place.w * d.y, place.w * d.x + place.z * d.y);\n"
    "    vec2 grad;\n"
    "    vec2 s = field(tex, float(uGrid) * 0.5 + turned * uCells, grad);\n"
    "    float density = max(s.r, 0.0) / n0;\n"
    "    float food = clamp(s.g / n0, 0.0, 1.0);\n"
    "    // The colony scatters light in proportion to how much of it there is; the scale is that of a\n"
    "    // negative, which keeps the thick rims of the branches apart from their thinner middles.\n"
    "    float thick = uGain * density;\n"
    "    float cover = thick / (thick + 0.9);\n"
    "    // Light from the upper left, raking across the colony as across a relief.\n"
    "    vec2 toLight = vec2(-0.62, 0.78);\n"
    "    vec2 lightTurned = vec2(place.z * toLight.x - place.w * toLight.y, place.w * toLight.x + place.z * toLight.y);\n"
    "    float slope = dot(grad, lightTurned) / n0;\n"
    "    float shade = 1.0 - uRelief * 0.55 * clamp(slope * 2.4, -1.0, 1.0);\n"
    "    // Where the cells are still feeding, the edge is wet and a little brighter.\n"
    "    float feeding = clamp(5.0 * density * food, 0.0, 1.0);\n"
    "    float body = (0.07 + 1.12 * pow(cover, 1.4) + 0.12 * feeding) * shade;\n"
    "    // The agar: faintly clouded where it still holds nutrient, clear where it is spent.\n"
    "    float uneven = cloud(d * 2.3 + place.zw * 7.0) - 0.5;\n"
    "    float agar = 0.03 + 0.016 * uneven + uHalo * 0.13 * food * (0.85 + 0.3 * uneven);\n"
    "    agar += 0.05 * smoothstep(0.9, 1.0, r) + 0.03 * (key + fill) * smoothstep(0.55, 1.0, r);\n"
    "    // Halation: bright silver bleeds a little into the dark around it.\n"
    "    float spin = 6.2831853 * hash(gl_FragCoord.xy + 3.0);\n"
    "    float glow = 0.0;\n"
    "    for (int k = 0; k < 6; k++) {\n"
    "      float a = spin + 1.0471976 * float(k);\n"
    "      vec2 e = vec2(cos(a), sin(a)) * (k % 2 == 0 ? 4.5 : 10.0);\n"
    "      glow += cell(tex, ivec2(floor(float(uGrid) * 0.5 + turned * uCells + e))).r;\n"
    "    }\n"
    "    agar += 0.07 * (glow / (6.0 * n0)) / (glow / (6.0 * n0) + 0.6);\n"
    "    float inner = mix(agar, body, smoothstep(0.03, 0.45, cover));\n"
    "    tone = mix(inner, tone, smoothstep(1.0 - aa, 1.0 + aa, r));\n"
    "  }\n"
    "  // The glass wall: two bright edges, and the two lamps reflected in it.\n"
    "  float line = max(0.0035, 1.1 / uRadius);\n"
    "  float inEdge = exp(-pow((r - 1.0 - line) / line, 2.0));\n"
    "  float outEdge = exp(-pow((r - 1.0 - wall + line) / line, 2.0));\n"
    "  float band = smoothstep(1.0 - aa, 1.0 + aa, r) * (1.0 - smoothstep(1.0 + wall - aa, 1.0 + wall + aa, r));\n"
    "  float glass = band * (0.055 + 0.5 * key + 0.22 * fill)\n"
    "    + inEdge * (0.16 + 0.45 * fill + 0.2 * key)\n"
    "    + outEdge * (0.2 + 0.75 * key + 0.3 * fill);\n"
    "  return max(tone, 0.0) + glass;\n"
    "}\n"
    "\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  float tone = plate(uNow, uNowPlace, uN0.x);\n"
    "  if (uFade < 1.0) tone = mix(plate(uBefore, uBeforePlace, uN0.y), tone, uFade);\n"
    "\n"
    "  vec2 v = gl_FragCoord.xy / uResolution - 0.5;\n"
    "  tone *= 1.0 - 0.3 * smoothstep(0.15, 1.0, dot(v, v) * 2.0);\n"
    "  // Grain of the emulsion: coarser than a pixel, strongest in the middle tones.\n"
    "  float grain = hash(floor(gl_FragCoord.xy / 1.0) + 11.0) + hash(floor(gl_FragCoord.xy * 0.5) + 37.0) - 1.0;\n"
    "  tone += uGrain * 0.045 * grain * (0.25 + sqrt(clamp(tone, 0.0, 1.0)));\n"
    "  tone = clamp(tone, 0.0, 1.0);\n"
    "\n"
    "  vec3 c;\n"
    "  if (uDark > 0.5) {\n"
    "    c = mix(uBackground, ramp(tone), 1.0 - pow(1.0 - tone, 1.7));\n"
    "  } else {\n"
    "    c = mix(uBackground, ramp(tone), 1.0 - pow(1.0 - tone, 1.3));\n"
    "  }\n"
    "  c += (hash(gl_FragCoord.xy + 5.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"nutrient", P_NUM, 1},     {"softness", P_NUM, 0.6},        {"noise", P_NUM, 1},
    {"tour", P_BOOL, 1},        {"pace", P_NUM, 75},             {"rest", P_NUM, 15},
    {"palette", P_STR, 0, "silver"}, {"exposure", P_NUM, 1},     {"relief", P_NUM, 0.6},
    {"halo", P_NUM, 0.5},       {"grain", P_NUM, 0.5},           {"drift", P_NUM, 1},
};

static const RefDef REFS[] = {
    {431997, ""},
    {271828, "nutrient=0.75 softness=0.55 tour=false"},
    {161803, "softness=1.2 halo=1 tour=false"},
    {314159, "softness=2.4 relief=1 palette=gilt tour=false"},
    {141421, "softness=6 palette=cyanotype tour=false"},
    {173205, "nutrient=0.8 softness=0.7 palette=ink tour=false"},
};

/* ───────────────────────────── growth.ts ───────────────────────────── */

typedef struct { double n0, sigma0; } Conditions;

static const Conditions TOUR[7] = {
    {0.75, 0.55}, {0.85, 0.6}, {0.9, 1}, {0.85, 1.6}, {1, 2.4}, {0.75, 4}, {1, 6},
};

/* JS `hash32(<double>)`: ToInt32 keeps the low 32 bits of an exact integer. */
static uint32_t h32d(uint64_t x) { return ss_hash32((uint32_t)x); }

static double unit_of(uint32_t seed, uint32_t salt) {
  return (double)(ss_hash32(seed ^ salt) >> 8) / 16777216.0;
}

static double stable_step(double h, double n0, double sigma0, double noise) {
  double diffusion = FRONT_PRODUCT * sigma0 * (1 + noise) * n0 * n0;
  if (diffusion < 1) diffusion = 1;
  return (STEP_NUMBER * h * h) / diffusion;
}

static double front_speed(double n0, double sigma0) {
  double s = sigma0 * n0 * n0;
  return ((SPEED_A * s) / (1 + SPEED_B * s) / (1 + pow(SPEED_C / s, 2.5))) * sqrt(n0);
}

static double growth_steps(int size, double h, double n0, double sigma0, double noise) {
  double radius = (size / 2.0 - WALL_MARGIN) * h;
  return ceil(radius / front_speed(n0, sigma0) / stable_step(h, n0, sigma0, noise));
}

static long steps_in_frame(long frame, double rate) {
  return (long)floor(frame * rate) - (long)floor((frame - 1) * rate);
}

static void tour_order(uint32_t seed, long r, int list[7]) {
  for (int i = 0; i < 7; i++) list[i] = i;
  for (int i = 6; i > 0; i--) {
    uint32_t j = ss_hash32(seed ^ h32d((uint64_t)r * 0x9e3779b1u + (uint64_t)i * 0x85ebca77u + 1)) %
                 (uint32_t)(i + 1);
    int t = list[i]; list[i] = list[j]; list[j] = t;
  }
}

static double to_precision3(double x) {
  char buf[64];
  snprintf(buf, sizeof buf, "%.3g", x);
  return strtod(buf, NULL);
}

static Conditions tour_conditions(uint32_t seed, long index) {
  long round = (index - 1) / 7;
  int slot = (int)((index - 1) % 7);
  int list[7];
  tour_order(seed, round, list);
  if (round > 0) {
    int before[7];
    tour_order(seed, round - 1, before);
    if (list[0] == before[6]) { int t = list[0]; list[0] = list[1]; list[1] = t; }
  }
  Conditions plate = TOUR[list[slot]];
  double jitter = (double)(ss_hash32(seed ^ h32d((uint64_t)index * 0x27d4eb2fu + 7)) >> 8) / 16777216.0;
  double s = to_precision3(plate.sigma0 * (0.88 + 0.24 * jitter));
  Conditions c = {plate.n0, s < SIGMA_MIN ? SIGMA_MIN : s};
  return c;
}

/* ───────────────────────────── artwork.ts ──────────────────────────── */

typedef struct {
  long index;
  Conditions cond;
  uint32_t seed;
  uint32_t salt[2];
  double drop[2];
  double place[2];
  double turn;
  double dt, rate;
  long frames, grow_frames;
} Plan;

typedef struct {
  const ArtCtx *ctx;
  GLuint lay_prog, step_prog, present_prog;
  GLuint tex[3], fbo[3];
  int cur, other, prev;
  GLuint lut;
  float background[3];
  int dark;
  Plan plan, before;
  int have_before;
  long local, steps_done;
  GLint ul_n0, ul_drop;
  GLint us_state, us_dt, us_sigma, us_noise, us_n0, us_salt, us_touch;
  GLint up_now, up_before, up_lut, up_grid, up_cells, up_radius, up_res, up_now_place,
      up_before_place, up_n0, up_fade, up_bg, up_dark, up_gain, up_relief, up_halo, up_grain;
} State;

static Plan make_plan(State *s, long index) {
  const Params *p = &s->ctx->params;
  Plan pl;
  memset(&pl, 0, sizeof pl);
  pl.index = index;
  if (index > 0 && P_bool(p, "tour")) pl.cond = tour_conditions(s->ctx->seed, index);
  else { pl.cond.n0 = P_num(p, "nutrient"); pl.cond.sigma0 = P_num(p, "softness"); }
  double noise = P_num(p, "noise");
  uint32_t seed = ss_hash32(s->ctx->seed ^ h32d((uint64_t)index + 0x6d2b79f5u));
  pl.seed = seed;
  pl.salt[0] = ss_hash32(seed ^ 0x9e3779b9u);
  pl.salt[1] = ss_hash32(seed ^ 0x7f4a7c15u);
  /* inoculumOffset(seed, GRID) */
  double a = unit_of(seed, 0x51ed270bu), r = unit_of(seed, 0x2545f491u);
  double radius = 0.06 * (GRID / 2.0 - WALL_MARGIN) * sqrt(r);
  pl.drop[0] = radius * cos(6.283185307179586 * a);
  pl.drop[1] = radius * sin(6.283185307179586 * a);
  pl.place[0] = 0.022 * (2 * unit_of(seed, 0x1b873593u) - 1);
  pl.place[1] = 0.022 * (2 * unit_of(seed, 0x3c6ef372u) - 1);
  pl.turn = SS_TAU * unit_of(seed, 0x632be59bu);
  pl.dt = stable_step(CELL, pl.cond.n0, pl.cond.sigma0, noise);
  double grow = GROWTH_MARGIN * growth_steps(GRID, CELL, pl.cond.n0, pl.cond.sigma0, noise);
  double rate = grow / (P_num(p, "pace") * 60);
  pl.rate = rate < MAX_RATE ? rate : MAX_RATE;
  pl.grow_frames = (long)ceil(grow / pl.rate);
  pl.frames = pl.grow_frames + (long)floor(P_num(p, "rest") * 60 + 0.5);
  return pl;
}

static void begin(void) {
  glDisable(GL_BLEND);
  glBindVertexArray(ss_empty_vao);
  glActiveTexture(GL_TEXTURE0);
  glViewport(0, 0, GRID, GRID);
}

static void end(void) {
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

static void lay(State *s, int target) {
  glUseProgram(s->lay_prog);
  glUniform1f(s->ul_n0, (float)s->plan.cond.n0);
  glUniform2f(s->ul_drop, (float)(GRID / 2 + s->plan.drop[0]), (float)(GRID / 2 + s->plan.drop[1]));
  glBindFramebuffer(GL_FRAMEBUFFER, s->fbo[target]);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void run(State *s, long steps) {
  if (steps <= 0) return;
  const Plan *pl = &s->plan;
  glUseProgram(s->step_prog);
  glUniform1i(s->us_state, 0);
  glUniform1f(s->us_dt, (float)pl->dt);
  glUniform1f(s->us_sigma, (float)pl->cond.sigma0);
  glUniform1f(s->us_noise, (float)P_num(&s->ctx->params, "noise"));
  glUniform1f(s->us_n0, (float)pl->cond.n0);
  glUniform2ui(s->us_salt, pl->salt[0], pl->salt[1]);
  glUniform3f(s->us_touch, 0, 0, 0);
  for (long k = 0; k < steps; k++) {
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbo[s->other]);
    glBindTexture(GL_TEXTURE_2D, s->tex[s->cur]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    int t = s->cur; s->cur = s->other; s->other = t;
  }
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
  s->lay_prog = ss_program(SS_FULLSCREEN_VERTEX, LAY_FRAGMENT);
  s->step_prog = ss_program(SS_FULLSCREEN_VERTEX, STEP_FRAGMENT);
#define U(prog, name, str) s->name = glGetUniformLocation(s->prog, str)
  U(lay_prog, ul_n0, "uN0"); U(lay_prog, ul_drop, "uDrop");
  U(step_prog, us_state, "uState"); U(step_prog, us_dt, "uDt"); U(step_prog, us_sigma, "uSigma");
  U(step_prog, us_noise, "uNoise"); U(step_prog, us_n0, "uN0"); U(step_prog, us_salt, "uSalt");
  U(step_prog, us_touch, "uTouch");
  U(present_prog, up_now, "uNow"); U(present_prog, up_before, "uBefore"); U(present_prog, up_lut, "uLut");
  U(present_prog, up_grid, "uGrid"); U(present_prog, up_cells, "uCells");
  U(present_prog, up_radius, "uRadius"); U(present_prog, up_res, "uResolution");
  U(present_prog, up_now_place, "uNowPlace"); U(present_prog, up_before_place, "uBeforePlace");
  U(present_prog, up_n0, "uN0"); U(present_prog, up_fade, "uFade");
  U(present_prog, up_bg, "uBackground"); U(present_prog, up_dark, "uDark");
  U(present_prog, up_gain, "uGain"); U(present_prog, up_relief, "uRelief");
  U(present_prog, up_halo, "uHalo"); U(present_prog, up_grain, "uGrain");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  for (int k = 0; k < 3; k++) {
    s->tex[k] = ss_texture(GRID, GRID, GL_RG32F, GL_RG, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
    s->fbo[k] = ss_fbo(s->tex[k]);
  }

  /* reset() */
  s->have_before = 0;
  s->plan = make_plan(s, 0);
  s->cur = 0; s->other = 1; s->prev = 2;
  s->local = (long)ceil(PRELUDE_SHARE * s->plan.grow_frames);
  long prelude = (long)floor(s->local * s->plan.rate);
  s->steps_done = prelude;
  begin();
  lay(s, s->cur);
  lay(s, s->other);
  int lo = (GRID - PRELUDE_WINDOW) / 2;
  glEnable(GL_SCISSOR_TEST);
  glScissor(lo, lo, PRELUDE_WINDOW, PRELUDE_WINDOW);
  run(s, prelude);
  glDisable(GL_SCISSOR_TEST);
  end();
}

static void next_dish(State *s) {
  s->before = s->plan;
  s->have_before = 1;
  s->plan = make_plan(s, s->plan.index + 1);
  s->local = 0;
  s->steps_done = 0;
  int t = s->cur; s->cur = s->prev; s->prev = t;
  begin();
  lay(s, s->cur);
  end();
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->local++;
  long steps = steps_in_frame(s->local, s->plan.rate);
  s->steps_done += steps;
  begin();
  run(s, steps);
  end();
  if (s->local >= s->plan.frames) next_dish(s);
}

static void centre(const State *s, const Plan *pl, double seconds, double out[2]) {
  double w = s->ctx->w, h = s->ctx->h;
  double side = w < h ? w : h;
  double drift = 0.012 * P_num(&s->ctx->params, "drift") * side;
  out[0] = w / 2 + pl->place[0] * side + drift * sin((SS_TAU * fmod(seconds, 173)) / 173);
  out[1] = h / 2 + pl->place[1] * side + drift * sin((SS_TAU * fmod(seconds, 127)) / 127 + 1.3);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double seconds = f->time + f->alpha * f->dt;
  const Plan *now = &s->plan;
  const Plan *before = s->have_before ? &s->before : now;
  double at = (s->local + f->alpha) / FADE_FRAMES;
  if (at > 1) at = 1;
  double fade = s->have_before ? at * at * (3 - 2 * at) : 1;
  double cn[2], cb[2];
  centre(s, now, seconds, cn);
  centre(s, before, seconds, cb);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->tex[s->cur]);
  glUniform1i(s->up_now, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->tex[s->have_before ? s->prev : s->cur]);
  glUniform1i(s->up_before, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->up_lut, 2);
  glUniform1i(s->up_grid, GRID);
  glUniform1f(s->up_cells, (float)(GRID / 2 - WALL_MARGIN));
  glUniform1f(s->up_radius, (float)(DISH_RADIUS * (c->w < c->h ? c->w : c->h)));
  glUniform2f(s->up_res, (float)c->w, (float)c->h);
  glUniform4f(s->up_now_place, (float)cn[0], (float)cn[1], (float)cos(now->turn), (float)sin(now->turn));
  glUniform4f(s->up_before_place, (float)cb[0], (float)cb[1], (float)cos(before->turn),
              (float)sin(before->turn));
  glUniform2f(s->up_n0, (float)now->cond.n0, (float)before->cond.n0);
  glUniform1f(s->up_fade, (float)fade);
  glUniform3fv(s->up_bg, 1, s->background);
  glUniform1f(s->up_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->up_gain, (float)P_num(p, "exposure"));
  glUniform1f(s->up_relief, (float)P_num(p, "relief"));
  glUniform1f(s->up_halo, (float)P_num(p, "halo"));
  glUniform1f(s->up_grain, (float)P_num(p, "grain"));
  ss_fullscreen();
  for (int u = 2; u >= 0; u--) {
    glActiveTexture(GL_TEXTURE0 + u);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->lay_prog);
  glDeleteProgram(s->step_prog);
  glDeleteProgram(s->present_prog);
  glDeleteFramebuffers(3, s->fbo);
  glDeleteTextures(3, s->tex);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "043",
    .slug = "colony",
    .title = "Colony",
    .title_ko = "군체",
    .statement =
        "A bacterium knows nothing of the colony it belongs to. It takes up what food there is where it "
        "lies, divides when it has taken enough, and is jostled a little by its neighbours as long as "
        "they too are fed. In the 1980s and 90s Mitsugu Matsushita and his colleagues grew Bacillus "
        "subtilis on plates in which they changed two things only, how much nutrient the agar held and "
        "how hard it was, and photographed what came of it: discs, rings, dense fans of branches, and "
        "thin ragged trees like the ones that form when dust settles on dust. The cells were the same on"
        " every plate. This work computes one of the models written to explain those photographs, and "
        "photographs the result in the same way. A branch here is not a plan. It is the part of an edge "
        "that happened to be ahead, reached the food first, and so stayed ahead; and the dark lanes "
        "between branches are agar that was eaten empty from both sides before anyone could move into "
        "it.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the lattice is resolution independent; present reads ctx->w/h */
    .destroy = destroy,
};
