/*
 * 020 Bent Light — port of gallery/src/artworks/020-bent-light (v1.0.0).
 * Renderer: single fragment shader (ShaderArtwork); lens positions, sky
 * offsets and layer constants computed on the CPU each frame (lens.ts).
 */
#include "../core/ss.h"

#include <string.h>

#define MAX_LENSES 5
#define NL 6
#define TAU SS_TAU

/* One design pixel: the plate is exposed for a sheet 1000 pixels on a side. */
#define DESIGN_PIXEL 0.002
#define PSF 0.75
#define HALO 7.0

#define SHEAR_PERIOD 1500.0
#define HOME_REACH 0.62
#define WANDER_REACH 0.3
#define MIN_HALF 0.72
#define SKY_PERIOD 4096.0
#define BULGE_SIZE 0.3
#define BULGE_BRIGHTNESS 2.5
#define DRIFT_SPEED 0.008
#define PARALLAX 1.5
#define HAZE_CELL 0.9
#define HAZE_PERIOD 256.0

static const char *FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "\n"
    "uniform vec2 uResolution;\n"
    "uniform float uUnit;        // model units per device pixel\n"
    "uniform int uCount;\n"
    "uniform vec4 uLens[5];      // x, y, m = thetaE^2, s^2\n"
    "uniform vec2 uShear;\n"
    "uniform float uF[6];             // distance factor of each layer\n"
    "uniform vec4 uOff[7];           // sky offset in cells: whole x, y; fraction x, y\n"
    "uniform float uMean[6];          // mean surface brightness of each layer\n"
    "uniform int uSeed[7];\n"
    "uniform float uPsf;         // sigma of the point-spread function, model units\n"
    "uniform float uHalo;        // sigma of the halation, model units (0 = none)\n"
    "uniform float uSize;\n"
    "uniform float uGalaxies;\n"
    "uniform float uHaze;\n"
    "uniform float uExposure;\n"
    "uniform float uGrain;\n"
    "uniform float uPx;          // one design pixel, in device pixels\n"
    "uniform float uDark;\n"
    "uniform float uFrame;\n"
    "uniform vec3 uBackground;\n"
    "uniform sampler2D uLut;\n"
    "out vec4 o;\n"
    "\n"
    "const float TAU = 6.283185307179586;\n"
    "const float INV24 = 1.0 / 16777216.0;\n"
    "\n"
    "// PCG output hash. Integer arithmetic only: the same on every GPU.\n"
    "uint pcg(uint v) {\n"
    "  uint state = v * 747796405u + 2891336453u;\n"
    "  uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;\n"
    "  return (word >> 22u) ^ word;\n"
    "}\n"
    "\n"
    "uint cellHash(ivec2 c, int period, uint seed) {\n"
    "  uvec2 w = uvec2(c & (period - 1));\n"
    "  return pcg(w.x + pcg(w.y + seed));\n"
    "}\n"
    "\n"
    "// A Gaussian of covariance C seen through footprint P (both symmetric,\n"
    "// xx xy yy): their convolution at offset d, with the peak that keeps flux.\n"
    "float splat(vec2 d, vec3 C, vec3 P) {\n"
    "  vec3 S = C + P;\n"
    "  float det = S.x * S.z - S.y * S.y;\n"
    "  float q = (S.z * d.x * d.x - 2.0 * S.y * d.x * d.y + S.x * d.y * d.y) / det;\n"
    "  return sqrt((C.x * C.z - C.y * C.y) / det) * exp(-0.5 * q);\n"
    "}\n"
    "\n"
    "float major(vec3 M) {\n"
    "  float h = 0.5 * (M.x - M.z);\n"
    "  return 0.5 * (M.x + M.z) + sqrt(h * h + M.y * M.y);\n"
    "}\n"
    "\n"
    "// psf^2 A A^T for A = I - f gradgradpsi: the pixel's footprint on the source plane.\n"
    "vec3 footprint(vec3 D, float f, float psf) {\n"
    "  vec3 A = vec3(1.0 - f * D.x, -f * D.y, 1.0 - f * D.z);\n"
    "  return psf * psf * vec3(A.x * A.x + A.y * A.y, A.y * (A.x + A.z), A.y * A.y + A.z * A.z);\n"
    "}\n"
    "\n"
    "// Where in the layer's lattice the ray lands: cell and position within it.\n"
    "void locate(int l, vec2 th, vec2 al, float inv, out ivec2 cell, out vec2 f) {\n"
    "  vec2 beta = th - uF[l] * al;\n"
    "  vec2 u = clamp(beta * inv, -30000.0, 30000.0) + uOff[l].zw;\n"
    "  vec2 fl = floor(u);\n"
    "  f = u - fl;\n"
    "  cell = ivec2(fl) + ivec2(uOff[l].xy);\n"
    "}\n"
    "\n"
    "// One layer of stars. Returns (brightness, brightness x tint).\n"
    "vec2 stars(int l, vec2 th, vec2 al, vec3 D, float cell, float fill, float s0, float s1,\n"
    "           float bright, float from, float to, bool wide, float halo) {\n"
    "  float inv = 1.0 / cell;\n"
    "  vec3 P = footprint(D, uF[l], uPsf * inv);\n"
    "  float top = s1 * uSize * inv;\n"
    "  float reach2 = top * top + major(P);\n"
    "  float keep = 1.0 - smoothstep(from, to, sqrt(reach2));\n"
    "  vec2 mean = uMean[l] * vec2(1.0, 0.5);\n"
    "  if (keep <= 0.0) return mean;\n"
    "\n"
    "  vec3 H = footprint(D, uF[l], uHalo * inv);\n"
    "  float haloReach2 = top * top + major(H);\n"
    "  float haloKeep = halo * step(1e-9, uHalo) * (1.0 - smoothstep(from, to, sqrt(haloReach2)));\n"
    "  float limit = wide ? 1.0 : 0.25;\n"
    "  float cut = min(limit, 16.0 * reach2);\n"
    "  float haloCut = min(limit, 16.0 * haloReach2);\n"
    "  float far = haloKeep > 0.0 ? max(cut, haloCut) : cut;\n"
    "\n"
    "  ivec2 base;\n"
    "  vec2 f;\n"
    "  locate(l, th, al, inv, base, f);\n"
    "  // The far side of the cell cannot reach this pixel unless the layer is wide.\n"
    "  ivec2 skip = wide ? ivec2(2) : ivec2(f.x < 0.5 ? 1 : -1, f.y < 0.5 ? 1 : -1);\n"
    "  uint seed = uint(uSeed[l]);\n"
    "  vec2 sum = vec2(0.0);\n"
    "  for (int j = -1; j <= 1; j++) {\n"
    "    for (int i = -1; i <= 1; i++) {\n"
    "      if (i == skip.x || j == skip.y) continue;\n"
    "      ivec2 c = ivec2(i, j);\n"
    "      uint h = cellHash(base + c, 4096, seed);\n"
    "      if (float(h >> 8u) * INV24 >= fill) continue;\n"
    "      h = pcg(h);\n"
    "      vec2 pos = vec2(float(h & 4095u), float((h >> 12u) & 4095u)) / 4096.0;\n"
    "      vec2 d = f - vec2(c) - pos;\n"
    "      float d2 = dot(d, d);\n"
    "      if (d2 >= far) continue;\n"
    "      float tint = float(h >> 24u) / 255.0;\n"
    "      h = pcg(h);\n"
    "      float b = float(h & 4095u) / 4095.0;\n"
    "      float v = float((h >> 12u) & 4095u) / 4095.0;\n"
    "      float sigma = mix(s0, s1, v) * uSize * inv;\n"
    "      vec3 C = vec3(sigma * sigma, 0.0, sigma * sigma);\n"
    "      float b2 = b * b;\n"
    "      float S = bright * (0.1 + 2.9 * b2 * b2);\n"
    "      float I = S * splat(d, C, P) * smoothstep(cut, 0.5 * cut, d2);\n"
    "      if (haloKeep > 0.0) {\n"
    "        I += 0.1 * haloKeep * S * splat(d, C, H) * smoothstep(haloCut, 0.5 * haloCut, d2);\n"
    "      }\n"
    "      sum += I * vec2(1.0, tint);\n"
    "    }\n"
    "  }\n"
    "  return mix(mean, sum, keep);\n"
    "}\n"
    "\n"
    "// One layer of galaxies: an inclined disc, sometimes with two arms, and a bulge.\n"
    "vec2 galaxies(int l, vec2 th, vec2 al, vec3 D, float cell, float fill, float s0, float s1,\n"
    "              float bright, float from, float to) {\n"
    "  float inv = 1.0 / cell;\n"
    "  vec3 P = footprint(D, uF[l], uPsf * inv);\n"
    "  float top = s1 * uSize * inv;\n"
    "  float e2 = major(P);\n"
    "  float reach2 = top * top + e2;\n"
    "  float keep = 1.0 - smoothstep(from, to, sqrt(reach2));\n"
    "  vec2 mean = uMean[l] * uGalaxies * vec2(1.0, 0.45);\n"
    "  if (keep <= 0.0 || uGalaxies <= 0.0) return mean;\n"
    "  float cut = min(1.0, 16.0 * reach2);\n"
    "\n"
    "  ivec2 base;\n"
    "  vec2 f;\n"
    "  locate(l, th, al, inv, base, f);\n"
    "  uint seed = uint(uSeed[l]);\n"
    "  vec2 sum = vec2(0.0);\n"
    "  for (int j = -1; j <= 1; j++) {\n"
    "    for (int i = -1; i <= 1; i++) {\n"
    "      ivec2 c = ivec2(i, j);\n"
    "      uint h = cellHash(base + c, 4096, seed);\n"
    "      if (float(h >> 8u) * INV24 >= fill) continue;\n"
    "      h = pcg(h);\n"
    "      vec2 pos = vec2(float(h & 4095u), float((h >> 12u) & 4095u)) / 4096.0;\n"
    "      vec2 d = f - vec2(c) - pos;\n"
    "      float d2 = dot(d, d);\n"
    "      if (d2 >= cut) continue;\n"
    "      float tint = float(h >> 24u) / 255.0;\n"
    "      h = pcg(h);\n"
    "      float b = float(h & 4095u) / 4095.0;\n"
    "      float v = float((h >> 12u) & 4095u) / 4095.0;\n"
    "      bool spiral = ((h >> 24u) & 1u) == 1u;\n"
    "      h = pcg(h);\n"
    "      float axis = 0.3 + 0.7 * float(h & 4095u) / 4095.0;\n"
    "      float angle = float((h >> 12u) & 4095u) / 4096.0 * 3.141592653589793;\n"
    "      float phase = float(h >> 24u) / 256.0 * TAU;\n"
    "\n"
    "      float a = mix(s0, s1, v) * uSize * inv;\n"
    "      float a2 = a * a;\n"
    "      float b2 = a2 * axis * axis;\n"
    "      vec2 e = vec2(cos(angle), sin(angle));\n"
    "      // R diag(a^2, b^2) R^T\n"
    "      vec3 C = vec3(a2 * e.x * e.x + b2 * e.y * e.y, (a2 - b2) * e.x * e.y, a2 * e.y * e.y + b2 * e.x * e.x);\n"
    "      float S = bright * (0.3 + 0.7 * b * b);\n"
    "      float disc = S * splat(d, C, P);\n"
    "      if (spiral && axis > 0.45) {\n"
    "        // Two logarithmic arms in the plane of the disc, faded out where a\n"
    "        // pixel would cover more than an arm.\n"
    "        vec2 q = vec2(dot(d, e), dot(d, vec2(-e.y, e.x)) / axis) / a;\n"
    "        float r2 = dot(q, q);\n"
    "        float arms = cos(2.0 * atan(q.y, q.x) - 1.7 * log(r2 + 0.03) + phase);\n"
    "        float depth = 0.62 * smoothstep(0.06, 0.7, r2) * (1.0 - smoothstep(0.25, 0.8, sqrt(e2) / (a * axis)));\n"
    "        disc *= 1.0 + depth * arms;\n"
    "      }\n"
    "      float sb = 0.09 * a2 * axis;\n"
    "      float bulge = 2.5 * S * splat(d, vec3(sb, 0.0, sb), P);\n"
    "      float w = smoothstep(cut, 0.5 * cut, d2);\n"
    "      sum += w * (disc * vec2(1.0, 0.5 * tint) + bulge * vec2(1.0, 0.5 + 0.5 * tint));\n"
    "    }\n"
    "  }\n"
    "  return mix(mean, sum * uGalaxies, keep);\n"
    "}\n"
    "\n"
    "float lattice(ivec2 c, uint seed) {\n"
    "  return float(cellHash(c, 256, seed) >> 8u) * INV24;\n"
    "}\n"
    "\n"
    "float valueNoise(vec2 u, ivec2 whole, uint seed) {\n"
    "  vec2 fl = floor(u);\n"
    "  vec2 f = u - fl;\n"
    "  ivec2 c = ivec2(fl) + whole;\n"
    "  vec2 s = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n"
    "  return mix(mix(lattice(c, seed), lattice(c + ivec2(1, 0), seed), s.x),\n"
    "             mix(lattice(c + ivec2(0, 1), seed), lattice(c + ivec2(1, 1), seed), s.x), s.y);\n"
    "}\n"
    "\n"
    "// Faint unresolved light behind everything, three octaves of value noise on\n"
    "// the farthest plane. Each octave gives way to its mean where a pixel would\n"
    "// cover more than a cell of it.\n"
    "float haze(vec2 th, vec2 al, vec3 D) {\n"
    "  vec2 beta = th - al;\n"
    "  float e = sqrt(major(footprint(D, 1.0, uUnit / 0.9)));\n"
    "  vec2 u = clamp(beta / 0.9, -3000.0, 3000.0) + uOff[6].zw;\n"
    "  ivec2 whole = ivec2(uOff[6].xy);\n"
    "  uint seed = uint(uSeed[6]);\n"
    "  float n = 0.0;\n"
    "  float amp = 0.5;\n"
    "  for (int k = 0; k < 3; k++) {\n"
    "    float scale = exp2(float(k));\n"
    "    float v = valueNoise(u * scale, whole * int(scale), seed + uint(k));\n"
    "    n += amp * mix(v, 0.5, smoothstep(0.25, 0.6, e * scale));\n"
    "    amp *= 0.5;\n"
    "  }\n"
    "  n /= 0.875;\n"
    "  return n * n * n;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 th = (gl_FragCoord.xy - 0.5 * uResolution) * uUnit;\n"
    "\n"
    "  // -- The lens: alpha = gradpsi and its derivative gradgradpsi (xx, xy, yy) ----------------\n"
    "  vec2 al = vec2(uShear.x * th.x + uShear.y * th.y, uShear.y * th.x - uShear.x * th.y);\n"
    "  vec3 D = vec3(uShear.x, uShear.y, -uShear.x);\n"
    "  for (int i = 0; i < 5; i++) {\n"
    "    if (i >= uCount) break;\n"
    "    vec2 d = th - uLens[i].xy;\n"
    "    float inv = 1.0 / max(dot(d, d) + uLens[i].w, 1e-9);\n"
    "    float k = uLens[i].z * inv;\n"
    "    float k2 = 2.0 * k * inv;\n"
    "    al += k * d;\n"
    "    D += vec3(k - k2 * d.x * d.x, -k2 * d.x * d.y, k - k2 * d.y * d.y);\n"
    "  }\n"
    "\n"
    "  // -- The sky behind it, layer by layer -----------------------------------\n"
    "  vec2 acc = vec2(0.0);\n"
    "  acc += stars(0, th, al, D, 0.24, 0.6, 0.0012, 0.0022, 9.0, 0.1, 0.165, false, 1.0);\n"
    "  acc += stars(1, th, al, D, 0.09, 0.8, 0.0006, 0.0012, 9.0, 0.1, 0.165, false, 0.0);\n"
    "  acc += stars(2, th, al, D, 0.04, 0.85, 0.0004, 0.0008, 8.0, 0.1, 0.165, false, 0.0);\n"
    "  acc += stars(3, th, al, D, 0.017, 0.9, 0.0002, 0.0004, 6.0, 0.2, 0.33, true, 0.0);\n"
    "  acc += galaxies(4, th, al, D, 0.26, 0.75, 0.012, 0.04, 1.5, 0.2, 0.33);\n"
    "  acc += galaxies(5, th, al, D, 0.09, 0.7, 0.005, 0.012, 1.4, 0.2, 0.33);\n"
    "  if (uHaze > 0.0) acc += uHaze * 0.4 * haze(th, al, D) * vec2(1.0, 0.25);\n"
    "\n"
    "  // -- The plate -----------------------------------------------------------\n"
    "  float I = acc.x;\n"
    "  float tint = acc.y / max(I, 1e-6);\n"
    "  ivec2 gc = ivec2(gl_FragCoord.xy / max(1.0, floor(uPx + 0.5)));\n"
    "  float tooth = float(pcg(uint(gc.x) + pcg(uint(gc.y))) >> 8u) * INV24 - 0.5;\n"
    "  I *= 1.0 + uGrain * tooth;\n"
    "  float v = 1.0 - exp(-uExposure * I);\n"
    "\n"
    "  vec2 p = gl_FragCoord.xy / uResolution - 0.5;\n"
    "  float edge = smoothstep(0.18, 1.0, dot(p, p) * 2.0);\n"
    "  vec3 pigment = texture(uLut, vec2(clamp(0.12 + 0.6 * tint * (1.0 - v) + 0.86 * v * v, 0.02, 0.98), 0.5)).rgb;\n"
    "  vec3 c;\n"
    "  if (uDark > 0.5) {\n"
    "    vec3 ground = uBackground * (1.0 + 0.5 * uGrain * tooth) * (1.0 - 0.35 * edge);\n"
    "    c = ground + (pigment - ground) * min(1.0, 1.08 * pow(v, 0.9)) * (1.0 - 0.22 * edge);\n"
    "  } else {\n"
    "    vec3 ground = uBackground * (1.0 + 0.06 * uGrain * tooth) * (1.0 - 0.1 * edge);\n"
    "    c = mix(ground, pigment, min(1.0, 1.05 * pow(v, 0.8)));\n"
    "  }\n"
    "  uint n = pcg(uint(gl_FragCoord.x) + pcg(uint(gl_FragCoord.y) + pcg(uint(uFrame))));\n"
    "  c += (float(n >> 8u) * INV24 - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"lenses", P_NUM, 3},        {"thetaE", P_NUM, 0.34},  {"ratio", P_NUM, 0.45},
    {"core", P_NUM, 0.3},        {"shear", P_NUM, 0.05},   {"spread", P_NUM, 0.8},
    {"depth", P_NUM, 0.5},       {"galaxies", P_NUM, 1},   {"size", P_NUM, 1},
    {"haze", P_NUM, 0.5},        {"exposure", P_NUM, 1},   {"palette", P_STR, 0, "silver"},
    {"drift", P_NUM, 1},         {"wander", P_NUM, 0.6},
};

static const RefDef REFS[] = {
    {100006, ""},
    {100009, "lenses=1 core=0 shear=0 thetaE=0.4"},
    {200002, "lenses=1 shear=0.25 thetaE=0.3"},
    {100004, "palette=ink lenses=2 thetaE=0.4"},
    {200002, "lenses=2 ratio=1 core=0 spread=0.6 shear=0 thetaE=0.3"},
    {200002, "palette=ember depth=1 lenses=4 core=0.6"},
};

typedef struct {
  const char *kind; /* "stars" | "galaxies" */
  double cell, fill, reach, min, max, brightness, nearer;
} Layer;

static const Layer LAYERS[NL] = {
    {"stars", 0.24, 0.6, 0.5, 0.0012, 0.0022, 9, 0.42},
    {"stars", 0.09, 0.8, 0.5, 0.0006, 0.0012, 9, 0.24},
    {"stars", 0.04, 0.85, 0.5, 0.0004, 0.0008, 8, 0.12},
    {"stars", 0.017, 0.9, 1, 0.0002, 0.0004, 6, 0},
    {"galaxies", 0.26, 0.75, 1, 0.012, 0.04, 1.5, 0.32},
    {"galaxies", 0.09, 0.7, 1, 0.005, 0.012, 1.4, 0.06},
};

typedef struct {
  double x, y, weight;
  double radius[2], omegaX[2], omegaY[2], phaseX[2], phaseY[2];
} LensSeed;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut;
  LensSeed lens[MAX_LENSES];
  double shearAngle, driftAngle;
  int seeds[NL + 1];
  int count;
  float upload[MAX_LENSES * 4];
  float shear[2];
  float offsets[(NL + 1) * 4];
  float factors[NL], means[NL];
  float background[3];
  int dark;
  GLint u_res, u_time, u_unit, u_count, u_lens, u_shear, u_f, u_off, u_mean, u_seed, u_psf, u_halo,
      u_size, u_galaxies, u_haze, u_exposure, u_grain, u_px, u_dark, u_frame, u_bg, u_lut;
} State;

/* PCG output hash on 32-bit integers — identical in the shader. */
static uint32_t pcg(uint32_t v) {
  uint32_t state = v * 747796405u + 2891336453u;
  uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return (word >> 22u) ^ word;
}

static double wrap(double a) {
  double r = fmod(a, TAU);
  return r < 0 ? r + TAU : r;
}

static void half_extents(double aspect, double *hw, double *hh) {
  double w = sqrt(aspect), h = 1 / w;
  double zoom = fmax(1, MIN_HALF / fmin(w, h));
  *hw = w * zoom;
  *hh = h * zoom;
}

static void seed_sky(State *s, uint32_t seed) {
  Rng base, place, motion, sky;
  rng_init(&base, seed); place = rng_fork_str(&base, "place");
  rng_init(&base, seed); motion = rng_fork_str(&base, "motion");
  rng_init(&base, seed); sky = rng_fork_str(&base, "sky");
  for (int i = 0; i < MAX_LENSES; i++) {
    double bx = 0, by = 0;
    if (i == 0) {
      bx = rng_range(&place, -0.22, 0.22);
      by = rng_range(&place, -0.22, 0.22);
    } else {
      double best = -1;
      for (int c = 0; c < 24; c++) {
        double x = rng_range(&place, -1, 1);
        double y = rng_range(&place, -1, 1);
        double nearest = INFINITY;
        for (int j = 0; j < i; j++) nearest = fmin(nearest, hypot(x - s->lens[j].x, y - s->lens[j].y));
        if (nearest > best) { best = nearest; bx = x; by = y; }
      }
    }
    LensSeed *L = &s->lens[i];
    L->x = bx;
    L->y = by;
    L->weight = rng_range(&motion, 0.5, 1);
    L->radius[0] = rng_range(&motion, 0.6, 1);
    L->radius[1] = rng_range(&motion, 0.25, 0.45);
    L->omegaX[0] = TAU / rng_range(&motion, 140, 300);
    L->omegaX[1] = TAU / rng_range(&motion, 80, 160);
    L->omegaY[0] = TAU / rng_range(&motion, 140, 300);
    L->omegaY[1] = TAU / rng_range(&motion, 80, 160);
    L->phaseX[0] = rng_range(&motion, 0, TAU);
    L->phaseX[1] = rng_range(&motion, 0, TAU);
    L->phaseY[0] = rng_range(&motion, 0, TAU);
    L->phaseY[1] = rng_range(&motion, 0, TAU);
  }
  s->shearAngle = rng_range(&sky, 0, M_PI);
  s->driftAngle = rng_range(&sky, 0, TAU);
}

static void lenses_at(State *s, double t, double aspect) {
  const Params *p = &s->ctx->params;
  int n = (int)floor(P_num(p, "lenses") + 0.5);
  if (n < 1) n = 1;
  if (n > MAX_LENSES) n = MAX_LENSES;
  double hw, hh;
  half_extents(aspect, &hw, &hh);
  double reach = HOME_REACH * P_num(p, "spread");
  double amp = WANDER_REACH * P_num(p, "wander") * fmin(hw, hh);
  double thetaE = P_num(p, "thetaE"), m0 = thetaE * thetaE;
  double ratio = P_num(p, "ratio"), core = P_num(p, "core");
  memset(s->upload, 0, sizeof s->upload);
  for (int i = 0; i < n; i++) {
    const LensSeed *L = &s->lens[i];
    double wx = L->radius[0] * sin(wrap(L->omegaX[0] * t) + L->phaseX[0]) +
                L->radius[1] * sin(wrap(L->omegaX[1] * t) + L->phaseX[1]);
    double wy = L->radius[0] * sin(wrap(L->omegaY[0] * t) + L->phaseY[0]) +
                L->radius[1] * sin(wrap(L->omegaY[1] * t) + L->phaseY[1]);
    double m = i == 0 ? m0 : m0 * ratio * L->weight;
    s->upload[i * 4] = (float)(L->x * reach * hw + amp * wx);
    s->upload[i * 4 + 1] = (float)(L->y * reach * hh + amp * wy);
    s->upload[i * 4 + 2] = (float)m;
    s->upload[i * 4 + 3] = (float)(core * core * m);
  }
  s->count = n;
  double angle = s->shearAngle + wrap((TAU * t) / SHEAR_PERIOD) * 0.5;
  double shear = P_num(p, "shear");
  s->shear[0] = (float)(shear * cos(2 * angle));
  s->shear[1] = (float)(shear * sin(2 * angle));
}

static double fold(double v, double period) {
  double r = fmod(v, period);
  return r < 0 ? r + period : r;
}

static void sky_offsets(State *s, double drift, double t) {
  double c = cos(s->driftAngle), sn = sin(s->driftAngle);
  for (int l = 0; l <= NL; l++) {
    int haze = l == NL;
    double cell = haze ? HAZE_CELL : LAYERS[l].cell;
    double period = haze ? HAZE_PERIOD : SKY_PERIOD;
    double speed = (DRIFT_SPEED * drift * (haze ? 1 : 1 + PARALLAX * LAYERS[l].nearer)) / cell;
    double ox = fold(speed * t * c, period);
    double oy = fold(speed * t * sn, period);
    s->offsets[l * 4] = (float)floor(ox);
    s->offsets[l * 4 + 1] = (float)floor(oy);
    s->offsets[l * 4 + 2] = (float)(ox - floor(ox));
    s->offsets[l * 4 + 3] = (float)(oy - floor(oy));
  }
}

static double layer_mean(const Layer *layer, double size) {
  double d = layer->max - layer->min;
  double meanSize2 = size * size * (layer->min * layer->min + layer->min * d + (d * d) / 3);
  if (layer->kind[0] == 's') {
    double meanBrightness = layer->brightness * (0.1 + 2.9 / 5);
    return (layer->fill * TAU * meanSize2 * meanBrightness) / (layer->cell * layer->cell);
  }
  double meanBrightness = layer->brightness * (0.3 + 0.7 / 3);
  double meanAxis = 0.65;
  double flux = TAU * meanSize2 * meanAxis * meanBrightness * (1 + BULGE_BRIGHTNESS * BULGE_SIZE * BULGE_SIZE);
  return (layer->fill * flux) / (layer->cell * layer->cell);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  seed_sky(s, ctx->seed);
  for (int l = 0; l < NL + 1; l++) s->seeds[l] = (int)pcg(ctx->seed ^ pcg((uint32_t)(l + 1)));

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_time, "uTime"); U(u_unit, "uUnit"); U(u_count, "uCount");
  U(u_lens, "uLens[0]"); U(u_shear, "uShear"); U(u_f, "uF[0]"); U(u_off, "uOff[0]");
  U(u_mean, "uMean[0]"); U(u_seed, "uSeed[0]"); U(u_psf, "uPsf"); U(u_halo, "uHalo");
  U(u_size, "uSize"); U(u_galaxies, "uGalaxies"); U(u_haze, "uHaze"); U(u_exposure, "uExposure");
  U(u_grain, "uGrain"); U(u_px, "uPx"); U(u_dark, "uDark"); U(u_frame, "uFrame");
  U(u_bg, "uBackground"); U(u_lut, "uLut");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double t = f->time + f->alpha * f->dt;
  double aspect = (double)c->w / c->h;
  lenses_at(s, t, aspect);
  sky_offsets(s, P_num(p, "drift"), t);
  double size = P_num(p, "size"), depth = P_num(p, "depth");
  for (int l = 0; l < NL; l++) {
    s->factors[l] = (float)(1 - depth * LAYERS[l].nearer);
    s->means[l] = (float)layer_mean(&LAYERS[l], size);
  }
  double hw, hh;
  half_extents(aspect, &hw, &hh);
  double unit = (2 * hh) / c->h;
  /* Never finer than half a device pixel, so small canvases do not alias. */
  double psf = fmax(PSF * DESIGN_PIXEL, 0.5 * unit);
  int low = c->quality == Q_LOW;

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1f(s->u_time, (float)t);
  glUniform1f(s->u_unit, (float)unit);
  glUniform1i(s->u_count, s->count);
  glUniform4fv(s->u_lens, MAX_LENSES, s->upload);
  glUniform2fv(s->u_shear, 1, s->shear);
  glUniform1fv(s->u_f, NL, s->factors);
  glUniform4fv(s->u_off, NL + 1, s->offsets);
  glUniform1fv(s->u_mean, NL, s->means);
  glUniform1iv(s->u_seed, NL + 1, s->seeds);
  glUniform1f(s->u_psf, (float)psf);
  glUniform1f(s->u_halo, low ? 0.0f : (float)(HALO * DESIGN_PIXEL));
  glUniform1f(s->u_size, (float)size);
  glUniform1f(s->u_galaxies, (float)P_num(p, "galaxies"));
  glUniform1f(s->u_haze, low ? 0.0f : (float)P_num(p, "haze"));
  glUniform1f(s->u_exposure, (float)P_num(p, "exposure"));
  glUniform1f(s->u_grain, 0.1f);
  glUniform1f(s->u_px, (float)(DESIGN_PIXEL / unit));
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1i(s->u_lut, 0);
  ss_fullscreen();
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "020",
    .slug = "bent-light",
    .title = "Bent Light",
    .title_ko = "휘어진 빛",
    .statement =
        "On 29 May 1919, during five minutes of a total eclipse, a telescope on the island of Príncipe "
        "exposed glass plates on the stars around the darkened Sun. Months later, under a measuring "
        "microscope, those stars were found a fraction of a hair’s width from where they belonged, and "
        "the displacement was the one Einstein had predicted: mass bends the path of light. The Sun moves "
        "a star by less than two seconds of arc. A galaxy, or a cluster of them, does much more — it pulls "
        "what lies behind it into arcs, shows it several times over, and, when the alignment is exact, "
        "draws it into a ring. Most of the mass that does this gives off no light at all; we know its "
        "amount and its shape only from what it does to the sky behind it. This plate is exposed on such "
        "a sky. The masses are not drawn. Only their handwriting is.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* shader reads ctx->w/h every frame; nothing to rebuild */
    .destroy = destroy,
};
