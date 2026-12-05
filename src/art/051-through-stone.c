/*
 * 051 Through Stone — port of gallery/src/artworks/051-through-stone (v1.0.0).
 * Monte Carlo photon transport in a scattering slab (MCML family, delta
 * tracking) on the CPU into a windowed integer plate; one shader presents it.
 */
#ifdef __clang__
#pragma STDC FP_CONTRACT OFF /* keep the walks bit-exact with the JS doubles */
#endif
#include "../core/ss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform sampler2D uFine;\n"
    "uniform sampler2D uCoarse;\n"
    "uniform sampler2D uGrain;\n"
    "uniform vec2 uRes;\n"
    "uniform vec2 uView;        // mm of slab across the canvas\n"
    "uniform float uTile;       // mm\n"
    "uniform vec2 uCells;       // cells of the fine and the coarse plate\n"
    "uniform float uGrainCells;\n"
    "uniform float uPhotons;    // photons per cell that the plate calls 1\n"
    "uniform vec3 uLamp;\n"
    "uniform float uExposure;\n"
    "uniform vec3 uVein;        // how a vein at the surface tints what passes it\n"
    "uniform vec3 uBody;        // colour of the unlit stone\n"
    "uniform float uPresence;\n"
    "uniform float uTexture;\n"
    "uniform vec2 uOffset;\n"
    "uniform vec2 uAcross;\n"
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
    "// Cubic B-spline from four bilinear reads: smooth, and never below zero.\n"
    "vec4 cubic(sampler2D tex, vec2 uv, float size) {\n"
    "  vec2 p = uv * size - 0.5;\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w0 = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  vec2 w1 = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  vec2 w2 = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  vec2 w3 = f3 / 6.0;\n"
    "  vec2 g0 = w0 + w1;\n"
    "  vec2 g1 = w2 + w3;\n"
    "  vec2 c0 = (i - 0.5 + w1 / g0) / size;\n"
    "  vec2 c1 = (i + 1.5 + w3 / g1) / size;\n"
    "  return g0.y * (g0.x * texture(tex, vec2(c0.x, c0.y)) + g1.x * texture(tex, vec2(c1.x, c0.y)))\n"
    "       + g1.y * (g0.x * texture(tex, vec2(c0.x, c1.y)) + g1.x * texture(tex, vec2(c1.x, c1.y)));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 mm = (vUv - 0.5) * uView;\n"
    "  vec2 at = mm / uTile + 0.5;\n"
    "\n"
    "  // Light that left the front face here. Where few photons arrived, read the coarser count.\n"
    "  vec4 fine = cubic(uFine, at, uCells.x);\n"
    "  vec4 coarse = cubic(uCoarse, at, uCells.y);\n"
    "  float arrived = coarse.a * uPhotons;\n"
    "  vec3 light = max(mix(coarse.rgb, fine.rgb, smoothstep(1.0, 10.0, arrived)), 0.0);\n"
    "\n"
    "  // The face of the slab: its veins where they reach the surface, its clouds, its crystals.\n"
    "  vec2 g = cubic(uGrain, at, uGrainCells).rg;\n"
    "  float px = uView.y / uRes.y;                       // mm per pixel\n"
    "  vec2 q = mm + uOffset;\n"
    "  float crystal = noise(q / max(0.55, 1.6 * px)) - 0.5;\n"
    "  float sugar = noise(q / max(1.9, 3.0 * px) + 31.0) - 0.5;\n"
    "  float haze = 0.6 * noise(q / 17.0 + 11.0) + 0.4 * noise(q / 6.5 + 57.0) - 0.5;\n"
    "  // Hairline veins: they run the way the slab's own veins run, bent by the haze.\n"
    "  float turb = 0.6 * noise(q / 41.0 + 5.0) + 0.3 * noise(q / 15.0 + 9.0) + 0.1 * noise(q / 5.0 + 3.0) - 0.5;\n"
    "  float run = dot(q, uAcross);\n"
    "  float h1 = 1.0 - abs(sin(3.14159265 * (run / 23.0 + 1.5 * turb)));\n"
    "  float h2 = 1.0 - abs(sin(3.14159265 * (dot(q, vec2(uAcross.y, uAcross.x)) / 37.0 + 1.2 * turb + 0.3)));\n"
    "  float f1 = smoothstep(0.4, 0.6, noise(q / 29.0 + 13.0));\n"
    "  float f2 = smoothstep(0.45, 0.65, noise(q / 33.0 + 91.0));\n"
    "  float hair = 0.3 * f1 * smoothstep(0.94, 0.995, h1) + 0.22 * f2 * smoothstep(0.95, 0.995, h2);\n"
    "  float vein = clamp(g.r * (1.0 + uTexture * 0.8 * (sugar + haze)) + uTexture * hair, 0.0, 1.0);\n"
    "  vec3 skin = exp(-uVein * vein);\n"
    "  float body = 1.0 + uTexture * (0.14 * crystal + 0.14 * sugar + 0.5 * haze + 0.5 * (g.g - 0.5));\n"
    "\n"
    "  vec3 lit = uLamp * light * uExposure * skin * body;\n"
    "  vec3 col = 1.0 - exp(-lit);\n"
    "  // A slab in a dark room is not quite black.\n"
    "  col += uPresence * uBody * skin * body * (0.75 + 0.5 * (g.g - 0.5));\n"
    "\n"
    "  col = pow(clamp(col, 0.0, 1.0), vec3(1.0 / 2.2));\n"
    "  col += (hash(ivec2(gl_FragCoord.xy) + ivec2(int(uFrame) * 17, 0)) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

#define STATEMENT \
    "Hold a lamp behind a slab of alabaster and the stone seems to light up from inside. " \
    "Nothing in it is glowing. The light that went in at one point is turned aside by grain " \
    "after grain until its direction means nothing, and it wanders: a few millimetres at a " \
    "time, some hundred millimetres in all before it finds a face to leave by. What is " \
    "swallowed on the way depends only on how long the way was, and blue is swallowed first. So " \
    "the middle of the glow, where the walks were short, is nearly the colour of the lamp, and " \
    "its rim, reached only by the long walks, is amber and then red. A vein is a place where " \
    "more is swallowed, and it shows as a shadow that has no sharp edge, because no photon " \
    "crossed it only once. The softness of a translucent stone is not a property of its " \
    "surface. It is the statistics of getting lost."

/* ─────────────────────────────── constants ──────────────────────────────── */

#define BLOCK 4
#define TILE 300.0
#define GRAIN 256
#define CELLS 128
#define VIEW 150.0
#define WINDOW 360
#define CAPACITY 640
#define REFERENCE 256
#define ROAM_X 0.3
#define ROAM_Y 0.27
#define EVENTS_REFERENCE 55.0
#define UNIT 4096
#define FOOTPRINT 1024
#define GAIN (REFERENCE * WINDOW * 1e-3)

static const float LAMP[3] = {1.0f, 0.88f, 0.72f};

static double js_round(double x) { return floor(x + 0.5); }

/* ──────────────────────────────── stones.ts ─────────────────────────────── */

typedef struct {
  const char *id;
  double musp;
  double mua[3], muv[3];
  double exposure;
  double band[5], ridge[4], mottle[4];
  int cloud;
} Stone;

#define NSTONES 5
static const Stone STONES[NSTONES] = {
    {"alabaster", 0.22, {0.0012, 0.0048, 0.014}, {0.028, 0.048, 0.072}, 1,
     {2, 4, 0.5, 2.4, 0.5}, {4, 0.9, 0.8, 3}, {5, 0.6, 0.85, 0.2}, 4},
    {"onyx", 0.15, {0.0011, 0.0062, 0.021}, {0.02, 0.04, 0.06}, 1.0,
     {7, 11, 0.32, 1.6, 0.85}, {5, 0.92, 0.45, 2}, {4, 0.62, 0.9, 0.1}, 3},
    {"jade", 0.26, {0.006, 0.0016, 0.0045}, {0.022, 0.009, 0.018}, 2.4,
     {1, 2, 0.6, 2, 0.15}, {4, 0.9, 0.7, 3}, {7, 0.5, 0.74, 0.9}, 6},
    {"marble", 0.34, {0.0012, 0.0034, 0.0095}, {0.05, 0.06, 0.07}, 1.7,
     {1, 2, 0.5, 3, 0.2}, {3, 0.93, 1, 4}, {3, 0.6, 0.9, 0.25}, 5},
    {"rose", 0.17, {0.0015, 0.0085, 0.0058}, {0.02, 0.04, 0.032}, 0.9,
     {1, 3, 0.7, 2, 0.2}, {6, 0.94, 0.9, 3}, {5, 0.52, 0.8, 0.5}, 7},
};

static const Stone *get_stone(const char *id) {
  for (int i = 0; i < NSTONES; i++)
    if (strcmp(STONES[i].id, id) == 0) return &STONES[i];
  return &STONES[0];
}

typedef struct {
  int m;
  float *values;
} Tile;

static void tile_init(Tile *t, Rng *rng, int m) {
  t->m = m;
  t->values = malloc(sizeof(float) * m * m);
  for (int i = 0; i < m * m; i++) t->values[i] = (float)rng_next(rng);
}

static double tile_at(const Tile *t, double u, double v) {
  int m = t->m;
  double x = u * m, y = v * m;
  double xf = floor(x), yf = floor(y);
  double fx = x - xf, fy = y - yf;
  fx = fx * fx * fx * (fx * (fx * 6 - 15) + 10);
  fy = fy * fy * fy * (fy * (fy * 6 - 15) + 10);
  int xi = (int)xf, yi = (int)yf;
  int x0 = ((xi % m) + m) % m;
  int y0 = ((yi % m) + m) % m;
  int x1 = (x0 + 1) % m;
  int y1 = (y0 + 1) % m;
  double a = t->values[y0 * m + x0];
  double b = t->values[y0 * m + x1];
  double c = t->values[y1 * m + x0];
  double d = t->values[y1 * m + x1];
  return a + (b - a) * fx + (c - a + (a - b - c + d) * fx) * fy;
}

typedef struct {
  Tile tiles[4];
  int n;
  double total, gain;
} Fbm;

static void fbm_init(Fbm *f, Rng rng, int m, int octaves, double gain) {
  double amp = 1;
  f->n = octaves;
  f->total = 0;
  f->gain = gain;
  for (int o = 0; o < octaves; o++) {
    tile_init(&f->tiles[o], &rng, m << o);
    f->total += amp;
    amp *= gain;
  }
}

static double fbm_at(const Fbm *f, double u, double v) {
  double sum = 0, amp = 1;
  for (int i = 0; i < f->n; i++) {
    sum += amp * tile_at(&f->tiles[i], u, v);
    amp *= f->gain;
  }
  return sum / f->total;
}

static void fbm_free(Fbm *f) {
  for (int i = 0; i < f->n; i++) free(f->tiles[i].values);
}

static double smoothstep_d(double a, double b, double x) {
  double t = fmin(1, fmax(0, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}

typedef struct {
  float vein[GRAIN * GRAIN];
  float cloud[GRAIN * GRAIN];
  double across[2];
} Grain;

typedef struct {
  double kx, ky, phase, wander, threshold, weight;
  Fbm warp, patch;
} Family;

static void wave_of(double angle, double cycles, double turn, double *kx, double *ky) {
  *kx = js_round(cycles * cos(angle + turn));
  *ky = js_round(cycles * sin(angle + turn));
  if (*kx == 0 && *ky == 0) *kx = 1;
}

static void quarry(const Stone *stone, Rng *rng, Grain *out) {
  const double *band = stone->band, *ridge = stone->ridge, *mottle = stone->mottle;
  const int size = GRAIN;
  Fbm warp, patch, blot, haze;
  fbm_init(&warp, rng_fork_str(rng, "warp"), 3, 4, 0.5);
  fbm_init(&patch, rng_fork_str(rng, "patch"), 2, 2, 0.5);
  fbm_init(&blot, rng_fork_str(rng, "blot"), (int)mottle[0], 3, 0.5);
  fbm_init(&haze, rng_fork_str(rng, "haze"), stone->cloud, 4, 0.55);

  double angle = rng_range(rng, 0, M_PI);
  Family fam[4];
  int nf = (int)ridge[3];
  for (int i = 0; i < nf; i++) {
    double turn = 0;
    if (i != 0) {
      double r = rng_range(rng, 0.35, 1.1);
      turn = r * (rng_next(rng) < 0.5 ? -1 : 1);
    }
    Family *f = &fam[i];
    wave_of(angle, ridge[0] * (1 + 0.7 * i), turn, &f->kx, &f->ky);
    f->phase = rng_next(rng);
    f->wander = rng_range(rng, 0.45, 0.95);
    f->threshold = fmin(0.985, ridge[1] + 0.015 * i);
    f->weight = ridge[2] / (1 + 0.55 * i);
    char label[16];
    snprintf(label, sizeof label, "bend%d", i);
    fbm_init(&f->warp, rng_fork_str(rng, label), 3 + i, 4, 0.5);
    snprintf(label, sizeof label, "fade%d", i);
    fbm_init(&f->patch, rng_fork_str(rng, label), 3 + 2 * i, 2, 0.5);
  }
  double bx, by;
  wave_of(angle, rng_int(rng, (int)band[0], (int)band[1]), 0, &bx, &by);
  double phase = rng_next(rng);

  for (int j = 0; j < size; j++) {
    double v = (j + 0.5) / size;
    for (int i = 0; i < size; i++) {
      double u = (i + 0.5) / size;
      double w = fbm_at(&warp, u, v) - 0.5;
      double here = smoothstep_d(0.3, 0.7, fbm_at(&patch, u, v));
      double swell = 0.5 + 0.5 * sin(SS_TAU * (bx * u + by * v + phase + band[2] * 6 * w));
      double a = band[4] * pow(swell, band[3]) * (0.35 + 0.65 * here);
      for (int k = 0; k < nf; k++) {
        const Family *f = &fam[k];
        double bend = fbm_at(&f->warp, u, v) - 0.5;
        double line = 1 - fabs(sin(M_PI * (f->kx * u + f->ky * v + f->phase + 2 * f->wander * bend)));
        double along = fbm_at(&f->patch, u, v);
        double strength = smoothstep_d(0.38, 0.62, along);
        double sharp = smoothstep_d(f->threshold - 0.05 * strength, 1, line);
        double smoke = smoothstep_d(f->threshold - 0.3, 1, line);
        a += f->weight * (0.78 * sharp + 0.22 * smoke * smoke) * strength;
      }
      a += mottle[3] * smoothstep_d(mottle[1], mottle[2], fbm_at(&blot, u, v));
      out->vein[j * size + i] = (float)fmin(1, a);
      out->cloud[j * size + i] = (float)fmax(-1, fmin(1, (fbm_at(&haze, u, v) - 0.5) * 5));
    }
  }
  double k0x = nf > 0 ? fam[0].kx : 1, k0y = nf > 0 ? fam[0].ky : 0;
  double k = hypot(k0x, k0y);
  out->across[0] = k0x / k;
  out->across[1] = k0y / k;
  fbm_free(&warp);
  fbm_free(&patch);
  fbm_free(&blot);
  fbm_free(&haze);
  for (int i = 0; i < nf; i++) {
    fbm_free(&fam[i].warp);
    fbm_free(&fam[i].patch);
  }
}

/* ────────────────────────────── transport.ts ────────────────────────────── */

enum { F_BACK = 0, F_FRONT = 1, F_SPENT = 2, F_LOST = 3 };

static double specular_of(double n) {
  double r = (n - 1) / (n + 1);
  return r * r;
}

typedef struct {
  double d, n, mus, g, mua, muv;
  const float *vein, *real;
  int size;
  double scale;
} Slab;

typedef struct {
  int fate;
  double x, y, length, veined, weight;
  int events;
} Flight;

#define FAINT 1e-3
#define CHANCE 10
#define STEP_LIMIT 2000000

static void walk(const Slab *slab, Rng *rng, double x, double y, Flight *flight) {
  const double d = slab->d, n = slab->n, mus = slab->mus, g = slab->g, mua = slab->mua, muv = slab->muv;
  const float *vein = slab->vein, *real = slab->real;
  const int size = slab->vein ? slab->size : 1;
  const int mask = size - 1;
  const double scale = slab->vein ? slab->scale : 1;
  const double g2 = g * g;
  const int isotropic = g > -1e-6 && g < 1e-6;
  const double n2 = n * n;
  const int mirror = n != 1;
  const double LN_FAINT = -log(FAINT), LN_CHANCE = log(CHANCE);

  double z = 0, ux = 0, uy = 0, uz = 1, length = 0, veined = 0, logWeight = 0, weight = 1;
  int events = 0, steps = 0, fate = F_LOST;

  for (;;) {
    double s = mus > 0 ? -log(1 - rng_next(rng)) / mus : INFINITY;
    int face = 0;
    if (uz > 0) {
      double reach = (d - z) / uz;
      if (s >= reach) {
        s = reach;
        face = 1;
      }
    } else if (uz < 0) {
      double reach = -z / uz;
      if (s >= reach) {
        s = reach;
        face = -1;
      }
    }
    if (vein) {
      int cx = (int)floor((x + 0.5 * s * ux) * scale) & mask;
      int cy = (int)floor((y + 0.5 * s * uy) * scale) & mask;
      double seam = vein[cy * size + cx];
      veined += s * seam;
    }
    x += s * ux;
    y += s * uy;
    z += s * uz;
    length += s;

    if (face != 0) {
      z = face > 0 ? d : 0;
      int reflect = 0;
      if (mirror) {
        double c = uz < 0 ? -uz : uz;
        double sin2 = n2 * (1 - c * c);
        if (sin2 >= 1) reflect = 1;
        else {
          double ct = sqrt(1 - sin2);
          double rs = (n * c - ct) / (n * c + ct);
          double rp = (c - n * ct) / (c + n * ct);
          reflect = rng_next(rng) < 0.5 * (rs * rs + rp * rp);
        }
      }
      if (!reflect) {
        fate = face > 0 ? F_FRONT : F_BACK;
        break;
      }
      uz = -uz;
    } else if (real && rng_next(rng) >= real[((int)floor(y * scale) & mask) * size + ((int)floor(x * scale) & mask)]) {
      /* null collision */
    } else {
      events++;
      double ct;
      if (isotropic) ct = 2 * rng_next(rng) - 1;
      else {
        double t = (1 - g2) / (1 - g + 2 * g * rng_next(rng));
        ct = (1 + g2 - t * t) / (2 * g);
        if (ct > 1) ct = 1;
        else if (ct < -1) ct = -1;
      }
      double st = sqrt(1 - ct * ct);
      double a, b, r2;
      do {
        a = 2 * rng_next(rng) - 1;
        b = 2 * rng_next(rng) - 1;
        r2 = a * a + b * b;
      } while (r2 > 1 || r2 < 1e-12);
      double inv = 1 / sqrt(r2);
      double cp = a * inv, sp = b * inv;
      if (uz > 0.99999 || uz < -0.99999) {
        ux = st * cp;
        uy = st * sp;
        uz = uz > 0 ? ct : -ct;
      } else {
        double t = sqrt(1 - uz * uz);
        double nx = (st * (ux * uz * cp - uy * sp)) / t + ux * ct;
        double ny = (st * (uy * uz * cp + ux * sp)) / t + uy * ct;
        uz = -st * cp * t + uz * ct;
        ux = nx;
        uy = ny;
      }
    }

    if (mua * length + muv * veined - logWeight > LN_FAINT) {
      if (rng_next(rng) * CHANCE < 1) {
        weight *= CHANCE;
        logWeight += LN_CHANCE;
      } else {
        fate = F_SPENT;
        break;
      }
    }
    if (++steps > STEP_LIMIT) {
      fate = F_LOST;
      break;
    }
  }
  flight->fate = fate;
  flight->x = x;
  flight->y = y;
  flight->length = length;
  flight->veined = veined;
  flight->weight = weight;
  flight->events = events;
}

/* ──────────────────────────────── plate.ts ──────────────────────────────── */

typedef struct {
  int key, radius;
  int *weights;
} Kernel;

static void footprint(Kernel *k, double sigma) {
  int radius = (int)fmax(1, ceil(2.6 * sigma));
  int side = 2 * radius + 1;
  double *raw = malloc(sizeof(double) * side * side);
  double total = 0;
  for (int j = 0; j < side; j++)
    for (int i = 0; i < side; i++) {
      double dx = i - radius, dy = j - radius;
      double w = exp(-(dx * dx + dy * dy) / (2 * sigma * sigma));
      raw[j * side + i] = w;
      total += w;
    }
  k->weights = malloc(sizeof(int) * side * side);
  int sum = 0;
  for (int i = 0; i < side * side; i++) {
    k->weights[i] = (int)floor((raw[i] / total) * FOOTPRINT);
    sum += k->weights[i];
  }
  k->weights[radius * side + radius] += FOOTPRINT - sum;
  k->radius = radius;
  free(raw);
}

#define MAX_KERNELS 16

typedef struct {
  double grid[CELLS * CELLS * 4];
  double stamp[WINDOW];
  int count[WINDOW];
  int kernel[WINDOW]; /* index into kernels, −1 none */
  uint32_t cell[WINDOW * CAPACITY];
  uint32_t light[WINDOW * CAPACITY * 3];
  Kernel kernels[MAX_KERNELS];
  int nkernels;
  int slot;
  long photons;
} Plate;

static int slot_of(long frame) { return (int)(((frame % WINDOW) + WINDOW) % WINDOW); }

static int plate_has(const Plate *p, long frame) { return p->stamp[slot_of(frame)] == (double)frame; }

static void plate_clear(Plate *p) {
  memset(p->grid, 0, sizeof p->grid);
  for (int i = 0; i < WINDOW; i++) {
    p->stamp[i] = NAN;
    p->count[i] = 0;
    p->kernel[i] = -1;
  }
  p->photons = 0;
  p->slot = -1;
}

static void plate_spread(Plate *p, const Kernel *kernel, int cx, int cy, double r, double g, double b,
                         double sign) {
  int radius = kernel->radius;
  int side = 2 * radius + 1;
  int y0 = cy - radius > 0 ? cy - radius : 0;
  int y1 = cy + radius < CELLS - 1 ? cy + radius : CELLS - 1;
  int x0 = cx - radius > 0 ? cx - radius : 0;
  int x1 = cx + radius < CELLS - 1 ? cx + radius : CELLS - 1;
  for (int y = y0; y <= y1; y++) {
    int k = (y - cy + radius) * side + (x0 - cx + radius);
    int at = (y * CELLS + x0) * 4;
    for (int x = x0; x <= x1; x++, k++, at += 4) {
      double w = sign * kernel->weights[k];
      p->grid[at] += w * r;
      p->grid[at + 1] += w * g;
      p->grid[at + 2] += w * b;
      p->grid[at + 3] += w * UNIT;
    }
  }
}

static void plate_lift(Plate *p, int slot) {
  int n = p->count[slot];
  if (p->kernel[slot] >= 0) {
    const Kernel *kernel = &p->kernels[p->kernel[slot]];
    for (int i = 0; i < n; i++) {
      int at = slot * CAPACITY + i;
      uint32_t c = p->cell[at];
      plate_spread(p, kernel, (int)(c % CELLS), (int)(c / CELLS), p->light[3 * at], p->light[3 * at + 1],
                   p->light[3 * at + 2], -1);
    }
  }
  p->photons -= n;
  p->count[slot] = 0;
  p->stamp[slot] = NAN;
}

static void plate_begin(Plate *p, long frame, double sigma) {
  int slot = slot_of(frame);
  plate_lift(p, slot);
  int key = (int)js_round(sigma * 64);
  int found = -1;
  for (int i = 0; i < p->nkernels; i++)
    if (p->kernels[i].key == key) found = i;
  if (found < 0) {
    if (p->nkernels >= MAX_KERNELS) {
      /* Never happens with fixed settings; recycle the oldest unused slot. */
      for (int i = 0; i < p->nkernels; i++) free(p->kernels[i].weights);
      p->nkernels = 0;
      for (int i = 0; i < WINDOW; i++) p->kernel[i] = -1;
    }
    found = p->nkernels++;
    p->kernels[found].key = key;
    footprint(&p->kernels[found], key / 64.0);
  }
  p->kernel[slot] = found;
  p->stamp[slot] = (double)frame;
  p->slot = slot;
}

static void plate_add(Plate *p, int cx, int cy, uint32_t r, uint32_t g, uint32_t b) {
  int slot = p->slot;
  int n = p->count[slot];
  if (n >= CAPACITY || cx < 0 || cy < 0 || cx >= CELLS || cy >= CELLS) return;
  int at = slot * CAPACITY + n;
  p->cell[at] = (uint32_t)(cy * CELLS + cx);
  p->light[3 * at] = r;
  p->light[3 * at + 1] = g;
  p->light[3 * at + 2] = b;
  p->count[slot] = n + 1;
  p->photons++;
  plate_spread(p, &p->kernels[p->kernel[slot]], cx, cy, r, g, b, 1);
}

static void plate_develop(const Plate *p, float *fine, float *coarse) {
  const int size = CELLS;
  double k = 1 / (UNIT * (double)FOOTPRINT * GAIN);
  for (int i = 0; i < size * size * 4; i++) fine[i] = (float)(p->grid[i] * k);
  int small = size / BLOCK;
  double kc = k / (BLOCK * BLOCK);
  memset(coarse, 0, sizeof(float) * small * small * 4);
  for (int y = 0; y < size; y++) {
    int row = (y / BLOCK) * small;
    for (int x = 0; x < size; x++) {
      int from = (y * size + x) * 4;
      int to = (row + x / BLOCK) * 4;
      coarse[to] += (float)(p->grid[from] * kc);
      coarse[to + 1] += (float)(p->grid[from + 1] * kc);
      coarse[to + 2] += (float)(p->grid[from + 2] * kc);
      coarse[to + 3] += (float)(p->grid[from + 3] * kc);
    }
  }
}

typedef struct {
  long cycle;
  double since, lamp, x, y;
} Moment;

typedef struct {
  long cycle, rise, fall, dark, lead;
} Timetable;

static Timetable timetable_of(double dwell, double dt, int window) {
  Timetable t;
  t.rise = (long)js_round(5 / dt);
  t.fall = (long)js_round(8 / dt);
  long c = (long)js_round(dwell / dt), m = t.rise + t.fall + 2 * window + 60;
  t.cycle = c > m ? c : m;
  t.dark = window;
  t.lead = t.rise + window + (long)js_round(4 / dt);
  return t;
}

static double ease(double t) {
  double c = fmin(1, fmax(0, t));
  return c * c * (3 - 2 * c);
}

/* ──────────────────────────────── studio.ts ─────────────────────────────── */

typedef struct {
  char stone[32];
  double thickness, scatter, absorb, g, index, beam, veins, clouds, pace, dwell, photons, aspect;
} Settings;

typedef struct {
  Plate plate;
  uint32_t seed;
  Settings settings;
  Timetable table;
  int haveTable;
  double dt;
  long cycle;
  int haveGrain;
  long grainGen;
  const Stone *current;
  Grain grain;
  float real[GRAIN * GRAIN];
  double fieldClouds;
  long phaseCycle;
  double phase[4];
} Studio;

static void viewsize(double aspect, double *w, double *h) {
  *w = VIEW * sqrt(aspect);
  *h = VIEW / sqrt(aspect);
  double limit = 0.94 * TILE;
  if (*w > limit) {
    *w = limit;
    *h = *w / aspect;
  }
  if (*h > limit) {
    *h = limit;
    *w = *h * aspect;
  }
}

static void studio_configure(Studio *s, const Settings *st) {
  int dwellChanged = !s->haveTable || s->settings.dwell != st->dwell;
  s->settings = *st;
  if (dwellChanged) {
    s->table = timetable_of(st->dwell, s->dt, WINDOW);
    s->haveTable = 1;
  }
  s->fieldClouds = NAN;
}

static void studio_restart(Studio *s, uint32_t seed, const Settings *st) {
  s->seed = seed;
  plate_clear(&s->plate);
  s->cycle = -1;
  s->phaseCycle = -1;
  s->haveGrain = 0;
  studio_configure(s, st);
}

static const Stone *studio_stone_of(const Studio *s, long cycle) {
  if (strcmp(s->settings.stone, "procession") != 0) return get_stone(s->settings.stone);
  long n = NSTONES;
  long start = ss_hash32(s->seed ^ 0x51abu) % NSTONES;
  return &STONES[(((start + cycle) % n) + n) % n];
}

static const double *studio_phases(Studio *s, long cycle) {
  if (cycle != s->phaseCycle) {
    Rng r;
    rng_init(&r, s->seed);
    char label[32];
    snprintf(label, sizeof label, "path%ld", cycle);
    Rng f = rng_fork_str(&r, label);
    for (int i = 0; i < 4; i++) s->phase[i] = rng_next(&f);
    s->phaseCycle = cycle;
  }
  return s->phase;
}

static Moment studio_at(Studio *s, long frame) {
  const Timetable *table = &s->table;
  double dt = s->dt;
  Moment out;
  long k = frame + table->lead;
  long cycle = (long)floor((double)k / table->cycle);
  long u = k - cycle * table->cycle;
  long lit = table->cycle - table->dark;
  out.cycle = cycle;
  out.since = u * dt;
  out.lamp = ease((double)u / table->rise) * (1 - ease((double)(u - (lit - table->fall)) / table->fall));
  const double *p = studio_phases(s, cycle);
  double t = u * dt * s->settings.pace;
  out.x = 0.62 * sin(0.021 * t + SS_TAU * p[0]) + 0.38 * sin(0.049 * t + SS_TAU * p[1]);
  out.y = 0.62 * sin(0.027 * t + SS_TAU * p[2]) + 0.38 * sin(0.061 * t + SS_TAU * p[3]);
  return out;
}

static double studio_presence(Studio *s, long frame) {
  const Timetable *table = &s->table;
  double u = studio_at(s, frame).since / s->dt;
  double up = fmin(1, u / table->rise);
  double down = fmin(1, fmax(0, (table->cycle - u) / table->dark));
  return up * up * (3 - 2 * up) * down * down * (3 - 2 * down);
}

static void studio_raise(Studio *s, long cycle) {
  if (cycle == s->cycle && s->haveGrain) return;
  s->cycle = cycle;
  s->current = studio_stone_of(s, cycle);
  Rng r;
  rng_init(&r, s->seed);
  char label[32];
  snprintf(label, sizeof label, "slab%ld", cycle);
  Rng f = rng_fork_str(&r, label);
  quarry(s->current, &f, &s->grain);
  s->haveGrain = 1;
  s->grainGen++;
  s->fieldClouds = NAN;
}

static double studio_cloud_depth(const Studio *s) { return 0.6 * s->settings.clouds; }

static void studio_medium(Studio *s, Slab *slab, double mua[3], double muv[3]) {
  const Settings *st = &s->settings;
  const Stone *stone = s->current;
  double depth = studio_cloud_depth(s);
  if (!(s->fieldClouds == depth) && s->haveGrain) {
    for (int i = 0; i < GRAIN * GRAIN; i++) s->real[i] = (float)((1 + depth * s->grain.cloud[i]) / (1 + depth));
    s->fieldClouds = depth;
  }
  for (int i = 0; i < 3; i++) {
    mua[i] = stone->mua[i] * st->absorb;
    muv[i] = stone->muv[i] * st->absorb * st->veins;
  }
  slab->d = st->thickness;
  slab->n = st->index;
  slab->mus = ((stone->musp * st->scatter) / (1 - st->g)) * (1 + depth);
  slab->g = st->g;
  slab->mua = fmin(mua[0], fmin(mua[1], mua[2]));
  slab->muv = fmin(muv[0], fmin(muv[1], muv[2]));
  slab->vein = s->grain.vein;
  slab->real = s->real;
  slab->size = GRAIN;
  slab->scale = GRAIN / TILE;
}

static int studio_photons_per_step(const Studio *s) {
  const Settings *st = &s->settings;
  const Stone *stone = s->current;
  double mus = ((stone->musp * st->scatter) / (1 - st->g)) * (1 + studio_cloud_depth(s));
  double events = fmax(4, 5 * mus * st->thickness);
  double share = fmin(1.6, fmax(0.2, EVENTS_REFERENCE / events));
  return (int)fmax(32, fmin(CAPACITY, js_round((st->photons / WINDOW) * share)));
}

static double studio_sigma(const Studio *s) {
  double cell = TILE / CELLS;
  return fmax(s->settings.thickness / 5, 1.25 * cell) / cell;
}

static void studio_expose(Studio *s, long frame) {
  Moment m = studio_at(s, frame);
  if (m.lamp > 0) studio_raise(s, m.cycle);
  plate_begin(&s->plate, frame, studio_sigma(s));
  if (m.lamp <= 0) return;

  const Settings *st = &s->settings;
  Slab slab;
  double mua[3], muv[3];
  studio_medium(s, &slab, mua, muv);
  int count = studio_photons_per_step(s);
  double w, h;
  viewsize(st->aspect, &w, &h);
  double bx = m.x * ROAM_X * w, by = m.y * ROAM_Y * h;
  Rng rng;
  rng_init(&rng, s->seed ^ ((uint32_t)(frame + 0x2545f) * 0x9e3779b1u));
  Flight flight;
  double enter = 1 - specular_of(slab.n);
  double unit = (enter * m.lamp * UNIT * REFERENCE) / count;
  double toCell = CELLS / TILE, half = TILE / 2;
  for (int i = 0; i < count; i++) {
    double px, py;
    do {
      px = 2 * rng_next(&rng) - 1;
      py = 2 * rng_next(&rng) - 1;
    } while (px * px + py * py > 1);
    walk(&slab, &rng, bx + st->beam * px, by + st->beam * py, &flight);
    if (flight.fate != F_FRONT) continue;
    double L = flight.length, Lv = flight.veined;
    double wr = flight.weight * exp(-(mua[0] * L + muv[0] * Lv));
    double wg = flight.weight * exp(-(mua[1] * L + muv[1] * Lv));
    double wb = flight.weight * exp(-(mua[2] * L + muv[2] * Lv));
    double fx = floor((flight.x + half) * toCell), fy = floor((flight.y + half) * toCell);
    if (fx < 0 || fy < 0 || fx >= CELLS || fy >= CELLS) continue;
    plate_add(&s->plate, (int)fx, (int)fy, (uint32_t)js_round(unit * wr), (uint32_t)js_round(unit * wg),
              (uint32_t)js_round(unit * wb));
  }
}

static void studio_sync(Studio *s, long frame, int one) {
  Plate *plate = &s->plate;
  if (one) {
    if (plate_has(plate, frame)) return;
    if (!plate_has(plate, frame - 1)) return;
    studio_expose(s, frame);
    return;
  }
  for (long k = frame - WINDOW + 1; k <= frame; k++)
    if (!plate_has(plate, k)) studio_expose(s, k);
}

/* ──────────────────────────────── artwork ───────────────────────────────── */

static const ParamDef PARAMS[] = {
    {"stone", P_STR, 0, "procession"}, {"thickness", P_NUM, 20}, {"scatter", P_NUM, 1},
    {"absorb", P_NUM, 1},              {"anisotropy", P_NUM, 0.5}, {"index", P_NUM, 1.5},
    {"veins", P_NUM, 1},               {"clouds", P_NUM, 0.5},   {"beam", P_NUM, 2},
    {"exposure", P_NUM, 0},            {"grain", P_NUM, 0.6},    {"pace", P_NUM, 1},
    {"dwell", P_NUM, 150},
};

static const RefDef REFS[] = {
    {195109, ""},
    {180411, "stone=jade veins=1.5"},
    {195512, "stone=onyx thickness=28"},
    {199509, "stone=marble thickness=12 beam=6 veins=1.6"},
    {187103, "stone=rose thickness=24 clouds=0.9"},
    {195109, "stone=alabaster index=1 exposure=0.6"},
};

typedef struct {
  const ArtCtx *ctx;
  Studio *studio;
  GLuint prog, fineTex, coarseTex, grainTex;
  float fine[CELLS * CELLS * 4];
  float coarse[(CELLS / BLOCK) * (CELLS / BLOCK) * 4];
  uint8_t grainBytes[GRAIN * GRAIN * 2];
  long steps;
  int unseen;
  long developed;
  long shownGen;
  const Stone *stone;
  double offset[2], across[2];
  GLint u_fine, u_coarse, u_grain, u_res, u_view, u_tile, u_cells, u_grainCells, u_photons, u_lamp, u_exposure,
      u_vein, u_body, u_presence, u_texture, u_offset, u_across, u_frame;
} State;

static Settings settings_of(const ArtCtx *ctx) {
  static const double PHOTONS[3] = {50000, 100000, 150000};
  const Params *p = &ctx->params;
  Settings st;
  memset(&st, 0, sizeof st);
  snprintf(st.stone, sizeof st.stone, "%s", P_str(p, "stone"));
  st.thickness = P_num(p, "thickness");
  st.scatter = P_num(p, "scatter");
  st.absorb = P_num(p, "absorb");
  st.g = P_num(p, "anisotropy");
  st.index = P_num(p, "index");
  st.beam = P_num(p, "beam");
  st.veins = P_num(p, "veins");
  st.clouds = P_num(p, "clouds");
  st.pace = P_num(p, "pace");
  st.dwell = P_num(p, "dwell");
  st.photons = PHOTONS[ctx->quality];
  st.aspect = (double)ctx->w / ctx->h;
  return st;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_fine, "uFine"); U(u_coarse, "uCoarse"); U(u_grain, "uGrain"); U(u_res, "uRes"); U(u_view, "uView");
  U(u_tile, "uTile"); U(u_cells, "uCells"); U(u_grainCells, "uGrainCells"); U(u_photons, "uPhotons");
  U(u_lamp, "uLamp"); U(u_exposure, "uExposure"); U(u_vein, "uVein"); U(u_body, "uBody");
  U(u_presence, "uPresence"); U(u_texture, "uTexture"); U(u_offset, "uOffset"); U(u_across, "uAcross");
  U(u_frame, "uFrame");
#undef U
  s->fineTex = ss_texture(CELLS, CELLS, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->coarseTex =
      ss_texture(CELLS / BLOCK, CELLS / BLOCK, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->grainTex = ss_texture(GRAIN, GRAIN, GL_RG8, GL_RG, GL_UNSIGNED_BYTE, GL_LINEAR, GL_REPEAT, NULL);
  glBindTexture(GL_TEXTURE_2D, 0);

  s->studio = calloc(1, sizeof(Studio));
  s->studio->dt = ctx->timestep;
  Settings st = settings_of(ctx);
  studio_restart(s->studio, ctx->seed, &st);
  s->steps = 0;
  s->unseen = 0;
  s->developed = -1;
  s->shownGen = -1;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->steps++;
  if (++s->unseen <= 4) studio_sync(s->studio, s->steps, 1);
}

static void develop(State *s) {
  Studio *studio = s->studio;
  s->unseen = 0;
  if (s->developed == s->steps) return;
  studio_sync(studio, s->steps, 0);
  plate_develop(&studio->plate, s->fine, s->coarse);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->fineTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, CELLS, CELLS, GL_RGBA, GL_FLOAT, s->fine);
  glBindTexture(GL_TEXTURE_2D, s->coarseTex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, CELLS / BLOCK, CELLS / BLOCK, GL_RGBA, GL_FLOAT, s->coarse);

  studio_raise(studio, studio_at(studio, s->steps).cycle);
  s->stone = studio->current;
  if (studio->grainGen != s->shownGen) {
    const Grain *grain = &studio->grain;
    for (int i = 0; i < GRAIN * GRAIN; i++) {
      s->grainBytes[2 * i] = (uint8_t)js_round(255 * (double)grain->vein[i]);
      s->grainBytes[2 * i + 1] = (uint8_t)js_round(127.5 + 127.5 * (double)grain->cloud[i]);
    }
    glBindTexture(GL_TEXTURE_2D, s->grainTex);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRAIN, GRAIN, GL_RG, GL_UNSIGNED_BYTE, s->grainBytes);
    s->shownGen = studio->grainGen;
    s->offset[0] = js_round(1024 * ((double)grain->cloud[1] + 1) + 311 * (double)grain->cloud[77]);
    s->offset[1] = js_round(1024 * ((double)grain->cloud[140] + 1) + 311 * (double)grain->cloud[9]);
    s->across[0] = grain->across[0];
    s->across[1] = grain->across[1];
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  s->developed = s->steps;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  develop(s);
  const Stone *stone = s->stone;
  double w, h;
  viewsize((double)c->w / c->h, &w, &h);
  double thickness = P_num(p, "thickness");
  double veins = P_num(p, "veins");

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->fineTex);
  glUniform1i(s->u_fine, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->coarseTex);
  glUniform1i(s->u_coarse, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->grainTex);
  glUniform1i(s->u_grain, 2);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform2f(s->u_view, (float)w, (float)h);
  glUniform1f(s->u_tile, (float)TILE);
  glUniform2f(s->u_cells, (float)CELLS, (float)(CELLS / BLOCK));
  glUniform1f(s->u_grainCells, (float)GRAIN);
  glUniform1f(s->u_photons, (float)GAIN);
  glUniform3f(s->u_lamp, LAMP[0], LAMP[1], LAMP[2]);
  double exposure = 2.4 * stone->exposure * pow(2, P_num(p, "exposure")) * pow(thickness / 20, 1.5);
  glUniform1f(s->u_exposure, (float)exposure);
  double top = fmax(stone->muv[0], fmax(stone->muv[1], stone->muv[2]));
  double skin = 1.7 * veins;
  glUniform3f(s->u_vein, (float)(skin * stone->muv[0] / top), (float)(skin * stone->muv[1] / top),
              (float)(skin * stone->muv[2] / top));
  double far = 90;
  double dim = 0.0035 * studio_presence(s->studio, s->steps);
  glUniform3f(s->u_body, (float)(LAMP[0] * exp(-stone->mua[0] * far)), (float)(LAMP[1] * exp(-stone->mua[1] * far)),
              (float)(LAMP[2] * exp(-stone->mua[2] * far)));
  glUniform1f(s->u_presence, (float)dim);
  glUniform1f(s->u_texture, (float)P_num(p, "grain"));
  glUniform2f(s->u_offset, (float)s->offset[0], (float)s->offset[1]);
  glUniform2f(s->u_across, (float)s->across[0], (float)s->across[1]);
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  Settings st = settings_of(ctx);
  studio_configure(s->studio, &st);
}

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->fineTex);
  glDeleteTextures(1, &s->coarseTex);
  glDeleteTextures(1, &s->grainTex);
  if (s->studio) {
    for (int i = 0; i < s->studio->plate.nkernels; i++) free(s->studio->plate.kernels[i].weights);
    free(s->studio);
  }
}

const ArtDesc ART = {
    .id = "051",
    .slug = "through-stone",
    .title = "Through Stone",
    .title_ko = "돌 속의 빛",
    .statement = STATEMENT,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
