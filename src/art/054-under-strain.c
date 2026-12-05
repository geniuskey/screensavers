/*
 * 054 Under Strain — port of gallery/src/artworks/054-under-strain (v1.0.0).
 * Renderer: single fragment shader. The stage (which piece, loads, polarizer) is
 * a closed function of seed and time computed on the CPU in double precision
 * (photoelastic.ts); the Michel-Lévy colour table is baked on the CPU at init.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── photoelastic.ts ───────────────────────────── */
#define LAMBDA0 550.0
#define GAMMA_MAX 4400.0
#define BLUR_MAX 320.0
#define TABLE_COLS 1024
#define TABLE_ROWS 32
#define SODIUM 589.3
#define MERCURY 546.1
#define LAMP_K 6500.0

#define MAX_LOADS 4
#define KIND_DISC 0
#define KIND_WEDGE 1
#define KIND_PLATE 2
#define NSPEC 7

#define VIEW_HALF 1.45
#define START 0.16
#define FADE 0.02
#define RISE_END 0.3
#define FALL_START 0.8
#define BREATH 0.28
#define ROTATION 0.012
#define WINDOW_R 1.12
#define WEDGE_REACH 2.0
#define HALF_REACH 1.25
#define SLAB_DEPTH 0.2
#define PLATE_FAR (1.0 / 3.0)

/* ──────────────────────────────── artwork.ts ─────────────────────────────── */
#define EDGE_STRESS 150.0

enum { SP_DISC, SP_TRIPOD, SP_CROSS, SP_WEDGE, SP_HALF, SP_SLAB, SP_PLATE };
static const char *SPECIMENS[NSPEC] = {"disc", "tripod", "cross", "wedge", "half", "slab", "plate"};
enum { LIGHT_WHITE, LIGHT_SODIUM, LIGHT_MERCURY };

static const char *FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "\n"
    "uniform vec2 uResolution;\n"
    "uniform float uUnit;        // specimen units per device pixel\n"
    "uniform int uKind;          // 0 disc, 1 wedge or slab, 2 sheet with a hole\n"
    "uniform int uCount;\n"
    "uniform vec4 uLoad[4];      // where it presses (x, y) and G (x, y), nm\n"
    "uniform vec2 uJaw[4];       // unit vector out of the body along the jaw\n"
    "uniform vec2 uOrigin;\n"
    "uniform vec2 uAxis;\n"
    "uniform vec2 uShape;\n"
    "uniform vec2 uWindow;      // centre of the round opening (sheet only)\n"
    "uniform float uTension;     // far-field stress of the strip, nm\n"
    "uniform vec2 uPol;          // cos 2alpha, sin 2alpha of the polarizer\n"
    "uniform float uPlane;       // 1 plane polariscope, 0 circular\n"
    "uniform float uEdge;        // residual edge stress, nm\n"
    "uniform float uVisible;\n"
    "uniform float uLevel;\n"
    "uniform float uExposure;\n"
    "uniform float uGlow;\n"
    "uniform float uJaws;\n"
    "uniform float uFrame;\n"
    "uniform int uSeed;\n"
    "uniform vec3 uLamp;         // mean colour of the light that comes through\n"
    "uniform sampler2D uTable;\n"
    "out vec4 o;\n"
    "\n"
    "const float INV24 = 1.0 / 16777216.0;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint state = v * 747796405u + 2891336453u;\n"
    "  uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;\n"
    "  return (word >> 22u) ^ word;\n"
    "}\n"
    "\n"
    "// A cut edge keeps a little stress of its own, along the edge, fading inwards.\n"
    "vec2 rim(float d, vec2 n) {\n"
    "  float e = uEdge * exp(min(d, 0.0) / 0.028);\n"
    "  return -0.5 * e * vec2(n.x * n.x - n.y * n.y, 2.0 * n.x * n.y);\n"
    "}\n"
    "\n"
    "// Signed distance to the outline (negative inside), its normal, the deviator\n"
    "// of the stress the cut edges hold, and how much of the field stop is open.\n"
    "float outline(vec2 p, out vec2 n, out vec2 E, out float stop) {\n"
    "  stop = 1.0;\n"
    "  vec2 q = p - uOrigin;\n"
    "  float r = length(q);\n"
    "  vec2 er = q / max(r, 1e-6);\n"
    "  if (uKind == 0) {\n"
    "    n = er;\n"
    "    E = rim(r - uShape.x, er);\n"
    "    return r - uShape.x;\n"
    "  }\n"
    "  vec2 b = vec2(-uAxis.y, uAxis.x);\n"
    "  float along = dot(q, uAxis);\n"
    "  float across = dot(q, b);\n"
    "  if (uKind == 1) {\n"
    "    float sa = sin(uShape.x);\n"
    "    float ca = cos(uShape.x);\n"
    "    vec2 n1 = ca * b - sa * uAxis;\n"
    "    vec2 n2 = -ca * b - sa * uAxis;\n"
    "    float d1 = across * ca - along * sa;\n"
    "    float d2 = -across * ca - along * sa;\n"
    "    float d3 = r - uShape.y;\n"
    "    E = rim(d1, n1) + rim(d3, er);\n"
    "    // A half-plane has one face, not two.\n"
    "    if (ca > 1e-4) E += rim(d2, n2);\n"
    "    float face = max(d1, d2);\n"
    "    n = d1 > d2 ? n1 : n2;\n"
    "    if (d3 > face) n = er;\n"
    "    return max(face, d3);\n"
    "  }\n"
    "  // A wide sheet seen through a round opening: only the hole is an edge.\n"
    "  float d3 = uShape.y - r;\n"
    "  E = rim(d3, -er);\n"
    "  n = -er;\n"
    "  stop = smoothstep(0.018, -0.018, length(p - uWindow) - uShape.x);\n"
    "  return d3;\n"
    "}\n"
    "\n"
    "// Deviator of the stress, ((sxx - syy)/2, sxy), in nanometres of path difference.\n"
    "vec2 deviator(vec2 p) {\n"
    "  if (uKind == 2) {\n"
    "    // Kirsch: a hole in a plate pulled along uAxis.\n"
    "    vec2 q = p - uOrigin;\n"
    "    float a2 = uShape.y * uShape.y;\n"
    "    float r2 = max(dot(q, q), 1e-9);\n"
    "    float k = a2 / max(r2, 0.36 * a2);\n"
    "    float ym = dot(q, uAxis);\n"
    "    float xb = dot(q, vec2(-uAxis.y, uAxis.x));\n"
    "    float c2 = (ym * ym - xb * xb) / r2;\n"
    "    float s2 = 2.0 * ym * xb / r2;\n"
    "    float dp = 0.5 * uTension * (-k + (1.0 - 2.0 * k + 3.0 * k * k) * c2);\n"
    "    float sp = -0.5 * uTension * (1.0 + 2.0 * k - 3.0 * k * k) * s2;\n"
    "    float cp = uAxis.x * uAxis.x - uAxis.y * uAxis.y;\n"
    "    float spsi = 2.0 * uAxis.x * uAxis.y;\n"
    "    float c = cp * c2 - spsi * s2;\n"
    "    float s = spsi * c2 + cp * s2;\n"
    "    return vec2(dp * c - sp * s, dp * s + sp * c);\n"
    "  }\n"
    "  // A sum of simple radial distributions: s_r = -2 (G*v) / r^2.\n"
    "  vec2 Q = vec2(0.0);\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    if (i >= uCount) break;\n"
    "    vec2 v = p - uLoad[i].xy;\n"
    "    float r2 = max(dot(v, v), 1e-7);\n"
    "    float k = -2.0 * dot(uLoad[i].zw, v) / (r2 * r2);\n"
    "    Q += k * vec2(0.5 * (v.x * v.x - v.y * v.y), v.x * v.y);\n"
    "  }\n"
    "  return Q;\n"
    "}\n"
    "\n"
    "// Dark steel, lit along one side and by the piece it presses.\n"
    "vec3 steel(float across, float along) {\n"
    "  float t = clamp(across, -1.0, 1.0);\n"
    "  float sheen = pow(max(0.0, 1.0 - (t + 0.45) * (t + 0.45) * 2.2), 3.0);\n"
    "  float near = exp(-max(along, 0.0) / 0.7);\n"
    "  float lit = 0.3 + 0.7 * near * (0.3 + 0.7 * uLevel);\n"
    "  return vec3(0.0046, 0.0048, 0.0066) + vec3(0.014, 0.016, 0.021) * sheen * lit;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = (gl_FragCoord.xy - 0.5 * uResolution) * uUnit;\n"
    "  vec2 n;\n"
    "  vec2 E;\n"
    "  float stop;\n"
    "  float d = outline(p, n, E, stop);\n"
    "  float inside = clamp(0.5 - d / uUnit, 0.0, 1.0) * stop;\n"
    "\n"
    "  // -- Stress, and what the polarizers pass --------------------------------\n"
    "  vec2 Q = deviator(p) + E * uVisible;\n"
    "  float h = length(Q);\n"
    "  float G = 2.0 * h;\n"
    "  float blur = 0.45 * length(vec2(dFdx(G), dFdy(G)));\n"
    "  blur = max(blur, 320.0 * smoothstep(3432.0, 4400.0, G));\n"
    "  vec2 uv = vec2(\n"
    "    (min(G, 4400.0) / 4400.0 * 1023.0 + 0.5) / 1024.0,\n"
    "    (sqrt(clamp(blur / 320.0, 0.0, 1.0)) * 31.0 + 0.5) / 32.0);\n"
    "  vec3 colour = texture(uTable, uv).rgb;\n"
    "  vec2 two = Q / max(h, 1e-9);                       // cos 2theta, sin 2theta\n"
    "  float sn = two.y * uPol.x - two.x * uPol.y;        // sin 2(theta - alpha)\n"
    "  vec3 light = colour * mix(1.0, sn * sn, uPlane) * uExposure;\n"
    "\n"
    "  // -- The field between crossed polarizers --------------------------------\n"
    "  vec2 c0 = (gl_FragCoord.xy - 0.5 * uResolution) / max(uResolution.x, uResolution.y);\n"
    "  vec3 c = vec3(0.0030, 0.0027, 0.0058) * (1.0 - 1.9 * dot(c0, c0));\n"
    "\n"
    "  // Light the piece throws around itself.\n"
    "  float halo = uKind == 2 ? exp(-max(length(p - uWindow) - uShape.x, 0.0) / 0.42) : exp(-max(d, 0.0) / 0.42);\n"
    "  c += uGlow * uVisible * uLevel * 0.028 * uLamp * halo * halo;\n"
    "\n"
    "  // -- Jaws ----------------------------------------------------------------\n"
    "  if (uJaws > 0.0) {\n"
    "    float cover = 0.0;\n"
    "    vec3 metal = vec3(0.0);\n"
    "    for (int i = 0; i < 4; i++) {\n"
    "      if (i >= uCount) break;\n"
    "      vec2 j = uJaw[i];\n"
    "      if (dot(j, j) < 0.5) continue;\n"
    "      vec2 v = p - uLoad[i].xy;\n"
    "      float along = dot(v, j);\n"
    "      float across = dot(v, vec2(-j.y, j.x));\n"
    "      // An anvil: a rounded nose that widens into a bar.\n"
    "      float wide = mix(0.045, 0.26, clamp(along / 0.42, 0.0, 1.0));\n"
    "      float dj = length(vec2(across, min(along - 0.045, 0.0))) - wide;\n"
    "      float a = clamp(0.5 - dj / uUnit, 0.0, 1.0);\n"
    "      if (a > cover) {\n"
    "        cover = a;\n"
    "        metal = steel(across / wide, along);\n"
    "      }\n"
    "    }\n"
    "    if (uKind == 1 && uShape.y < 100.0) {\n"
    "      // The seat a wedge rests on: an arc of the same centre.\n"
    "      vec2 q = p - uOrigin;\n"
    "      float r = length(q);\n"
    "      float sa = sin(uShape.x);\n"
    "      float ca = cos(uShape.x);\n"
    "      float face = abs(dot(q, vec2(-uAxis.y, uAxis.x))) * ca - dot(q, uAxis) * sa;\n"
    "      float t = (r - uShape.y) / 0.17;\n"
    "      float ds = max(face, max(-t, t - 1.0) * 0.17);\n"
    "      float a = clamp(0.5 - ds / uUnit, 0.0, 1.0);\n"
    "      if (a > cover) {\n"
    "        cover = a;\n"
    "        metal = steel(1.0 - 2.0 * t, 2.0 * t * 0.17);\n"
    "      }\n"
    "    }\n"
    "    c = mix(c, metal, cover * uJaws * uVisible);\n"
    "  }\n"
    "\n"
    "  // -- The piece -----------------------------------------------------------\n"
    "  vec3 glass = vec3(0.0035, 0.0040, 0.0050) + light;\n"
    "  c = mix(c, glass, inside * uVisible);\n"
    "  // The cut edge scatters a little light whatever the polarizers do.\n"
    "  float w = max(1.1 * uUnit, 0.0032);\n"
    "  float glint = exp(-d * d / (w * w)) * (0.22 + 0.78 * smoothstep(-0.3, 1.0, dot(n, vec2(-0.42, 0.91))));\n"
    "  c += uVisible * stop * glint * vec3(0.050, 0.060, 0.066);\n"
    "\n"
    "  // Dust on the faces of the piece: it scatters, so the analyser cannot stop it.\n"
    "  vec2 cellAt = (p - uOrigin) / 0.13;\n"
    "  ivec2 cell = ivec2(floor(cellAt));\n"
    "  uint hd = pcg(uint(cell.x + 4096) + pcg(uint(cell.y + 4096) + uint(uSeed)));\n"
    "  if ((hd & 255u) < 56u) {\n"
    "    vec2 at = vec2(float((hd >> 8u) & 1023u), float((hd >> 18u) & 1023u)) / 1023.0 * 0.8 + 0.1;\n"
    "    uint h2 = pcg(hd);\n"
    "    float size = max(uUnit * 0.7, 0.0045 * (0.4 + float(h2 & 255u) / 255.0));\n"
    "    vec2 dv = (cellAt - vec2(cell) - at) * 0.13;\n"
    "    float speck = exp(-dot(dv, dv) / (size * size)) * (0.2 + 0.8 * float((h2 >> 8u) & 255u) / 255.0);\n"
    "    c += uVisible * inside * speck * vec3(0.042, 0.046, 0.054);\n"
    "  }\n"
    "\n"
    "  // -- Shoulder, transfer curve, dither ------------------------------------\n"
    "  c = max(c, 0.0);\n"
    "  c = mix(c, 0.82 + 0.18 * tanh((c - 0.82) / 0.18), step(0.82, c));\n"
    "  c = pow(c, vec3(1.0 / 2.2));\n"
    "  uint hsh = pcg(uint(gl_FragCoord.x) + pcg(uint(gl_FragCoord.y) + pcg(uint(uFrame))));\n"
    "  c += (float(hsh >> 8u) * INV24 - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"specimen", P_STR, 0, "sequence"},
    {"load", P_NUM, 3},
    {"edge", P_NUM, 0.5},
    {"polariscope", P_STR, 0, "plane"},
    {"light", P_STR, 0, "white"},
    {"turn", P_NUM, 2},
    {"dwell", P_NUM, 150},
    {"swell", P_NUM, 1},
    {"wander", P_NUM, 0.6},
    {"exposure", P_NUM, 1},
    {"glow", P_NUM, 0.5},
    {"jaws", P_BOOL, 1},
};

static const RefDef REFS[] = {
    {100018, ""},
    {100018, "specimen=tripod polariscope=circular"},
    {100018, "specimen=disc light=sodium polariscope=circular load=5"},
    {100018, "specimen=half"},
    {100018, "specimen=plate load=4"},
    {100018, "specimen=cross load=0.8 edge=1"},
};

/* ─────────────────────────────── colour ─────────────────────────────────── */

static double lobe(double lambda, double mu, double s1, double s2) {
  double t = (lambda - mu) / (lambda < mu ? s1 : s2);
  return exp(-0.5 * t * t);
}

static void cmf(double l, double out[3]) {
  out[0] = 1.056 * lobe(l, 599.8, 37.9, 31.0) + 0.362 * lobe(l, 442.0, 16.0, 26.7) -
           0.065 * lobe(l, 501.1, 20.4, 26.2);
  out[1] = 0.821 * lobe(l, 568.8, 46.9, 40.5) + 0.286 * lobe(l, 530.9, 16.3, 31.1);
  out[2] = 1.217 * lobe(l, 437.0, 11.8, 36.0) + 0.681 * lobe(l, 459.0, 26.0, 13.8);
}

static double planck(double lambda, double kelvin) {
  double l = lambda * 1e-9;
  return 1e-30 / (l * l * l * l * l * (exp(0.014387769 / (l * kelvin)) - 1));
}

static void xyz_to_rgb(double x, double y, double z, double out[3]) {
  out[0] = 3.2404542 * x - 1.5371385 * y - 0.4985314 * z;
  out[1] = -0.969266 * x + 1.8760108 * y + 0.041556 * z;
  out[2] = 0.0556434 * x - 0.2040259 * y + 1.0572252 * z;
}

static void into_gamut(double rgb[3]) {
  double y = fmax(0, 0.2126729 * rgb[0] + 0.7151522 * rgb[1] + 0.072175 * rgb[2]);
  double low = fmin(rgb[0], fmin(rgb[1], rgb[2]));
  if (low >= 0) return;
  double t = y / (y - low);
  for (int i = 0; i < 3; i++) rgb[i] = fmax(0, y + t * (rgb[i] - y));
}

typedef struct {
  int n;
  double lambda[201], r[201], g[201], b[201];
} Spectrum;

static void spectrum_of(int light, Spectrum *s) {
  double power[201];
  if (light == LIGHT_WHITE) {
    s->n = 201;
    for (int i = 0; i < 201; i++) {
      s->lambda[i] = 380 + 2 * i;
      power[i] = planck(s->lambda[i], LAMP_K);
    }
  } else {
    s->n = 1;
    s->lambda[0] = light == LIGHT_SODIUM ? SODIUM : MERCURY;
    power[0] = 1;
  }
  double sum[3] = {0, 0, 0};
  for (int i = 0; i < s->n; i++) {
    double c[3], rgb[3];
    cmf(s->lambda[i], c);
    xyz_to_rgb(power[i] * c[0], power[i] * c[1], power[i] * c[2], rgb);
    s->r[i] = rgb[0];
    s->g[i] = rgb[1];
    s->b[i] = rgb[2];
    sum[0] += rgb[0];
    sum[1] += rgb[1];
    sum[2] += rgb[2];
  }
  if (light == LIGHT_WHITE) {
    for (int i = 0; i < s->n; i++) {
      s->r[i] /= sum[0];
      s->g[i] /= sum[1];
      s->b[i] /= sum[2];
    }
  } else {
    double line[3] = {s->r[0], s->g[0], s->b[0]};
    into_gamut(line);
    double top = fmax(line[0], fmax(line[1], line[2]));
    s->r[0] = line[0] / top;
    s->g[0] = line[1] / top;
    s->b[0] = line[2] / top;
  }
}

static void interference_colour(const Spectrum *s, double gamma, double blur, double out[3]) {
  double r = 0, g = 0, b = 0;
  for (int i = 0; i < s->n; i++) {
    double l = s->lambda[i];
    double w = 0.5 * (1 - cos((SS_TAU * gamma) / l) * exp((-2 * M_PI * M_PI * blur * blur) / (l * l)));
    r += s->r[i] * w;
    g += s->g[i] * w;
    b += s->b[i] * w;
  }
  out[0] = r;
  out[1] = g;
  out[2] = b;
  into_gamut(out);
}

static float *colour_table(const Spectrum *s) {
  int n = s->n;
  double *cosines = malloc(sizeof(double) * TABLE_COLS * n);
  double damp[201];
  float *out = malloc(sizeof(float) * TABLE_COLS * TABLE_ROWS * 4);
  for (int c = 0; c < TABLE_COLS; c++) {
    double gamma = (GAMMA_MAX * c) / (TABLE_COLS - 1);
    for (int i = 0; i < n; i++) cosines[c * n + i] = cos((SS_TAU * gamma) / s->lambda[i]);
  }
  for (int row = 0; row < TABLE_ROWS; row++) {
    double v = (double)row / (TABLE_ROWS - 1);
    double blur = BLUR_MAX * v * v;
    for (int i = 0; i < n; i++)
      damp[i] = exp((-2 * M_PI * M_PI * blur * blur) / (s->lambda[i] * s->lambda[i]));
    for (int c = 0; c < TABLE_COLS; c++) {
      double rgb[3] = {0, 0, 0};
      const double *cs = cosines + c * n;
      for (int i = 0; i < n; i++) {
        double w = 0.5 * (1 - cs[i] * damp[i]);
        rgb[0] += s->r[i] * w;
        rgb[1] += s->g[i] * w;
        rgb[2] += s->b[i] * w;
      }
      into_gamut(rgb);
      float *o = out + (row * TABLE_COLS + c) * 4;
      o[0] = (float)rgb[0];
      o[1] = (float)rgb[1];
      o[2] = (float)rgb[2];
      o[3] = 1;
    }
  }
  free(cosines);
  return out;
}

/* ─────────────────────────────── the stage ──────────────────────────────── */

typedef struct {
  int specimen, kind, count;
  long act;
  double u, level, visible, polarizer, tension;
  float loads[MAX_LOADS * 4];
  float jaws[MAX_LOADS * 2];
  double origin[2], axis[2], shape[2], window[2];
} Scene;

static double smoother(double a, double b, double x) {
  double t = fmin(1, fmax(0, (x - a) / (b - a)));
  return t * t * t * (t * (t * 6 - 15) + 10);
}

static double envelope(double u, double swell) {
  double rise = smoother(FADE, RISE_END, u);
  double fall = 1 - smoother(FALL_START, 1 - FADE, u);
  double hold = fmin(1, fmax(0, (u - RISE_END) / (FALL_START - RISE_END)));
  double s = sin(3 * M_PI * hold);
  double full = rise * fall * (1 - BREATH * s * s);
  return 1 - swell * (1 - full);
}

static double presence(double u) { return smoother(0, FADE, u) * (1 - smoother(1 - FADE, 1, u)); }

static void round_order(uint32_t seed, long round, int order[NSPEC]) {
  Rng rng;
  rng_init(&rng, ss_hash32((seed ^ 0x51ed270bu) + (uint32_t)(round + 1) * 0x9e3779b1u));
  for (int i = 0; i < NSPEC; i++) order[i] = i;
  for (int i = NSPEC - 1; i > 0; i--) {
    int j = rng_int(&rng, 0, i);
    int tmp = order[i];
    order[i] = order[j];
    order[j] = tmp;
  }
}

static int specimen_of(uint32_t seed, long act, const char *choice) {
  if (strcmp(choice, "sequence") != 0) {
    for (int i = 0; i < NSPEC; i++)
      if (strcmp(choice, SPECIMENS[i]) == 0) return i;
    return SP_DISC;
  }
  long round = (long)floor((double)act / NSPEC);
  int order[NSPEC], before[NSPEC];
  round_order(seed, round, order);
  if (round > 0) {
    round_order(seed, round - 1, before);
    if (order[0] == before[NSPEC - 1]) {
      order[0] = order[1];
      order[1] = before[NSPEC - 1];
    }
  }
  return order[act - round * NSPEC];
}

static double fold(double x, double period) {
  double r = fmod(x, period);
  return r < 0 ? r + period : r;
}

static double polarizer_at(uint32_t seed, double turn, double t) {
  double start = (ss_hash32(seed ^ 0x2f6b1a3du) / 4294967296.0) * M_PI;
  return fold(start + fold(((turn * M_PI) / 180) * t, M_PI), M_PI);
}

static void set_load(Scene *sc, int i, double ax, double ay, double gx, double gy, double jx, double jy) {
  sc->loads[i * 4] = (float)ax;
  sc->loads[i * 4 + 1] = (float)ay;
  sc->loads[i * 4 + 2] = (float)gx;
  sc->loads[i * 4 + 3] = (float)gy;
  sc->jaws[i * 2] = (float)jx;
  sc->jaws[i * 2 + 1] = (float)jy;
}

static void wedge_g(double fx, double fy, double ax, double ay, double alpha, double *gx, double *gy) {
  double bx = -ay, by = ax;
  double fa = (fx * ax + fy * ay) / (2 * alpha + sin(2 * alpha));
  double fb = (fx * bx + fy * by) / (2 * alpha - sin(2 * alpha));
  *gx = fa * ax + fb * bx;
  *gy = fa * ay + fb * by;
}

static void balance_three(double a0, double a1, double a2, double out[3]) {
  double p0 = sin(a2 - a1), p1 = sin(a0 - a2), p2 = sin(a1 - a0);
  double m = fmax(fabs(p0), fmax(fabs(p1), fabs(p2)));
  out[0] = p0 / m;
  out[1] = p1 / m;
  out[2] = p2 / m;
}

static void scene_at(uint32_t seed, const Params *p, double t, Scene *out) {
  double dwell = P_num(p, "dwell");
  double tau = t / dwell + START;
  long act = (long)floor(tau);
  double u = tau - act;
  int specimen = specimen_of(seed, act, P_str(p, "specimen"));
  Rng rng;
  rng_init(&rng, ss_hash32((seed ^ 0x7a3c9e15u) + (uint32_t)(act + 1) * 0x85ebca6bu));
  double s = u * dwell;
  double w = P_num(p, "wander");
  double level = envelope(u, P_num(p, "swell"));
  double full = P_num(p, "load") * LAMBDA0 * level;

  out->specimen = specimen;
  out->act = act;
  out->u = u;
  out->level = level;
  out->visible = presence(u);
  out->polarizer = polarizer_at(seed, P_num(p, "turn"), t);
  memset(out->loads, 0, sizeof out->loads);
  memset(out->jaws, 0, sizeof out->jaws);
  out->tension = 0;

  /* A slow drift of the whole piece, against burn-in. */
  double cx = 0.07 * sin((SS_TAU * s) / 173 + rng_range(&rng, 0, SS_TAU));
  double cy = 0.05 * sin((SS_TAU * s) / 131 + rng_range(&rng, 0, SS_TAU));
  double phi0 = rng_range(&rng, 0, SS_TAU);
  double dir = rng_next(&rng) < 0.5 ? -1 : 1;
  double p1 = rng_range(&rng, 0, SS_TAU);
  double p2 = rng_range(&rng, 0, SS_TAU);
  double p3 = rng_range(&rng, 0, SS_TAU);
  double v1 = rng_next(&rng);
  double v2 = rng_next(&rng);

  if (specimen == SP_DISC || specimen == SP_TRIPOD || specimen == SP_CROSS) {
    double phi = phi0 + dir * ROTATION * w * s;
    double angles[4], forces[4];
    int n;
    if (specimen == SP_DISC) {
      angles[0] = phi;
      angles[1] = phi + M_PI;
      forces[0] = forces[1] = 1;
      n = 2;
    } else if (specimen == SP_TRIPOD) {
      double a1 = phi + SS_TAU / 3 + 0.45 * w * sin((SS_TAU * s) / 71 + p1);
      double a2 = phi + (2 * SS_TAU) / 3 + 0.45 * w * sin((SS_TAU * s) / 97 + p2);
      angles[0] = phi;
      angles[1] = a1;
      angles[2] = a2;
      balance_three(phi, a1, a2, forces);
      n = 3;
    } else {
      double beta = M_PI / 2 + 0.6 * w * sin((SS_TAU * s) / 83 + p1);
      double q = 0.7 + 0.3 * sin((SS_TAU * s) / 61 + p2);
      angles[0] = phi;
      angles[1] = phi + M_PI;
      angles[2] = phi + beta;
      angles[3] = phi + beta + M_PI;
      forces[0] = forces[1] = 1;
      forces[2] = forces[3] = q;
      n = 4;
    }
    /* Two unit forces across a disc of radius 1 give s1 - s2 = 4/pi at its centre. */
    double P = (full * M_PI) / 4;
    out->kind = KIND_DISC;
    out->count = n;
    out->origin[0] = cx;
    out->origin[1] = cy;
    out->axis[0] = 0;
    out->axis[1] = -1;
    out->shape[0] = 1;
    out->shape[1] = 0;
    for (int i = 0; i < n; i++) {
      double ax = cos(angles[i]), ay = sin(angles[i]);
      double g = (P * forces[i]) / M_PI;
      set_load(out, i, cx + ax, cy + ay, -g * ax, -g * ay, ax, ay);
    }
  } else if (specimen == SP_WEDGE || specimen == SP_HALF) {
    double alpha = specimen == SP_HALF ? M_PI / 2 : 0.5 + 0.45 * v1;
    double reach = specimen == SP_HALF ? HALF_REACH : fmin(WEDGE_REACH, HALF_REACH / sin(alpha));
    double tilt = 0.3 * (v2 - 0.5) + 0.1 * w * sin((SS_TAU * s) / 149 + p3);
    double ax = sin(tilt), ay = -cos(tilt);
    double swing = fmin(0.6, 0.8 * alpha) * w * sin((SS_TAU * s) / 67 + p1);
    double fx = cos(swing) * ax + sin(swing) * -ay;
    double fy = cos(swing) * ay + sin(swing) * ax;
    double P = (full * 0.5 * reach * (2 * alpha + sin(2 * alpha))) / 2;
    double gx, gy;
    wedge_g(P * fx, P * fy, ax, ay, alpha, &gx, &gy);
    out->kind = KIND_WEDGE;
    out->count = 1;
    out->origin[0] = cx - 0.5 * reach * ax;
    out->origin[1] = cy - 0.5 * reach * ay;
    out->axis[0] = ax;
    out->axis[1] = ay;
    out->shape[0] = alpha;
    out->shape[1] = reach;
    set_load(out, 0, out->origin[0], out->origin[1], gx, gy, -fx, -fy);
  } else if (specimen == SP_SLAB) {
    double tilt = 0.12 * (v2 - 0.5);
    double ax = sin(tilt), ay = -cos(tilt);
    double bx = -ay, by = ax;
    double ox = cx, oy = 0.62 + cy;
    double P = (full * M_PI * SLAB_DEPTH) / 2;
    double xs[2] = {-0.72 + 0.4 * w * sin((SS_TAU * s) / 89 + p1), 0.78 + 0.4 * w * sin((SS_TAU * s) / 113 + p2)};
    double lean[2] = {0.4 * w * sin((SS_TAU * s) / 59 + p3), 0.4 * w * sin((SS_TAU * s) / 73 + p1 + 1.7)};
    double size[2] = {1, 0.5 + 0.4 * v1};
    out->kind = KIND_WEDGE;
    out->count = 2;
    out->origin[0] = ox;
    out->origin[1] = oy;
    out->axis[0] = ax;
    out->axis[1] = ay;
    out->shape[0] = M_PI / 2;
    out->shape[1] = 1e4;
    for (int i = 0; i < 2; i++) {
      double fx = cos(lean[i]) * ax + sin(lean[i]) * bx;
      double fy = cos(lean[i]) * ay + sin(lean[i]) * by;
      double g = (P * size[i]) / M_PI;
      set_load(out, i, ox + xs[i] * bx, oy + xs[i] * by, g * fx, g * fy, -fx, -fy);
    }
  } else {
    /* The sheet slides a little behind the opening and its pull sways. */
    double psi = phi0 + 0.25 * w * sin((SS_TAU * s) / 127 + p1);
    out->kind = KIND_PLATE;
    out->count = 0;
    out->window[0] = cx;
    out->window[1] = cy;
    out->origin[0] = cx + 0.22 * w * sin((SS_TAU * s) / 211 + p2);
    out->origin[1] = cy + 0.22 * w * sin((SS_TAU * s) / 167 + p3);
    out->axis[0] = cos(psi);
    out->axis[1] = sin(psi);
    out->shape[0] = WINDOW_R;
    out->shape[1] = 0.26 + 0.1 * v1;
    out->tension = full * PLATE_FAR;
  }
}

/* ─────────────────────────────── artwork ────────────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, table;
  float lamp[3];
  Scene scene;
  GLint u_res, u_unit, u_kind, u_count, u_load, u_jaw, u_origin, u_axis, u_shape, u_window, u_tension,
      u_pol, u_plane, u_edge, u_visible, u_level, u_exposure, u_glow, u_jaws, u_frame, u_seed, u_lamp,
      u_table;
} State;

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_unit, "uUnit"); U(u_kind, "uKind"); U(u_count, "uCount");
  U(u_load, "uLoad[0]"); U(u_jaw, "uJaw[0]"); U(u_origin, "uOrigin"); U(u_axis, "uAxis");
  U(u_shape, "uShape"); U(u_window, "uWindow"); U(u_tension, "uTension"); U(u_pol, "uPol");
  U(u_plane, "uPlane"); U(u_edge, "uEdge"); U(u_visible, "uVisible"); U(u_level, "uLevel");
  U(u_exposure, "uExposure"); U(u_glow, "uGlow"); U(u_jaws, "uJaws"); U(u_frame, "uFrame");
  U(u_seed, "uSeed"); U(u_lamp, "uLamp"); U(u_table, "uTable");
#undef U

  int light = LIGHT_WHITE;
  if (P_is(p, "light", "sodium")) light = LIGHT_SODIUM;
  else if (P_is(p, "light", "mercury")) light = LIGHT_MERCURY;
  Spectrum *sp = malloc(sizeof *sp);
  spectrum_of(light, sp);
  float *table = colour_table(sp);
  s->table = ss_texture(TABLE_COLS, TABLE_ROWS, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE,
                        table);
  free(table);
  double lamp[3];
  interference_colour(sp, GAMMA_MAX, BLUR_MAX, lamp);
  for (int i = 0; i < 3; i++) s->lamp[i] = (float)lamp[i];
  free(sp);
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double t = f->time + f->alpha * f->dt;
  Scene *sc = &s->scene;
  scene_at(c->seed, p, t, sc);
  int dust = (int)((c->seed ^ ((uint32_t)(sc->act + 1) * 0x9e3779b1u)) & 0xffffffu);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->table);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1f(s->u_unit, (float)((2 * VIEW_HALF) / (c->w < c->h ? c->w : c->h)));
  glUniform1i(s->u_kind, sc->kind);
  glUniform1i(s->u_count, sc->count);
  glUniform4fv(s->u_load, MAX_LOADS, sc->loads);
  glUniform2fv(s->u_jaw, MAX_LOADS, sc->jaws);
  glUniform2f(s->u_origin, (float)sc->origin[0], (float)sc->origin[1]);
  glUniform2f(s->u_axis, (float)sc->axis[0], (float)sc->axis[1]);
  glUniform2f(s->u_shape, (float)sc->shape[0], (float)sc->shape[1]);
  glUniform2f(s->u_window, (float)sc->window[0], (float)sc->window[1]);
  glUniform1f(s->u_tension, (float)sc->tension);
  glUniform2f(s->u_pol, (float)cos(2 * sc->polarizer), (float)sin(2 * sc->polarizer));
  glUniform1f(s->u_plane, P_is(p, "polariscope", "plane") ? 1.0f : 0.0f);
  glUniform1f(s->u_edge, (float)(EDGE_STRESS * P_num(p, "edge")));
  glUniform1f(s->u_visible, (float)sc->visible);
  glUniform1f(s->u_level, (float)sc->level);
  glUniform1f(s->u_exposure, (float)P_num(p, "exposure"));
  glUniform1f(s->u_glow, (float)P_num(p, "glow"));
  glUniform1f(s->u_jaws, P_bool(p, "jaws") ? 1.0f : 0.0f);
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform1i(s->u_seed, dust);
  glUniform3fv(s->u_lamp, 1, s->lamp);
  glUniform1i(s->u_table, 0);
  ss_fullscreen();
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->table);
}

const ArtDesc ART = {
    .id = "054",
    .slug = "under-strain",
    .title = "Under Strain",
    .title_ko = "눌린 유리",
    .statement =
        "In 1815 David Brewster squeezed a piece of glass between two polarizers and saw it "
        "light up. Glass under stress is no longer the same in every direction: light "
        "polarized along the pull and light polarized across it travel at different speeds, "
        "and leave the glass out of step. Between crossed polarizers that lag is the only "
        "thing that lets light through, and since the lag is a different fraction of a wave "
        "for each colour, each amount of stress has a colour of its own. For a century "
        "engineers cut models of bridges, hooks and gear teeth from glass and resin and read "
        "the stress off them in this way, counting bands. Here are the simplest of those "
        "models, the few whose stress can be written down exactly. The glass is clear and the "
        "field is black. Everything that shines is strain.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* closed function of time and canvas size; nothing to rebuild */
    .destroy = destroy,
};
