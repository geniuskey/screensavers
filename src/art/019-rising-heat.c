/*
 * 019 Rising Heat — port of gallery/src/artworks/019-rising-heat (v1.0.0).
 * Renderer: Rayleigh–Bénard convection on the GPU (RG32F state, multigrid
 * Poisson solve), first field grown on the CPU in double precision exactly as
 * convection.ts does, then shown through one of four optical instruments.
 * The CPU fallback of the original (no float render targets) is not needed:
 * GL 3.3 core always renders to RG32F/R32F.
 */
#include "../core/ss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── constants (convection.ts) ─────────────────── */
#define GRID_NX 1024
#define GRID_NY 256
#define DIFFUSION_NUMBER 0.2
#define COURANT 0.6
#define JACOBI_WEIGHT 0.8
#define PRE_SWEEPS 1
#define POST_SWEEPS 1
#define COARSE_SWEEPS 4
#define FIRST_COARSENING 8
#define SPEED_BLOCK 16
#define DRIFT_SPEED 0.004
#define FIRST_CYCLES 6
#define MAX_LEVELS 12

/* ─────────────────────────────── shaders ─────────────────────────────────── */
#define HEADER                       \
  "#version 300 es\n"                \
  "precision highp float;\n"         \
  "precision highp int;\n"           \
  "precision highp sampler2D;\n"

static const char *SPEED_FRAGMENT = HEADER
    "uniform sampler2D uPsi;\n"
    "out vec4 o;\n"
    "const int NX = 1024;\n"
    "float P(int i, int j) { return texelFetch(uPsi, ivec2(i & (NX - 1), j), 0).r; }\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy) * 16;\n"
    "  float mu = 0.0;\n"
    "  float mv = 0.0;\n"
    "  for (int b = 0; b < 16; b++) {\n"
    "    for (int a = 0; a < 16; a++) {\n"
    "      float p = P(c.x + a, c.y + b);\n"
    "      mu = max(mu, abs(P(c.x + a, c.y + b + 1) - p));\n"
    "      mv = max(mv, abs(P(c.x + a + 1, c.y + b) - p));\n"
    "    }\n"
    "  }\n"
    "  o = vec4(mu, mv, 0.0, 1.0);\n"
    "}";

static const char *CLOCK_FRAGMENT = HEADER
    "uniform sampler2D uSpeed;\n"
    "uniform float uPr;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float mu = 0.0;\n"
    "  float mv = 0.0;\n"
    "  for (int b = 0; b < 16; b++) {\n"
    "    for (int a = 0; a < 64; a++) {\n"
    "      vec2 s = texelFetch(uSpeed, ivec2(a, b), 0).rg;\n"
    "      mu = max(mu, s.x);\n"
    "      mv = max(mv, s.y);\n"
    "    }\n"
    "  }\n"
    "  float h = 0.00390625;\n"
    "  float speed = (mu + mv) / h;\n"
    "  float dt = 1.0 / (max(1.0, uPr) / (0.2 * h * h) + speed / (0.6 * h));\n"
    "  o = vec4(dt, speed, 0.0, 1.0);\n"
    "}";

static const char *STAGE_FRAGMENT = HEADER
    "uniform sampler2D uBase;\n"
    "uniform sampler2D uAt;\n"
    "uniform sampler2D uPsi;\n"
    "uniform sampler2D uClock;\n"
    "uniform float uFraction;\n"
    "uniform float uRa;\n"
    "uniform float uPr;\n"
    "uniform vec4 uTouch;   // x, y (layer heights), radius, rate\n"
    "out vec4 o;\n"
    "const int NX = 1024;\n"
    "const int NY = 256;\n"
    "const float IH = 256.0;\n"
    "const float IH2 = 65536.0;\n"
    "\n"
    "vec2 S(int i, int j) { return texelFetch(uAt, ivec2(i & (NX - 1), clamp(j, 0, NY)), 0).rg; }\n"
    "float P(int i, int j) { return texelFetch(uPsi, ivec2(i & (NX - 1), clamp(j, 0, NY)), 0).r; }\n"
    "// Temperature with the plates reflected into ghost rows.\n"
    "float T(int i, int j) {\n"
    "  if (j < 0) return 2.0 - S(i, -1 - j).g;\n"
    "  if (j >= NY) return -S(i, 2 * NY - 1 - j).g;\n"
    "  return S(i, j).g;\n"
    "}\n"
    "float face(float a, float b, float c, float d, float u) {\n"
    "  return (7.0 * (b + c) - (a + d)) / 12.0 + sign(u) * (d - a - 3.0 * (c - b)) / 12.0;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  ivec2 cell = ivec2(gl_FragCoord.xy);\n"
    "  int i = cell.x;\n"
    "  int j = cell.y;\n"
    "  float dt = texelFetch(uClock, ivec2(0), 0).r * uFraction;\n"
    "  vec2 base = texelFetch(uBase, cell, 0).rg;\n"
    "\n"
    "  vec2 sSW = S(i - 1, j - 1), sS = S(i, j - 1), sSE = S(i + 1, j - 1);\n"
    "  vec2 sW = S(i - 1, j), sC = S(i, j), sE = S(i + 1, j);\n"
    "  vec2 sNW = S(i - 1, j + 1), sN = S(i, j + 1), sNE = S(i + 1, j + 1);\n"
    "  float pSW = P(i - 1, j - 1), pS = P(i, j - 1), pSE = P(i + 1, j - 1);\n"
    "  float pW = P(i - 1, j), pC = P(i, j), pE = P(i + 1, j);\n"
    "  float pNW = P(i - 1, j + 1), pN = P(i, j + 1), pNE = P(i + 1, j + 1);\n"
    "\n"
    "  /* Heat, in cell (i, j). */\n"
    "  float temperature = 0.0;\n"
    "  if (j < NY) {\n"
    "    float tC = sC.g;\n"
    "    float tW = sW.g;\n"
    "    float tE = sE.g;\n"
    "    float tWW = S(i - 2, j).g;\n"
    "    float tEE = S(i + 2, j).g;\n"
    "    float tS = j > 0 ? sS.g : 2.0 - tC;\n"
    "    float tN = j < NY - 1 ? sN.g : -tC;\n"
    "    float tSS = T(i, j - 2);\n"
    "    float tNN = T(i, j + 2);\n"
    "    float uW = (pN - pC) * IH;\n"
    "    float uE = (pNE - pE) * IH;\n"
    "    float vS = -(pE - pC) * IH;\n"
    "    float vN = -(pNE - pN) * IH;\n"
    "    float fW = uW * face(tWW, tW, tC, tE, uW);\n"
    "    float fE = uE * face(tW, tC, tE, tEE, uE);\n"
    "    float fS = j > 0 ? vS * face(tSS, tS, tC, tN, vS) : 0.0;\n"
    "    float fN = j < NY - 1 ? vN * face(tS, tC, tN, tNN, vN) : 0.0;\n"
    "    float rate = -(fE - fW + fN - fS) * IH + (tE + tW + tN + tS - 4.0 * tC) * IH2;\n"
    "    if (uTouch.w > 0.0) {\n"
    "      // A fingertip is a small source of heat.\n"
    "      vec2 d = (vec2(cell) + 0.5) / IH - uTouch.xy;\n"
    "      d.x -= 4.0 * floor(d.x / 4.0 + 0.5);\n"
    "      float w = 1.0 - smoothstep(0.0, uTouch.z * uTouch.z, dot(d, d));\n"
    "      rate += uTouch.w * w * (1.0 - tC);\n"
    "    }\n"
    "    temperature = base.g + dt * rate;\n"
    "    // What is not a finite, sane number must never spread: back to conduction.\n"
    "    if (!(temperature > -0.5 && temperature < 1.5)) temperature = 1.0 - (float(j) + 0.5) / IH;\n"
    "  }\n"
    "\n"
    "  /* Vorticity, at node (i, j). */\n"
    "  float vorticity = 0.0;\n"
    "  if (j > 0 && j < NY) {\n"
    "    float oSW = sSW.r, oS = sS.r, oSE = sSE.r;\n"
    "    float oW = sW.r, oC = sC.r, oE = sE.r;\n"
    "    float oNW = sNW.r, oN = sN.r, oNE = sNE.r;\n"
    "    // Thom's formula on the plates.\n"
    "    if (j == 1) {\n"
    "      oSW = -2.0 * IH2 * pW;\n"
    "      oS = -2.0 * IH2 * pC;\n"
    "      oSE = -2.0 * IH2 * pE;\n"
    "    }\n"
    "    if (j == NY - 1) {\n"
    "      oNW = -2.0 * IH2 * pW;\n"
    "      oN = -2.0 * IH2 * pC;\n"
    "      oNE = -2.0 * IH2 * pE;\n"
    "    }\n"
    "    float jacobian = (pE - pW) * (oN - oS) - (pN - pS) * (oE - oW)\n"
    "      + (pE * (oNE - oSE) - pW * (oNW - oSW) - pN * (oNE - oNW) + pS * (oSE - oSW))\n"
    "      + (oN * (pNE - pNW) - oS * (pSE - pSW) - oE * (pNE - pSE) + oW * (pNW - pSW));\n"
    "    float tx = sC.g + sS.g - (sW.g + sSW.g);\n"
    "    float rate = (IH2 / 12.0) * jacobian + uPr * IH2 * (oE + oW + oN + oS - 4.0 * oC)\n"
    "      + uRa * uPr * 0.5 * IH * tx;\n"
    "    vorticity = base.r + dt * rate;\n"
    "    if (!(abs(vorticity) < 1.0e12)) vorticity = 0.0;\n"
    "  }\n"
    "  o = vec4(vorticity, temperature, 0.0, 1.0);\n"
    "}";

static const char *JACOBI_FRAGMENT = HEADER
    "uniform sampler2D uPsi;\n"
    "uniform sampler2D uRhs;\n"
    "uniform ivec2 uSize;     // nodes across, cells up\n"
    "uniform float uH2;\n"
    "uniform float uWeight;\n"
    "uniform int uZero;       // 1: psi is to be read as zero (first sweep on a coarse grid)\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  if (c.y == 0 || c.y >= uSize.y) { o = vec4(0.0); return; }\n"
    "  float rhs = texelFetch(uRhs, c, 0).r;\n"
    "  if (uZero == 1) { o = vec4(0.25 * uWeight * uH2 * rhs, 0.0, 0.0, 1.0); return; }\n"
    "  int m = uSize.x - 1;\n"
    "  float sum = texelFetch(uPsi, ivec2((c.x + 1) & m, c.y), 0).r + texelFetch(uPsi, ivec2((c.x - 1) & m, c.y), 0).r\n"
    "    + texelFetch(uPsi, ivec2(c.x, c.y + 1), 0).r + texelFetch(uPsi, ivec2(c.x, c.y - 1), 0).r;\n"
    "  o = vec4((1.0 - uWeight) * texelFetch(uPsi, c, 0).r + 0.25 * uWeight * (sum + uH2 * rhs), 0.0, 0.0, 1.0);\n"
    "}";

static const char *RESTRICT_FRAGMENT = HEADER
    "uniform sampler2D uPsi;\n"
    "uniform sampler2D uRhs;\n"
    "uniform ivec2 uSize;     // of the fine grid\n"
    "uniform float uIh2;      // of the fine grid\n"
    "out vec4 o;\n"
    "float P(int i, int j) { return texelFetch(uPsi, ivec2(i & (uSize.x - 1), j), 0).r; }\n"
    "float residual(int i, int j) {\n"
    "  return texelFetch(uRhs, ivec2(i & (uSize.x - 1), j), 0).r\n"
    "    + (P(i + 1, j) + P(i - 1, j) + P(i, j + 1) + P(i, j - 1) - 4.0 * P(i, j)) * uIh2;\n"
    "}\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  if (c.y == 0 || 2 * c.y >= uSize.y) { o = vec4(0.0); return; }\n"
    "  int i = 2 * c.x;\n"
    "  int j = 2 * c.y;\n"
    "  float r = 4.0 * residual(i, j)\n"
    "    + 2.0 * (residual(i + 1, j) + residual(i - 1, j) + residual(i, j + 1) + residual(i, j - 1))\n"
    "    + (residual(i + 1, j + 1) + residual(i - 1, j + 1) + residual(i + 1, j - 1) + residual(i - 1, j - 1));\n"
    "  o = vec4(r / 16.0, 0.0, 0.0, 1.0);\n"
    "}";

static const char *PROLONG_FRAGMENT = HEADER
    "uniform sampler2D uPsi;\n"
    "uniform sampler2D uCoarse;\n"
    "uniform ivec2 uSize;     // of the fine grid\n"
    "out vec4 o;\n"
    "float C(int i, int j) { return texelFetch(uCoarse, ivec2(i & (uSize.x / 2 - 1), j), 0).r; }\n"
    "void main() {\n"
    "  ivec2 c = ivec2(gl_FragCoord.xy);\n"
    "  if (c.y == 0 || c.y >= uSize.y) { o = vec4(0.0); return; }\n"
    "  int I = c.x >> 1;\n"
    "  int J = c.y >> 1;\n"
    "  float e;\n"
    "  if ((c.y & 1) == 0) {\n"
    "    e = (c.x & 1) == 0 ? C(I, J) : 0.5 * (C(I, J) + C(I + 1, J));\n"
    "  } else if ((c.x & 1) == 0) {\n"
    "    e = 0.5 * (C(I, J) + C(I, J + 1));\n"
    "  } else {\n"
    "    e = 0.25 * (C(I, J) + C(I + 1, J) + C(I, J + 1) + C(I + 1, J + 1));\n"
    "  }\n"
    "  o = vec4(texelFetch(uPsi, c, 0).r + e, 0.0, 0.0, 1.0);\n"
    "}";

static const char *PRESENT_FRAGMENT = HEADER
    "uniform sampler2D uState;\n"
    "uniform sampler2D uLut;\n"
    "uniform ivec2 uGrid;        // cells across, cells up\n"
    "uniform vec2 uCentre;       // of the view, in layer heights\n"
    "uniform vec2 uSpan;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uGain;\n"
    "uniform float uTint;\n"
    "uniform float uExposure;\n"
    "uniform float uFringes;\n"
    "uniform float uFrame;\n"
    "uniform float uNorm;\n"
    "uniform float uPixel;\n"
    "uniform int uMode;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "float cell(int i, int j) {\n"
    "  int m = uGrid.x;\n"
    "  i = ((i % m) + m) % m;\n"
    "  if (j < 0) return 2.0 - texelFetch(uState, ivec2(i, -1 - j), 0).g;\n"
    "  if (j >= uGrid.y) return -texelFetch(uState, ivec2(i, 2 * uGrid.y - 1 - j), 0).g;\n"
    "  return texelFetch(uState, ivec2(i, j), 0).g;\n"
    "}\n"
    "\n"
    "// Temperature through a cubic B-spline over the cell centres, with its\n"
    "// gradient and second derivatives (xx, yy, xy) per layer height.\n"
    "float field(vec2 p, out vec2 grad, out vec3 hess) {\n"
    "  float n = float(uGrid.y);\n"
    "  vec2 q = p * n - 0.5;\n"
    "  vec2 i0 = floor(q);\n"
    "  vec2 f = q - i0;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  vec2 d[4];\n"
    "  vec2 s[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  w[2] = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  d[0] = -0.5 * (1.0 - f) * (1.0 - f);\n"
    "  d[1] = 1.5 * f2 - 2.0 * f;\n"
    "  d[2] = 0.5 + f - 1.5 * f2;\n"
    "  d[3] = 0.5 * f2;\n"
    "  s[0] = 1.0 - f;\n"
    "  s[1] = 3.0 * f - 2.0;\n"
    "  s[2] = 1.0 - 3.0 * f;\n"
    "  s[3] = f;\n"
    "  float value = 0.0;\n"
    "  grad = vec2(0.0);\n"
    "  hess = vec3(0.0);\n"
    "  ivec2 base = ivec2(i0);\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      float t = cell(base.x + a - 1, base.y + b - 1);\n"
    "      value += w[a].x * w[b].y * t;\n"
    "      grad += vec2(d[a].x * w[b].y, w[a].x * d[b].y) * t;\n"
    "      hess += vec3(s[a].x * w[b].y, w[a].x * s[b].y, d[a].x * d[b].y) * t;\n"
    "    }\n"
    "  }\n"
    "  grad *= n;\n"
    "  hess *= n * n;\n"
    "  return value;\n"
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
    "  vec2 g;\n"
    "  vec3 h;\n"
    "  float t = field(p, g, h);\n"
    "  float steep = length(g) * uNorm;\n"
    "\n"
    "  // How much light the instrument lets through, 0 ... 1.\n"
    "  float amount;\n"
    "  if (uMode == 0) {\n"
    "    // Dark field: only light that has been bent passes the stop.\n"
    "    amount = 1.0 - exp(-uGain * steep);\n"
    "  } else if (uMode == 1) {\n"
    "    // Knife edge: light bent one way is cut, the other way passed.\n"
    "    amount = 0.5 + 0.5 * tanh(2.4 * uGain * g.x * uNorm);\n"
    "    amount = 0.12 + 0.88 * amount * amount;\n"
    "  } else if (uMode == 2) {\n"
    "    // Shadowgraph: bent rays crowd together or spread apart on a screen.\n"
    "    float a = 0.03 * uGain * uNorm * uNorm;\n"
    "    float det = (1.0 - a * h.x) * (1.0 - a * h.y) - a * a * h.z * h.z;\n"
    "    float intensity = 1.0 / sqrt(det * det + 0.02);\n"
    "    amount = 1.0 - exp(-0.3 * intensity * intensity);\n"
    "  } else {\n"
    "    // Interferogram: one fringe for every 1/N of the temperature difference.\n"
    "    float cycles = uFringes * length(g) * uPixel;      // fringes per pixel\n"
    "    float contrast = clamp(1.5 - 2.5 * cycles, 0.0, 1.0);\n"
    "    amount = 0.5 + 0.5 * contrast * cos(6.2831853 * uFringes * t);\n"
    "  }\n"
    "\n"
    "  // Warm fluid passes warm light. The interior is nearly isothermal, so the\n"
    "  // scale is stretched around the mean.\n"
    "  float warmth = 0.5 + 0.5 * tanh(3.2 * (t - 0.5));\n"
    "  float tone = mix(0.55, warmth, uTint);\n"
    "  vec3 c;\n"
    "  if (uDark > 0.5) {\n"
    "    vec3 light = ramp(mix(tone, 1.0, 0.55 * amount * amount));\n"
    "    c = uBackground + light * pow(amount, 1.3) * uExposure;\n"
    "  } else {\n"
    "    vec3 ink = ramp(mix(mix(0.25, 0.8, tone), 1.0, 0.5 * amount));\n"
    "    c = mix(uBackground, ink, clamp(amount * uExposure, 0.0, 1.0));\n"
    "  }\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.2, 1.0, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.06, 0.28, uDark) * vignette;\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}";

/* ─────────────────────────────── params ──────────────────────────────────── */
static const ParamDef PARAMS[] = {
    {"rayleigh", P_NUM, 8},   {"prandtl", P_NUM, 4},
    {"speed", P_NUM, 2},      {"reading", P_STR, 0, "schlieren"},
    {"gain", P_NUM, 1},       {"tint", P_NUM, 1},
    {"fringes", P_NUM, 12},   {"palette", P_STR, 0, "ember"},
    {"drift", P_NUM, 1},      {"exposure", P_NUM, 1},
};

static const RefDef REFS[] = {
    {190016, ""},
    {271828, "palette=ink"},
    {314159, "reading=knife palette=silver"},
    {161803, "reading=shadow palette=glacier gain=1.5"},
    {141421, "reading=fringes rayleigh=7"},
    {173205, "rayleigh=6.5 prandtl=10 palette=gilt speed=4"},
};

/* ─────────────────────── CPU reference solver (convection.ts) ────────────── */
typedef struct {
  int nx, ny;
  double h;
  double *psi, *rhs, *tmp;
} Level;

typedef struct {
  int nx, ny;
  double h, gamma;
  double *T, *omega, *psi;
  double time, dt, speed;
  int cycles;
  double *T1, *omega1, *dT, *dOmega, *fx, *fy, *padded;
  int *west, *east;
  Level levels[MAX_LEVELS];
  int nlevels;
} Convection;

static double *dalloc(size_t n) { return calloc(n, sizeof(double)); }

static void conv_conduction(Convection *c) {
  for (int j = 0; j < c->ny; j++) {
    double t = 1 - (j + 0.5) * c->h;
    for (int i = 0; i < c->nx; i++) c->T[j * c->nx + i] = t;
  }
  memset(c->omega, 0, sizeof(double) * c->nx * (c->ny + 1));
  memset(c->psi, 0, sizeof(double) * c->nx * (c->ny + 1));
  c->time = 0;
  c->dt = 0;
  c->speed = 0;
}

static void conv_init(Convection *c, int nx, int ny) {
  memset(c, 0, sizeof *c);
  c->nx = nx;
  c->ny = ny;
  c->h = 1.0 / ny;
  c->gamma = (double)nx / ny;
  c->cycles = 1;
  size_t cells = (size_t)nx * ny, nodes = (size_t)nx * (ny + 1);
  c->T = dalloc(cells);
  c->omega = dalloc(nodes);
  c->psi = dalloc(nodes);
  c->T1 = dalloc(cells);
  c->omega1 = dalloc(nodes);
  c->dT = dalloc(cells);
  c->dOmega = dalloc(nodes);
  c->fx = dalloc(cells);
  c->fy = dalloc(nodes);
  c->padded = dalloc((size_t)nx * (ny + 4));
  c->west = calloc(nx, sizeof(int));
  c->east = calloc(nx, sizeof(int));
  for (int i = 0; i < nx; i++) {
    c->west[i] = (i + nx - 1) % nx;
    c->east[i] = (i + 1) % nx;
  }
  int lx = nx, ly = ny;
  for (;;) {
    size_t n = (size_t)lx * (ly + 1);
    Level *L = &c->levels[c->nlevels++];
    L->nx = lx;
    L->ny = ly;
    L->h = 1.0 / ly;
    L->psi = dalloc(n);
    L->rhs = dalloc(n);
    L->tmp = dalloc(n);
    if (ly <= 2 || ly % 2 != 0 || lx % 2 != 0 || lx <= 4 || c->nlevels == MAX_LEVELS) break;
    lx /= 2;
    ly /= 2;
  }
  conv_conduction(c);
}

static void conv_free(Convection *c) {
  free(c->T); free(c->omega); free(c->psi); free(c->T1); free(c->omega1);
  free(c->dT); free(c->dOmega); free(c->fx); free(c->fy); free(c->padded);
  free(c->west); free(c->east);
  for (int l = 0; l < c->nlevels; l++) {
    free(c->levels[l].psi); free(c->levels[l].rhs); free(c->levels[l].tmp);
  }
}

static double conv_max_speed(Convection *c, const double *psi) {
  int nx = c->nx, ny = c->ny;
  double mu = 0, mv = 0;
  for (int j = 0; j < ny; j++) {
    int row = j * nx;
    for (int i = 0; i < nx; i++) {
      int k = row + i;
      double a = fabs(psi[k + nx] - psi[k]);
      double b = fabs(psi[row + c->east[i]] - psi[k]);
      if (a > mu) mu = a;
      if (b > mv) mv = b;
    }
  }
  return (mu + mv) / c->h;
}

static void conv_wall_vorticity(Convection *c, double *omega, const double *psi) {
  int nx = c->nx, ny = c->ny;
  double s = -2 / (c->h * c->h);
  int top = ny * nx;
  for (int i = 0; i < nx; i++) {
    omega[i] = s * psi[nx + i];
    omega[top + i] = s * psi[top - nx + i];
  }
}

static double *conv_pad(Convection *c, const double *T) {
  int nx = c->nx, ny = c->ny;
  double *padded = c->padded;
  memcpy(padded + 2 * nx, T, sizeof(double) * nx * ny);
  int top = (ny + 2) * nx;
  for (int i = 0; i < nx; i++) {
    padded[nx + i] = 2 - T[i];
    padded[i] = 2 - T[nx + i];
    padded[top + i] = -T[(ny - 1) * nx + i];
    padded[top + nx + i] = -T[(ny - 2) * nx + i];
  }
  return padded;
}

static double sgn(double x) { return x > 0 ? 1 : x < 0 ? -1 : 0; }

static double face_value(double a, double b, double c, double d, double u) {
  return (7 * (b + c) - (a + d)) / 12 + (sgn(u) * (d - a - 3 * (c - b))) / 12;
}

static double stable_step(double h, double prandtl, double speed) {
  return 1 / ((prandtl > 1 ? prandtl : 1) / (DIFFUSION_NUMBER * h * h) + speed / (COURANT * h));
}

static void conv_tendencies(Convection *c, const double *T, const double *omega, const double *psi,
                            double rayleigh, double prandtl, double *dT, double *dOmega) {
  int nx = c->nx, ny = c->ny;
  const int *west = c->west, *east = c->east;
  double *fx = c->fx, *fy = c->fy;
  double ih = 1 / c->h;
  double ih2 = ih * ih;
  const double *P = conv_pad(c, T);

  for (int j = 0; j < ny; j++) {
    int row = j * nx, prow = (j + 2) * nx;
    for (int i = 0; i < nx; i++) {
      int w = west[i];
      double u = (psi[row + nx + i] - psi[row + i]) * ih;
      fx[row + i] = u * face_value(P[prow + west[w]], P[prow + w], P[prow + i], P[prow + east[i]], u);
    }
  }
  for (int i = 0; i < nx; i++) {
    fy[i] = 0;
    fy[ny * nx + i] = 0;
  }
  for (int j = 1; j < ny; j++) {
    int row = j * nx, prow = (j + 2) * nx;
    for (int i = 0; i < nx; i++) {
      double v = -(psi[row + east[i]] - psi[row + i]) * ih;
      fy[row + i] =
          v * face_value(P[prow - 2 * nx + i], P[prow - nx + i], P[prow + i], P[prow + nx + i], v);
    }
  }
  for (int j = 0; j < ny; j++) {
    int row = j * nx, prow = (j + 2) * nx;
    for (int i = 0; i < nx; i++) {
      int k = prow + i;
      double cc = P[k];
      int e = east[i];
      dT[row + i] = -(fx[row + e] - fx[row + i] + fy[row + nx + i] - fy[row + i]) * ih +
                    (P[prow + e] + P[prow + west[i]] + P[k + nx] + P[k - nx] - 4 * cc) * ih2;
    }
  }

  double buoyancy = rayleigh * prandtl * 0.5 * ih;
  double jac = ih2 / 12;
  for (int i = 0; i < nx; i++) {
    dOmega[i] = 0;
    dOmega[ny * nx + i] = 0;
  }
  for (int j = 1; j < ny; j++) {
    int row = j * nx;
    for (int i = 0; i < nx; i++) {
      int w = west[i], e = east[i], cc = row + i;
      double pE = psi[row + e], pW = psi[row + w], pN = psi[cc + nx], pS = psi[cc - nx];
      double pNE = psi[row + nx + e], pNW = psi[row + nx + w];
      double pSE = psi[row - nx + e], pSW = psi[row - nx + w];
      double oE = omega[row + e], oW = omega[row + w], oN = omega[cc + nx], oS = omega[cc - nx];
      double oNE = omega[row + nx + e], oNW = omega[row + nx + w];
      double oSE = omega[row - nx + e], oSW = omega[row - nx + w];
      double jacobian = (pE - pW) * (oN - oS) - (pN - pS) * (oE - oW) +
                        (pE * (oNE - oSE) - pW * (oNW - oSW) - pN * (oNE - oNW) + pS * (oSE - oSW)) +
                        (oN * (pNE - pNW) - oS * (pSE - pSW) - oE * (pNE - pSE) + oW * (pNW - pSW));
      double tx = T[row + i] + T[row - nx + i] - (T[row + w] + T[row - nx + w]);
      dOmega[cc] = jac * jacobian + prandtl * ih2 * (oE + oW + oN + oS - 4 * omega[cc]) + buoyancy * tx;
    }
  }
}

static void level_smooth(Level *L, int sweeps, double weight) {
  int nx = L->nx, ny = L->ny;
  double q = 0.25 * weight, keep = 1 - weight, h2 = L->h * L->h;
  for (int s = 0; s < sweeps; s++) {
    double *psi = L->psi, *rhs = L->rhs, *tmp = L->tmp;
    for (int j = 1; j < ny; j++) {
      int row = j * nx;
      int w = row + nx - 1;
      for (int i = 0; i < nx; i++) {
        int c = row + i;
        int e = i + 1 < nx ? c + 1 : row;
        tmp[c] = keep * psi[c] + q * (psi[e] + psi[w] + psi[c + nx] + psi[c - nx] + h2 * rhs[c]);
        w = c;
      }
    }
    L->psi = tmp;
    L->tmp = psi;
  }
}

static void conv_vcycle(Convection *cv, int index) {
  Level *fine = &cv->levels[index];
  if (index == cv->nlevels - 1) {
    level_smooth(fine, COARSE_SWEEPS, fine->ny == 2 ? 1 : JACOBI_WEIGHT);
    return;
  }
  level_smooth(fine, PRE_SWEEPS, JACOBI_WEIGHT);

  int nx = fine->nx, ny = fine->ny;
  double *psi = fine->psi, *rhs = fine->rhs, *tmp = fine->tmp;
  double ih2 = 1 / (fine->h * fine->h);
  for (int i = 0; i < nx; i++) {
    tmp[i] = 0;
    tmp[ny * nx + i] = 0;
  }
  for (int j = 1; j < ny; j++) {
    int row = j * nx;
    int w = row + nx - 1;
    for (int i = 0; i < nx; i++) {
      int c = row + i;
      int e = i + 1 < nx ? c + 1 : row;
      tmp[c] = rhs[c] + (psi[e] + psi[w] + psi[c + nx] + psi[c - nx] - 4 * psi[c]) * ih2;
      w = c;
    }
  }
  Level *coarse = &cv->levels[index + 1];
  int cx = coarse->nx, cy = coarse->ny;
  memset(coarse->psi, 0, sizeof(double) * cx * (cy + 1));
  for (int J = 1; J < cy; J++) {
    int row = 2 * J * nx;
    for (int I = 0; I < cx; I++) {
      int i = 2 * I;
      int e = i + 1;
      int w = i == 0 ? nx - 1 : i - 1;
      coarse->rhs[J * cx + I] =
          (4 * tmp[row + i] + 2 * (tmp[row + e] + tmp[row + w] + tmp[row + nx + i] + tmp[row - nx + i]) +
           (tmp[row + nx + e] + tmp[row + nx + w] + tmp[row - nx + e] + tmp[row - nx + w])) /
          16;
    }
  }
  conv_vcycle(cv, index + 1);

  const double *corr = coarse->psi;
  double *out = fine->psi;
  for (int j = 1; j < ny; j++) {
    int J = j >> 1, oddJ = j & 1;
    for (int i = 0; i < nx; i++) {
      int I = i >> 1;
      int I1 = I + 1 < cx ? I + 1 : 0;
      double e;
      if (oddJ == 0) {
        e = (i & 1) == 0 ? corr[J * cx + I] : 0.5 * (corr[J * cx + I] + corr[J * cx + I1]);
      } else if ((i & 1) == 0) {
        e = 0.5 * (corr[J * cx + I] + corr[(J + 1) * cx + I]);
      } else {
        e = 0.25 * (corr[J * cx + I] + corr[J * cx + I1] + corr[(J + 1) * cx + I] + corr[(J + 1) * cx + I1]);
      }
      out[j * nx + i] += e;
    }
  }
  level_smooth(fine, POST_SWEEPS, JACOBI_WEIGHT);
}

static void conv_solve(Convection *c, double *psi, const double *omega, int cycles) {
  Level *top = &c->levels[0];
  size_t n = sizeof(double) * c->nx * (c->ny + 1);
  memcpy(top->psi, psi, n);
  memcpy(top->rhs, omega, n);
  for (int k = 0; k < cycles; k++) conv_vcycle(c, 0);
  memcpy(psi, top->psi, n);
}

static double conv_step(Convection *c, double rayleigh, double prandtl) {
  int cells = c->nx * c->ny, nodes = c->nx * (c->ny + 1);
  c->speed = conv_max_speed(c, c->psi);
  double dt = stable_step(c->h, prandtl, c->speed);

  conv_wall_vorticity(c, c->omega, c->psi);
  conv_tendencies(c, c->T, c->omega, c->psi, rayleigh, prandtl, c->dT, c->dOmega);
  double half = 0.5 * dt;
  for (int k = 0; k < cells; k++) c->T1[k] = c->T[k] + half * c->dT[k];
  for (int k = 0; k < nodes; k++) c->omega1[k] = c->omega[k] + half * c->dOmega[k];
  conv_solve(c, c->psi, c->omega1, c->cycles);

  conv_wall_vorticity(c, c->omega1, c->psi);
  conv_tendencies(c, c->T1, c->omega1, c->psi, rayleigh, prandtl, c->dT, c->dOmega);
  for (int k = 0; k < cells; k++) c->T[k] += dt * c->dT[k];
  for (int k = 0; k < nodes; k++) c->omega[k] += dt * c->dOmega[k];
  conv_solve(c, c->psi, c->omega, c->cycles);
  conv_wall_vorticity(c, c->omega, c->psi);

  c->dt = dt;
  c->time += dt;
  return dt;
}

static void conv_run(Convection *c, double rayleigh, double prandtl, double free_falls) {
  double until = c->time + free_falls / sqrt(rayleigh * prandtl);
  for (int n = 0; n < 20000 && c->time < until; n++) conv_step(c, rayleigh, prandtl);
}

typedef struct { double x, width, height; int plate; } Bump;

static void lay_films(Convection *c, Rng *random) {
  int nx = c->nx, ny = c->ny;
  double h = c->h, gamma = c->gamma;
  conv_conduction(c);
  Bump bumps[64];
  int nb = 0;
  for (int plate = 0; plate < 2; plate++) {
    int count = (int)floor(gamma * 1.75 + 0.5);
    if (count < 3) count = 3;
    for (int n = 0; n < count && nb < 64; n++) {
      Bump *b = &bumps[nb++];
      b->x = ((n + 0.15 + 0.7 * rng_next(random)) / count) * gamma;
      b->width = 0.1 + 0.14 * rng_next(random);
      b->height = 0.5 + 0.7 * rng_next(random);
      b->plate = plate;
    }
  }
  double film = 0.11;
  for (int i = 0; i < nx; i++) {
    double x = (i + 0.5) * h;
    double lower = film, upper = film;
    for (int k = 0; k < nb; k++) {
      const Bump *b = &bumps[k];
      double d = fabs(x - b->x);
      if (d > 0.5 * gamma) d = gamma - d;
      double r = d / b->width;
      if (r >= 1) continue;
      double lift = film * b->height * (1 - r * r) * (1 - r * r);
      if (b->plate == 0) lower += lift;
      else upper += lift;
    }
    for (int j = 0; j < ny; j++) {
      double y = (j + 0.5) * h;
      double a = 1 - y / lower; if (a < 0) a = 0;
      double bb = 1 - (1 - y) / upper; if (bb < 0) bb = 0;
      c->T[j * nx + i] = 0.5 + 0.5 * a * a * a - 0.5 * bb * bb * bb;
    }
  }
}

typedef struct { int nx, ny; double *T, *omega, *psi; } Refined;

static void bspline_weights(double f, double w[4]) {
  double f2 = f * f, f3 = f2 * f;
  w[0] = (1 - 3 * f + 3 * f2 - f3) / 6;
  w[1] = (4 - 6 * f2 + 3 * f3) / 6;
  w[2] = (1 + 3 * f + 3 * f2 - 3 * f3) / 6;
  w[3] = f3 / 6;
}

static double refine_t(const Convection *c, int i, int j) {
  int cx = c->nx, cy = c->ny;
  int w = ((i % cx) + cx) % cx;
  if (j < 0) return 2 - c->T[(-1 - j) * cx + w];
  if (j >= cy) return -c->T[(2 * cy - 1 - j) * cx + w];
  return c->T[j * cx + w];
}

static Refined refine(Convection *coarse, int factor) {
  int cx = coarse->nx, cy = coarse->ny;
  int nx = cx * factor, ny = cy * factor;
  Refined r = {nx, ny, dalloc((size_t)nx * ny), dalloc((size_t)nx * (ny + 1)), dalloc((size_t)nx * (ny + 1))};
  double wx[4], wy[4];
  for (int j = 0; j < ny; j++) {
    double v = (j + 0.5) / factor - 0.5;
    int j0 = (int)floor(v);
    bspline_weights(v - j0, wy);
    for (int i = 0; i < nx; i++) {
      double u = (i + 0.5) / factor - 0.5;
      int i0 = (int)floor(u);
      bspline_weights(u - i0, wx);
      double sum = 0;
      for (int b = 0; b < 4; b++) {
        double line = 0;
        for (int a = 0; a < 4; a++) line += wx[a] * refine_t(coarse, i0 + a - 1, j0 + b - 1);
        sum += wy[b] * line;
      }
      r.T[j * nx + i] = sum;
    }
  }
  conv_wall_vorticity(coarse, coarse->omega, coarse->psi);
  for (int j = 0; j <= ny; j++) {
    double v = (double)j / factor;
    int j0 = (int)floor(v);
    if (j0 > cy - 1) j0 = cy - 1;
    double fy = v - j0;
    for (int i = 0; i < nx; i++) {
      double u = (double)i / factor;
      int i0 = (int)floor(u);
      double fx = u - i0;
      int a = j0 * cx + (((i0 % cx) + cx) % cx);
      int b = j0 * cx + ((((i0 + 1) % cx) + cx) % cx);
      int k = j * nx + i;
      r.omega[k] = (1 - fy) * ((1 - fx) * coarse->omega[a] + fx * coarse->omega[b]) +
                   fy * ((1 - fx) * coarse->omega[a + cx] + fx * coarse->omega[b + cx]);
      r.psi[k] = (1 - fy) * ((1 - fx) * coarse->psi[a] + fx * coarse->psi[b]) +
                 fy * ((1 - fx) * coarse->psi[a + cx] + fx * coarse->psi[b + cx]);
    }
  }
  return r;
}

static void refined_free(Refined *r) { free(r->T); free(r->omega); free(r->psi); }

/* growFirstField: writes the second-round state into `second` (caller frees). */
static void grow_first_field(Convection *second, int nx, int ny, double rayleigh, double prandtl,
                             Rng *random) {
  Convection first;
  conv_init(&first, nx / 2, ny / 2);
  lay_films(&first, random);
  conv_run(&first, rayleigh < 1e6 ? rayleigh : 1e6, prandtl, 30);
  conv_init(second, nx, ny);
  Refined fine = refine(&first, 2);
  size_t nodes = sizeof(double) * nx * (ny + 1);
  memcpy(second->T, fine.T, sizeof(double) * nx * ny);
  memcpy(second->omega, fine.omega, nodes);
  memcpy(second->psi, fine.psi, nodes);
  refined_free(&fine);
  conv_free(&first);
  conv_solve(second, second->psi, second->omega, 4);
  conv_run(second, rayleigh < 1e7 ? rayleigh : 1e7, prandtl, 8);
}

/* ───────────────────────────────── GPU side ──────────────────────────────── */
typedef struct {
  int nx, ny;
  GLuint psi[2], psi_fbo[2];
  int cur;
  GLuint rhs, rhs_fbo; /* 0 on level 0 */
} GpuLevel;

typedef struct {
  const ArtCtx *ctx;
  GLuint p_speed, p_clock, p_stage, p_jacobi, p_restrict, p_prolong, p_present;
  GLuint state[3], state_fbo[3];
  int base;
  GpuLevel levels[MAX_LEVELS];
  int nlevels;
  GLuint speed_tex, speed_fbo, clock_tex, clock_fbo, lut;
  double drift_origin, drift_sign, rayleigh;
  float background[3];
  int dark, mode;
} State;

static double rayleigh_of(const Params *p) {
  /* Number(Math.pow(10, r).toPrecision(4)) */
  char buf[64];
  snprintf(buf, sizeof buf, "%.3e", pow(10, P_num(p, "rayleigh")));
  return strtod(buf, NULL);
}

static double sensitivity(double rayleigh) { return 0.16 * pow(1e7 / rayleigh, 0.22); }

static void target(int w, int h, GLint ifmt, GLenum fmt, GLuint *tex, GLuint *fbo) {
  *tex = ss_texture(w, h, ifmt, fmt, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
  *fbo = ss_fbo(*tex);
}

static void bind(int unit, GLuint tex) {
  glActiveTexture(GL_TEXTURE0 + unit);
  glBindTexture(GL_TEXTURE_2D, tex);
}

static GLint U(GLuint prog, const char *name) { return glGetUniformLocation(prog, name); }

static void smooth(State *s, GpuLevel *L, GLuint rhs, int sweeps, double weight, int from_zero) {
  GLuint pr = s->p_jacobi;
  glUseProgram(pr);
  glViewport(0, 0, L->nx, L->ny + 1);
  glUniform1i(U(pr, "uPsi"), 0);
  glUniform1i(U(pr, "uRhs"), 1);
  glUniform2i(U(pr, "uSize"), L->nx, L->ny);
  glUniform1f(U(pr, "uH2"), (float)(1.0 / ((double)L->ny * L->ny)));
  glUniform1f(U(pr, "uWeight"), (float)weight);
  bind(1, rhs);
  for (int k = 0; k < sweeps; k++) {
    glUniform1i(U(pr, "uZero"), from_zero && k == 0 ? 1 : 0);
    glBindFramebuffer(GL_FRAMEBUFFER, L->psi_fbo[1 - L->cur]);
    bind(0, L->psi[L->cur]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    L->cur = 1 - L->cur;
  }
}

static void vcycle(State *s, GLuint omega) {
  int last = s->nlevels - 1;
  for (int l = 0; l < last; l++) {
    GpuLevel *fine = &s->levels[l], *coarse = &s->levels[l + 1];
    GLuint rhs = fine->rhs ? fine->rhs : omega;
    smooth(s, fine, rhs, PRE_SWEEPS, JACOBI_WEIGHT, l > 0);
    GLuint pr = s->p_restrict;
    glUseProgram(pr);
    glViewport(0, 0, coarse->nx, coarse->ny + 1);
    glUniform1i(U(pr, "uPsi"), 0);
    glUniform1i(U(pr, "uRhs"), 1);
    glUniform2i(U(pr, "uSize"), fine->nx, fine->ny);
    glUniform1f(U(pr, "uIh2"), (float)fine->ny * (float)fine->ny);
    glBindFramebuffer(GL_FRAMEBUFFER, coarse->rhs_fbo);
    bind(1, rhs);
    bind(0, fine->psi[fine->cur]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  GpuLevel *bottom = &s->levels[last];
  smooth(s, bottom, bottom->rhs ? bottom->rhs : omega, COARSE_SWEEPS,
         bottom->ny == 2 ? 1 : JACOBI_WEIGHT, last > 0);
  for (int l = last - 1; l >= 0; l--) {
    GpuLevel *fine = &s->levels[l], *coarse = &s->levels[l + 1];
    GLuint pr = s->p_prolong;
    glUseProgram(pr);
    glViewport(0, 0, fine->nx, fine->ny + 1);
    glUniform1i(U(pr, "uPsi"), 0);
    glUniform1i(U(pr, "uCoarse"), 1);
    glUniform2i(U(pr, "uSize"), fine->nx, fine->ny);
    glBindFramebuffer(GL_FRAMEBUFFER, fine->psi_fbo[1 - fine->cur]);
    bind(1, coarse->psi[coarse->cur]);
    bind(0, fine->psi[fine->cur]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    fine->cur = 1 - fine->cur;
    smooth(s, fine, fine->rhs ? fine->rhs : omega, POST_SWEEPS, JACOBI_WEIGHT, 0);
  }
}

static void stage(State *s, int at, int out, double fraction) {
  const Params *p = &s->ctx->params;
  GpuLevel *top = &s->levels[0];
  GLuint pr = s->p_stage;
  glUseProgram(pr);
  glViewport(0, 0, GRID_NX, GRID_NY + 1);
  glUniform1i(U(pr, "uBase"), 0);
  glUniform1i(U(pr, "uAt"), 1);
  glUniform1i(U(pr, "uPsi"), 2);
  glUniform1i(U(pr, "uClock"), 3);
  glUniform1f(U(pr, "uFraction"), (float)fraction);
  glUniform1f(U(pr, "uRa"), (float)s->rayleigh);
  glUniform1f(U(pr, "uPr"), (float)P_num(p, "prandtl"));
  glUniform4f(U(pr, "uTouch"), 0, 0, 0, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, s->state_fbo[out]);
  bind(3, s->clock_tex);
  bind(2, top->psi[top->cur]);
  bind(1, s->state[at]);
  bind(0, s->state[s->base]);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void step(State *s) {
  const Params *p = &s->ctx->params;
  GpuLevel *top = &s->levels[0];
  glUseProgram(s->p_speed);
  glViewport(0, 0, GRID_NX / SPEED_BLOCK, GRID_NY / SPEED_BLOCK);
  glUniform1i(U(s->p_speed, "uPsi"), 0);
  glBindFramebuffer(GL_FRAMEBUFFER, s->speed_fbo);
  bind(0, top->psi[top->cur]);
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glUseProgram(s->p_clock);
  glViewport(0, 0, 1, 1);
  glUniform1i(U(s->p_clock, "uSpeed"), 0);
  glUniform1f(U(s->p_clock, "uPr"), (float)P_num(p, "prandtl"));
  glBindFramebuffer(GL_FRAMEBUFFER, s->clock_fbo);
  bind(0, s->speed_tex);
  glDrawArrays(GL_TRIANGLES, 0, 3);

  int a = (s->base + 1) % 3, b = (s->base + 2) % 3;
  stage(s, s->base, a, 0.5);
  vcycle(s, s->state[a]);
  stage(s, a, b, 1);
  vcycle(s, s->state[b]);
  s->base = b;
}

static void begin(void) {
  glDisable(GL_BLEND);
  glBindVertexArray(ss_empty_vao);
  glActiveTexture(GL_TEXTURE0);
}

static void end(void) {
  for (int unit = 3; unit >= 0; unit--) bind(unit, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->p_present = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
  s->p_speed = ss_program(SS_FULLSCREEN_VERTEX, SPEED_FRAGMENT);
  s->p_clock = ss_program(SS_FULLSCREEN_VERTEX, CLOCK_FRAGMENT);
  s->p_stage = ss_program(SS_FULLSCREEN_VERTEX, STAGE_FRAGMENT);
  s->p_jacobi = ss_program(SS_FULLSCREEN_VERTEX, JACOBI_FRAGMENT);
  s->p_restrict = ss_program(SS_FULLSCREEN_VERTEX, RESTRICT_FRAGMENT);
  s->p_prolong = ss_program(SS_FULLSCREEN_VERTEX, PROLONG_FRAGMENT);

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  static const char *READINGS[] = {"schlieren", "knife", "shadow", "fringes"};
  s->mode = 0;
  for (int i = 0; i < 4; i++)
    if (P_is(p, "reading", READINGS[i])) s->mode = i;

  for (int n = 0; n < 3; n++) target(GRID_NX, GRID_NY + 1, GL_RG32F, GL_RG, &s->state[n], &s->state_fbo[n]);
  for (int nx = GRID_NX, ny = GRID_NY;; nx /= 2, ny /= 2) {
    GpuLevel *L = &s->levels[s->nlevels];
    L->nx = nx;
    L->ny = ny;
    target(nx, ny + 1, GL_R32F, GL_RED, &L->psi[0], &L->psi_fbo[0]);
    target(nx, ny + 1, GL_R32F, GL_RED, &L->psi[1], &L->psi_fbo[1]);
    if (s->nlevels) target(nx, ny + 1, GL_R32F, GL_RED, &L->rhs, &L->rhs_fbo);
    s->nlevels++;
    if (ny <= 2) break;
  }
  target(GRID_NX / SPEED_BLOCK, GRID_NY / SPEED_BLOCK, GL_RG32F, GL_RG, &s->speed_tex, &s->speed_fbo);
  target(1, 1, GL_RG32F, GL_RG, &s->clock_tex, &s->clock_fbo);

  /* reset() */
  s->rayleigh = rayleigh_of(p);
  double prandtl = P_num(p, "prandtl");
  Rng rng;
  rng_init(&rng, ctx->seed);
  s->drift_origin = rng_range(&rng, 0, (double)GRID_NX / GRID_NY);
  s->drift_sign = rng_next(&rng) < 0.5 ? -1 : 1;
  Rng field = rng_fork_str(&rng, "field");
  Convection coarse;
  grow_first_field(&coarse, GRID_NX / FIRST_COARSENING, GRID_NY / FIRST_COARSENING, s->rayleigh, prandtl,
                   &field);
  Refined first = refine(&coarse, FIRST_COARSENING);
  conv_free(&coarse);

  size_t nodes = (size_t)GRID_NX * (GRID_NY + 1);
  float *buf = calloc(nodes * 2, sizeof(float));
  for (size_t k = 0; k < nodes; k++) buf[2 * k] = (float)first.omega[k];
  for (size_t k = 0; k < (size_t)GRID_NX * GRID_NY; k++) buf[2 * k + 1] = (float)first.T[k];
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  s->base = 0;
  glBindTexture(GL_TEXTURE_2D, s->state[0]);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_NX, GRID_NY + 1, GL_RG, GL_FLOAT, buf);
  for (size_t k = 0; k < nodes; k++) buf[k] = (float)first.psi[k];
  s->levels[0].cur = 0;
  glBindTexture(GL_TEXTURE_2D, s->levels[0].psi[0]);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_NX, GRID_NY + 1, GL_RED, GL_FLOAT, buf);
  glBindTexture(GL_TEXTURE_2D, 0);
  free(buf);
  refined_free(&first);

  begin();
  for (int n = 0; n < FIRST_CYCLES; n++) vcycle(s, s->state[0]);
  end();
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  int steps = (int)floor(P_num(&s->ctx->params, "speed") + 0.5);
  if (steps < 1) steps = 1;
  begin();
  for (int n = 0; n < steps; n++) step(s);
  end();
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double gamma = (double)GRID_NX / GRID_NY;
  double aspect = (double)c->w / c->h;
  double height = gamma / aspect < 1 ? gamma / aspect : 1;
  float span[2] = {(float)(height * aspect), (float)height};
  double seconds = f->time + f->alpha * f->dt;
  double x = s->drift_origin + s->drift_sign * seconds * DRIFT_SPEED * P_num(p, "drift");
  float centre[2] = {(float)fmod(fmod(x, gamma) + gamma, gamma), 0.5f};

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  GLuint pr = s->p_present;
  glUseProgram(pr);
  bind(0, s->state[s->base]);
  glUniform1i(U(pr, "uState"), 0);
  bind(1, s->lut);
  glUniform1i(U(pr, "uLut"), 1);
  glUniform2i(U(pr, "uGrid"), GRID_NX, GRID_NY);
  glUniform2f(U(pr, "uCentre"), centre[0], centre[1]);
  glUniform2f(U(pr, "uSpan"), span[0], span[1]);
  glUniform3fv(U(pr, "uBackground"), 1, s->background);
  glUniform1f(U(pr, "uDark"), s->dark ? 1.0f : 0.0f);
  glUniform1f(U(pr, "uGain"), (float)P_num(p, "gain"));
  glUniform1f(U(pr, "uTint"), (float)P_num(p, "tint"));
  glUniform1f(U(pr, "uExposure"), (float)P_num(p, "exposure"));
  glUniform1f(U(pr, "uFringes"), (float)P_num(p, "fringes"));
  glUniform1f(U(pr, "uFrame"), (float)(f->frame % 61));
  glUniform1f(U(pr, "uNorm"), (float)sensitivity(s->rayleigh));
  glUniform1f(U(pr, "uPixel"), (float)(span[1] / c->h));
  glUniform1i(U(pr, "uMode"), s->mode);
  ss_fullscreen();
  bind(1, 0);
  bind(0, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  GLuint progs[] = {s->p_speed, s->p_clock, s->p_stage, s->p_jacobi, s->p_restrict, s->p_prolong, s->p_present};
  for (int i = 0; i < SS_COUNT(progs); i++) glDeleteProgram(progs[i]);
  glDeleteTextures(3, s->state);
  glDeleteFramebuffers(3, s->state_fbo);
  for (int l = 0; l < s->nlevels; l++) {
    GpuLevel *L = &s->levels[l];
    glDeleteTextures(2, L->psi);
    glDeleteFramebuffers(2, L->psi_fbo);
    if (L->rhs) glDeleteTextures(1, &L->rhs);
    if (L->rhs_fbo) glDeleteFramebuffers(1, &L->rhs_fbo);
  }
  glDeleteTextures(1, &s->speed_tex);
  glDeleteFramebuffers(1, &s->speed_fbo);
  glDeleteTextures(1, &s->clock_tex);
  glDeleteFramebuffers(1, &s->clock_fbo);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "019",
    .slug = "rising-heat",
    .title = "Rising Heat",
    .title_ko = "오르는 열",
    .statement =
        "Nobody has seen heat rise. What can be seen is a mirage over a road, the tremor of air above a "
        "candle, the shadow of something that is not there on the wall behind a radiator: light, bent by "
        "fluid that is a little warmer here than there. In 1900 Henri B\xc3\xa9nard heated a thin layer of "
        "liquid from below and found it dividing itself into cells; in 1916 Lord Rayleigh explained when "
        "it must. Below a certain difference in temperature the layer stays still and lets the heat pass "
        "through. Above it, stillness is no longer possible: warm fluid is lighter, and the smallest "
        "unevenness lifts it. This work computes that layer and then does what a laboratory does to see a "
        "transparent thing \xe2\x80\x94 it sends light through and looks at where the light went. The plumes "
        "are not drawn. They are the places where the light was turned aside.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the simulation grid is fixed; the view reads ctx->w/h every frame */
    .destroy = destroy,
};
