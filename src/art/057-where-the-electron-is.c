/*
 * 057 Where the Electron Is — port of gallery/src/artworks/057-where-the-electron-is (v1.0.0).
 * Renderer: CPU sampling of |psi|^2 of exact hydrogen eigenstates and their superpositions
 * (hydrogen.ts) into a ring of position measurements; a paper fragment shader, then the
 * ring drawn as multiplied point sprites.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#ifndef GL_PROGRAM_POINT_SIZE
#define GL_PROGRAM_POINT_SIZE 0x8642
#endif

/* ─────────────────────────────── hydrogen.ts ─────────────────────────────── */
#define RYDBERG_EV 13.605693122994
#define RYDBERG_INFINITY 10973731.56816
#define ELECTRON_PROTON_MASS_RATIO (1 / 1836.15267343)
#define REDUCED_MASS (1 / (1 + ELECTRON_PROTON_MASS_RATIO))
#define RYDBERG_HYDROGEN (RYDBERG_INFINITY * REDUCED_MASS)
#define FINE_STRUCTURE 7.2973525693e-3
#define ATOMIC_TIME 2.4188843265857e-17
#define N_LIMIT 6
#define N_STATES 91 /* states with n <= 6 */
#define CDF_CELLS 1024
#define QUAD_N 16
#define QUAD_PHI 32

/* ──────────────────────────────── artwork.ts ─────────────────────────────── */
#define MAX_STAINS 4
#define FRAME_SHARE 0.4
#define EXTENT_QUANTILE 0.95
#define H_ALPHA_EV 1.8887
#define REBIRTH_SECONDS 5.0
#define TURN_PERIOD 110.0

enum { PH_DWELL, PH_TRANSITION, PH_REBIRTH };

static const char *PAPER =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform vec2 uRes;\n"
    "uniform vec3 uPaper;\n"
    "uniform float uFrame;\n"
    "uniform vec4 uStain[4];   // centre (short side = 1, origin at the middle), radius, strength\n"
    "uniform vec4 uTint[4];    // colour, seed\n"
    "uniform float uWet[4];    // 1 just landed, 0 dry\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float hash(ivec2 p) {\n"
    "  return float(pcg(uint(p.x + 32768) + pcg(uint(p.y + 32768)))) * (1.0 / 4294967295.0);\n"
    "}\n"
    "float vnoise(vec2 p) {\n"
    "  ivec2 i = ivec2(floor(p));\n"
    "  vec2 f = fract(p);\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  float a = hash(i), b = hash(i + ivec2(1, 0)), c = hash(i + ivec2(0, 1)), d = hash(i + ivec2(1, 1));\n"
    "  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
    "}\n"
    "float fbm(vec2 p) {\n"
    "  float s = 0.0, a = 0.5;\n"
    "  for (int k = 0; k < 4; k++) {\n"
    "    s += a * vnoise(p);\n"
    "    p = p * 2.03 + 17.3;\n"
    "    a *= 0.5;\n"
    "  }\n"
    "  return s / 0.9375 - 0.5;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  float md = min(uRes.x, uRes.y);\n"
    "  vec2 u = (gl_FragCoord.xy - 0.5 * uRes) / md;\n"
    "\n"
    "  float mottle = fbm(u * 2.6 + 40.0);\n"
    "  float cloud = fbm(u * 9.0 + 90.0);\n"
    "  float tooth = vnoise(u * 430.0 + 300.0) - 0.5;\n"
    "  float fibre = vnoise(vec2(u.x * 60.0 + 3.0 * cloud, u.y * 700.0) + 500.0) - 0.5;\n"
    "  float fine = hash(ivec2(gl_FragCoord.xy)) - 0.5;\n"
    "  vec3 col = uPaper * (1.0 + 0.05 * mottle + 0.03 * cloud + 0.035 * tooth + 0.022 * fibre + 0.012 * fine);\n"
    "\n"
    "  for (int i = 0; i < 4; i++) {\n"
    "    vec4 s = uStain[i];\n"
    "    if (s.w < 0.002) continue;\n"
    "    vec2 q = (u - s.xy) / s.z;\n"
    "    float len = length(q);\n"
    "    if (len > 1.9) continue;\n"
    "    float seed = uTint[i].w;\n"
    "    float lobes = fbm(q * 1.5 + seed);\n"
    "    float frill = fbm(q * 5.5 + seed * 1.7 + 30.0);\n"
    "    float d = len * (1.0 + 0.7 * lobes + 0.2 * frill);\n"
    "    float kind = step(1.5, uWet[i]);          // 1: a photon the eye cannot see\n"
    "    float wet = uWet[i] - 2.0 * kind;\n"
    "    float edge = mix(0.05, 0.4, wet);\n"
    "    float body = 1.0 - smoothstep(1.0 - edge, 1.0, d);\n"
    "    // Pigment gathers at the rim as the wash dries, and settles into the tooth of the paper.\n"
    "    float rim = smoothstep(0.35, 1.0 - 0.5 * edge, d) * (1.0 - 0.8 * wet);\n"
    "    float pool = 0.42 + 0.7 * rim + 0.7 * frill + 0.5 * tooth - 0.25 * fibre;\n"
    "    // Water without pigment leaves only its tide line.\n"
    "    float line = smoothstep(0.72, 1.0 - 0.6 * edge, d) * (1.0 - 0.7 * wet);\n"
    "    pool = mix(pool, 0.12 + 1.1 * line + 0.3 * tooth, kind);\n"
    "    float a = clamp(s.w * body * pool, 0.0, 1.0);\n"
    "    col *= mix(vec3(1.0), uTint[i].rgb, a);\n"
    "  }\n"
    "\n"
    "  // The plate mark of an intaglio print: a faint tone inside, a bevel pressed into the sheet.\n"
    "  vec2 b = abs(u) - (0.5 * uRes / md - 0.05);\n"
    "  float box = length(max(b, 0.0)) + min(max(b.x, b.y), 0.0);\n"
    "  vec2 normal = b.x > b.y ? vec2(sign(u.x), 0.0) : vec2(0.0, sign(u.y));\n"
    "  col *= 1.0 - 0.022 * (1.0 - smoothstep(-0.0015, 0.0015, box));\n"
    "  col *= 1.0 + 0.05 * dot(normal, vec2(-0.6, 0.8)) * exp(-(box * box) / (0.0022 * 0.0022));\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  col *= 1.0 - 0.1 * smoothstep(0.12, 0.62, dot(v, v));\n"
    "  col += (hash(ivec2(gl_FragCoord.xy) + ivec2(int(uFrame) * 17, 7)) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

static const char *DOT_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec3 aPos;\n"
    "uniform mat3 uRot;\n"
    "uniform vec2 uCentre;\n"
    "uniform vec2 uScale;       // clip units per a0\n"
    "uniform float uInvExtent;\n"
    "uniform float uHead;\n"
    "uniform float uCount;\n"
    "uniform float uFadeIn;\n"
    "uniform float uSize;\n"
    "uniform float uDepth;\n"
    "uniform float uSlab;       // 1/(2s^2) of the plane of focus, in extents\n"
    "out float vAlpha;\n"
    "out float vSize;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec3 p = uRot * aPos;\n"
    "  float id = float(gl_VertexID);\n"
    "  float age = mod(uHead - 1.0 - id + uCount, uCount);   // 0: the newest dot\n"
    "  float fade = smoothstep(0.0, uFadeIn, age + 1.0) * (1.0 - smoothstep(0.55 * uCount, uCount, age));\n"
    "  uint h = pcg(uint(gl_VertexID) + 977u);\n"
    "  float r1 = float(h & 0xffffu) / 65535.0;\n"
    "  float r2 = float(h >> 16u) / 65535.0;\n"
    "  float zn = clamp(p.z * uInvExtent, -1.3, 1.3);\n"
    "  // Dots near the plane through the nucleus that faces the viewer are inked in full;\n"
    "  // the rest of the cloud is there, but faint, so that the nodes stay bare paper.\n"
    "  float focus = exp(-zn * zn * uSlab);\n"
    "  float size = uSize * (0.74 + 0.5 * r1 * r1) * (1.0 + 0.38 * uDepth * zn) * (0.55 + 0.45 * fade) * (0.62 + 0.38 * focus);\n"
    "  float alpha = (0.62 + 0.38 * r2) * (1.0 + 0.55 * uDepth * zn) * fade * (0.1 + 0.9 * focus);\n"
    "  // A dot cannot be drawn smaller than a pixel: keep its ink instead.\n"
    "  float drawn = max(size, 1.25);\n"
    "  alpha *= (size * size) / (drawn * drawn);\n"
    "  vAlpha = min(alpha, 1.0);\n"
    "  vSize = drawn;\n"
    "  gl_Position = vec4(uCentre + p.xy * uScale, 0.0, 1.0);\n"
    "  gl_PointSize = drawn + 1.0;\n"
    "}\n";

static const char *DOT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec3 uInk;\n"
    "in float vAlpha;\n"
    "in float vSize;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float r = length(gl_PointCoord - 0.5) * (vSize + 1.0);\n"
    "  float a = vAlpha * (1.0 - smoothstep(0.5 * vSize - 0.5, 0.5 * vSize + 0.5, r));\n"
    "  // Multiplied onto the sheet: ink darkens paper, and ink on ink goes darker still.\n"
    "  o = vec4(mix(vec3(1.0), uInk, a), 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"levels", P_NUM, 5},      {"visible", P_NUM, 0.5}, {"dwell", P_NUM, 14},   {"transition", P_NUM, 9},
    {"beat", P_NUM, 0.35},     {"life", P_NUM, 7},      {"turn", P_NUM, 1},     {"dots", P_NUM, 90000},
    {"size", P_NUM, 1},        {"depth", P_NUM, 0.7},   {"section", P_NUM, 0.6}, {"follow", P_NUM, 0.75},
    {"stain", P_NUM, 0.7},     {"ink", P_STR, 0, "indigo"},
};

static const RefDef REFS[] = {
    {191300, ""},
    {191300, ""},
    {13, ""},
    {24, ""},
    {11, ""},
    {191300, "levels=6 section=0.9 ink=sumi"},
};

typedef struct { const char *id, *paper, *ink; } PaperDef;
static const PaperDef PAPERS[] = {
    {"indigo", "#ece6d6", "#161f3d"},
    {"sumi", "#ebe7de", "#12110f"},
    {"sepia", "#efe5cf", "#3a2114"},
    {"graphite", "#dfe1dd", "#22262b"},
};

/* ──────────────────────────── special functions ──────────────────────────── */

static double FACT[41];

static double binomial(int a, int b) {
  if (b < 0 || b > a) return 0;
  return FACT[a] / (FACT[b] * FACT[a - b]);
}

static double legendre(int l, int m, double x) {
  double pmm = 1;
  if (m > 0) {
    double s = sqrt(fmax(0, (1 - x) * (1 + x)));
    double f = 1;
    for (int i = 1; i <= m; i++) {
      pmm *= -f * s;
      f += 2;
    }
  }
  if (l == m) return pmm;
  double pm1 = x * (2 * m + 1) * pmm;
  if (l == m + 1) return pm1;
  double p = 0;
  for (int k = m + 2; k <= l; k++) {
    p = (x * (2 * k - 1) * pm1 - (k + m - 1) * pmm) / (k - m);
    pmm = pm1;
    pm1 = p;
  }
  return p;
}

static double harmonic_norm(int l, int m) {
  int am = abs(m);
  return sqrt(((2 * l + 1) / (4 * M_PI)) * (FACT[l - am] / FACT[l + am]));
}

static double radial_norm(int n, int l) {
  return sqrt((pow(2.0 / n, 3) * FACT[n - l - 1]) / (2 * n * FACT[n + l]));
}

static double QX[QUAD_N], QW[QUAD_N];

static void gauss_legendre(void) {
  int count = QUAD_N;
  for (int i = 0; i < count; i++) {
    double z = cos((M_PI * (i + 0.75)) / (count + 0.5));
    double dp = 1;
    for (int it = 0; it < 60; it++) {
      double p0 = 1, p1 = z;
      for (int k = 2; k <= count; k++) {
        double p2 = ((2 * k - 1) * z * p1 - (k - 1) * p0) / k;
        p0 = p1;
        p1 = p2;
      }
      dp = (count * (z * p1 - p0)) / (z * z - 1);
      double dz = p1 / dp;
      z -= dz;
      if (fabs(dz) < 1e-15) break;
    }
    QX[i] = z;
    QW[i] = 2 / ((1 - z * z) * dp * dp);
  }
}

static double energy_ev(int n, int reduced) { return (-RYDBERG_EV * (reduced ? REDUCED_MASS : 1)) / (n * n); }
static double energy_h(int n) { return -0.5 / (n * n); }

static double vacuum_wavelength_nm(int low, int high) {
  return 1e9 / (RYDBERG_HYDROGEN * (1.0 / (low * low) - 1.0 / (high * high)));
}

static double air_index(double vacuum_nm) {
  double s2 = pow(1000 / vacuum_nm, 2);
  return 1 + 1e-8 * (8342.13 + 2406030 / (130 - s2) + 15997 / (38.9 - s2));
}

static double air_wavelength_nm(int low, int high) {
  double v = vacuum_wavelength_nm(low, high);
  return v / air_index(v);
}

static double lobe(double x, double mean, double below, double above) {
  double t = (x - mean) / (x < mean ? below : above);
  return exp(-0.5 * t * t);
}

static void wavelength_to_rgb(double nm, float out[3]) {
  double x = 1.056 * lobe(nm, 599.8, 37.9, 31.0) + 0.362 * lobe(nm, 442.0, 16.0, 26.7) -
             0.065 * lobe(nm, 501.1, 20.4, 26.2);
  double y = 0.821 * lobe(nm, 568.8, 46.9, 40.5) + 0.286 * lobe(nm, 530.9, 16.3, 31.1);
  double z = 1.217 * lobe(nm, 437.0, 11.8, 36.0) + 0.681 * lobe(nm, 459.0, 26.0, 13.8);
  double c[3] = {3.2406 * x - 1.5372 * y - 0.4986 * z, -0.9689 * x + 1.8758 * y + 0.0415 * z,
                 0.0557 * x - 0.204 * y + 1.057 * z};
  double low = fmin(fmin(c[0], c[1]), fmin(c[2], 0));
  for (int i = 0; i < 3; i++) c[i] -= low;
  double high = fmax(c[0], fmax(c[1], c[2]));
  if (!(high > 1e-9)) {
    out[0] = out[1] = out[2] = 0;
    return;
  }
  for (int i = 0; i < 3; i++) {
    double v = c[i] / high;
    out[i] = (float)(v <= 0.0031308 ? 12.92 * v : 1.055 * pow(v, 1 / 2.4) - 0.055);
  }
}

/* ───────────────────────────────── orbitals ──────────────────────────────── */

struct Orbital;

typedef struct {
  struct Orbital *to;
  double rate, wavelength, photon_ev;
  int visible;
  double dipole[3];
} Channel;

typedef struct Orbital {
  int n, l, m, index;
  double poly[N_LIMIT];
  double survival[2 * N_LIMIT + 1];
  double r_max, theta_bound, angular;
  double cdf[CDF_CELLS + 1];
  int channels_ready, nch;
  Channel *ch;
} Orbital;

static Orbital *ORB[N_STATES];
static int hydrogen_ready;

static int state_index(int n, int l, int m) { return ((n - 1) * n * (2 * n - 1)) / 6 + l * l + l + m; }
static int state_count(int n) { return (n * (n + 1) * (2 * n + 1)) / 6; }

static double orb_radial(const Orbital *o, double r) {
  double sum = 0;
  for (int k = o->n - 1; k >= 0; k--) sum = sum * r + o->poly[k];
  return sum * exp(-r / o->n);
}

static double orb_radial_density(const Orbital *o, double r) {
  double R = orb_radial(o, r);
  return r * r * R * R;
}

static double orb_radial_cdf(const Orbital *o, double r) {
  if (r <= 0) return 0;
  double sum = 0;
  for (int j = 2 * o->n; j >= 0; j--) sum = sum * r + o->survival[j];
  return 1 - sum * exp((-2 * r) / o->n);
}

static double orb_radial_quantile(const Orbital *o, double u) {
  const double *cdf = o->cdf;
  if (u <= 0) return 0;
  if (u >= cdf[CDF_CELLS]) return o->r_max;
  int lo = 0, hi = CDF_CELLS;
  while (hi - lo > 1) {
    int mid = (lo + hi) >> 1;
    if (cdf[mid] <= u) lo = mid;
    else hi = mid;
  }
  double h = o->r_max / CDF_CELLS;
  double a = lo * h, b = a + h;
  double span = cdf[hi] - cdf[lo];
  double r = span > 0 ? a + (h * (u - cdf[lo])) / span : a + 0.5 * h;
  for (int it = 0; it < 8; it++) {
    double f = orb_radial_cdf(o, r) - u;
    if (f == 0) break;
    if (f > 0) b = r;
    else a = r;
    double d = orb_radial_density(o, r);
    double next = d > 0 ? r - f / d : NAN;
    if (!(next >= a && next <= b)) next = 0.5 * (a + b);
    double step = fabs(next - r);
    r = next;
    if (step < 1e-13 * o->r_max) break;
  }
  return r;
}

static double orb_harmonic(const Orbital *o, double mu, double phi) {
  double base = o->angular * legendre(o->l, abs(o->m), mu);
  if (o->m == 0) return base;
  return base * (o->m > 0 ? cos(o->m * phi) : sin(-o->m * phi));
}

static double orb_psi(const Orbital *o, double r, double mu, double phi) {
  return orb_radial(o, r) * orb_harmonic(o, mu, phi);
}

static Orbital *orbital_new(int n, int l, int m) {
  Orbital *o = calloc(1, sizeof *o);
  o->n = n;
  o->l = l;
  o->m = m;
  o->index = state_index(n, l, m);
  int k = n - l - 1, alpha = 2 * l + 1;
  double norm = radial_norm(n, l);
  for (int i = 0; i <= k; i++) {
    double c = ((i & 1 ? -1 : 1) * binomial(k + alpha, k - i)) / FACT[i];
    o->poly[l + i] = norm * pow(2.0 / n, l + i) * c;
  }
  double beta = 2.0 / n;
  double s[2 * N_LIMIT + 1] = {0};
  for (int i = 0; i < n; i++)
    for (int j = 0; j < n; j++) s[i + j + 2] += o->poly[i] * o->poly[j];
  double tail = 0;
  for (int j = 2 * n; j >= 0; j--) {
    tail += (s[j] * FACT[j]) / pow(beta, j + 1);
    o->survival[j] = (pow(beta, j) / FACT[j]) * tail;
  }
  o->r_max = 4 * n * n + 22 * n;
  o->cdf[0] = 0;
  for (int i = 1; i <= CDF_CELLS; i++)
    o->cdf[i] = fmax(o->cdf[i - 1], orb_radial_cdf(o, (i * o->r_max) / CDF_CELLS));
  int am = abs(m);
  double bound = 0;
  for (int i = 0; i <= 2000; i++) {
    double p = legendre(l, am, -1 + i / 1000.0);
    bound = fmax(bound, p * p);
  }
  o->theta_bound = bound * 1.002;
  o->angular = harmonic_norm(l, m) * (m == 0 ? 1 : (am & 1 ? -1 : 1) * 1.4142135623730951);
  return o;
}

static void hydrogen_init(void) {
  if (hydrogen_ready) return;
  FACT[0] = 1;
  for (int i = 1; i <= 40; i++) FACT[i] = FACT[i - 1] * i;
  gauss_legendre();
  for (int n = 1; n <= N_LIMIT; n++)
    for (int l = 0; l < n; l++)
      for (int m = -l; m <= l; m++) ORB[state_index(n, l, m)] = orbital_new(n, l, m);
  hydrogen_ready = 1;
}

static Orbital *orbital(int n, int l, int m) { return ORB[state_index(n, l, m)]; }

/* One position measurement in spherical coordinates: (r, cos theta, phi). */
static void sample_spherical(const Orbital *o, Rng *rng, double out[3]) {
  out[0] = orb_radial_quantile(o, rng_next(rng));
  int am = abs(o->m);
  double mu = 0;
  if (o->l == 0) {
    mu = 2 * rng_next(rng) - 1;
  } else {
    for (int tries = 0; tries < 4096; tries++) {
      mu = 2 * rng_next(rng) - 1;
      double p = legendre(o->l, am, mu);
      if (rng_next(rng) * o->theta_bound < p * p) break;
    }
  }
  double phi = SS_TAU * rng_next(rng);
  if (am > 0) {
    for (int tries = 0; tries < 4096; tries++) {
      double t = o->m > 0 ? cos(am * phi) : sin(am * phi);
      if (rng_next(rng) < t * t) break;
      phi = SS_TAU * rng_next(rng);
    }
  }
  out[1] = mu;
  out[2] = phi;
}

static void write_cartesian(const double s[3], float *out) {
  double r = s[0], mu = s[1];
  double st = sqrt(fmax(0, 1 - mu * mu));
  out[0] = (float)(r * st * cos(s[2]));
  out[1] = (float)(r * st * sin(s[2]));
  out[2] = (float)(r * mu);
}

static void orb_sample(const Orbital *o, Rng *rng, float *out) {
  double s[3];
  sample_spherical(o, rng, s);
  write_cartesian(s, out);
}

static void sample_superposition(const Orbital *a, const Orbital *b, double w, double cos_phase, Rng *rng,
                                 float *out) {
  if (w <= 0 || w >= 1) {
    orb_sample(w <= 0 ? a : b, rng, out);
    return;
  }
  double cross = 2 * sqrt(w * (1 - w)) * cos_phase;
  double s[3];
  int tries = 0;
  for (;;) {
    tries++;
    sample_spherical(rng_next(rng) < w ? b : a, rng, s);
    double pa = orb_psi(a, s[0], s[1], s[2]);
    double pb = orb_psi(b, s[0], s[1], s[2]);
    double mixture = (1 - w) * pa * pa + w * pb * pb;
    if (rng_next(rng) * 2 * mixture < mixture + cross * pa * pb || tries >= 256) break;
  }
  write_cartesian(s, out);
}

static double transfer_weight(double p) {
  if (p <= 0) return 0;
  if (p >= 1) return 1;
  double f0 = 1 / (1 + exp(-12 * (0 - 0.5)));
  double fp = 1 / (1 + exp(-12 * (p - 0.5)));
  return (fp - f0) / (1 - 2 * f0);
}

static double radial_integral(const Orbital *a, const Orbital *b, int power) {
  double beta = 1.0 / a->n + 1.0 / b->n;
  double sum = 0;
  for (int i = 0; i < a->n; i++) {
    if (a->poly[i] == 0) continue;
    for (int j = 0; j < b->n; j++) {
      int k = i + j + power;
      sum += (a->poly[i] * b->poly[j] * FACT[k]) / pow(beta, k + 1);
    }
  }
  return sum;
}

static void dipole(const Orbital *a, const Orbital *b, double out[3]) {
  double dx = 0, dy = 0, dz = 0;
  for (int i = 0; i < QUAD_N; i++) {
    double mu = QX[i];
    double st = sqrt(1 - mu * mu);
    for (int j = 0; j < QUAD_PHI; j++) {
      double phi = (SS_TAU * (j + 0.5)) / QUAD_PHI;
      double f = QW[i] * (SS_TAU / QUAD_PHI) * orb_harmonic(a, mu, phi) * orb_harmonic(b, mu, phi);
      dx += f * st * cos(phi);
      dy += f * st * sin(phi);
      dz += f * mu;
    }
  }
  double rad = radial_integral(a, b, 3);
  out[0] = dx * rad;
  out[1] = dy * rad;
  out[2] = dz * rad;
}

static double einstein_a(const Orbital *from, const Orbital *to) {
  double omega = (energy_h(from->n) - energy_h(to->n)) * REDUCED_MASS;
  if (!(omega > 0)) return 0;
  double d[3];
  dipole(to, from, d);
  double d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
  return ((4.0 / 3.0) * pow(FINE_STRUCTURE, 3) * pow(omega, 3) * d2) / ATOMIC_TIME;
}

static void decay_channels(Orbital *from) {
  if (from->channels_ready) return;
  int total = state_count(from->n - 1);
  from->ch = calloc(total > 0 ? total : 1, sizeof(Channel));
  from->nch = 0;
  for (int idx = 0; idx < total; idx++) {
    Orbital *to = ORB[idx];
    double d[3];
    dipole(to, from, d);
    double d2 = d[0] * d[0] + d[1] * d[1] + d[2] * d[2];
    if (d2 < 1e-18) continue;
    Channel *c = &from->ch[from->nch++];
    c->to = to;
    c->rate = einstein_a(from, to);
    c->wavelength = air_wavelength_nm(to->n, from->n);
    c->photon_ev = energy_ev(from->n, 1) - energy_ev(to->n, 1);
    c->visible = c->wavelength >= 380 && c->wavelength <= 750;
    c->dipole[0] = d[0];
    c->dipole[1] = d[1];
    c->dipole[2] = d[2];
  }
  from->channels_ready = 1;
}

static Channel *choose_decay(Orbital *from, double u, double boost) {
  decay_channels(from);
  if (from->nch == 0) return NULL;
  double total = 0;
  for (int i = 0; i < from->nch; i++) total += from->ch[i].rate * (from->ch[i].visible ? boost : 1);
  double x = u * total;
  for (int i = 0; i < from->nch; i++) {
    x -= from->ch[i].rate * (from->ch[i].visible ? boost : 1);
    if (x < 0) return &from->ch[i];
  }
  return &from->ch[from->nch - 1];
}

static Orbital *choose_excited(double u, int n_max) {
  const int n_min = 3;
  int first = state_count(n_min - 1);
  int count = state_count(n_max) - first;
  int target = first + (int)fmin(count - 1, floor(u * count));
  if (target >= 0 && target < N_STATES) return ORB[target];
  return orbital(n_min, 0, 0);
}

static void sample_photon_direction(const double axis[3], Rng *rng, double out[3]) {
  double norm = sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
  if (norm == 0) norm = 1;
  for (int tries = 0; tries < 256; tries++) {
    double z = 2 * rng_next(rng) - 1;
    double phi = SS_TAU * rng_next(rng);
    double s = sqrt(1 - z * z);
    out[0] = s * cos(phi);
    out[1] = s * sin(phi);
    out[2] = z;
    double c = (out[0] * axis[0] + out[1] * axis[1] + out[2] * axis[2]) / norm;
    if (rng_next(rng) < 1 - c * c) return;
  }
}

/* ──────────────────────────────── the work ───────────────────────────────── */

typedef struct {
  double dx, dy, reach, radius, r, g, b, seed, strength, age;
  int live, pigment;
} Stain;

typedef struct {
  const ArtCtx *ctx;
  GLuint paper_prog, dot_prog, dot_vao, dot_buf;
  int allocated;

  float *positions;
  int capacity, head, pending;

  Rng rng;
  Orbital *current, *incoming;
  Channel *channel;
  int phase;
  long steps, length;
  double weight, beat, beat_rate;
  int emitted;
  double carry, rate, log_extent, log_reference, azimuth, clock;
  Stain stains[MAX_STAINS];
  float rot[9];
} State;

static double round_js(double x) { return floor(x + 0.5); }

static double extent_of(const Orbital *o) { return log(orb_radial_quantile(o, EXTENT_QUANTILE)); }

static int dot_count(const State *s) {
  Quality q = s->ctx->quality;
  double share = q == Q_LOW ? 0.45 : q == Q_MEDIUM ? 0.7 : 1;
  return (int)fmax(2000, round_js(P_num(&s->ctx->params, "dots") * share));
}

static double numv(const State *s, const char *k) { return P_num(&s->ctx->params, k); }

static void reset(State *s) {
  const ArtCtx *c = s->ctx;
  rng_init(&s->rng, c->seed);
  int levels = (int)numv(s, "levels");
  if (levels < 1) levels = 1;
  if (levels > N_LIMIT) levels = N_LIMIT;
  double widest = 0;
  for (int i = 0; i < state_count(levels); i++) widest = fmax(widest, extent_of(ORB[i]));
  s->log_reference = widest;

  int cap = dot_count(s);
  if (cap != s->capacity || !s->positions) {
    free(s->positions);
    s->positions = calloc((size_t)cap * 3, sizeof(float));
  }
  s->capacity = cap;
  s->current = choose_excited(rng_next(&s->rng), levels);
  s->channel = NULL;
  s->incoming = NULL;
  for (int i = 0; i < s->capacity; i++) orb_sample(s->current, &s->rng, s->positions + 3 * i);
  s->head = 0;
  s->pending = s->capacity;

  s->phase = PH_DWELL;
  s->length = (long)fmax(1, round_js(numv(s, "dwell") / c->timestep));
  s->steps = (long)round_js(s->length * (0.5 + 0.2 * rng_next(&s->rng)));
  s->weight = 0;
  s->beat = 0;
  s->beat_rate = 0;
  s->emitted = 0;
  s->carry = 0;
  s->rate = s->capacity / numv(s, "life");
  s->log_extent = extent_of(s->current);
  s->azimuth = SS_TAU * rng_next(&s->rng);
  s->clock = 0;
  for (int i = 0; i < MAX_STAINS; i++) {
    s->stains[i].live = 0;
    s->stains[i].strength = 0;
  }
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  hydrogen_init();
  s->paper_prog = ss_program(SS_FULLSCREEN_VERTEX, PAPER);
  s->dot_prog = ss_program(DOT_VERTEX, DOT_FRAGMENT);
  glGenVertexArrays(1, &s->dot_vao);
  glGenBuffers(1, &s->dot_buf);
  glBindVertexArray(s->dot_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->dot_buf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 0, 0);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  for (int i = 0; i < MAX_STAINS; i++) {
    Stain *st = &s->stains[i];
    memset(st, 0, sizeof *st);
    st->radius = 1;
    st->r = st->g = st->b = 1;
    st->pigment = 1;
  }
  s->allocated = 0;
  reset(s);
}

static void begin_next(State *s) {
  double dt = s->ctx->timestep;
  s->steps = 0;
  s->emitted = 0;
  double boost = pow(10, 4 * numv(s, "visible"));
  Channel *ch = choose_decay(s->current, rng_next(&s->rng), boost);
  if (ch) {
    s->phase = PH_TRANSITION;
    s->channel = ch;
    s->length = (long)fmax(1, round_js(numv(s, "transition") / dt));
    s->beat = 0;
    s->beat_rate = fmin(2.4, fmax(0.55, sqrt(ch->photon_ev / H_ALPHA_EV)));
  } else {
    s->phase = PH_REBIRTH;
    s->incoming = choose_excited(rng_next(&s->rng), (int)numv(s, "levels"));
    s->length = (long)fmax(1, round_js(REBIRTH_SECONDS / dt));
  }
}

static void settle(State *s, Orbital *state) {
  s->current = state;
  s->channel = NULL;
  s->incoming = NULL;
  s->phase = PH_DWELL;
  s->steps = 0;
  s->weight = 0;
  s->length = (long)fmax(1, round_js((numv(s, "dwell") * (0.8 + 0.4 * rng_next(&s->rng))) / s->ctx->timestep));
}

static void update_rotation(State *s, double azimuth) {
  double lean = 0.62 + 0.3 * sin(0.37 * azimuth + 1.1);
  double ca = cos(azimuth), sa = sin(azimuth), cb = cos(lean), sb = sin(lean);
  float *m = s->rot;
  m[0] = (float)ca;
  m[1] = 0;
  m[2] = (float)-sa;
  m[3] = (float)(-sa * cb);
  m[4] = (float)sb;
  m[5] = (float)(-ca * cb);
  m[6] = (float)(sa * sb);
  m[7] = (float)cb;
  m[8] = (float)(ca * sb);
}

static void emit_photon(State *s, const Channel *ch) {
  double k[3];
  sample_photon_direction(ch->dipole, &s->rng, k);
  update_rotation(s, s->azimuth);
  const float *m = s->rot;
  double sx = m[0] * k[0] + m[3] * k[1] + m[6] * k[2];
  double sy = m[1] * k[0] + m[4] * k[1] + m[7] * k[2];
  Stain *slot = &s->stains[0];
  for (int i = 0; i < MAX_STAINS; i++) {
    Stain *st = &s->stains[i];
    if (!st->live) {
      slot = st;
      break;
    }
    if (st->age > slot->age) slot = st;
  }
  slot->live = 1;
  slot->age = 0;
  slot->dx = sx;
  slot->dy = sy;
  slot->reach = 0.2 + 0.1 * rng_next(&s->rng);
  slot->radius = 0.17 + 0.07 * rng_next(&s->rng);
  slot->pigment = ch->visible;
  slot->seed = 100 * rng_next(&s->rng);
  if (ch->visible) {
    float rgb[3];
    wavelength_to_rgb(ch->wavelength, rgb);
    slot->r = rgb[0];
    slot->g = rgb[1];
    slot->b = rgb[2];
    slot->strength = 1;
  } else {
    slot->r = 0.72;
    slot->g = 0.7;
    slot->b = 0.66;
    slot->strength = 0.55;
  }
}

static void write_dots(State *s, int count) {
  for (int i = 0; i < count; i++) {
    float *o = s->positions + 3 * s->head;
    if (s->phase == PH_TRANSITION && s->channel) {
      sample_superposition(s->current, s->channel->to, s->weight, cos(s->beat), &s->rng, o);
    } else if (s->phase == PH_REBIRTH && s->incoming) {
      orb_sample(rng_next(&s->rng) < s->weight ? s->incoming : s->current, &s->rng, o);
    } else {
      orb_sample(s->current, &s->rng, o);
    }
    s->head = (s->head + 1) % s->capacity;
  }
  s->pending = s->pending + count < s->capacity ? s->pending + count : s->capacity;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  double dt = f->dt;
  s->clock += dt;
  s->azimuth = fmod(s->azimuth + (SS_TAU / TURN_PERIOD) * numv(s, "turn") * dt, SS_TAU * 1000);

  s->steps++;
  double calm = s->capacity / numv(s, "life");
  double rate = calm;
  double target = extent_of(s->current);
  if (s->phase == PH_DWELL) {
    if (s->steps >= s->length) begin_next(s);
  } else if (s->phase == PH_TRANSITION && s->channel) {
    double p = (double)s->steps / s->length;
    s->weight = transfer_weight(p);
    double beat_hz = numv(s, "beat") * s->beat_rate;
    s->beat = fmod(s->beat + SS_TAU * beat_hz * dt, SS_TAU);
    double swing = 4 * s->weight * (1 - s->weight);
    double brisk = s->capacity / fmin(numv(s, "life"), fmax(0.6, 0.42 / beat_hz));
    rate = calm + (brisk - calm) * swing;
    target += (extent_of(s->channel->to) - target) * s->weight;
    if (!s->emitted && p >= 0.5) {
      s->emitted = 1;
      emit_photon(s, s->channel);
    }
    if (s->steps >= s->length) settle(s, s->channel->to);
  } else if (s->phase == PH_REBIRTH && s->incoming) {
    double p = (double)s->steps / s->length;
    s->weight = p * p * (3 - 2 * p);
    double brisk = s->capacity / fmin(numv(s, "life"), 1.6);
    double sn = sin(M_PI * p);
    rate = calm + (brisk - calm) * sn * sn;
    target += (extent_of(s->incoming) - target) * s->weight;
    if (s->steps >= s->length) settle(s, s->incoming);
  }
  s->rate = rate;
  s->log_extent += (target - s->log_extent) * (1 - exp(-dt / 1.4));

  s->carry += rate * dt;
  int count = (int)fmin(s->capacity, floor(s->carry));
  s->carry -= count;
  if (count > 0) write_dots(s, count);

  for (int i = 0; i < MAX_STAINS; i++) {
    Stain *st = &s->stains[i];
    if (!st->live) continue;
    st->age += dt;
    if (st->age > 75) st->live = 0;
  }
}

static void upload(State *s) {
  glBindBuffer(GL_ARRAY_BUFFER, s->dot_buf);
  if (s->allocated != s->capacity) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)s->capacity * 12, s->positions, GL_DYNAMIC_DRAW);
    s->allocated = s->capacity;
    s->pending = 0;
  } else if (s->pending >= s->capacity) {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)s->capacity * 12, s->positions);
    s->pending = 0;
  } else if (s->pending > 0) {
    int start = (s->head - s->pending + s->capacity) % s->capacity;
    int first = s->pending < s->capacity - start ? s->pending : s->capacity - start;
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)start * 12, (GLsizeiptr)first * 12, s->positions + 3 * start);
    if (first < s->pending)
      glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(s->pending - first) * 12, s->positions);
    s->pending = 0;
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static double clampd(double v, double lo, double hi) { return lo > hi ? 0 : fmin(hi, fmax(lo, v)); }

static double smooth(double a, double b, double x) {
  double t = fmin(1, fmax(0, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}

#define LOC(prog, name) glGetUniformLocation(prog, name)

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  if (!s->capacity) return;
  upload(s);
  int W = c->w, H = c->h;
  double shortside = W < H ? W : H;
  const PaperDef *sheet = &PAPERS[0];
  for (int i = 0; i < SS_COUNT(PAPERS); i++)
    if (P_is(&c->params, "ink", PAPERS[i].id)) sheet = &PAPERS[i];
  float paper[3], ink[3];
  ss_hex(sheet->paper, paper);
  ss_hex(sheet->ink, ink);
  double t = s->clock + f->alpha * f->dt;

  double cx = 0.022 * sin((SS_TAU * t) / 173) + 0.008 * sin((SS_TAU * t) / 41);
  double cy = 0.018 * sin((SS_TAU * t) / 127 + 1.3) + 0.008 * cos((SS_TAU * t) / 53);
  double half_x = (0.5 * W) / shortside, half_y = (0.5 * H) / shortside;

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glDisable(GL_BLEND);
  GLuint up = s->paper_prog;
  glUseProgram(up);
  float stain_data[4 * MAX_STAINS] = {0}, tint_data[4 * MAX_STAINS] = {0}, wet_data[MAX_STAINS] = {0};
  double amount = numv(s, "stain");
  for (int i = 0; i < MAX_STAINS; i++) {
    const Stain *st = &s->stains[i];
    int o = 4 * i;
    if (!st->live || amount <= 0) {
      stain_data[o + 3] = 0;
      continue;
    }
    double age = st->age;
    double grown = 1 - exp(-age / 2.2);
    double radius = st->radius * (0.3 + 0.7 * grown);
    double shown = (1 - exp(-age / 0.9)) * exp(-fmax(0, age - 5) / 13) * (1 - smooth(60, 75, age));
    double margin = 0.6 * st->radius;
    stain_data[o] = (float)clampd(cx + st->dx * st->reach, -half_x + margin, half_x - margin);
    stain_data[o + 1] = (float)clampd(cy + st->dy * st->reach, -half_y + margin, half_y - margin);
    stain_data[o + 2] = (float)radius;
    stain_data[o + 3] = (float)(0.3 * amount * st->strength * shown);
    tint_data[o] = (float)st->r;
    tint_data[o + 1] = (float)st->g;
    tint_data[o + 2] = (float)st->b;
    tint_data[o + 3] = (float)st->seed;
    wet_data[i] = (float)(exp(-age / 3.5) + (st->pigment ? 0 : 2));
  }
  glUniform2f(LOC(up, "uRes"), (float)W, (float)H);
  glUniform3f(LOC(up, "uPaper"), paper[0], paper[1], paper[2]);
  glUniform1f(LOC(up, "uFrame"), (float)(f->frame % 61));
  glUniform4fv(LOC(up, "uStain[0]"), MAX_STAINS, stain_data);
  glUniform4fv(LOC(up, "uTint[0]"), MAX_STAINS, tint_data);
  glUniform1fv(LOC(up, "uWet[0]"), MAX_STAINS, wet_data);
  ss_fullscreen();

  /* The dots. */
  double extent = exp(s->log_extent);
  double zoom = exp((1 - numv(s, "follow")) * (s->log_extent - s->log_reference));
  double pixels_per_bohr = (FRAME_SHARE * zoom * shortside) / extent;
  double coarse = c->quality == Q_LOW ? 1.35 : c->quality == Q_MEDIUM ? 1.12 : 1;
  double size = (numv(s, "size") * coarse * 2.1 * shortside * pow(zoom, 0.9)) / 1000;
  double turn = (SS_TAU / TURN_PERIOD) * numv(s, "turn");
  update_rotation(s, s->azimuth + f->alpha * f->dt * turn);

  GLuint ud = s->dot_prog;
  glUseProgram(ud);
  glUniformMatrix3fv(LOC(ud, "uRot"), 1, GL_FALSE, s->rot);
  glUniform2f(LOC(ud, "uCentre"), (float)((cx * shortside * 2) / W), (float)((cy * shortside * 2) / H));
  glUniform2f(LOC(ud, "uScale"), (float)((2 * pixels_per_bohr) / W), (float)((2 * pixels_per_bohr) / H));
  glUniform1f(LOC(ud, "uInvExtent"), (float)(1 / extent));
  glUniform1f(LOC(ud, "uHead"), (float)s->head);
  glUniform1f(LOC(ud, "uCount"), (float)s->capacity);
  glUniform1f(LOC(ud, "uFadeIn"), (float)fmax(1, 0.3 * s->rate));
  glUniform1f(LOC(ud, "uSize"), (float)size);
  glUniform1f(LOC(ud, "uDepth"), (float)numv(s, "depth"));
  double sigma = 0.11 / pow(fmax(1e-3, numv(s, "section")), 1.5);
  glUniform1f(LOC(ud, "uSlab"), (float)(0.5 / (sigma * sigma)));
  glUniform3f(LOC(ud, "uInk"), ink[0], ink[1], ink[2]);
  glEnable(GL_BLEND);
  glBlendFunc(GL_DST_COLOR, GL_ZERO);
  glEnable(GL_PROGRAM_POINT_SIZE);
  glBindVertexArray(s->dot_vao);
  glDrawArrays(GL_POINTS, 0, s->capacity);
  glBindVertexArray(0);
  glDisable(GL_PROGRAM_POINT_SIZE);
  glDisable(GL_BLEND);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  if (s->capacity && dot_count(s) != s->capacity) reset(s);
}

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->paper_prog);
  glDeleteProgram(s->dot_prog);
  glDeleteVertexArrays(1, &s->dot_vao);
  glDeleteBuffers(1, &s->dot_buf);
  free(s->positions);
  s->positions = NULL;
}

const ArtDesc ART = {
    .id = "057",
    .slug = "where-the-electron-is",
    .title = "Where the Electron Is",
    .title_ko = "전자가 있는 곳",
    .statement =
        "A heated gas does not glow in every colour. Hydrogen gives a red, a blue-green, a "
        "blue and a violet, always the same four, and nothing between them. The old picture of "
        "a small planet circling a sun could not say why. The answer was that the electron "
        "does not circle at all. It has no path. It has a list of shapes it may take, each "
        "with its own energy, and what can be said of it is only where it is likely to be "
        "found. This sheet is that statement made literally. Every dot is one finding. No dot "
        "knows about any other, and still they gather into lobes and rings and leave the nodes "
        "untouched, because each was drawn from the same square of the same wave. When the "
        "atom lets go of some energy the cloud does not jump. For a while it is both shapes at "
        "once, and the two beat against each other so that the charge sways from side to side. "
        "That sway is the light. What reaches the paper afterwards is a stain of exactly the "
        "colour that the difference between the two shapes allows.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
