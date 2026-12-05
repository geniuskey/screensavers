/*
 * 037 Accretion — port of gallery/src/artworks/037-accretion (v1.0.0).
 * Off-lattice diffusion-limited aggregation grown exactly on the CPU (64-bit
 * floats, sfc32), drawn as instanced discs into an ink sheet, then composed on
 * a procedural slab by a fullscreen shader.
 */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF /* keep the aggregate bit-exact with the JS doubles */
#endif
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* GLSL from artwork.ts; only non-ASCII characters in comments were replaced. */
static const char *BEAD_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aBead;   // x, y (grain diameters), step of arrival (-1: crack), a number in 0..1\n"
    "uniform vec2 uResolution;\n"
    "uniform vec2 uCentre;\n"
    "uniform float uScale;      // pixels to a grain diameter\n"
    "uniform vec4 uLie;         // how the ground lies on the slab: cos, sin, shift\n"
    "uniform float uNow;\n"
    "uniform float uCut;        // grains that arrived after this step are gone\n"
    "uniform float uCrack;      // how much of the crack is there\n"
    "uniform float uDeposit;\n"
    "uniform float uArrive;\n"
    "uniform float uDarken;\n"
    "uniform float uThicken;\n"
    "uniform float uEdge;\n"
    "flat out vec2 vAt;\n"
    "flat out float vRadius;\n"
    "flat out vec4 vInk;\n"
    "\n"
    "void main() {\n"
    "  bool crack = aBead.z < 0.0;\n"
    "  float age = max(uNow - aBead.z, 0.0);\n"
    "  float mature = 1.0 - exp(-age / uThicken);\n"
    "  float fresh = exp(-age / uDarken);\n"
    "  float there = crack\n"
    "    ? uCrack\n"
    "    : clamp(age / uArrive, 0.0, 1.0) * clamp((uCut - aBead.z) / uEdge, 0.0, 1.0);\n"
    "  float r = crack\n"
    "    ? uScale * 0.3\n"
    "    : uScale * (0.56 + 0.12 * aBead.w + uDeposit * 0.6 * mature) * (0.6 + 0.4 * there);\n"
    "  // A grain smaller than a pixel is drawn a pixel wide and that much fainter.\n"
    "  if (r < 0.5) {\n"
    "    there *= r / 0.5;\n"
    "    r = 0.5;\n"
    "  }\n"
    "  vec2 slab = vec2(uLie.x * aBead.x - uLie.y * aBead.y, uLie.y * aBead.x + uLie.x * aBead.y) + uLie.zw;\n"
    "  vec2 at = (slab - uCentre) * uScale + 0.5 * uResolution;\n"
    "  vec2 corner = vec2(float(gl_VertexID & 1), float(gl_VertexID >> 1)) * 2.0 - 1.0;\n"
    "  vec2 p = at + corner * (r + 1.0);\n"
    "  if (there <= 0.0) p = vec2(-10.0);\n"
    "  vAt = at;\n"
    "  vRadius = r;\n"
    "  vInk = crack ? vec4(0.0, 0.0, there, 0.0) : there * vec4(1.0, fresh, 0.0, mature);\n"
    "  gl_Position = vec4(p / uResolution * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n"
    ;

static const char *BEAD_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "flat in vec2 vAt;\n"
    "flat in float vRadius;\n"
    "flat in vec4 vInk;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float cover = clamp(vRadius + 0.5 - length(gl_FragCoord.xy - vAt), 0.0, 1.0);\n"
    "  o = vInk * cover;\n"
    "}\n"
    ;

static const char *SLAB_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uInk;      // r: mineral, g: fresh mineral, b: crack, a: old mineral\n"
    "uniform vec2 uResolution;\n"
    "uniform vec2 uCentre;\n"
    "uniform float uScale;\n"
    "uniform float uGrain;\n"
    "uniform vec3 uStoneA;\n"
    "uniform vec3 uStoneB;\n"
    "uniform vec3 uMineral;\n"
    "uniform vec3 uYoung;\n"
    "uniform vec3 uFresh;\n"
    "uniform vec3 uStain;\n"
    "uniform vec3 uCrackTone;\n"
    "uniform vec2 uSlabA;\n"
    "uniform vec2 uSlabB;\n"
    "uniform float uSlabMix;\n"
    "uniform float uFigure;\n"
    "uniform float uStainAmount;\n"
    "uniform float uFreshAmount;\n"
    "uniform float uFrame;\n"
    "uniform float uDetail;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float lattice(ivec2 p) {\n"
    "  return float(pcg(uint(p.x) + pcg(uint(p.y))) >> 8u) / 16777216.0;\n"
    "}\n"
    "// Gradient noise, about -0.5..0.5.\n"
    "float corner(ivec2 c, vec2 f) {\n"
    "  uint h = pcg(uint(c.x) + pcg(uint(c.y)));\n"
    "  vec2 g = vec2(float(h & 0xffffu), float(h >> 16u)) / 32767.5 - 1.0;\n"
    "  return dot(g, f);\n"
    "}\n"
    "float noise(vec2 p) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  vec2 w = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n"
    "  ivec2 c = ivec2(i);\n"
    "  return 0.7 * mix(\n"
    "    mix(corner(c, f), corner(c + ivec2(1, 0), f - vec2(1.0, 0.0)), w.x),\n"
    "    mix(corner(c + ivec2(0, 1), f - vec2(0.0, 1.0)), corner(c + ivec2(1, 1), f - vec2(1.0, 1.0)), w.x),\n"
    "    w.y);\n"
    "}\n"
    "float fbm(vec2 p) {\n"
    "  float sum = 0.0;\n"
    "  float amp = 0.5;\n"
    "  for (int k = 0; k < 4; k++) {\n"
    "    sum += amp * noise(p);\n"
    "    p = mat2(1.616, 1.228, -1.228, 1.616) * p + vec2(17.3, 9.1);\n"
    "    amp *= 0.5;\n"
    "  }\n"
    "  return sum;\n"
    "}\n"
    "// Specks: one point somewhere in each cell, a few of them dark, fewer pale.\n"
    "float specks(vec2 p) {\n"
    "  vec2 i = floor(p);\n"
    "  float sum = 0.0;\n"
    "  for (int dy = -1; dy <= 1; dy++) {\n"
    "    for (int dx = -1; dx <= 1; dx++) {\n"
    "      ivec2 c = ivec2(i) + ivec2(dx, dy);\n"
    "      uint h = pcg(uint(c.x) + pcg(uint(c.y) + 77u));\n"
    "      vec2 at = vec2(c) + vec2(float(h & 255u), float((h >> 8u) & 255u)) / 255.0;\n"
    "      float kind = float((h >> 16u) & 255u) / 255.0;\n"
    "      float size = 0.07 + 0.2 * float(h >> 24u) / 255.0;\n"
    "      float dot_ = 1.0 - smoothstep(0.4 * size, size, length(p - at));\n"
    "      sum += dot_ * (kind < 0.16 ? -1.0 : kind > 0.95 ? 0.7 : 0.0);\n"
    "    }\n"
    "  }\n"
    "  return sum;\n"
    "}\n"
    "\n"
    "// The slab: q is in units of the square root of its area.\n"
    "vec3 stone(vec2 q) {\n"
    "  vec2 bend = q + 0.2 * vec2(fbm(q * 1.1 + 3.0), fbm(q * 1.1 + 40.0));\n"
    "  float cloud = fbm(bend * 1.6);\n"
    "  float mottle = fbm(bend * 5.5 + 31.0);\n"
    "  float rust = smoothstep(0.08, 0.3, fbm(bend * 2.3 + 57.0));\n"
    "  float sugar = lattice(ivec2(floor(q * 900.0))) - 0.5;\n"
    "  vec3 c = mix(uStoneA, uStoneB, smoothstep(-0.22, 0.22, cloud + 0.4 * mottle * uFigure));\n"
    "  c *= mix(vec3(1.0), uStain, 0.34 * uFigure * rust);\n"
    "  float shade = 1.0 + uFigure * (0.26 * mottle + 0.12 * cloud) + 0.03 * sugar;\n"
    "  if (uDetail > 0.5) {\n"
    "    shade += 0.13 * uFigure * specks(q * 110.0);\n"
    "  }\n"
    "  return c * shade;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 px = gl_FragCoord.xy;\n"
    "  vec2 world = uCentre + (px - 0.5 * uResolution) / uScale;\n"
    "  vec2 q = world / uGrain;\n"
    "  vec3 ground = stone(q + uSlabA);\n"
    "  if (uSlabMix > 0.0) ground = mix(ground, stone(q + uSlabB), uSlabMix);\n"
    "  vec2 d = vUv - 0.5;\n"
    "  ground *= 1.0 - 0.16 * smoothstep(0.12, 0.9, dot(d, d) * 2.0);\n"
    "\n"
    "  vec4 ink = texture(uInk, vUv);\n"
    "  // What has seeped into the stone round the mineral and along the crack.\n"
    "  float halo = 0.0;\n"
    "  if (uStainAmount > 0.0) {\n"
    "    vec4 a = textureLod(uInk, vUv, 2.0);\n"
    "    vec4 b = textureLod(uInk, vUv, 3.5);\n"
    "    vec4 c = textureLod(uInk, vUv, 5.0);\n"
    "    halo = 0.55 * (a.r + 0.8 * a.b) + 0.75 * (b.r + 1.6 * b.b) + 0.9 * (c.r + 2.0 * c.b);\n"
    "    halo *= 1.0 + 0.9 * noise(q * 23.0 + 13.0);\n"
    "  }\n"
    "  ground *= mix(vec3(1.0), uStain, clamp(uStainAmount * halo, 0.0, 0.9));\n"
    "\n"
    "  float cover = ink.r;\n"
    "  float mature = cover > 0.0 ? ink.a / cover : 0.0;\n"
    "  float fresh = cover > 0.0 ? ink.g / cover : 0.0;\n"
    "  vec3 mineral = mix(uYoung, uMineral, mature);\n"
    "  mineral = mix(mineral, uFresh, uFreshAmount * fresh);\n"
    "  // A film of oxide, not paint: a little of the stone's grain shows through it.\n"
    "  float film = cover * (0.93 + 0.14 * noise(q * 150.0 + 7.0));\n"
    "  vec3 c = mix(ground, mineral * (1.0 + 0.3 * noise(q * 60.0)), film);\n"
    "  c = mix(c, uCrackTone, 0.8 * ink.b * (1.0 - cover));\n"
    "\n"
    "  // +-1/2 level of noise against banding.\n"
    "  uint n = pcg(uint(px.x) + pcg(uint(px.y) + pcg(uint(uFrame))));\n"
    "  c += (float(n >> 8u) / 16777216.0 - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n"
    ;


/* ─────────────────────────────── constants ─────────────────────────────── */

#define CAPACITY 160000
#define DISSOLVE 20.0
#define LEAD 5.0
#define ARRIVE 10.0
#define DARKEN 2.6
#define THICKEN 26.0
#define EDGE 50.0

#define EPS 1e-3
#define CELL 2
#define GRID 2048
#define HALF ((GRID * CELL) / 2)
#define LIMIT 2000.0
#define CLEARANCE 2.0
#define LEVELS 10
#define KICKS 64
#define ASPECT_MIN 0.42
#define ASPECT_MAX 3.6

#define MAX_CRACKS 5
#define MAX_LINE 65 /* (1 << 6) + 1 points */
#define MAX_POINTS 8

/* ──────────────────────────────── integers ─────────────────────────────── */

static uint32_t hash32(uint32_t x) { return ss_hash32(x); }

static uint32_t mix(uint32_t a, uint32_t b) {
  return hash32(hash32(a ^ 0x9e3779b9u) + b * 0x85ebca6bu + 0x632be5abu);
}

static double unit(uint32_t key, uint32_t i) { return mix(key, i) / 4294967296.0; }

typedef struct { uint32_t a, b, c, d; } Random;

static double rnd_next(Random *r) {
  uint32_t t = r->a + r->b + r->d;
  r->d = r->d + 1;
  r->a = r->b ^ (r->b >> 9);
  r->b = r->c + (r->c << 3);
  r->c = (r->c << 21) | (r->c >> 11);
  r->c = r->c + t;
  return t / 4294967296.0;
}

static void rnd_seed(Random *r, uint32_t seed) {
  r->a = hash32(seed ^ 0x9e3779b9u);
  r->b = hash32(r->a ^ 0x243f6a88u);
  r->c = hash32(r->b ^ 0xb7e15162u);
  r->d = 1;
  for (int i = 0; i < 12; i++) rnd_next(r);
}

/* ───────────────────────────── exact sampling ──────────────────────────── */

static void direction(Random *rng, double *out) {
  for (;;) {
    double a = 2 * rnd_next(rng) - 1;
    double b = 2 * rnd_next(rng) - 1;
    double s = a * a + b * b;
    if (s > 1 || s < 1e-12) continue;
    out[0] = (a * a - b * b) / s;
    out[1] = (2 * a * b) / s;
    return;
  }
}

static void come_back(Random *rng, double x, double y, double R, double *out) {
  double r = sqrt(x * x + y * y);
  double k = (r - R) / (r + R);
  direction(rng, out);
  double c = out[0], s = out[1];
  double den = c * c + k * k * s * s;
  double ct = (c * c - k * k * s * s) / den;
  double st = (2 * k * s * c) / den;
  double ux = x / r, uy = y / r;
  out[0] = R * (ux * ct - uy * st);
  out[1] = R * (uy * ct + ux * st);
}

static double come_down(Random *rng, double above, double *scratch) {
  for (;;) {
    direction(rng, scratch);
    double c = scratch[0];
    if (c > 1e-9 || c < -1e-9) return (above * scratch[1]) / c;
  }
}

/* ──────────────────────────────── the scene ────────────────────────────── */

enum { SRC_CRACK, SRC_FRACTURES, SRC_POINT, SRC_POINTS };

typedef struct {
  int index;
  double grain, reach, period;
  int ncracks;
  int crack_len[MAX_CRACKS]; /* points per polyline */
  double cracks[MAX_CRACKS][2 * MAX_LINE];
  int npoints;
  double points[2 * MAX_POINTS];
  double cos, sin, ox, oy;
} Scene;

static double clamp_aspect(double a) { return a < ASPECT_MIN ? ASPECT_MIN : a > ASPECT_MAX ? ASPECT_MAX : a; }

static void rough_line(double *out, uint32_t key, double ax, double ay, double bx, double by, double px,
                       double py, double amplitude, int levels) {
  int count = (1 << levels) + 1;
  double off[MAX_LINE] = {0};
  double amp = amplitude;
  uint32_t k = 0;
  for (int span = count - 1; span > 1; span >>= 1) {
    int half = span >> 1;
    for (int i = half; i < count - 1; i += span)
      off[i] = 0.5 * (off[i - half] + off[i + half]) + amp * (2 * unit(key, k++) - 1);
    amp *= 0.52;
  }
  for (int i = 0; i < count; i++) {
    double t = (double)i / (count - 1);
    out[2 * i] = ax + (bx - ax) * t + px * off[i];
    out[2 * i + 1] = ay + (by - ay) * t + py * off[i];
  }
}

static void make_scene(Scene *sc, uint32_t seed, int index, double aspect, int source, double grain,
                       double reach) {
  memset(sc, 0, sizeof *sc);
  double a = clamp_aspect(aspect);
  double w = grain * sqrt(a);
  double h = grain / sqrt(a);
  int portrait = h > w;
  double L = portrait ? h : w;
  double S = portrait ? w : h;
  uint32_t key = mix(mix(seed, 0x037acc), (uint32_t)index);
#define u(i) unit(key, (uint32_t)(i))
  double period = 0, limit = reach * S, t = 0, ox = 0, oy = 0;

  if (source == SRC_CRACK) {
    period = 4 * ceil((1.1 * L + 8) / 4);
    rough_line(sc->cracks[0], mix(key, 11), -0.5 * period, 0, 0.5 * period, 0, 0, 1, 0.02 * S, 6);
    sc->crack_len[0] = (1 << 6) + 1;
    sc->ncracks = 1;
    t = 0.09 * (u(3) - 0.5) * fmin(1, (1.6 * S) / L);
    oy = (u(1) < 0.5 ? -1 : 1) * S * (0.04 + 0.12 * u(2));
  } else if (source == SRC_FRACTURES) {
    int count = 2 + (int)floor(3 * u(1));
    double mid[2 * 4];
    limit *= 0.7;
    int c = 0;
    for (int i = 0; i < count; i++) {
      double q = 2 * u(40 + i) - 1;
      double cs = (1 - q * q) / (1 + q * q);
      double sn = (2 * q) / (1 + q * q);
      double half = S * (0.1 + 0.16 * u(50 + i));
      double roomX = fmax(0.05 * L, 0.46 * L - half * fabs(cs) - 0.5 * limit);
      double roomY = fmax(0.03 * S, 0.44 * S - half * fabs(sn) - 0.5 * limit);
      double best = -1;
      for (int k = 0; k < 12; k++) {
        double x = 2 * roomX * (u(100 + c) - 0.5);
        double y = 2 * roomY * (u(101 + c) - 0.5);
        c += 2;
        double nearby = 1e30;
        for (int p = 0; p < i; p++) {
          double dx = x - mid[2 * p], dy = y - mid[2 * p + 1];
          nearby = fmin(nearby, dx * dx + dy * dy);
        }
        if (nearby > best) {
          best = nearby;
          mid[2 * i] = x;
          mid[2 * i + 1] = y;
        }
      }
      double mx = mid[2 * i], my = mid[2 * i + 1];
      rough_line(sc->cracks[i], mix(key, 60 + i), mx - half * cs, my - half * sn, mx + half * cs,
                 my + half * sn, -sn, cs, 0.03 * half, 4);
      sc->crack_len[i] = (1 << 4) + 1;
    }
    sc->ncracks = count;
  } else if (source == SRC_POINT) {
    sc->points[0] = 0.2 * L * (u(1) - 0.5);
    sc->points[1] = 0.08 * S * (u(2) - 0.5);
    sc->npoints = 1;
  } else {
    int count = 4 + (int)floor(5 * u(1));
    limit *= 0.8;
    double roomX = fmax(0.1 * L, 0.48 * L - limit);
    double roomY = fmax(0.05 * S, 0.48 * S - limit);
    int c = 0;
    double *points = sc->points;
    for (int i = 0; i < count; i++) {
      double best = -1;
      for (int k = 0; k < 12; k++) {
        double x = 2 * roomX * (u(100 + c) - 0.5);
        double y = 2 * roomY * (u(101 + c) - 0.5);
        c += 2;
        double nearby = 1e30;
        for (int p = 0; p < i; p++) {
          double dx = x - points[2 * p], dy = y - points[2 * p + 1];
          nearby = fmin(nearby, dx * dx + dy * dy);
        }
        if (nearby > best) {
          best = nearby;
          points[2 * i] = x;
          points[2 * i + 1] = y;
        }
      }
    }
    sc->npoints = count;
  }
#undef u

  double cs = (1 - t * t) / (1 + t * t);
  double sn = (2 * t) / (1 + t * t);
  if (portrait) {
    double c = cs;
    cs = -sn;
    sn = c;
    double o = ox;
    ox = -oy;
    oy = o;
  }
  sc->index = index;
  sc->grain = grain;
  sc->reach = limit;
  sc->period = period;
  sc->cos = cs;
  sc->sin = sn;
  sc->ox = ox;
  sc->oy = oy;
}

/* ────────────────────────────── the aggregate ──────────────────────────── */

typedef struct {
  double *x, *y;
  int32_t *parent, *root, *next, *head;
  uint8_t *nearby;
  int offset[LEVELS];
  int n, seeds, done;
  double period, rmax, launch, top, bottom, spread, reach, stick;
  Random rng;
  double v[2];
  int i0, i1, nx;
  int hit;
  double hit_shift;
  size_t near_total;
} Aggregate;

static void agg_alloc(Aggregate *g) {
  g->x = malloc(sizeof(double) * CAPACITY);
  g->y = malloc(sizeof(double) * CAPACITY);
  g->parent = malloc(sizeof(int32_t) * CAPACITY);
  g->root = malloc(sizeof(int32_t) * CAPACITY);
  g->next = malloc(sizeof(int32_t) * CAPACITY);
  g->head = malloc(sizeof(int32_t) * GRID * GRID);
  size_t total = 0;
  for (int l = 0; l < LEVELS; l++) {
    g->offset[l] = (int)total;
    total += (size_t)(GRID >> l) * (GRID >> l);
  }
  g->near_total = total;
  g->nearby = malloc(total);
}

static void agg_free(Aggregate *g) {
  free(g->x); free(g->y); free(g->parent); free(g->root); free(g->next); free(g->head); free(g->nearby);
}

static double agg_wrap(const Aggregate *g, double x) {
  double P = g->period;
  return P > 0 ? x - P * floor((x + 0.5 * P) / P) : x;
}

static double agg_nearest(Aggregate *g, double x, double y, int ix, int iy, double within) {
  double P = g->period;
  double best = within * within;
  int at = -1;
  double by = 0;
  for (int cy = iy - 1; cy <= iy + 1; cy++) {
    if (cy < 0 || cy >= GRID) continue;
    int row = cy * GRID;
    for (int cx = ix - 1; cx <= ix + 1; cx++) {
      int wx = cx;
      double shift = 0;
      if (P > 0) {
        if (cx < g->i0) { wx = cx + g->nx; shift = -P; }
        else if (cx > g->i1) { wx = cx - g->nx; shift = P; }
      } else if (cx < 0 || cx >= GRID) continue;
      for (int j = g->head[row + wx]; j >= 0; j = g->next[j]) {
        double dx = g->x[j] + shift - x;
        double dy = g->y[j] - y;
        double d2 = dx * dx + dy * dy;
        if (d2 < best) {
          best = d2;
          at = j;
          by = shift;
        }
      }
    }
  }
  g->hit = at;
  g->hit_shift = by;
  return sqrt(best);
}

static int agg_free_at(Aggregate *g, double x, double y, double within) {
  agg_nearest(g, x, y, (int)floor((x + HALF) / CELL), (int)floor((y + HALF) / CELL), within);
  return g->hit < 0;
}

static void agg_mark(Aggregate *g, int ix, int iy) {
  for (int l = 0; l < LEVELS; l++) {
    int size = GRID >> l;
    int cx = ix >> l, cy = iy >> l;
    if (cx < -1 || cx > size) continue;
    int base = g->offset[l];
    int x0 = cx > 0 ? cx - 1 : 0;
    int x1 = cx < size - 1 ? cx + 1 : size - 1;
    int y0 = cy > 0 ? cy - 1 : 0;
    int y1 = cy < size - 1 ? cy + 1 : size - 1;
    for (int yy = y0; yy <= y1; yy++)
      for (int xx = x0; xx <= x1; xx++) g->nearby[base + yy * size + xx] = 1;
  }
}

static void agg_put(Aggregate *g, double x, double y, int parent) {
  int i = g->n++;
  double P = g->period;
  g->x[i] = x;
  g->y[i] = y;
  g->parent[i] = parent;
  int root = parent < 0 ? i : g->root[parent];
  g->root[i] = root;
  int ix = (int)floor((x + HALF) / CELL);
  int iy = (int)floor((y + HALF) / CELL);
  int cell = iy * GRID + ix;
  g->next[i] = g->head[cell];
  g->head[cell] = i;
  for (int copy = P > 0 ? -1 : 0; copy <= (P > 0 ? 1 : 0); copy++) agg_mark(g, ix + copy * g->nx, iy);
  if (P > 0) {
    if (y + CLEARANCE > g->top) g->top = y + CLEARANCE;
    if (y - CLEARANCE < g->bottom) g->bottom = y - CLEARANCE;
    if (g->top > LIMIT || g->bottom < -LIMIT) g->done = 1;
  } else {
    double r = sqrt(x * x + y * y);
    if (r > g->rmax) {
      g->rmax = r;
      g->launch = r + CLEARANCE;
    }
    if (g->launch > LIMIT) g->done = 1;
  }
  if (parent >= 0) {
    double dx = x - g->x[root];
    if (P > 0) dx -= P * floor(dx / P + 0.5);
    double dy = y - g->y[root];
    double away = sqrt(dx * dx + dy * dy);
    if (away > g->spread) g->spread = away;
    if (away > g->reach) g->done = 1;
  }
  if (g->n >= CAPACITY) g->done = 1;
}

static int agg_seed(Aggregate *g, double x, double y) {
  if (g->n >= CAPACITY) return 0;
  x = agg_wrap(g, x);
  double room = LIMIT - CLEARANCE - 1;
  if (g->period > 0 ? (y > room || y < -room) : x * x + y * y > room * room) return 0;
  if (!agg_free_at(g, x, y, 1 - 1e-9)) return 0;
  agg_put(g, x, y, -1);
  return 1;
}

static void agg_chain(Aggregate *g, const double *line, int npts) {
  int len = 2 * npts;
  double cx = line[0], cy = line[1];
  agg_seed(g, cx, cy);
  for (int i = 2; i < len; i += 2) {
    double ax = line[i - 2], ay = line[i - 1];
    double dx = line[i] - ax, dy = line[i + 1] - ay;
    double dd = dx * dx + dy * dy;
    if (dd < 1e-18) continue;
    for (;;) {
      double fx = ax - cx, fy = ay - cy;
      double b = fx * dx + fy * dy;
      double c = fx * fx + fy * fy - 1;
      double disc = b * b - dd * c;
      if (disc < 0) break;
      double t = (-b + sqrt(disc)) / dd;
      if (t > 1) break;
      cx = ax + dx * t;
      cy = ay + dy * t;
      agg_seed(g, cx, cy);
    }
  }
}

static void agg_begin(Aggregate *g, uint32_t seed, const Scene *sc, double stick) {
  for (int i = 0; i < GRID * GRID; i++) g->head[i] = -1;
  memset(g->nearby, 0, g->near_total);
  g->n = 0;
  g->seeds = 0;
  g->done = 0;
  g->rmax = 0;
  g->launch = CLEARANCE;
  g->top = CLEARANCE;
  g->bottom = -CLEARANCE;
  g->spread = 0;
  g->stick = stick;
  g->reach = sc->reach;
  g->period = sc->period;
  g->nx = (int)(sc->period / CELL);
  g->i0 = sc->period > 0 ? (int)((HALF - sc->period / 2) / CELL) : 0;
  g->i1 = sc->period > 0 ? g->i0 + g->nx - 1 : GRID - 1;
  rnd_seed(&g->rng, mix(mix(seed, 0x0d1a), (uint32_t)sc->index));
  for (int i = 0; i < sc->npoints; i++) agg_seed(g, sc->points[2 * i], sc->points[2 * i + 1]);
  for (int k = 0; k < sc->ncracks; k++) agg_chain(g, sc->cracks[k], sc->crack_len[k]);
  if (g->n == 0) agg_seed(g, 0, 0);
  g->seeds = g->n;
}

static void agg_walk(Aggregate *g) {
  Random *rng = &g->rng;
  double *v = g->v;
  double P = g->period;
  double R = g->launch;
  double outside = R * R * (1 + 1e-12);
  double top = g->top, bottom = g->bottom;
  double x, y;
  if (P > 0) {
    y = rnd_next(rng) < 0.5 ? top : bottom;
    x = P * (rnd_next(rng) - 0.5);
  } else {
    direction(rng, v);
    x = R * v[0];
    y = R * v[1];
  }
  for (;;) {
    if (P > 0) {
      if (y > top + 1e-9) {
        x = agg_wrap(g, x + come_down(rng, y - top, v));
        y = top;
        continue;
      }
      if (y < bottom - 1e-9) {
        x = agg_wrap(g, x + come_down(rng, bottom - y, v));
        y = bottom;
        continue;
      }
    } else if (x * x + y * y > outside) {
      come_back(rng, x, y, R, v);
      x = v[0];
      y = v[1];
      continue;
    }
    int ix = (int)floor((x + HALF) / CELL);
    int iy = (int)floor((y + HALF) / CELL);
    double radius;
    if (g->nearby[iy * GRID + ix]) {
      double d = agg_nearest(g, x, y, ix, iy, 2);
      double gap = d - 1;
      if (gap < EPS) {
        int j = g->hit;
        double jx = g->x[j] + g->hit_shift;
        if (g->stick < 1 && rnd_next(rng) >= g->stick) {
          int moved = 0;
          for (int k = 0; k < KICKS; k++) {
            direction(rng, v);
            double nx = agg_wrap(g, x + v[0]);
            double ny = y + v[1];
            if (agg_free_at(g, nx, ny, 1)) {
              x = nx;
              y = ny;
              moved = 1;
              break;
            }
          }
          if (moved) continue;
        }
        double px = agg_wrap(g, jx + (x - jx) / d);
        double py = g->y[j] + (y - g->y[j]) / d;
        agg_put(g, px, py, j);
        return;
      }
      radius = gap;
    } else {
      int l = 1;
      while (l < LEVELS && !g->nearby[g->offset[l] + (iy >> l) * (GRID >> l) + (ix >> l)]) l++;
      radius = (1 << l) - 1;
    }
    direction(rng, v);
    x = agg_wrap(g, x + radius * v[0]);
    y += radius * v[1];
  }
}

static void agg_grow(Aggregate *g, long count) {
  long added = 0;
  while (added < count && !g->done) {
    agg_walk(g);
    added++;
  }
}

static long shown_by(long step, long steps, long total) {
  if (step <= 0) return 0;
  if (step >= steps) return total;
  double v = 1 - (double)step / steps;
  return (long)floor(total * (1 - v * sqrt(v)));
}

/* ─────────────────────────────── materials ─────────────────────────────── */

typedef struct {
  const char *id, *stoneA, *stoneB, *mineral, *young, *fresh, *stain, *crack;
} Material;

static const Material MATERIALS[] = {
    {"limestone", "#e9e0cb", "#dbcfb4", "#15100c", "#3b2415", "#8a5326", "#c99a5e", "#5f4d3a"},
    {"sandstone", "#e3c9a2", "#d3ad7c", "#1f0f08", "#4a2410", "#9a4a1c", "#b86a30", "#6a4526"},
    {"marble", "#eeeeea", "#dadcdd", "#0e1114", "#28313a", "#56687a", "#a9b3bb", "#646b72"},
    {"ink", NULL, "#e2dccd", NULL, NULL, NULL, "#c9c2b2", NULL}, /* filled from the ink palette */
};

static double smooth01(double v) {
  double t = v < 0 ? 0 : v > 1 ? 1 : v;
  return t * t * (3 - 2 * t);
}

/* ─────────────────────────────── the piece ─────────────────────────────── */

typedef struct {
  float *data;
  int count, seeds;
  int has_scene;
  Scene scene;
} Sheet;

static const ParamDef PARAMS[] = {
    {"source", P_STR, 0, "crack"}, {"grain", P_NUM, 760},    {"reach", P_NUM, 0.3},
    {"stick", P_NUM, 1},           {"growth", P_NUM, 90},    {"rest", P_NUM, 25},
    {"deposit", P_NUM, 0.5},       {"fresh", P_NUM, 0.7},    {"stain", P_NUM, 0.5},
    {"figure", P_NUM, 0.6},        {"stone", P_STR, 0, "limestone"},
};

static const RefDef REFS[] = {
    {198111, ""},
    {1981, ""},
    {47, "source=point grain=900 reach=0.4 stone=ink"},
    {47, "source=fractures stone=sandstone"},
    {1400, "source=points reach=0.36 stone=marble"},
    {9, "stick=0.2 reach=0.24"},
};

typedef struct {
  const ArtCtx *ctx;
  double timestep;
  Aggregate agg;
  Sheet now, old, ahead;
  int ahead_ready;
  long step, tick, grow_steps, rest_steps, shown;
  long old_age, old_grow, old_since;
  GLuint bead_prog, slab_prog;
  GLuint vaos[2], buffers[2];
  int now_buffer, uploaded, old_dirty;
  GLuint ink_tex, ink_fbo;
  int tw, th;
  GLint ub_res, ub_centre, ub_scale, ub_lie, ub_now, ub_cut, ub_crack, ub_deposit, ub_arrive,
      ub_darken, ub_thicken, ub_edge;
  GLint us_ink, us_res, us_centre, us_scale, us_grain, us_stoneA, us_stoneB, us_mineral, us_young,
      us_fresh, us_stain, us_crack, us_slabA, us_slabB, us_slabmix, us_figure, us_stainamt,
      us_freshamt, us_frame, us_detail;
} State;

static double js_round(double v) { return floor(v + 0.5); }

static int source_of(const Params *p) {
  if (P_is(p, "source", "fractures")) return SRC_FRACTURES;
  if (P_is(p, "source", "point")) return SRC_POINT;
  if (P_is(p, "source", "points")) return SRC_POINTS;
  return SRC_CRACK;
}

static double slab_aspect(const State *s) {
  double width = s->ctx->w / s->ctx->dpr, height = s->ctx->h / s->ctx->dpr;
  return js_round((64 * fmax(1, width)) / fmax(1, height)) / 64;
}

static void prepare(State *s, int index) {
  const Params *p = &s->ctx->params;
  make_scene(&s->ahead.scene, s->ctx->seed, index, slab_aspect(s), source_of(p), P_num(p, "grain"),
             P_num(p, "reach"));
  s->ahead.has_scene = 1;
  agg_begin(&s->agg, s->ctx->seed, &s->ahead.scene, P_num(p, "stick"));
  s->ahead_ready = 0;
}

static void pump(State *s, long count) {
  Aggregate *g = &s->agg;
  agg_grow(g, count);
  if (!g->done) return;
  float *data = s->ahead.data;
  int crack = s->ahead.scene.ncracks > 0;
  for (int i = 0; i < g->n; i++) {
    data[4 * i] = (float)g->x[i];
    data[4 * i + 1] = (float)g->y[i];
    data[4 * i + 2] = i < g->seeds && crack ? -1.0f : 0.0f;
    data[4 * i + 3] = (float)((hash32((uint32_t)i + 0x9e37) >> 8) / 16777216.0);
  }
  s->ahead.count = g->n;
  s->ahead.seeds = g->seeds;
  s->ahead_ready = 1;
}

static void take(State *s) {
  const Params *p = &s->ctx->params;
  if (!s->ahead_ready) pump(s, 0x7fffffffL);
  Sheet t = s->now;
  s->now = s->ahead;
  s->ahead = t;
  s->step = 0;
  s->shown = 0;
  s->uploaded = 0;
  s->grow_steps = (long)fmax(120, js_round(P_num(p, "growth") / s->timestep));
  s->rest_steps = (long)fmax(60, js_round(P_num(p, "rest") / s->timestep));
}

static long lead_steps(const State *s) {
  long a = (long)js_round(LEAD / s->timestep), b = s->grow_steps >> 2;
  return a < b ? a : b;
}

static void reveal(State *s) {
  long total = s->now.count - s->now.seeds;
  long lead = lead_steps(s);
  long target = shown_by(s->step - lead, s->grow_steps - lead, total);
  for (long k = s->shown; k < target; k++) s->now.data[4 * (s->now.seeds + k) + 2] = (float)s->step;
  if (target > s->shown) s->shown = target;
}

static void advance(State *s) {
  Sheet t = s->old;
  s->old = s->now;
  s->now = t;
  s->old_age = s->step;
  s->old_grow = s->grow_steps;
  s->old_since = s->tick;
  s->old_dirty = 1;
  s->now_buffer = 1 - s->now_buffer;
  int next = s->ahead.scene.index + 1;
  take(s);
  prepare(s, next);
}

static void release_targets(State *s) {
  if (s->ink_fbo) glDeleteFramebuffers(1, &s->ink_fbo);
  if (s->ink_tex) glDeleteTextures(1, &s->ink_tex);
  s->ink_fbo = s->ink_tex = 0;
}

static void allocate_targets(State *s) {
  release_targets(s);
  s->tw = s->ctx->w > 1 ? s->ctx->w : 1;
  s->th = s->ctx->h > 1 ? s->ctx->h : 1;
  s->ink_tex = ss_texture(s->tw, s->th, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  s->ink_fbo = ss_fbo(s->ink_tex);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->timestep = ctx->timestep > 0 ? ctx->timestep : 1.0 / 60;

  s->bead_prog = ss_program(BEAD_VERTEX, BEAD_FRAGMENT);
  s->slab_prog = ss_program(SS_FULLSCREEN_VERTEX, SLAB_FRAGMENT);
#define UB(name, str) s->name = glGetUniformLocation(s->bead_prog, str)
  UB(ub_res, "uResolution"); UB(ub_centre, "uCentre"); UB(ub_scale, "uScale"); UB(ub_lie, "uLie");
  UB(ub_now, "uNow"); UB(ub_cut, "uCut"); UB(ub_crack, "uCrack"); UB(ub_deposit, "uDeposit");
  UB(ub_arrive, "uArrive"); UB(ub_darken, "uDarken"); UB(ub_thicken, "uThicken"); UB(ub_edge, "uEdge");
#undef UB
#define US(name, str) s->name = glGetUniformLocation(s->slab_prog, str)
  US(us_ink, "uInk"); US(us_res, "uResolution"); US(us_centre, "uCentre"); US(us_scale, "uScale");
  US(us_grain, "uGrain"); US(us_stoneA, "uStoneA"); US(us_stoneB, "uStoneB"); US(us_mineral, "uMineral");
  US(us_young, "uYoung"); US(us_fresh, "uFresh"); US(us_stain, "uStain"); US(us_crack, "uCrackTone");
  US(us_slabA, "uSlabA"); US(us_slabB, "uSlabB"); US(us_slabmix, "uSlabMix"); US(us_figure, "uFigure");
  US(us_stainamt, "uStainAmount"); US(us_freshamt, "uFreshAmount"); US(us_frame, "uFrame");
  US(us_detail, "uDetail");
#undef US

  glGenVertexArrays(2, s->vaos);
  glGenBuffers(2, s->buffers);
  for (int k = 0; k < 2; k++) {
    glBindVertexArray(s->vaos[k]);
    glBindBuffer(GL_ARRAY_BUFFER, s->buffers[k]);
    glBufferData(GL_ARRAY_BUFFER, CAPACITY * 16, NULL, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 16, (const void *)0);
    glVertexAttribDivisor(0, 1);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  agg_alloc(&s->agg);
  s->now.data = calloc((size_t)CAPACITY * 4, sizeof(float));
  s->old.data = calloc((size_t)CAPACITY * 4, sizeof(float));
  s->ahead.data = calloc((size_t)CAPACITY * 4, sizeof(float));
  s->old_since = -1000000000L;
  s->old_dirty = 1;
  allocate_targets(s);

  /* reset(): open on the dendrite before the first, fully grown. */
  s->tick = 0;
  s->now_buffer = 0;
  prepare(s, -1);
  take(s);
  for (s->step = 1; s->step <= s->grow_steps; s->step++) reveal(s);
  s->step = s->grow_steps + s->rest_steps;
  prepare(s, 0);
  advance(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->step++;
  if (s->step <= s->grow_steps) reveal(s);
  if (!s->ahead_ready) {
    long n = (long)ceil((3.0 * CAPACITY) / (s->grow_steps + s->rest_steps));
    pump(s, n > 40 ? n : 40);
  }
  s->tick++;
  if (s->step >= s->grow_steps + s->rest_steps) advance(s);
}

static void tone(GLint loc, const char *hex) {
  float c[3];
  ss_hex(hex, c);
  glUniform3f(loc, c[0], c[1], c[2]);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (!s->ink_fbo || !s->now.has_scene) return;
  int W = c->w, H = c->h;
  double ts = s->timestep;
  double now = s->step + f->alpha;
  double tick = s->tick + f->alpha;
  double seconds = tick * ts;
  double grain = s->now.scene.grain;
  double scale = sqrt((double)W * H) / grain;
  double sway = 0.012 * grain;
  double cx = sway * sin(SS_TAU * fmod(seconds / 211, 1));
  double cy = sway * 0.7 * sin(SS_TAU * fmod(seconds / 157, 1) + 1.3);

  int now_count = s->now.seeds + (int)s->shown;
  glBindBuffer(GL_ARRAY_BUFFER, s->buffers[s->now_buffer]);
  if (s->uploaded < s->now.seeds) {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)16 * s->now.seeds, s->now.data);
    s->uploaded = s->now.seeds;
  }
  if (s->uploaded < now_count) {
    glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)16 * s->uploaded, (GLsizeiptr)16 * (now_count - s->uploaded),
                    s->now.data + 4 * s->uploaded);
    s->uploaded = now_count;
  }
  if (s->old_dirty) {
    glBindBuffer(GL_ARRAY_BUFFER, s->buffers[1 - s->now_buffer]);
    if (s->old.count > 0) glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)16 * s->old.count, s->old.data);
    s->old_dirty = 0;
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  /* 1 — the mineral, into its own sheet. Grains that overlap do not add up. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->ink_fbo);
  glViewport(0, 0, W, H);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendEquation(GL_MAX);
  glBlendFunc(GL_ONE, GL_ONE);
  glUseProgram(s->bead_prog);
  glUniform2f(s->ub_res, (float)W, (float)H);
  glUniform2f(s->ub_centre, (float)cx, (float)cy);
  glUniform1f(s->ub_scale, (float)scale);
  glUniform1f(s->ub_deposit, (float)P_num(p, "deposit"));
  glUniform1f(s->ub_arrive, (float)ARRIVE);
  glUniform1f(s->ub_darken, (float)(DARKEN / ts));
  glUniform1f(s->ub_thicken, (float)(THICKEN / ts));
  glUniform1f(s->ub_edge, (float)EDGE);

  double melt = (tick - s->old_since) / (DISSOLVE / ts);
  if (melt < 1 && s->old.count > 0) {
    double m = melt < 0 ? 0 : melt;
    double back = 1 - (1 - m) * (1 - m);
    const Scene *lie = &s->old.scene;
    glUniform4f(s->ub_lie, (float)lie->cos, (float)lie->sin, (float)lie->ox, (float)lie->oy);
    glUniform1f(s->ub_now, (float)s->old_age);
    glUniform1f(s->ub_cut, (float)((s->old_grow + EDGE) * (1 - back) - EDGE * back));
    glUniform1f(s->ub_crack, (float)(1 - smooth01((m - 0.55) / 0.45)));
    glBindVertexArray(s->vaos[1 - s->now_buffer]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, s->old.count);
  }
  {
    const Scene *lie = &s->now.scene;
    long lead = lead_steps(s);
    glUniform4f(s->ub_lie, (float)lie->cos, (float)lie->sin, (float)lie->ox, (float)lie->oy);
    glUniform1f(s->ub_now, (float)now);
    glUniform1f(s->ub_cut, 1e9f);
    glUniform1f(s->ub_crack, (float)smooth01(now / (double)(lead > 1 ? lead : 1)));
    glBindVertexArray(s->vaos[s->now_buffer]);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, now_count);
  }
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);

  /* 2 — the slab, and the mineral on it. */
  Material mat = MATERIALS[0];
  for (int i = 0; i < SS_COUNT(MATERIALS); i++)
    if (P_is(p, "stone", MATERIALS[i].id)) mat = MATERIALS[i];
  if (!mat.stoneA) {
    const Palette *ink = ss_palette("ink");
    mat.stoneA = ink->background;
    mat.mineral = ink->stops[3];
    mat.young = ink->stops[2];
    mat.fresh = ink->stops[1];
    mat.crack = ink->stops[1];
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glUseProgram(s->slab_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->ink_tex);
  glGenerateMipmap(GL_TEXTURE_2D);
  glUniform1i(s->us_ink, 0);
  glUniform2f(s->us_res, (float)W, (float)H);
  glUniform2f(s->us_centre, (float)cx, (float)cy);
  glUniform1f(s->us_scale, (float)scale);
  glUniform1f(s->us_grain, (float)grain);
  tone(s->us_stoneA, mat.stoneA);
  tone(s->us_stoneB, mat.stoneB);
  tone(s->us_mineral, mat.mineral);
  tone(s->us_young, mat.young);
  tone(s->us_fresh, mat.fresh);
  tone(s->us_stain, mat.stain);
  tone(s->us_crack, mat.crack);
  int index = s->now.scene.index;
  for (int k = 0; k < 2; k++) {
    uint32_t h = hash32(c->seed ^ ((uint32_t)(index - k + 7) * 0x9e3779b1u));
    glUniform2f(k == 0 ? s->us_slabA : s->us_slabB, (float)((h & 0xffff) / 512.0), (float)((h >> 16) / 512.0));
  }
  glUniform1f(s->us_slabmix, (float)(melt < 1 ? 1 - smooth01(melt < 0 ? 0 : melt) : 0));
  glUniform1f(s->us_figure, (float)P_num(p, "figure"));
  glUniform1f(s->us_stainamt, (float)P_num(p, "stain"));
  glUniform1f(s->us_freshamt, (float)P_num(p, "fresh"));
  glUniform1f(s->us_frame, (float)(f->frame % 251));
  glUniform1f(s->us_detail, c->quality == Q_LOW ? 0.0f : 1.0f);
  ss_fullscreen();
}

/* The dendrites on screen keep their layout; only the ink sheet follows the size. */
static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_targets(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release_targets(s);
  glDeleteProgram(s->bead_prog);
  glDeleteProgram(s->slab_prog);
  glDeleteVertexArrays(2, s->vaos);
  glDeleteBuffers(2, s->buffers);
  agg_free(&s->agg);
  free(s->now.data);
  free(s->old.data);
  free(s->ahead.data);
}

const ArtDesc ART = {
    .id = "037",
    .slug = "accretion",
    .title = "Accretion",
    .title_ko = "붙어 자라는 것",
    .statement =
        "In 1981 Thomas Witten and Leonard Sander asked what shape comes of the least possible rule of "
        "growth: a particle wanders at random, and stops where it first touches. One might expect a blob. "
        "What comes is a tree, branched at every scale, so open that its mass grows only as the 1.7th power "
        "of its width, and it comes for a reason that has nothing to do with trees. A random walker comes "
        "upon the outermost points of a thing first. Whatever sticks out is fed; whatever lies behind is "
        "shielded by it, and the more it is shielded the less it grows, and the less it grows the more it "
        "is shielded. No grain knows this. The same sum is done by soot, by zinc plating out of a solution, "
        "by lightning in a block of acrylic, and by the black manganese oxide that creeps from a crack along "
        "the bedding of a limestone, which is what this work looks at. Those stones were sold for a long "
        "time as fossil ferns. Nothing in them was ever alive, and nothing in them was ever aimed; the fern "
        "is what aimlessness looks like when it is added up. The aggregate here is grown exactly as "
        "defined, one grain at a time. Most of the slab stays bare, and that is the point: the bare stone "
        "is where the wanderers never got to, because something was already in their way.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
