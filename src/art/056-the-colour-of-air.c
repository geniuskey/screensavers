/*
 * 056 The Colour of Air — port of gallery/src/artworks/056-the-colour-of-air (v1.0.0).
 * Renderer: single scattering integral in a fragment shader into a small RGBA16F sky
 * buffer (recomputed every 6 steps), presented through a cubic B-spline with tone and
 * dither. The air, the sun, the second-scattering term and the exposure are computed on
 * the CPU in double precision (air.ts).
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ────────────────────────────────── air.ts ───────────────────────────────── */
#define DEG (M_PI / 180)
#define EARTH_RADIUS 6371.0
#define ATMOSPHERE_TOP 100.0
#define RAYLEIGH_HEIGHT 8.0
#define MIE_HEIGHT 1.2
#define RAYLEIGH_TAU_550 0.0973
#define ANGSTROM 1.3
#define MIE_ALBEDO 0.92
#define OZONE_BASE 10.0
#define OZONE_PEAK 25.0
#define OZONE_TOP 40.0
#define OZONE_THICKNESS ((OZONE_TOP - OZONE_BASE) / 2)
#define DOBSON 2.687e20
#define SUN_TEMPERATURE 5778.0
#define SUN_RADIUS 0.00465
#define AIRGLOW_HEIGHT 90.0
#define BANDS 16
#define LAMBDA_MIN 380.0
#define LAMBDA_MAX 700.0
#define BAND_WIDTH ((LAMBDA_MAX - LAMBDA_MIN) / BANDS)
#define AMBIENT_HEIGHT 8.0
#define NIGHT_LEVEL 2e-9
#define SKYLIGHT_RINGS 5
#define SKYLIGHT_SPOKES 6
#define MAX_SPAN 150.0
#define SUN_MARGIN 8.0
#define HORIZON_STRETCH 0.5
#define HALF_DAY 900.0
#define CHANGE_ABOVE 7.0
#define CHANGE_BELOW -10.5
#define HAZE_RANGE 3.0
#define HAZE_LIMIT 0.6
#define DAY_LEVEL 0.01
#define DAY_TONE 0.55
#define ADAPTATION 0.9
#define PEAK_TONE 1.6
#define SUN_PATH_N 8

/* ──────────────────────────────── artwork.ts ─────────────────────────────── */
#define STRIDE 6
#define GRAIN_DEPTH 0.06

static const int BUFFER[3][3] = {{64, 128, 32}, {96, 192, 48}, {128, 256, 64}};

static const char *SKY =
    "\n"
    "uniform float uAltitude;\n"
    "uniform vec2 uSun;          // sin, cos of the sun's elevation\n"
    "uniform float uAzimuth;     // centre of the frame from the sun's azimuth, rad\n"
    "uniform float uSpan;        // azimuth across the frame, rad\n"
    "uniform float uTop;         // elevation at the top edge, rad\n"
    "uniform float uG;\n"
    "uniform float uNight;\n"
    "uniform float uExposure;\n"
    "uniform int uSteps;\n"
    "uniform vec4 uRayleigh[4];\n"
    "uniform vec4 uMieS[4];\n"
    "uniform vec4 uMieE[4];\n"
    "uniform vec4 uOzone[4];\n"
    "uniform vec4 uFlat[4];\n"
    "uniform vec4 uAmbient[4];\n"
    "uniform vec3 uWeights[16];\n"
    "\n"
    "const float R = 6371.0;\n"
    "const float HR = 8.0;\n"
    "const float HM = 1.2;\n"
    "const float PI = 3.141592653589793;\n"
    "\n"
    "float erfcx(float y) {\n"
    "  if (y < 2.0) {\n"
    "    float t = 1.0 / (1.0 + 0.3275911 * y);\n"
    "    return t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))));\n"
    "  }\n"
    "  float q = y;\n"
    "  for (int k = 12; k >= 1; k--) q = y + 0.5 * float(k) / q;\n"
    "  return 0.5641895835 / q;\n"
    "}\n"
    "\n"
    "float chapman(float x, float mu) {\n"
    "  float s = sqrt(max(1e-6, 1.0 - mu * mu));\n"
    "  return sqrt(0.5 * PI * x) / s * erfcx(sqrt(0.5 * x) * mu / s);\n"
    "}\n"
    "\n"
    "float chord(float rt, float h) {\n"
    "  float top = R + h;\n"
    "  return sqrt(max(0.0, (top - rt) * (top + rt)));\n"
    "}\n"
    "\n"
    "float linearPiece(float rt, float a, float b, float c0, float c1) {\n"
    "  float m = 0.5 * (a + b);\n"
    "  float ht = rt - R;\n"
    "  float ha = ht + a * a / (rt + sqrt(rt * rt + a * a));\n"
    "  float hm = ht + m * m / (rt + sqrt(rt * rt + m * m));\n"
    "  float hb = ht + b * b / (rt + sqrt(rt * rt + b * b));\n"
    "  return (b - a) / 6.0 * (6.0 * c0 + c1 * (ha + 4.0 * hm + hb));\n"
    "}\n"
    "\n"
    "float ozonePartial(float rt, float S) {\n"
    "  float a = min(chord(rt, 10.0), S);\n"
    "  float b = min(chord(rt, 25.0), S);\n"
    "  float c = min(chord(rt, 40.0), S);\n"
    "  return linearPiece(rt, a, b, -0.6666666666666666, 0.06666666666666667)\n"
    "       + linearPiece(rt, b, c, 2.6666666666666665, -0.06666666666666667);\n"
    "}\n"
    "\n"
    "vec3 sky(vec2 uv) {\n"
    "  float el = uTop * uv.y * (0.5 + 0.5 * uv.y);\n"
    "  float az = uAzimuth + (uv.x - 0.5) * uSpan;\n"
    "  float mu = sin(el);\n"
    "  float vx = cos(el) * cos(az);\n"
    "\n"
    "  float r0 = R + uAltitude;\n"
    "  float top = R + 100.0;\n"
    "  float cosTheta = vx * uSun.y + mu * uSun.x;\n"
    "  float b = r0 * mu;\n"
    "  float T = -b + sqrt(b * b + (top - r0) * (top + r0));\n"
    "  float phaseR = 3.0 / (16.0 * PI) * (1.0 + cosTheta * cosTheta);\n"
    "  float g2 = uG * uG;\n"
    "  float dd = 1.0 + g2 - 2.0 * uG * cosTheta;\n"
    "  float phaseM = 3.0 / (8.0 * PI) * (1.0 - g2) * (1.0 + cosTheta * cosTheta) / ((2.0 + g2) * dd * sqrt(dd));\n"
    "\n"
    "  float rho0R = exp(-uAltitude / HR);\n"
    "  float rho0M = exp(-uAltitude / HM);\n"
    "  float viewR = HR * rho0R * chapman(r0 / HR, mu);\n"
    "  float viewM = HM * rho0M * chapman(r0 / HM, mu);\n"
    "  float rtView = r0 * sqrt(max(0.0, 1.0 - mu * mu));\n"
    "  float viewO0 = ozonePartial(rtView, b);\n"
    "\n"
    "  vec4 acc[4];\n"
    "  for (int k = 0; k < 4; k++) acc[k] = vec4(0.0);\n"
    "  float n = float(uSteps);\n"
    "  for (int i = 0; i < 64; i++) {\n"
    "    if (i >= uSteps) break;\n"
    "    float u = (float(i) + 0.5) / n;\n"
    "    float t = T * u * u;\n"
    "    float dt = 2.0 * T * u / n;\n"
    "    float grow = 2.0 * b * t + t * t;\n"
    "    float rP = sqrt(r0 * r0 + grow);\n"
    "    float hP = uAltitude + grow / (rP + r0);\n"
    "    float rhoR = exp(-hP / HR);\n"
    "    float rhoM = exp(-hP / HM);\n"
    "\n"
    "    float d = r0 * uSun.x + t * cosTheta;\n"
    "    float rt = sqrt(max(0.0, rP * rP - d * d));\n"
    "    float seen = 1.0;\n"
    "    float sunR = 0.0;\n"
    "    float sunM = 0.0;\n"
    "    float sunO = 0.0;\n"
    "    if (d >= 0.0) {\n"
    "      float muS = d / rP;\n"
    "      sunR = HR * rhoR * chapman(rP / HR, muS);\n"
    "      sunM = HM * rhoM * chapman(rP / HM, muS);\n"
    "      sunO = ozonePartial(rt, 1e9) - ozonePartial(rt, d);\n"
    "    } else {\n"
    "      float ht = (hP * (rP + R) - d * d) / (rt + R);\n"
    "      float pen = 0.00465 * -d;\n"
    "      seen = smoothstep(-pen, pen, ht);\n"
    "      if (seen > 0.0) {\n"
    "        float muS = -d / rP;\n"
    "        sunR = HR * (2.0 * exp(-ht / HR) * chapman(rt / HR, 0.0) - rhoR * chapman(rP / HR, muS));\n"
    "        sunM = HM * (2.0 * exp(-ht / HM) * chapman(rt / HM, 0.0) - rhoM * chapman(rP / HM, muS));\n"
    "        sunO = ozonePartial(rt, 1e9) + ozonePartial(rt, -d);\n"
    "      }\n"
    "    }\n"
    "\n"
    "    float muV = (b + t) / rP;\n"
    "    float pathR = viewR - HR * rhoR * chapman(rP / HR, muV);\n"
    "    float pathM = viewM - HM * rhoM * chapman(rP / HM, muV);\n"
    "    float pathO = ozonePartial(rtView, b + t) - viewO0;\n"
    "    float w = seen * dt;\n"
    "    for (int k = 0; k < 4; k++) {\n"
    "      vec4 back = exp(-(uRayleigh[k] * pathR + uMieE[k] * pathM + uOzone[k] * pathO));\n"
    "      vec4 there = exp(-(uRayleigh[k] * sunR + uMieE[k] * sunM + uOzone[k] * sunO));\n"
    "      acc[k] += back * (w * (uRayleigh[k] * (rhoR * phaseR) + uMieS[k] * (rhoM * phaseM)) * there\n"
    "                        + dt * (uRayleigh[k] * rhoR + uMieS[k] * rhoM) * uAmbient[k]);\n"
    "    }\n"
    "  }\n"
    "\n"
    "  float kk = r0 / (R + 90.0);\n"
    "  float glow = uNight / sqrt(1.0 - kk * kk * (1.0 - mu * mu));\n"
    "  float viewO = ozonePartial(rtView, 1e9) - viewO0;\n"
    "  vec3 c = vec3(0.0);\n"
    "  for (int k = 0; k < 4; k++) {\n"
    "    vec4 band = acc[k] + glow * uFlat[k] * exp(-(uRayleigh[k] * viewR + uMieE[k] * viewM + uOzone[k] * viewO));\n"
    "    c += band.x * uWeights[4 * k] + band.y * uWeights[4 * k + 1] + band.z * uWeights[4 * k + 2] + band.w * uWeights[4 * k + 3];\n"
    "  }\n"
    "  return c * uExposure;\n"
    "}\n"
    "\n";

static const char *BUFFER_HEAD =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec2 uSize;\n"
    "out vec4 o;\n";
static const char *BUFFER_TAIL =
    "\n"
    "void main() {\n"
    "  o = vec4(sky(gl_FragCoord.xy / uSize), 1.0);\n"
    "}";

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform vec2 uResolution;\n"
    "uniform float uGrain;\n"
    "uniform float uPx;          // one design pixel, in device pixels\n"
    "uniform int uSeed;\n"
    "uniform int uFrame;\n"
    "out vec4 o;\n"
    "\n"
    "uniform sampler2D uSky;\n"
    "uniform vec2 uSize;\n"
    "\n"
    "// Cubic B-spline through four bilinear taps: no creases between texels.\n"
    "vec3 sky(vec2 uv) {\n"
    "  vec2 p = uv * uSize - 0.5;\n"
    "  vec2 i = floor(p);\n"
    "  vec2 t = p - i;\n"
    "  vec2 t2 = t * t;\n"
    "  vec2 t3 = t2 * t;\n"
    "  vec2 w0 = (1.0 - 3.0 * t + 3.0 * t2 - t3) / 6.0;\n"
    "  vec2 w1 = (4.0 - 6.0 * t2 + 3.0 * t3) / 6.0;\n"
    "  vec2 w2 = (1.0 + 3.0 * t + 3.0 * t2 - 3.0 * t3) / 6.0;\n"
    "  vec2 w3 = t3 / 6.0;\n"
    "  vec2 g0 = w0 + w1;\n"
    "  vec2 g1 = w2 + w3;\n"
    "  vec2 h0 = (i - 0.5 + w1 / g0) / uSize;\n"
    "  vec2 h1 = (i + 1.5 + w3 / g1) / uSize;\n"
    "  return (texture(uSky, h0).rgb * g0.x + texture(uSky, vec2(h1.x, h0.y)).rgb * g1.x) * g0.y\n"
    "       + (texture(uSky, vec2(h0.x, h1.y)).rgb * g0.x + texture(uSky, h1).rgb * g1.x) * g1.y;\n"
    "}\n"
    "\n"
    "const float INV24 = 1.0 / 16777216.0;\n"
    "\n"
    "// PCG output hash. Integer arithmetic only: the same on every GPU.\n"
    "uint pcg(uint v) {\n"
    "  uint state = v * 747796405u + 2891336453u;\n"
    "  uint word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;\n"
    "  return (word >> 22u) ^ word;\n"
    "}\n"
    "\n"
    "float cell(ivec2 c, uint seed) {\n"
    "  return float(pcg(uint(c.x) + pcg(uint(c.y) + seed)) >> 8u) * INV24;\n"
    "}\n"
    "\n"
    "float mottle(vec2 p, uint seed) {\n"
    "  vec2 fl = floor(p);\n"
    "  vec2 t = p - fl;\n"
    "  ivec2 c = ivec2(fl);\n"
    "  vec2 s = t * t * (3.0 - 2.0 * t);\n"
    "  return mix(mix(cell(c, seed), cell(c + ivec2(1, 0), seed), s.x),\n"
    "             mix(cell(c + ivec2(0, 1), seed), cell(c + ivec2(1, 1), seed), s.x), s.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec3 c = sky(gl_FragCoord.xy / uResolution);\n"
    "\n"
    "  // Colours outside sRGB are drawn in towards grey at the same luminance.\n"
    "  float Y = dot(c, vec3(0.2126729, 0.7151522, 0.072175));\n"
    "  float low = min(c.r, min(c.g, c.b));\n"
    "  if (low < 0.0) c = Y + (c - Y) * (Y / (Y - low));\n"
    "\n"
    "  // The ground the colour sits in: a fine tooth and a slower unevenness.\n"
    "  float px = max(1.0, floor(uPx + 0.5));\n"
    "  vec2 q = gl_FragCoord.xy / px;\n"
    "  uint seed = uint(uSeed);\n"
    "  float tooth = cell(ivec2(q), seed) - 0.5;\n"
    "  float cloud = mottle(q / 13.0, seed + 17u) - 0.5;\n"
    "  c *= 1.0 + uGrain * (tooth + 0.35 * cloud);\n"
    "\n"
    "  // The shoulder. Mostly on the strongest channel, which keeps the hue; partly\n"
    "  // channel by channel, which lets the brightest light pale.\n"
    "  c = max(c, 0.0);\n"
    "  float top = max(c.r, max(c.g, c.b));\n"
    "  c = mix(c * ((1.0 - exp(-top)) / max(top, 1e-6)), 1.0 - exp(-c), 0.3);\n"
    "  c = mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));\n"
    "\n"
    "  uint n = pcg(uint(gl_FragCoord.x) + pcg(uint(gl_FragCoord.y) + pcg(uint(uFrame))));\n"
    "  uint m = pcg(n);\n"
    "  c += (float(n >> 8u) * INV24 + float(m >> 8u) * INV24 - 1.0) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"sun", P_NUM, 1.5},      {"speed", P_NUM, 1},     {"azimuth", P_NUM, 90},
    {"variety", P_NUM, 1},    {"field", P_NUM, 40},    {"haze", P_NUM, 0.1},
    {"g", P_NUM, 0.76},       {"ozone", P_NUM, 300},   {"altitude", P_NUM, 0},
    {"exposure", P_NUM, 0},   {"grain", P_NUM, 0.5},
};

static const RefDef REFS[] = {
    {100001, ""},
    {100001, "sun=-2 azimuth=180 variety=0"},
    {100001, "sun=-6 field=90 variety=0"},
    {100001, "sun=-6 field=90 variety=0 ozone=0"},
    {100001, "sun=2 azimuth=50 variety=0 haze=0.4"},
    {100001, "sun=-4 azimuth=60 variety=0 altitude=12 field=25"},
};

/* ─────────────────────────────── the model ──────────────────────────────── */

static double band_centre(int i) { return LAMBDA_MIN + (i + 0.5) * BAND_WIDTH; }

static double rayleigh_coefficient(double lambda) {
  double s = 550 / lambda;
  return (RAYLEIGH_TAU_550 / RAYLEIGH_HEIGHT) * s * s * s * s;
}

static double mie_extinction(double lambda, double tau550) {
  return (tau550 / MIE_HEIGHT) * pow(550 / lambda, ANGSTROM);
}

static const double OZONE_CROSS_SECTION[48] = {
    1.18e-27,  2.182e-28, 2.818e-28, 6.636e-28, 1.527e-27, 2.763e-27, 5.52e-27,  8.451e-27, 1.582e-26, 2.316e-26,
    3.669e-26, 4.924e-26, 7.752e-26, 9.016e-26, 1.48e-25,  1.602e-25, 2.139e-25, 2.755e-25, 3.091e-25, 3.5e-25,
    4.266e-25, 4.672e-25, 4.398e-25, 4.701e-25, 5.019e-25, 4.305e-25, 3.74e-25,  3.215e-25, 2.662e-25, 2.238e-25,
    1.852e-25, 1.473e-25, 1.209e-25, 9.423e-26, 7.455e-26, 6.566e-26, 5.105e-26, 4.15e-26,  4.228e-26, 3.237e-26,
    2.451e-26, 2.801e-26, 2.534e-26, 1.624e-26, 1.465e-26, 2.078e-26, 1.383e-26, 7.105e-27,
};

static double ozone_cross_section(double from, double to) {
  double sum = 0, width = 0;
  for (int k = 0; k < 48; k++) {
    double a = fmax(from, 360 + 10 * k), b = fmin(to, 370 + 10 * k);
    if (b > a) {
      sum += OZONE_CROSS_SECTION[k] * (b - a);
      width += b - a;
    }
  }
  return width > 0 ? sum / width : 0;
}

static double rayleigh_phase(double mu) { return (3 / (16 * M_PI)) * (1 + mu * mu); }

static double mie_phase(double mu, double g) {
  double g2 = g * g;
  double d = 1 + g2 - 2 * g * mu;
  return ((3 / (8 * M_PI)) * (1 - g2) * (1 + mu * mu)) / ((2 + g2) * d * sqrt(d));
}

static double erfcx_(double y) {
  if (y < 2) {
    double t = 1 / (1 + 0.3275911 * y);
    return t * (0.254829592 + t * (-0.284496736 + t * (1.421413741 + t * (-1.453152027 + t * 1.061405429))));
  }
  double f = y;
  for (int k = 12; k >= 1; k--) f = y + (0.5 * k) / f;
  return 0.5641895835477563 / f;
}

static double chapman(double x, double mu) {
  double s = sqrt(fmax(1e-6, 1 - mu * mu));
  return (sqrt(0.5 * M_PI * x) / s) * erfcx_((sqrt(0.5 * x) * mu) / s);
}

static double column(double H, double r, double mu) {
  double rho = exp(-(r - EARTH_RADIUS) / H);
  if (mu >= 0) return H * rho * chapman(r / H, mu);
  double rt = r * sqrt(1 - mu * mu);
  double rho_t = exp(-(rt - EARTH_RADIUS) / H);
  return H * (2 * rho_t * chapman(rt / H, 0) - rho * chapman(r / H, -mu));
}

static double chord(double rt, double h) {
  double top = EARTH_RADIUS + h;
  return sqrt(fmax(0, (top - rt) * (top + rt)));
}

static double linear_piece(double rt, double a, double b, double c0, double c1) {
  double m = 0.5 * (a + b);
  double ht = rt - EARTH_RADIUS;
  double ha = ht + (a * a) / (rt + sqrt(rt * rt + a * a));
  double hm = ht + (m * m) / (rt + sqrt(rt * rt + m * m));
  double hb = ht + (b * b) / (rt + sqrt(rt * rt + b * b));
  return ((b - a) / 6) * (6 * c0 + c1 * (ha + 4 * hm + hb));
}

static double ozone_partial(double rt, double S) {
  double a = fmin(chord(rt, OZONE_BASE), S);
  double b = fmin(chord(rt, OZONE_PEAK), S);
  double c = fmin(chord(rt, OZONE_TOP), S);
  double up = OZONE_PEAK - OZONE_BASE, down = OZONE_TOP - OZONE_PEAK;
  return linear_piece(rt, a, b, -OZONE_BASE / up, 1 / up) + linear_piece(rt, b, c, OZONE_TOP / down, -1 / down);
}

static double planck(double lambda, double temperature) {
  double l = lambda * 1e-9;
  return 1e-30 / (l * l * l * l * l) / expm1(0.014387769 / (l * temperature));
}

static double lobe(double lambda, double centre, double below, double above) {
  double t = (lambda - centre) * (lambda < centre ? below : above);
  return exp(-0.5 * t * t);
}

static double colour_matching(double l, int c) {
  if (c == 0)
    return 0.362 * lobe(l, 442.0, 0.0624, 0.0374) + 1.056 * lobe(l, 599.8, 0.0264, 0.0323) -
           0.065 * lobe(l, 501.1, 0.049, 0.0382);
  if (c == 1) return 0.821 * lobe(l, 568.8, 0.0213, 0.0247) + 0.286 * lobe(l, 530.9, 0.0613, 0.0322);
  return 1.217 * lobe(l, 437.0, 0.0845, 0.0278) + 0.681 * lobe(l, 459.0, 0.0385, 0.0725);
}

/* Mean of f over band i by Simpson's rule on 8 sub-intervals. f: 0..2 cmf*planck, 3 planck, 4 cmf y,
   5 rayleigh coefficient. */
static double band_fn(int which, double l) {
  switch (which) {
    case 0: case 1: case 2: return planck(l, SUN_TEMPERATURE) * colour_matching(l, which);
    case 3: return planck(l, SUN_TEMPERATURE);
    case 4: return colour_matching(l, 1);
    default: return rayleigh_coefficient(l);
  }
}

static double band_mean(int i, int which) {
  const int cuts = 8;
  double a = LAMBDA_MIN + i * BAND_WIDTH;
  double h = BAND_WIDTH / cuts;
  double sum = 0;
  for (int k = 0; k <= cuts; k++)
    sum += band_fn(which, a + k * h) * (k == 0 || k == cuts ? 1 : k % 2 ? 4 : 2);
  return sum / (3 * cuts);
}

typedef struct {
  double g, night;
  float rayleigh[BANDS], mie_scatter[BANDS], mie_extinct[BANDS], ozone[BANDS], flat[BANDS], ambient[BANDS];
  float weights[BANDS * 3];
} Air;

static void spectral_weights(Air *air) {
  double sun_y = 0, flat_y = 0, xyz[BANDS][3], sun[BANDS];
  for (int i = 0; i < BANDS; i++) {
    sun[i] = band_mean(i, 3);
    for (int c = 0; c < 3; c++) xyz[i][c] = band_mean(i, c);
    sun_y += xyz[i][1];
    flat_y += band_mean(i, 4);
  }
  for (int i = 0; i < BANDS; i++) {
    double x = xyz[i][0] / sun_y, y = xyz[i][1] / sun_y, z = xyz[i][2] / sun_y;
    air->weights[i * 3] = (float)(3.2404542 * x - 1.5371385 * y - 0.4985314 * z);
    air->weights[i * 3 + 1] = (float)(-0.969266 * x + 1.8760108 * y + 0.041556 * z);
    air->weights[i * 3 + 2] = (float)(0.0556434 * x - 0.2040259 * y + 1.0572252 * z);
    air->flat[i] = (float)(sun_y / (sun[i] * flat_y));
  }
}

static void set_air(Air *air, double haze, double g, double ozone, double night) {
  air->g = g;
  air->night = night;
  for (int i = 0; i < BANDS; i++) {
    double lambda = band_centre(i);
    air->rayleigh[i] = (float)band_mean(i, 5);
    double extinct = mie_extinction(lambda, haze);
    air->mie_extinct[i] = (float)extinct;
    air->mie_scatter[i] = (float)(MIE_ALBEDO * extinct);
    double sigma = ozone_cross_section(lambda - 0.5 * BAND_WIDTH, lambda + 0.5 * BAND_WIDTH);
    air->ozone[i] = (float)((sigma * ozone * DOBSON) / OZONE_THICKNESS);
  }
}

static double smoothstep_(double a, double b, double x) {
  double t = fmin(1, fmax(0, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}

static void sky_bands(const Air *air, double altitude, double sun_elevation, double vx, double vz, int steps,
                      double *out, int second) {
  const double R = EARTH_RADIUS;
  double r0 = R + altitude, top = R + ATMOSPHERE_TOP;
  double mu = vz;
  double sin_s = sin(sun_elevation), cos_s = cos(sun_elevation);
  double cos_theta = vx * cos_s + vz * sin_s;
  double b = r0 * mu;
  double T = -b + sqrt(b * b + top * top - r0 * r0);
  double phase_r = rayleigh_phase(cos_theta), phase_m = mie_phase(cos_theta, air->g);
  double view_r = column(RAYLEIGH_HEIGHT, r0, mu);
  double view_m = column(MIE_HEIGHT, r0, mu);
  double rt_view = r0 * sqrt(fmax(0, 1 - mu * mu));
  double view_o0 = ozone_partial(rt_view, b);

  for (int k = 0; k < BANDS; k++) out[k] = 0;
  for (int i = 0; i < steps; i++) {
    double u = (i + 0.5) / steps;
    double t = T * u * u;
    double dt = (2 * T * u) / steps;
    double grow = 2 * b * t + t * t;
    double rP = sqrt(r0 * r0 + grow);
    double hP = altitude + grow / (rP + r0);
    double rho_r = exp(-hP / RAYLEIGH_HEIGHT), rho_m = exp(-hP / MIE_HEIGHT);

    double d = r0 * sin_s + t * cos_theta;
    double rt = sqrt(fmax(0, rP * rP - d * d));
    double seen = 1, sun_r = 0, sun_m = 0, sun_o = 0;
    if (d >= 0) {
      double mu_s = d / rP;
      sun_r = RAYLEIGH_HEIGHT * rho_r * chapman(rP / RAYLEIGH_HEIGHT, mu_s);
      sun_m = MIE_HEIGHT * rho_m * chapman(rP / MIE_HEIGHT, mu_s);
      sun_o = ozone_partial(rt, 1e9) - ozone_partial(rt, d);
    } else {
      double ht = (hP * (rP + R) - d * d) / (rt + R);
      double penumbra = SUN_RADIUS * -d;
      seen = smoothstep_(-penumbra, penumbra, ht);
      if (seen <= 0 && !second) continue;
      if (seen > 0) {
        double mu_s = -d / rP;
        sun_r = RAYLEIGH_HEIGHT * (2 * exp(-ht / RAYLEIGH_HEIGHT) * chapman(rt / RAYLEIGH_HEIGHT, 0) -
                                   rho_r * chapman(rP / RAYLEIGH_HEIGHT, mu_s));
        sun_m = MIE_HEIGHT *
                (2 * exp(-ht / MIE_HEIGHT) * chapman(rt / MIE_HEIGHT, 0) - rho_m * chapman(rP / MIE_HEIGHT, mu_s));
        sun_o = ozone_partial(rt, 1e9) + ozone_partial(rt, -d);
      }
    }

    double mu_v = (b + t) / rP;
    double path_r = view_r - RAYLEIGH_HEIGHT * rho_r * chapman(rP / RAYLEIGH_HEIGHT, mu_v);
    double path_m = view_m - MIE_HEIGHT * rho_m * chapman(rP / MIE_HEIGHT, mu_v);
    double path_o = ozone_partial(rt_view, b + t) - view_o0;

    double w = seen * dt;
    for (int k = 0; k < BANDS; k++) {
      double back = exp(-(air->rayleigh[k] * path_r + air->mie_extinct[k] * path_m + air->ozone[k] * path_o));
      if (w > 0) {
        double there = exp(-(air->rayleigh[k] * sun_r + air->mie_extinct[k] * sun_m + air->ozone[k] * sun_o));
        out[k] += w * (air->rayleigh[k] * rho_r * phase_r + air->mie_scatter[k] * rho_m * phase_m) * there * back;
      }
      if (second) out[k] += dt * (air->rayleigh[k] * rho_r + air->mie_scatter[k] * rho_m) * air->ambient[k] * back;
    }
  }

  if (air->night > 0) {
    double kk = r0 / (EARTH_RADIUS + AIRGLOW_HEIGHT);
    double glow = air->night * (1 / sqrt(1 - kk * kk * (1 - mu * mu)));
    double view_o = ozone_partial(rt_view, 1e9) - view_o0;
    for (int k = 0; k < BANDS; k++) {
      double tau = air->rayleigh[k] * view_r + air->mie_extinct[k] * view_m + air->ozone[k] * view_o;
      out[k] += glow * air->flat[k] * exp(-tau);
    }
  }
}

static void sky_colour(const Air *air, double altitude, double sun_elevation, double azimuth, double elevation,
                       int steps, double rgb[3]) {
  double bands[BANDS];
  double c = cos(elevation);
  sky_bands(air, altitude, sun_elevation, c * cos(azimuth), sin(elevation), steps, bands, 1);
  rgb[0] = rgb[1] = rgb[2] = 0;
  for (int i = 0; i < BANDS; i++) {
    rgb[0] += bands[i] * air->weights[i * 3];
    rgb[1] += bands[i] * air->weights[i * 3 + 1];
    rgb[2] += bands[i] * air->weights[i * 3 + 2];
  }
}

static void set_skylight(Air *air, double altitude, double sun_elevation) {
  double sum[BANDS] = {0}, one[BANDS];
  for (int i = 0; i < SKYLIGHT_RINGS; i++) {
    double sin_e = (i + 0.5) / SKYLIGHT_RINGS;
    double cos_e = sqrt(1 - sin_e * sin_e);
    for (int j = 0; j < SKYLIGHT_SPOKES; j++) {
      double phi = ((j + 0.5) / SKYLIGHT_SPOKES) * M_PI;
      sky_bands(air, altitude, sun_elevation, cos_e * cos(phi), sin_e, 24, one, 0);
      for (int k = 0; k < BANDS; k++) sum[k] += one[k];
    }
  }
  for (int k = 0; k < BANDS; k++) air->ambient[k] = (float)(sum[k] / (2 * SKYLIGHT_RINGS * SKYLIGHT_SPOKES));
}

/* ─────────────────────────────── framing ────────────────────────────────── */

typedef struct { double top, span, min_azimuth; } Framing;

static Framing framing(double aspect, double field) {
  Framing f;
  if (aspect >= 1) {
    f.top = fmin(field, MAX_SPAN / aspect);
    f.span = f.top * aspect;
  } else {
    f.top = fmin(90, field / aspect);
    f.span = f.top * aspect;
  }
  f.min_azimuth = 0.5 * f.span + SUN_MARGIN;
  return f;
}

static double elevation_at(double v, double top) { return top * v * (HORIZON_STRETCH + (1 - HORIZON_STRETCH) * v); }

/* ───────────────────────────────── time ─────────────────────────────────── */

static const double SUN_PATH[SUN_PATH_N][2] = {
    {0, 24}, {0.08, 10}, {0.17, 4}, {0.33, 0}, {0.53, -4}, {0.73, -8}, {0.9, -12}, {1, -13.5},
};
static double SUN_SLOPES[SUN_PATH_N];
static double Q_DAY, Q_NIGHT;
static int tables_ready;

static double dusk_elevation(double q) {
  double x = fmin(1, fmax(0, q));
  int i = 0;
  while (i < SUN_PATH_N - 2 && x > SUN_PATH[i + 1][0]) i++;
  double x0 = SUN_PATH[i][0], y0 = SUN_PATH[i][1], x1 = SUN_PATH[i + 1][0], y1 = SUN_PATH[i + 1][1];
  double h = x1 - x0;
  double t = (x - x0) / h, t2 = t * t, t3 = t2 * t;
  return (2 * t3 - 3 * t2 + 1) * y0 + (t3 - 2 * t2 + t) * h * SUN_SLOPES[i] + (-2 * t3 + 3 * t2) * y1 +
         (t3 - t2) * h * SUN_SLOPES[i + 1];
}

static double dusk_fraction(double elevation) {
  double lo = 0, hi = 1;
  for (int i = 0; i < 50; i++) {
    double mid = 0.5 * (lo + hi);
    if (dusk_elevation(mid) > elevation) lo = mid;
    else hi = mid;
  }
  return 0.5 * (lo + hi);
}

static void init_tables(void) {
  if (tables_ready) return;
  double secant[SUN_PATH_N - 1];
  for (int i = 0; i < SUN_PATH_N - 1; i++)
    secant[i] = (SUN_PATH[i + 1][1] - SUN_PATH[i][1]) / (SUN_PATH[i + 1][0] - SUN_PATH[i][0]);
  for (int i = 0; i < SUN_PATH_N; i++) SUN_SLOPES[i] = 0;
  for (int i = 1; i < SUN_PATH_N - 1; i++) {
    double h0 = SUN_PATH[i][0] - SUN_PATH[i - 1][0];
    double h1 = SUN_PATH[i + 1][0] - SUN_PATH[i][0];
    SUN_SLOPES[i] = secant[i - 1] * secant[i] <= 0
                        ? 0
                        : (3 * (h0 + h1)) / ((2 * h1 + h0) / secant[i - 1] + (h1 + 2 * h0) / secant[i]);
  }
  Q_DAY = dusk_fraction(CHANGE_ABOVE);
  Q_NIGHT = dusk_fraction(CHANGE_BELOW);
  tables_ready = 1;
}

static void day_numbers(uint32_t seed, long long k, double out[2]) {
  uint32_t lo = (uint32_t)k;
  uint32_t hi = (uint32_t)(int32_t)floor((double)k / 4294967296.0);
  uint32_t a = ss_hash32((seed ^ 0x9e3779b9u) + lo * 0x632be5abu + hi * 0x7f4a7c15u);
  uint32_t b = ss_hash32(a ^ 0x243f6a88u);
  out[0] = a / 4294967296.0;
  out[1] = b / 4294967296.0;
}

typedef struct { double sun, azimuth, haze; } Moment;

static void day_of(const Params *p, uint32_t seed, long long k, double min_azimuth, double *azimuth, double *haze) {
  double ab[2];
  day_numbers(seed, k, ab);
  double variety = P_num(p, "variety");
  double az = P_num(p, "azimuth") + variety * 180 * (2 * ab[0] - 1);
  az -= 360 * floor(az / 360);
  *azimuth = fmin(360 - min_azimuth, fmax(min_azimuth, az));
  *haze = fmin(HAZE_LIMIT, P_num(p, "haze") * pow(HAZE_RANGE, variety * (2 * ab[1] - 1)));
}

static double smoother(double t) {
  double x = fmin(1, fmax(0, t));
  return x * x * x * (x * (x * 6 - 15) + 10);
}

static Moment moment_at(const Params *p, uint32_t seed, double time, double min_azimuth) {
  double start = dusk_fraction(fmin(SUN_PATH[0][1], fmax(SUN_PATH[SUN_PATH_N - 1][1], P_num(p, "sun"))));
  double clock = (P_num(p, "speed") * time) / HALF_DAY + start;
  long long half = (long long)floor(clock);
  double fraction = clock - half;
  int dusk = half % 2 == 0;
  double q = dusk ? fraction : 1 - fraction;
  Moment m;
  m.sun = dusk_elevation(q);
  double q_in = dusk ? Q_DAY : 1 - Q_NIGHT;
  double q_out = dusk ? 1 - Q_NIGHT : Q_DAY;
  long long from = half;
  double s = 0;
  if (fraction < q_in) {
    from = half - 1;
    s = smoother(0.5 + (0.5 * fraction) / q_in);
  } else if (fraction > 1 - q_out) {
    s = smoother((0.5 * (fraction - (1 - q_out))) / q_out);
  }
  double az_a, hz_a;
  day_of(p, seed, from, min_azimuth, &az_a, &hz_a);
  if (s == 0) {
    m.azimuth = az_a;
    m.haze = hz_a;
    return m;
  }
  double az_b, hz_b;
  day_of(p, seed, from + 1, min_azimuth, &az_b, &hz_b);
  m.azimuth = az_a + (az_b - az_a) * s;
  m.haze = hz_a + (hz_b - hz_a) * s;
  return m;
}

/* ─────────────────────────────── exposure ───────────────────────────────── */

static double exposure_at(const Air *air, double altitude, const Moment *m, const Framing *fr, double stops) {
  static const double MU[3] = {0.15, 0.5, 0.85};
  static const double MV[4] = {0.1, 0.32, 0.56, 0.84};
  double sum = 0, peak = 0;
  for (int j = 0; j < 4; j++) {
    double elevation = elevation_at(MV[j], fr->top) * DEG;
    for (int i = 0; i < 3; i++) {
      double azimuth = (m->azimuth + (MU[i] - 0.5) * fr->span) * DEG;
      double rgb[3];
      sky_colour(air, altitude, m->sun * DEG, azimuth, elevation, 24, rgb);
      double y = fmax(1e-12, 0.2126729 * rgb[0] + 0.7151522 * rgb[1] + 0.072175 * rgb[2]);
      sum += log(y);
      peak = fmax(peak, y);
    }
  }
  double mean = exp(sum / 12);
  double follow = (DAY_TONE / DAY_LEVEL) * pow(mean / DAY_LEVEL, -ADAPTATION);
  double hold = PEAK_TONE / peak;
  return pow(2, stops) / sqrt(1 / (follow * follow) + 1 / (hold * hold));
}

/* ─────────────────────────────── artwork ────────────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  GLuint sky_prog, present_prog, tex, fbo;
  int size[3];
  long computed;
  Air air;
  Moment moment;
  Framing frame;
  double exposure;
} State;

static void release(State *s) {
  if (s->fbo) glDeleteFramebuffers(1, &s->fbo);
  if (s->tex) glDeleteTextures(1, &s->tex);
  s->fbo = 0;
  s->tex = 0;
}

static void allocate(State *s) {
  release(s);
  const int *b = BUFFER[s->ctx->quality];
  s->size[0] = b[0];
  s->size[1] = b[1];
  s->size[2] = b[2];
  s->tex = ss_texture(s->size[0], s->size[1], GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->fbo = ss_fbo(s->tex);
  s->computed = -1;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  init_tables();
  spectral_weights(&s->air);
  size_t n = strlen(BUFFER_HEAD) + strlen(SKY) + strlen(BUFFER_TAIL) + 1;
  char *src = malloc(n);
  strcpy(src, BUFFER_HEAD);
  strcat(src, SKY);
  strcat(src, BUFFER_TAIL);
  s->sky_prog = ss_program(SS_FULLSCREEN_VERTEX, src);
  free(src);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
  allocate(s);
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void settle(State *s, long step) {
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  s->frame = framing((double)c->w / c->h, P_num(p, "field"));
  s->moment = moment_at(p, c->seed, step * c->timestep, s->frame.min_azimuth);
  double altitude = P_num(p, "altitude");
  set_air(&s->air, s->moment.haze, P_num(p, "g"), P_num(p, "ozone"), NIGHT_LEVEL);
  set_skylight(&s->air, fmax(altitude, AMBIENT_HEIGHT), s->moment.sun * DEG);
  s->exposure = exposure_at(&s->air, altitude, &s->moment, &s->frame, P_num(p, "exposure"));
}

#define LOC(prog, name) glGetUniformLocation(prog, name)

static void sky_uniforms(State *s, GLuint prog, int steps) {
  const Params *p = &s->ctx->params;
  const Air *air = &s->air;
  double sun = s->moment.sun * DEG;
  glUniform1f(LOC(prog, "uAltitude"), (float)P_num(p, "altitude"));
  glUniform2f(LOC(prog, "uSun"), (float)sin(sun), (float)cos(sun));
  glUniform1f(LOC(prog, "uAzimuth"), (float)(s->moment.azimuth * DEG));
  glUniform1f(LOC(prog, "uSpan"), (float)(s->frame.span * DEG));
  glUniform1f(LOC(prog, "uTop"), (float)(s->frame.top * DEG));
  glUniform1f(LOC(prog, "uG"), (float)air->g);
  glUniform1f(LOC(prog, "uNight"), (float)air->night);
  glUniform1f(LOC(prog, "uExposure"), (float)s->exposure);
  glUniform1i(LOC(prog, "uSteps"), steps);
  glUniform4fv(LOC(prog, "uRayleigh[0]"), 4, air->rayleigh);
  glUniform4fv(LOC(prog, "uMieS[0]"), 4, air->mie_scatter);
  glUniform4fv(LOC(prog, "uMieE[0]"), 4, air->mie_extinct);
  glUniform4fv(LOC(prog, "uOzone[0]"), 4, air->ozone);
  glUniform4fv(LOC(prog, "uFlat[0]"), 4, air->flat);
  glUniform4fv(LOC(prog, "uAmbient[0]"), 4, air->ambient);
  glUniform3fv(LOC(prog, "uWeights[0]"), BANDS, air->weights);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  long step = (f->frame / STRIDE) * STRIDE;
  int stale = step != s->computed;
  if (stale) {
    settle(s, step);
    s->computed = step;
  }
  glDisable(GL_BLEND);
  glBindVertexArray(ss_empty_vao);

  if (stale) {
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbo);
    glViewport(0, 0, s->size[0], s->size[1]);
    glUseProgram(s->sky_prog);
    glUniform2f(LOC(s->sky_prog, "uSize"), (float)s->size[0], (float)s->size[1]);
    sky_uniforms(s, s->sky_prog, s->size[2]);
    ss_fullscreen();
  }

  GLuint u = s->present_prog;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glUseProgram(u);
  glUniform2f(LOC(u, "uResolution"), (float)c->w, (float)c->h);
  glUniform1f(LOC(u, "uGrain"), (float)(GRAIN_DEPTH * P_num(p, "grain")));
  glUniform1f(LOC(u, "uPx"), (float)((c->w < c->h ? c->w : c->h) / 900.0));
  glUniform1i(LOC(u, "uSeed"), (int)c->seed);
  glUniform1i(LOC(u, "uFrame"), (int)(f->frame % 61));
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->tex);
  glUniform1i(LOC(u, "uSky"), 0);
  glUniform2f(LOC(u, "uSize"), (float)s->size[0], (float)s->size[1]);
  ss_fullscreen();
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate(s); /* quality may have changed; the framing follows the aspect */
}

static void destroy(void *vs) {
  State *s = vs;
  release(s);
  glDeleteProgram(s->sky_prog);
  glDeleteProgram(s->present_prog);
}

const ArtDesc ART = {
    .id = "056",
    .slug = "the-colour-of-air",
    .title = "The Colour of Air",
    .title_ko = "공기의 빛깔",
    .statement =
        "Air has no colour. A flask of it is as clear as glass, and from a hundred kilometres "
        "up the sky overhead is black. What we call the blue of the sky is sunlight that was "
        "on its way somewhere else and was turned aside by the molecules of the air, and the "
        "molecules turn blue light aside about five times as readily as red. So every part of "
        "the sky is a sum over a road: how much air the light met before it was turned, how "
        "much it met afterwards, and what was taken from it along the way. Overhead at noon "
        "the road is short and the sum is blue. Towards a sun on the horizon the road runs "
        "through nearly forty thicknesses of air and only the red arrives. After sunset the "
        "light comes in over the edge of the Earth, crosses the ozone layer nearly edge-on and "
        "loses its orange, and the zenith goes a blue that scattering alone would not give it. "
        "This piece computes that sum and hangs the result as a field of colour, with nothing "
        "in it but the air.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
