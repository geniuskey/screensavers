/*
 * 015 Sound Made Visible — port of gallery/src/artworks/015-sound-made-visible (v1.1.0).
 * Renderer: CPU plate field (modal sum) + CPU sand random walk; grains splatted as
 * points into a float density buffer, mipmapped, then lit by a present shader.
 * Audio (microphone / speaker) is left out: the plate always follows its journey.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

/* Steps over which one field is computed. */
#define BUILD_STEPS 6
#define KICK 0.008
#define LEAP_BOOST 9.0
#define MARGIN 0.015

static const char *GRAIN_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in float aX;\n"
    "layout(location = 1) in float aY;\n"
    "uniform vec2 uOrigin;\n"
    "uniform vec2 uScale;\n"
    "uniform float uRadius;\n"
    "uniform float uDeposit;\n"
    "out vec3 vGrain; // radius (px), weight, tint\n"
    "\n"
    "float hash(uint n) {\n"
    "  n = (n ^ 61u) ^ (n >> 16u); n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;\n"
    "  return float(n >> 8u) / 16777216.0;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  uint id = uint(gl_VertexID);\n"
    "  float h1 = hash(id * 747796405u + 2891336453u);\n"
    "  float h2 = hash(id * 2654435761u + 97u);\n"
    "  // Sand is not sieved: grains differ in size and in colour.\n"
    "  float radius = uRadius * mix(0.7, 1.35, h1 * h1);\n"
    "  float drawn = max(radius, 0.72);\n"
    "  float weight = (radius * radius) / (drawn * drawn);\n"
    "  vGrain = vec3(drawn, weight * uDeposit, h2);\n"
    "  gl_Position = vec4(uOrigin + vec2(aX, aY) * uScale, 0.0, 1.0);\n"
    "  gl_PointSize = 2.0 * drawn + 2.0;\n"
    "}\n"
    ;

static const char *GRAIN_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec3 vGrain;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float d = length(gl_PointCoord - 0.5) * (2.0 * vGrain.x + 2.0);\n"
    "  float m = (1.0 - smoothstep(vGrain.x - 0.6, vGrain.x + 0.6, d)) * vGrain.y;\n"
    "  o = vec4(m, m * vGrain.z, 0.0, 0.0);\n"
    "}\n"
    ;

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uAccum;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uRes;\n"
    "uniform vec4 uPlate;   // centre, half size (px)\n"
    "uniform float uCorner; // px\n"
    "uniform float uUnit;   // px per unit of plate\n"
    "uniform vec2 uDrive;   // px\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uGain;\n"
    "uniform float uRelief;\n"
    "uniform float uFrame;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "\n"
    "float sdBox(vec2 p, vec2 h, float r) {\n"
    "  vec2 q = abs(p) - h + r;\n"
    "  return length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
    "}\n"
    "\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "float heap(vec2 uv, float lod) {\n"
    "  return textureLod(uAccum, uv, lod).r * uGain;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 frag = gl_FragCoord.xy;\n"
    "  vec2 pc = frag - uPlate.xy;\n"
    "  float mil = uUnit / 1000.0;\n"
    "  vec2 toLight = normalize(vec2(-0.55, 0.84));\n"
    "  float sd = sdBox(pc, uPlate.zw, uCorner);\n"
    "\n"
    "  /* The wall, and the shadow the plate throws on it. */\n"
    "  vec2 w = (frag - 0.5 * uRes) / max(uRes.x, uRes.y);\n"
    "  vec3 wall = uBackground * mix(0.86, 0.66, uDark);\n"
    "  wall *= 1.0 - mix(0.10, 0.30, uDark) * smoothstep(0.05, 0.6, dot(w, w) * 2.4);\n"
    "  float sdShadow = sdBox(pc + toLight * 16.0 * mil, uPlate.zw, uCorner);\n"
    "  float shadow = 1.0 - smoothstep(-10.0 * mil, 34.0 * mil, sdShadow);\n"
    "  wall *= 1.0 - mix(0.22, 0.6, uDark) * shadow * shadow;\n"
    "\n"
    "  /* The plate: a dark lacquered (or pale, on paper) sheet with a soft sheen. */\n"
    "  vec3 tint = ramp(0.1);\n"
    "  vec3 plate = mix(uBackground, uBackground * 1.5 + tint * 0.055, uDark);\n"
    "  float across = dot(pc, vec2(0.62, 0.78)) / uUnit;\n"
    "  float sheen = exp(-pow((across - 0.18) * 1.5, 2.0)) + 0.5 * exp(-pow((across + 0.62) * 2.6, 2.0));\n"
    "  plate += mix(-0.012, 0.022, uDark) * sheen * mix(vec3(1.0), 0.5 + ramp(0.55), uDark);\n"
    "  // Brushed grain, a few hairlines long.\n"
    "  float brush = hash(floor(vec2(frag.x * 0.35 + frag.y * 0.9, frag.y * 0.04 - frag.x * 0.02))) - 0.5;\n"
    "  plate += brush * mix(0.006, 0.0075, uDark);\n"
    "  vec2 e = pc / uPlate.zw;\n"
    "  plate *= 1.0 - mix(0.05, 0.22, uDark) * smoothstep(0.35, 1.5, dot(e, e));\n"
    "\n"
    "  /* Sand. */\n"
    "  float d0 = heap(vUv, 0.0);\n"
    "  float d1 = heap(vUv, 1.6);\n"
    "  float d3 = heap(vUv, 3.2);\n"
    "  float d5 = heap(vUv, 5.0);\n"
    "  vec4 acc = texture(uAccum, vUv);\n"
    "  float grainTint = acc.r > 1e-5 ? clamp(acc.g / acc.r, 0.0, 1.0) : 0.5;\n"
    "  float cover = 1.0 - exp(-1.5 * d0);\n"
    "  float piled = 1.0 - exp(-0.55 * d1);\n"
    "\n"
    "  // The heaps have height: light them from the upper left.\n"
    "  vec2 px = 1.6 / uRes;\n"
    "  float hx = heap(vUv + vec2(px.x, 0.0), 1.6) - heap(vUv - vec2(px.x, 0.0), 1.6);\n"
    "  float hy = heap(vUv + vec2(0.0, px.y), 1.6) - heap(vUv - vec2(0.0, px.y), 1.6);\n"
    "  float lit = clamp(-dot(vec2(hx, hy), toLight) * 1.1, -1.0, 1.0);\n"
    "\n"
    "  float t = 0.34 + 0.4 * piled + 0.34 * (grainTint - 0.5) + 0.16 * lit * uRelief;\n"
    "  vec3 sand = ramp(t);\n"
    "  sand *= 1.0 + uRelief * mix(0.22, 0.5, uDark) * lit;\n"
    "\n"
    "  // Sand shades the plate beside it.\n"
    "  vec2 off = -toLight * 5.0 * mil / uRes;\n"
    "  float occl = 1.0 - exp(-0.45 * heap(vUv + off, 3.0));\n"
    "  plate *= 1.0 - uRelief * mix(0.16, 0.5, uDark) * occl;\n"
    "  // On a dark plate dense sand scatters a little light around itself.\n"
    "  plate += uDark * ramp(0.5) * (0.035 * (1.0 - exp(-0.5 * d3)) + 0.014 * (1.0 - exp(-0.8 * d5)));\n"
    "\n"
    "  vec3 c = mix(plate, sand, cover);\n"
    "\n"
    "  /* The post the plate is driven through. */\n"
    "  float post = length(frag - uDrive);\n"
    "  float boss = 1.0 - smoothstep(6.5 * mil, 7.5 * mil, post);\n"
    "  vec3 metal = mix(uBackground * 0.72, uBackground * 2.4 + tint * 0.16, uDark);\n"
    "  metal *= 1.0 + 0.5 * dot(normalize(frag - uDrive + 1e-4), toLight) * smoothstep(2.0 * mil, 7.0 * mil, post);\n"
    "  c = mix(c, metal, boss * 0.9);\n"
    "  c *= 1.0 - 0.3 * (1.0 - smoothstep(7.0 * mil, 11.0 * mil, post)) * (1.0 - boss);\n"
    "\n"
    "  /* The edge of the plate: a bevel that catches the light on two sides. */\n"
    "  vec2 q = abs(pc) - uPlate.zw + uCorner;\n"
    "  vec2 g = (q.x > 0.0 && q.y > 0.0) ? normalize(q) : (q.x > q.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0));\n"
    "  g *= sign(pc + 1e-4);\n"
    "  float bevel = smoothstep(-3.2 * mil, -0.6 * mil, sd);\n"
    "  float facing = dot(g, toLight);\n"
    "  c = mix(c, c * (1.0 + mix(-0.2, 2.4, uDark) * max(facing, 0.0)) + mix(0.0, 0.055, uDark) * max(facing, 0.0) * (0.4 + ramp(0.6)), bevel);\n"
    "  c *= 1.0 - 0.45 * bevel * max(-facing, 0.0);\n"
    "\n"
    "  float inside = 1.0 - smoothstep(-0.7, 0.7, sd);\n"
    "  c = mix(wall, c, inside);\n"
    "  c += (hash(frag + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n"
    ;

/* ───────────────────────────── trigonometry ─────────────────────────────── */

static const double PI_ = 3.141592653589793;

static double cos_kernel(double t) {
  double z = t * t;
  double p = 1 / 6402373705728000.0;
  p = -1 / 20922789888000.0 + z * p;
  p = 1 / 87178291200.0 + z * p;
  p = -1 / 479001600.0 + z * p;
  p = 1 / 3628800.0 + z * p;
  p = -1 / 40320.0 + z * p;
  p = 1 / 720.0 + z * p;
  p = -1 / 24.0 + z * p;
  p = 1 / 2.0 + z * p;
  return 1 - z * p;
}

static double sin_kernel(double t) {
  double z = t * t;
  double p = 1 / 355687428096000.0;
  p = -1 / 1307674368000.0 + z * p;
  p = 1 / 6227020800.0 + z * p;
  p = -1 / 39916800.0 + z * p;
  p = 1 / 362880.0 + z * p;
  p = -1 / 5040.0 + z * p;
  p = 1 / 120.0 + z * p;
  p = -1 / 6.0 + z * p;
  return t + t * z * p;
}

static double cos_pi(double x) {
  if (x < 0) x = -x;
  x -= 2 * floor(x / 2);
  if (x > 1) x = 2 - x;
  double sign = 1;
  if (x > 0.5) {
    x = 1 - x;
    sign = -1;
  }
  return sign * (x <= 0.25 ? cos_kernel(PI_ * x) : sin_kernel(PI_ * (0.5 - x)));
}

static double sin_pi(double x) { return cos_pi(x - 0.5); }

/* ──────────────────────────────── the plate ─────────────────────────────── */

#define MAX_ASPECT 2.4
#define CUT 40
#define GRID 192
#define PITCH_MIN 2.0
#define PITCH_MAX 12.0

typedef struct { double a, b; } Plate;
typedef struct { double x, y; } Drive;

static Plate plate_of(double aspect) {
  if (!(aspect > 0)) aspect = 1;
  int wide = aspect >= 1;
  double r = wide ? aspect : 1 / aspect;
  r = floor(r * 48 + 0.5) / 48;
  if (r < 1) r = 1;
  if (r > MAX_ASPECT) r = MAX_ASPECT;
  Plate p;
  if (wide) { p.a = r; p.b = 1; } else { p.a = 1; p.b = r; }
  return p;
}

static double lambda_of(Plate p, int n, int m) {
  return (n / p.a) * (n / p.a) + (m / p.b) * (m / p.b);
}

static Drive drive_of(Plate p, const char *kind, uint32_t seed) {
  Drive d;
  if (!strcmp(kind, "corner")) { d.x = 0; d.y = 0; return d; }
  if (!strcmp(kind, "edge")) {
    if (p.a >= p.b) { d.x = p.a / 2; d.y = 0; } else { d.x = 0; d.y = p.b / 2; }
    return d;
  }
  if (!strcmp(kind, "free")) {
    Rng r0, r;
    rng_init(&r0, seed);
    r = rng_fork_str(&r0, "drive");
    d.x = p.a * (0.18 + 0.64 * rng_next(&r));
    d.y = p.b * (0.18 + 0.64 * rng_next(&r));
    return d;
  }
  d.x = p.a / 2;
  d.y = p.b / 2;
  return d;
}

/* ──────────────────────────── the gridded field ─────────────────────────── */

typedef struct {
  Plate plate;
  int gx, gy, stride, nodes;
  float *re, *im, *back_re, *back_im;
  double pitch, gain, back_pitch;
  int row, n_max, m_max;
  double *c_re, *c_im;
  int *active;
  int active_count;
  double *tx, *ty, *inner_re, *inner_im;
} Field;

static void field_free(Field *f) {
  free(f->re); free(f->im); free(f->back_re); free(f->back_im);
  free(f->c_re); free(f->c_im); free(f->active);
  free(f->tx); free(f->ty); free(f->inner_re); free(f->inner_im);
  memset(f, 0, sizeof *f);
}

static void field_create(Field *f, Plate plate) {
  field_free(f);
  f->plate = plate;
  f->gx = (int)ceil(plate.a * GRID - 1e-9);
  f->gy = (int)ceil(plate.b * GRID - 1e-9);
  f->stride = f->gx + 1;
  f->nodes = (f->gx + 1) * (f->gy + 1);
  f->n_max = (int)floor(CUT * plate.a);
  f->m_max = (int)floor(CUT * plate.b);
  size_t nodes = (size_t)f->nodes, coef = (size_t)(f->n_max + 1) * (f->m_max + 1);
  f->re = calloc(nodes, sizeof(float));
  f->im = calloc(nodes, sizeof(float));
  f->back_re = calloc(nodes, sizeof(float));
  f->back_im = calloc(nodes, sizeof(float));
  f->c_re = calloc(coef, sizeof(double));
  f->c_im = calloc(coef, sizeof(double));
  f->active = calloc((size_t)f->n_max + 1, sizeof(int));
  f->inner_re = calloc((size_t)f->n_max + 1, sizeof(double));
  f->inner_im = calloc((size_t)f->n_max + 1, sizeof(double));
  f->tx = malloc(sizeof(double) * 2 * f->gx);
  for (int j = 0; j < 2 * f->gx; j++) f->tx[j] = cos_pi((double)j / f->gx);
  f->ty = malloc(sizeof(double) * 2 * f->gy);
  for (int j = 0; j < 2 * f->gy; j++) f->ty[j] = cos_pi((double)j / f->gy);
  f->row = f->gy + 1;
}

static int field_building(const Field *f) { return f->row <= f->gy; }

static void field_begin(Field *f, Drive drive, double pitch, double zeta) {
  Plate plate = f->plate;
  double lam = pitch * pitch;
  int width = f->m_max + 1, count = 0;
  for (int n = 0; n <= f->n_max; n++) {
    double sx = cos_pi((n * drive.x) / plate.a) * (n == 0 ? 1 : 2);
    int any = 0;
    for (int m = 0; m <= f->m_max; m++) {
      int k = n * width + m;
      double l = lambda_of(plate, n, m);
      double source = sx * cos_pi((m * drive.y) / plate.b) * (m == 0 ? 1 : 2);
      if (l > CUT * CUT || fabs(source) < 1e-12) {
        f->c_re[k] = 0;
        f->c_im[k] = 0;
        continue;
      }
      double A = l * l - lam * lam;
      double B = 2 * zeta * l * lam;
      double d = A * A + B * B;
      f->c_re[k] = (source * A) / d;
      f->c_im[k] = (-source * B) / d;
      any = 1;
    }
    if (any) f->active[count++] = n;
  }
  f->active_count = count;
  f->back_pitch = pitch;
  f->row = 0;
}

static int field_advance(Field *f, int rows) {
  if (!field_building(f)) return 0;
  int gx = f->gx, gy = f->gy, stride = f->stride, width = f->m_max + 1;
  int px = 2 * gx, py = 2 * gy;
  int end = f->row + rows;
  if (end > gy + 1) end = gy + 1;
  for (int j = f->row; j < end; j++) {
    for (int q = 0; q < f->active_count; q++) {
      int n = f->active[q];
      double sr = 0, si = 0;
      int base = n * width;
      for (int m = 0; m <= f->m_max; m++) {
        double c = f->ty[(m * j) % py];
        sr += f->c_re[base + m] * c;
        si += f->c_im[base + m] * c;
      }
      f->inner_re[q] = sr;
      f->inner_im[q] = si;
    }
    int out = j * stride;
    for (int i = 0; i <= gx; i++) {
      double sr = 0, si = 0;
      for (int q = 0; q < f->active_count; q++) {
        double c = f->tx[(f->active[q] * i) % px];
        sr += f->inner_re[q] * c;
        si += f->inner_im[q] * c;
      }
      f->back_re[out + i] = (float)sr;
      f->back_im[out + i] = (float)si;
    }
  }
  f->row = end;
  if (end <= gy) return 0;

  double sum = 0;
  for (int k = 0; k < f->nodes; k++)
    sum += (double)f->back_re[k] * f->back_re[k] + (double)f->back_im[k] * f->back_im[k];
  double rms = sqrt(sum / f->nodes);
  double scale = rms > 0 ? 1 / rms : 0;
  for (int k = 0; k < f->nodes; k++) {
    f->back_re[k] = (float)(f->back_re[k] * scale);
    f->back_im[k] = (float)(f->back_im[k] * scale);
  }
  f->gain = rms;
  f->pitch = f->back_pitch;
  float *r = f->re, *i = f->im;
  f->re = f->back_re;
  f->im = f->back_im;
  f->back_re = r;
  f->back_im = i;
  return 1;
}

static void field_build(Field *f, Drive drive, double pitch, double zeta) {
  field_begin(f, drive, pitch, zeta);
  field_advance(f, f->gy + 1);
}

/* ──────────────────────────────── the tone ──────────────────────────────── */

typedef struct { double pitch, span, dwell, drift; } Journey;
typedef struct { double pitch; int index; double leap; } Tone;

#define DRIFT 0.5
#define GOLDEN 0.6180339887498949
#define CREEP_SHARE 0.62

static double leap_seconds(double dwell) {
  double v = 0.16 * dwell;
  if (v < 3) v = 3;
  if (v > 7) v = 7;
  return v;
}

static double journey_phase(uint32_t seed) {
  Rng r0, r;
  rng_init(&r0, seed);
  r = rng_fork_str(&r0, "journey");
  return rng_next(&r);
}

static double frac_(double x) { return x - floor(x); }

static void station(const Journey *j, double phase, long k, double *pitch, double *drift) {
  double half = 0.5 * DRIFT * j->drift;
  double lo = j->pitch - j->span, hi = j->pitch + j->span;
  if (lo < PITCH_MIN + half) lo = PITCH_MIN + half;
  if (hi > PITCH_MAX - half) hi = PITCH_MAX - half;
  double u = frac_(phase + k * GOLDEN);
  if (hi > lo) {
    *pitch = lo + (hi - lo) * u;
  } else {
    double p = j->pitch;
    if (p < PITCH_MIN + half) p = PITCH_MIN + half;
    if (p > PITCH_MAX - half) p = PITCH_MAX - half;
    *pitch = p;
  }
  uint32_t h = ss_hash32((uint32_t)(int32_t)floor(phase * 65536) ^ ((uint32_t)k * 0x9e3779b1u));
  double direction = (h & 1) ? 1 : -1;
  *drift = 2 * half * direction;
}

static double creep(double s) {
  double u = s / CREEP_SHARE;
  if (u < 0) u = 0;
  if (u > 1) u = 1;
  return u * (2 - u);
}

static Tone tone_at(const Journey *j, double phase, double t) {
  double leap = leap_seconds(j->dwell);
  double period = j->dwell + leap;
  long k = (long)floor(t / period);
  double tau = t - k * period;
  double hp, hd;
  station(j, phase, k, &hp, &hd);
  Tone out;
  out.index = (int)k;
  if (tau < j->dwell) {
    out.pitch = hp + hd * (creep(tau / j->dwell) - 0.5);
    out.leap = 0;
    return out;
  }
  double np, nd;
  station(j, phase, k + 1, &np, &nd);
  double s = (tau - j->dwell) / leap;
  double e = s * s * s * (s * (s * 6 - 15) + 10);
  double from = hp + 0.5 * hd;
  double to = np - 0.5 * nd;
  double bump = 4 * s * (1 - s);
  out.pitch = from + (to - from) * e;
  out.leap = bump * bump;
  return out;
}

/* ──────────────────────────────── the sand ──────────────────────────────── */

#define DIRECTIONS 256
static double DIR_X[DIRECTIONS], DIR_Y[DIRECTIONS];
static int dirs_ready;

static void init_dirs(void) {
  if (dirs_ready) return;
  for (int k = 0; k < DIRECTIONS; k++) {
    DIR_X[k] = cos_pi((2.0 * k) / DIRECTIONS);
    DIR_Y[k] = sin_pi((2.0 * k) / DIRECTIONS);
  }
  dirs_ready = 1;
}

typedef struct {
  int count;
  float *x, *y;
  uint32_t *state;
} Grains;

static void grains_create(Grains *g, int count, uint32_t seed, Plate plate) {
  g->count = count;
  g->x = malloc(sizeof(float) * count);
  g->y = malloc(sizeof(float) * count);
  g->state = malloc(sizeof(uint32_t) * count);
  uint32_t base = ss_hash32(seed ^ 0x5a17d00du);
  for (int i = 0; i < count; i++) {
    uint32_t h = ss_hash32(base ^ ((uint32_t)(i + 1) * 0x9e3779b1u));
    g->x[i] = (float)((ss_hash32(h ^ 0x68bc21ebu) / 4294967296.0) * plate.a);
    g->y[i] = (float)((ss_hash32(h ^ 0x02e5be93u) / 4294967296.0) * plate.b);
    g->state[i] = h == 0 ? 0x1234567u : h;
  }
}

static void grains_free(Grains *g) {
  free(g->x); free(g->y); free(g->state);
  memset(g, 0, sizeof *g);
}

static void grains_step(Grains *g, const Field *f, double kick, double floor_, int count) {
  double a = f->plate.a, b = f->plate.b;
  double sx = f->gx / a, sy = f->gy / b;
  double floor2 = floor_ * floor_;
  int last_x = f->gx - 1, last_y = f->gy - 1, stride = f->stride;
  double unit = kick / 1048576;
  const float *re = f->re, *im = f->im;
  float *x = g->x, *y = g->y;
  uint32_t *state = g->state;
  for (int i = 0; i < count; i++) {
    uint32_t s = state[i];
    s ^= s << 13;
    s ^= s >> 17;
    s ^= s << 5;
    state[i] = s;

    double px = x[i], py = y[i];
    double fx = px * sx, fy = py * sy;
    int ix = (int)fx, iy = (int)fy;
    if (ix > last_x) ix = last_x;
    if (iy > last_y) iy = last_y;
    double u = fx - ix, v = fy - iy;
    int k = iy * stride + ix, k2 = k + stride;
    double r0 = (double)re[k] + ((double)re[k + 1] - re[k]) * u;
    double r1 = (double)re[k2] + ((double)re[k2 + 1] - re[k2]) * u;
    double i0 = (double)im[k] + ((double)im[k + 1] - im[k]) * u;
    double i1 = (double)im[k2] + ((double)im[k2 + 1] - im[k2]) * u;
    double wr = r0 + (r1 - r0) * v;
    double wi = i0 + (i1 - i0) * v;

    double hop = unit * (double)((s >> 4) & 0xfffffu) * sqrt(wr * wr + wi * wi + floor2);
    unsigned d = s >> 24;
    px += hop * DIR_X[d];
    py += hop * DIR_Y[d];

    if (px < 0) px = -px;
    if (px > a) px = 2 * a - px;
    if (!(px >= 0)) px = 0;
    else if (px > a) px = a;
    if (py < 0) py = -py;
    if (py > b) py = 2 * b - py;
    if (!(py >= 0)) py = 0;
    else if (py > b) py = b;
    x[i] = (float)px;
    y[i] = (float)py;
  }
}

static void grains_refit(Grains *g, Plate from, Plate to) {
  double kx = to.a / from.a, ky = to.b / from.b;
  for (int i = 0; i < g->count; i++) {
    double nx = g->x[i] * kx, ny = g->y[i] * ky;
    g->x[i] = (float)(nx < to.a ? nx : to.a);
    g->y[i] = (float)(ny < to.b ? ny : to.b);
  }
}

/* ─────────────────────────────── artwork ───────────────────────────────── */

static const ParamDef PARAMS[] = {
    {"plate", P_STR, 0, "wall"},     {"drive", P_STR, 0, "centre"},
    {"zeta", P_NUM, 0.006},          {"source", P_STR, 0, "journey"},
    {"sound", P_BOOL, 0},            {"pitch", P_NUM, 6.5},
    {"span", P_NUM, 3},              {"dwell", P_NUM, 40},
    {"drift", P_NUM, 0.5},           {"grains", P_NUM, 160000},
    {"kick", P_NUM, 1},              {"rest", P_NUM, 0.05},
    {"scatter", P_NUM, 0.6},         {"palette", P_STR, 0, "gilt"},
    {"size", P_NUM, 1.2},            {"relief", P_NUM, 0.6},
};

static const RefDef REFS[] = {
    {178787, ""},
    {178787, "plate=square palette=ink"},
    {314159, "plate=square drive=corner zeta=0.002 palette=glacier"},
    {178787, "drive=free zeta=0.02 palette=silver"},
    {271828, "pitch=10 span=1 zeta=0.003 grains=320000 size=1 palette=rose"},
    {178787, "drive=edge palette=vermilion"},
};

typedef struct {
  Plate plate;
  double x, y, unit;
} Layout;

typedef struct {
  const ArtCtx *ctx;
  GLuint grain_prog, present_prog, grain_vao, xbuf, ybuf, lut, accum_tex, accum_fbo;
  int buffer_capacity, acc_w, acc_h;
  float background[3];
  int dark;
  Layout layout;
  Field field;
  Grains grains;
  Drive drive;
  double phase;
  long steps;
  Tone tone;
  int dirty;
  GLint ug_origin, ug_scale, ug_radius, ug_deposit;
  GLint up_accum, up_lut, up_res, up_plate, up_corner, up_unit, up_drive, up_bg, up_dark, up_gain,
      up_relief, up_frame;
} State;

static const double QUALITY_GRAINS[3] = {0.4, 0.7, 1.0};

static int active_grains(const State *s) {
  int n = (int)floor(s->grains.count * QUALITY_GRAINS[s->ctx->quality] + 0.5);
  return n < 1 ? 1 : n;
}

static Journey journey_of(const State *s) {
  const Params *p = &s->ctx->params;
  Journey j = {P_num(p, "pitch"), P_num(p, "span"), P_num(p, "dwell"), P_num(p, "drift")};
  return j;
}

static Layout compute_layout(const State *s) {
  const ArtCtx *c = s->ctx;
  double pw = c->w, ph = c->h;
  double width = pw / c->dpr, height = ph / c->dpr;
  double css_margin = MARGIN * (width < height ? width : height);
  double hh = height - 2 * css_margin;
  Layout l;
  l.plate = P_is(&c->params, "plate", "square") ? plate_of(1)
                                                 : plate_of((width - 2 * css_margin) / (hh > 1 ? hh : 1));
  double margin = MARGIN * (pw < ph ? pw : ph);
  double ua = (pw - 2 * margin) / l.plate.a, ub = (ph - 2 * margin) / l.plate.b;
  l.unit = ua < ub ? ua : ub;
  l.x = 0.5 * (pw - l.plate.a * l.unit);
  l.y = 0.5 * (ph - l.plate.b * l.unit);
  return l;
}

static void release_accum(State *s) {
  if (s->accum_fbo) glDeleteFramebuffers(1, &s->accum_fbo);
  if (s->accum_tex) glDeleteTextures(1, &s->accum_tex);
  s->accum_fbo = 0;
  s->accum_tex = 0;
}

static void allocate_accum(State *s) {
  release_accum(s);
  s->accum_tex = ss_texture(s->ctx->w, s->ctx->h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR,
                            GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  s->accum_fbo = ss_fbo(s->accum_tex);
  s->acc_w = s->ctx->w;
  s->acc_h = s->ctx->h;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  init_dirs();

  s->grain_prog = ss_program(GRAIN_VERTEX, GRAIN_FRAGMENT);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
#define G(name, str) s->name = glGetUniformLocation(s->grain_prog, str)
#define P(name, str) s->name = glGetUniformLocation(s->present_prog, str)
  G(ug_origin, "uOrigin"); G(ug_scale, "uScale"); G(ug_radius, "uRadius"); G(ug_deposit, "uDeposit");
  P(up_accum, "uAccum"); P(up_lut, "uLut"); P(up_res, "uRes"); P(up_plate, "uPlate");
  P(up_corner, "uCorner"); P(up_unit, "uUnit"); P(up_drive, "uDrive"); P(up_bg, "uBackground");
  P(up_dark, "uDark"); P(up_gain, "uGain"); P(up_relief, "uRelief"); P(up_frame, "uFrame");
#undef G
#undef P

  glGenVertexArrays(1, &s->grain_vao);
  glGenBuffers(1, &s->xbuf);
  glGenBuffers(1, &s->ybuf);
  glBindVertexArray(s->grain_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->xbuf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 1, GL_FLOAT, GL_FALSE, 0, 0);
  glBindBuffer(GL_ARRAY_BUFFER, s->ybuf);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 0, 0);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  /* reset() */
  s->layout = compute_layout(s);
  Plate plate = s->layout.plate;
  s->phase = journey_phase(ctx->seed);
  s->drive = drive_of(plate, P_str(p, "drive"), ctx->seed);
  s->steps = 0;
  Journey j = journey_of(s);
  s->tone = tone_at(&j, s->phase, 0);
  field_create(&s->field, plate);
  field_build(&s->field, s->drive, s->tone.pitch, P_num(p, "zeta"));
  grains_create(&s->grains, (int)floor(P_num(p, "grains") + 0.5), ctx->seed, plate);
  allocate_accum(s);
  s->buffer_capacity = 0;
  s->dirty = 1;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  const Params *p = &s->ctx->params;
  Field *field = &s->field;
  s->steps++;
  Journey j = journey_of(s);
  Tone tone = tone_at(&j, s->phase, s->steps * s->ctx->timestep);
  s->tone = tone;
  if (!field_building(field)) field_begin(field, s->drive, tone.pitch, P_num(p, "zeta"));
  field_advance(field, (int)ceil((field->gy + 1) / (double)BUILD_STEPS));

  double kick = KICK * P_num(p, "kick") * 1.0 * (1 + LEAP_BOOST * P_num(p, "scatter") * tone.leap);
  grains_step(&s->grains, field, kick, P_num(p, "rest"), active_grains(s));
  s->dirty = 1;
  (void)f;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  int pw = c->w, ph = c->h;
  if (pw != s->acc_w || ph != s->acc_h) allocate_accum(s);
  Layout *L = &s->layout;
  int count = active_grains(s);

  if (s->dirty) {
    Grains *g = &s->grains;
    int fresh = g->count != s->buffer_capacity;
    glBindBuffer(GL_ARRAY_BUFFER, s->xbuf);
    if (fresh) glBufferData(GL_ARRAY_BUFFER, sizeof(float) * g->count, g->x, GL_DYNAMIC_DRAW);
    else glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * count, g->x);
    glBindBuffer(GL_ARRAY_BUFFER, s->ybuf);
    if (fresh) glBufferData(GL_ARRAY_BUFFER, sizeof(float) * g->count, g->y, GL_DYNAMIC_DRAW);
    else glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(float) * count, g->y);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    s->buffer_capacity = g->count;
    s->dirty = 0;
  }

  /* 1 — every grain, as a small soft disc, into the density buffer. */
  double radius = 0.5 * P_num(p, "size") * (L->unit / 1000) * sqrt(160000.0 / (count > 1 ? count : 1)) * 1.25;
  glBindFramebuffer(GL_FRAMEBUFFER, s->accum_fbo);
  glViewport(0, 0, pw, ph);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ONE, GL_ONE);
  glEnable(GL_PROGRAM_POINT_SIZE);
  glUseProgram(s->grain_prog);
  glUniform2f(s->ug_origin, (float)(2 * L->x / pw - 1), (float)(2 * L->y / ph - 1));
  glUniform2f(s->ug_scale, (float)(2 * L->unit / pw), (float)(2 * L->unit / ph));
  glUniform1f(s->ug_radius, (float)radius);
  glUniform1f(s->ug_deposit, 1.0f);
  glBindVertexArray(s->grain_vao);
  glDrawArrays(GL_POINTS, 0, count);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDisable(GL_PROGRAM_POINT_SIZE);

  /* 2 — blurred copies of the density, for the relief and the shadows. */
  glBindTexture(GL_TEXTURE_2D, s->accum_tex);
  glGenerateMipmap(GL_TEXTURE_2D);

  /* 3 — the plate, the sand on it, the wall behind it. */
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, pw, ph);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->accum_tex);
  glUniform1i(s->up_accum, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->up_lut, 1);
  glUniform2f(s->up_res, (float)pw, (float)ph);
  glUniform4f(s->up_plate, pw / 2.0f, ph / 2.0f, (float)(L->plate.a * L->unit / 2),
              (float)(L->plate.b * L->unit / 2));
  glUniform1f(s->up_corner, (float)(0.012 * L->unit));
  glUniform1f(s->up_unit, (float)L->unit);
  glUniform2f(s->up_drive, (float)(L->x + s->drive.x * L->unit), (float)(L->y + s->drive.y * L->unit));
  glUniform3fv(s->up_bg, 1, s->background);
  glUniform1f(s->up_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->up_gain, 1.0f);
  glUniform1f(s->up_relief, (float)P_num(p, "relief"));
  glUniform1f(s->up_frame, (float)(f->frame % 61));
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_accum(s);
  Layout next = compute_layout(s);
  Plate prev = s->layout.plate;
  s->layout = next;
  if (next.plate.a != prev.a || next.plate.b != prev.b) {
    grains_refit(&s->grains, prev, next.plate);
    s->drive = drive_of(next.plate, P_str(&ctx->params, "drive"), ctx->seed);
    field_create(&s->field, next.plate);
    field_build(&s->field, s->drive, s->tone.pitch, P_num(&ctx->params, "zeta"));
  }
  s->dirty = 1;
}

static void destroy(void *vs) {
  State *s = vs;
  release_accum(s);
  glDeleteProgram(s->grain_prog);
  glDeleteProgram(s->present_prog);
  glDeleteVertexArrays(1, &s->grain_vao);
  glDeleteBuffers(1, &s->xbuf);
  glDeleteBuffers(1, &s->ybuf);
  glDeleteTextures(1, &s->lut);
  field_free(&s->field);
  grains_free(&s->grains);
}

const ArtDesc ART = {
    .id = "015",
    .slug = "sound-made-visible",
    .title = "Sound Made Visible",
    .title_ko = "보이는 소리",
    .statement =
        "In 1787 Ernst Chladni strewed sand on a brass plate, drew a violin bow down its edge, and "
        "watched the sand arrange itself into a star. Sound until then had been something heard; here it "
        "had a shape, and a different one for every note. The sand is not drawing the motion. It is "
        "drawing the absence of motion: thrown about wherever the plate moves, it can only stay where the "
        "plate does not, and those places form lines, because a vibrating plate divides itself into "
        "regions that swing in opposite directions, and between two such regions there must be a seam that "
        "does not swing at all. This work keeps a plate sounding and lets the note wander. While the note "
        "creeps the seams bend and the sand follows them; when it leaps, the figure is shaken to nothing "
        "and another condenses from the scatter. Napoleon paid to have this shown to him twice. Nobody "
        "could then say why the figures looked as they did; the equation of the plate was found, by Sophie "
        "Germain, in answer to a prize offered because of them.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
