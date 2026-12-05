/*
 * 024 Tides — port of gallery/src/artworks/024-tides (v1.0.0).
 * Toomre & Toomre's restricted three-body experiment. All physics on the CPU
 * in doubles (tides.ts, bit-for-bit: own sine/cosine, imul hashing); stars are
 * splatted as points into a half-float density buffer, then one present pass.
 */
#ifdef __clang__ /* bit-exact doubles: no fused multiply-add (gcc -std=c11 already off) */
#pragma STDC FP_CONTRACT OFF
#endif
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── tides.ts ─────────────────────────────── */

#define TAU_D 6.283185307179586
#define HALF_PI 1.5707963267948966
#define HALF_PI_LOW 6.123233995736766e-17
#define DEG (TAU_D / 360)

static double js_round(double x) { return floor(x + 0.5); }

static double sin_kernel(double r) {
  double s = r * r;
  return r * (1 + s * (-1.0 / 6 + s * (1.0 / 120 + s * (-1.0 / 5040 + s * (1.0 / 362880 + s * (-1.0 / 39916800 +
         s * (1.0 / 6227020800 + s * (-1.0 / 1307674368000 + s / 355687428096000))))))));
}

static double cos_kernel(double r) {
  double s = r * r;
  return 1 + s * (-1.0 / 2 + s * (1.0 / 24 + s * (-1.0 / 720 + s * (1.0 / 40320 + s * (-1.0 / 3628800 +
         s * (1.0 / 479001600 + s * (-1.0 / 87178291200 + s / 20922789888000)))))));
}

static double sine(double x) {
  double k = js_round(x / HALF_PI);
  double r = x - k * HALF_PI - k * HALF_PI_LOW;
  long long q = (((long long)k % 4) + 4) % 4;
  switch (q) {
    case 0: return sin_kernel(r);
    case 1: return cos_kernel(r);
    case 2: return -sin_kernel(r);
    default: return -cos_kernel(r);
  }
}

static double cosine(double x) {
  double k = js_round(x / HALF_PI);
  double r = x - k * HALF_PI - k * HALF_PI_LOW;
  long long q = (((long long)k % 4) + 4) % 4;
  switch (q) {
    case 0: return cos_kernel(r);
    case 1: return -sin_kernel(r);
    case 2: return -cos_kernel(r);
    default: return sin_kernel(r);
  }
}

static double cube_root(double x) {
  double y = x > 1 ? x : 1;
  for (int i = 0; i < 80; i++) y = (2 * y + x / (y * y)) / 3;
  return y;
}

static uint32_t hmix(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static double unit(uint32_t seed, int index, int label) {
  return hmix(hmix(seed ^ ((uint32_t)(index + 1) * 0x9e3779b1u)) ^ ((uint32_t)(label + 1) * 0x7feb352du)) /
         4294967296.0;
}

typedef struct { double mu, q, e, a, b, n, period; } Orbit;

static Orbit orbit_of(double mu, double q, double e) {
  Orbit o;
  double a = q / (1 - e);
  o.mu = mu; o.q = q; o.e = e; o.a = a;
  o.b = a * sqrt(1 - e * e);
  o.n = sqrt((1 + mu) / (a * a * a));
  o.period = TAU_D / o.n;
  return o;
}

static double eccentric_anomaly(double M, double e) {
  double m = M - TAU_D * js_round(M / TAU_D);
  double sign = m < 0 ? -1 : 1;
  m *= sign;
  double E = m + e < TAU_D / 2 ? m + e : TAU_D / 2;
  for (int i = 0; i < 64; i++) {
    double f = E - e * sine(E) - m;
    double d = f / (1 - e * cosine(E));
    E -= d;
    if (d < 1e-16 && d > -1e-16) break;
  }
  return sign * E + (M - sign * m);
}

static void relative_at(const Orbit *o, double t, double *out) {
  double E = eccentric_anomaly(o->n * t, o->e);
  double s = sine(E), c = cosine(E);
  double rate = o->n / (1 - o->e * c);
  out[0] = o->a * (c - o->e);
  out[1] = o->b * s;
  out[2] = -o->a * s * rate;
  out[3] = o->b * c * rate;
}

static void centres_at(const Orbit *o, double t, double *out) {
  relative_at(o, t, out);
  double x = out[0], y = out[1], vx = out[2], vy = out[3];
  double f1 = -o->mu / (1 + o->mu);
  double f2 = 1 / (1 + o->mu);
  out[0] = f1 * x; out[1] = f1 * y; out[2] = f2 * x; out[3] = f2 * y;
  out[4] = f1 * vx; out[5] = f1 * vy; out[6] = f2 * vx; out[7] = f2 * vy;
}

typedef struct { int count; double *x, *y, *z, *vx, *vy, *vz; } Stars;

typedef struct { double x1, y1, m1, s1, x2, y2, m2, s2; } Masses;

static void step_stars(Stars *st, int count, double h, const Masses *m) {
  double *x = st->x, *y = st->y, *z = st->z, *vx = st->vx, *vy = st->vy, *vz = st->vz;
  double half = 0.5 * h;
  double x1 = m->x1, y1 = m->y1, m1 = m->m1, s1 = m->s1, x2 = m->x2, y2 = m->y2, m2 = m->m2, s2 = m->s2;
  for (int i = 0; i < count; i++) {
    double px = x[i] + half * vx[i];
    double py = y[i] + half * vy[i];
    double pz = z[i] + half * vz[i];
    double ax = x1 - px, ay = y1 - py, bx = x2 - px, by = y2 - py;
    double zz = pz * pz;
    double ra = ax * ax + ay * ay + zz + s1;
    double rb = bx * bx + by * by + zz + s2;
    double ka = m1 / (ra * sqrt(ra));
    double kb = m2 / (rb * sqrt(rb));
    double ux = vx[i] + h * (ax * ka + bx * kb);
    double uy = vy[i] + h * (ay * ka + by * kb);
    double uz = vz[i] - h * pz * (ka + kb);
    vx[i] = ux; vy[i] = uy; vz[i] = uz;
    x[i] = px + half * ux;
    y[i] = py + half * uy;
    z[i] = pz + half * uz;
  }
}

static double circular_speed(double mass, double r, double soft2) {
  double d = r * r + soft2;
  return sqrt((mass * r * r) / (d * sqrt(d)));
}

#define INNER 0.0
#define SOFTENING 0.1
#define T_BEFORE 4.0
#define T_AFTER 9.5
#define OVERLAP_SECONDS 9
#define H_MAX 0.0075
#define T_OPEN 2.0
#define ZOOM 0.5
#define PAD_LONG 1.5
#define PAD_SHORT 1.7
#define GROW 2.4
#define GROW_TIME 6.0
#define TILT_SPREAD 75.0
#define ARGUMENT (-30.0)
#define FRAMES_PER_SECOND 60

typedef struct {
  double mass, peri, ecc, tilt, variety, rings;
  int second;
  double duration;
} Settings;

typedef struct {
  double mass, radius, soft2, inclination, argument;
  double e1[3], e2[3];
} Disc;

typedef struct {
  int index;
  Orbit orbit;
  Disc discs[2];
  double share;
  int rings;
  double start, frameTime;
  int substeps;
  double h;
  int periodSteps, overlapSteps;
  double ux, uy, hand, halfLong, halfShort, reach;
} Encounter;

static double reflect(double angle) {
  double a = angle;
  if (a < 0) a = -a;
  if (a > 180) a = 360 - a;
  return a < 0 ? 0 : a;
}

static Disc disc_of(double mass, double radius, double inclination, double argument) {
  Disc d;
  double si = sine(inclination * DEG), ci = cosine(inclination * DEG);
  double sw = sine(argument * DEG), cw = cosine(argument * DEG);
  double e1[3] = {cw, -sw, 0};
  double spin[3] = {-sw * si, -cw * si, ci};
  d.e1[0] = e1[0]; d.e1[1] = e1[1]; d.e1[2] = e1[2];
  d.e2[0] = spin[1] * e1[2] - spin[2] * e1[1];
  d.e2[1] = spin[2] * e1[0] - spin[0] * e1[2];
  d.e2[2] = spin[0] * e1[1] - spin[1] * e1[0];
  double soft = SOFTENING * radius;
  d.mass = mass; d.radius = radius; d.soft2 = soft * soft;
  d.inclination = inclination; d.argument = argument;
  return d;
}

static int period_steps(double duration) { return (int)js_round(duration * FRAMES_PER_SECOND); }

static double draw_u(uint32_t seed, int index, int label) { return 2 * unit(seed, index, label) - 1; }

static void encounter_of(Encounter *E, uint32_t seed, int index, const Settings *st) {
  E->orbit = orbit_of(st->mass, st->peri, st->ecc);
  double v = st->variety;
  double radius2 = cube_root(st->mass);
  E->discs[0] = disc_of(1, 1, reflect(st->tilt + v * TILT_SPREAD * draw_u(seed, index, 1)),
                        ARGUMENT + v * 180 * draw_u(seed, index, 2));
  E->discs[1] = disc_of(st->mass, radius2, reflect(st->tilt + v * TILT_SPREAD * draw_u(seed, index, 3)),
                        ARGUMENT + v * 180 * draw_u(seed, index, 4));
  double hand = v > 0 && draw_u(seed, index, 5) < 0 ? -1 : 1;

  int period = period_steps(st->duration);
  int overlap = OVERLAP_SECONDS * FRAMES_PER_SECOND;
  double frameTime = (T_BEFORE + T_AFTER) / period;
  int substeps = (int)ceil(frameTime / H_MAX);

  double rel[4];
  const int SAMPLES = 256;
  double span = frameTime * (period + overlap);
  double sxx = 0, sxy = 0, syy = 0;
  for (int k = 0; k <= SAMPLES; k++) {
    relative_at(&E->orbit, -T_BEFORE + (span * k) / SAMPLES, rel);
    sxx += rel[0] * rel[0];
    sxy += rel[0] * rel[1];
    syy += rel[1] * rel[1];
  }
  double mean = 0.5 * (sxx + syy);
  double diff = 0.5 * (sxx - syy);
  double lambda = mean + sqrt(diff * diff + sxy * sxy);
  double ux = lambda - syy, uy = sxy;
  if (ux * ux + uy * uy < 1e-18 * lambda * lambda) {
    ux = sxy;
    uy = lambda - sxx;
  }
  double norm = sqrt(ux * ux + uy * uy);
  if (!(norm > 0)) { ux = 1; uy = 0; norm = 1; }
  ux /= norm;
  uy /= norm;
  double halfLong = 0, halfShort = 0, reach = 0;
  for (int k = 0; k <= SAMPLES; k++) {
    relative_at(&E->orbit, -T_BEFORE + (span * k) / SAMPLES, rel);
    double along = 0.5 * fabs(rel[0] * ux + rel[1] * uy);
    double across = 0.5 * fabs(rel[1] * ux - rel[0] * uy);
    double r = sqrt(rel[0] * rel[0] + rel[1] * rel[1]);
    if (along > halfLong) halfLong = along;
    if (across > halfShort) halfShort = across;
    if (r > reach) reach = r;
  }
  double area2 = st->second ? radius2 * radius2 : 0;
  E->index = index;
  E->share = area2 / (1 + area2);
  E->rings = (int)js_round(st->rings);
  E->start = -T_BEFORE;
  E->frameTime = frameTime;
  E->substeps = substeps;
  E->h = frameTime / substeps;
  E->periodSteps = period;
  E->overlapSteps = overlap;
  E->ux = ux; E->uy = uy; E->hand = hand;
  E->halfLong = halfLong; E->halfShort = halfShort; E->reach = reach;
}

static int home_of(uint32_t seed, int i, double share) { return unit(seed, i, 11) < share ? 1 : 0; }

#define GOLDEN 0.6180339887498949
#define MAX_RINGS 64

static void populate(Stars *stars, int count, const Encounter *enc, uint32_t seed) {
  double c[8];
  centres_at(&enc->orbit, enc->start, c);
  int rings = enc->rings;
  if (rings > MAX_RINGS) rings = MAX_RINGS;
  double cumulative[MAX_RINGS] = {0};
  double total = 0;
  for (int j = 0; j < rings; j++) {
    total += INNER + ((1 - INNER) * (j + 0.5)) / rings;
    cumulative[j] = total;
  }
  double rank[2 * MAX_RINGS] = {0};
  double turn[2] = {unit(seed, enc->index, 21), unit(seed, enc->index, 22)};
  for (int i = 0; i < count; i++) {
    int home = home_of(seed, i, enc->share);
    const Disc *disc = &enc->discs[home];
    double u = unit(seed, i, 12);
    double r, phase;
    if (rings > 0) {
      int j = 0;
      double target = u * total;
      while (j < rings - 1 && cumulative[j] <= target) j++;
      r = INNER + ((1 - INNER) * (j + 0.5)) / rings;
      int k = home * rings + j;
      phase = rank[k] * GOLDEN + j * 0.37;
      rank[k] += 1;
    } else {
      r = INNER + (1 - INNER) * u;
      phase = i * GOLDEN;
    }
    phase += turn[home];
    phase -= floor(phase);
    r *= disc->radius;
    double cp = cosine(TAU_D * phase), sp = sine(TAU_D * phase);
    double speed = circular_speed(disc->mass, r, disc->soft2);
    const double *e1 = disc->e1, *e2 = disc->e2;
    stars->x[i] = c[2 * home] + r * (cp * e1[0] + sp * e2[0]);
    stars->y[i] = c[2 * home + 1] + r * (cp * e1[1] + sp * e2[1]);
    stars->z[i] = r * (cp * e1[2] + sp * e2[2]);
    stars->vx[i] = c[4 + 2 * home] + speed * (cp * e2[0] - sp * e1[0]);
    stars->vy[i] = c[5 + 2 * home] + speed * (cp * e2[1] - sp * e1[1]);
    stars->vz[i] = speed * (cp * e2[2] - sp * e1[2]);
  }
}

static void masses_at(const Encounter *enc, double t, Masses *out) {
  double c[8];
  centres_at(&enc->orbit, t, c);
  out->x1 = c[0]; out->y1 = c[1]; out->x2 = c[2]; out->y2 = c[3];
  out->m1 = enc->discs[0].mass; out->m2 = enc->discs[1].mass;
  out->s1 = enc->discs[0].soft2; out->s2 = enc->discs[1].soft2;
}

static double time_at(const Encounter *enc, int step) { return enc->start + step * enc->frameTime; }

static void advance(Stars *stars, int count, const Encounter *enc, int from, int to) {
  Masses m;
  for (int step = from; step < to; step++) {
    double t = enc->start + step * enc->frameTime;
    for (int k = 0; k < enc->substeps; k++) {
      masses_at(enc, t + (k + 0.5) * enc->h, &m);
      step_stars(stars, count, enc->h, &m);
    }
  }
}

typedef struct { int index, step; double weight; int previous, previousStep; } Moment;

static int lead_steps(const Encounter *enc) { return (int)js_round((T_BEFORE - T_OPEN) / enc->frameTime); }

static Moment moment_at(long steps, int period, int overlap, int lead) {
  Moment m;
  long g = steps + lead;
  long index = g / period; /* g >= 0 */
  int step = (int)(g - index * period);
  m.index = (int)index;
  m.step = step;
  if (index > 0 && step < overlap) {
    double s = (double)step / overlap;
    m.weight = s * s * (3 - 2 * s);
    m.previous = (int)index - 1;
    m.previousStep = step + period;
  } else {
    m.weight = 1;
    m.previous = -1;
    m.previousStep = 0;
  }
  return m;
}

typedef struct {
  double cx, cy, cvx, cvy;
  double lng[3], shrt[3];
  double halfLong, halfShort, separation;
} View;

static void frame_at(const Encounter *enc, double t, double view, View *out) {
  double rel[4];
  relative_at(&enc->orbit, t, rel);
  double mid = (0.5 * (1 - enc->orbit.mu)) / (1 + enc->orbit.mu);
  out->cx = mid * rel[0];
  out->cy = mid * rel[1];
  out->cvx = mid * rel[2];
  out->cvy = mid * rel[3];
  double r = sqrt(rel[0] * rel[0] + rel[1] * rel[1]);
  double cv = cosine(view * DEG), sv = sine(view * DEG);
  out->lng[0] = enc->ux; out->lng[1] = enc->uy; out->lng[2] = 0;
  out->shrt[0] = -enc->uy * cv * enc->hand;
  out->shrt[1] = enc->ux * cv * enc->hand;
  out->shrt[2] = sv;
  double g = t <= 0 ? 0 : t >= GROW_TIME ? 1 : t / GROW_TIME;
  double grow = GROW * g * g * (3 - 2 * g);
  double half = 0.5 * r;
  double along = half < enc->halfLong ? half : enc->halfLong;
  double across = half < enc->halfShort ? half : enc->halfShort;
  out->halfLong = PAD_LONG + grow + (1 - ZOOM) * enc->halfLong + ZOOM * along;
  out->halfShort = PAD_SHORT + grow + cv * ((1 - ZOOM) * enc->halfShort + ZOOM * across);
  out->separation = r;
}

static double fit(const View *v, int width, int height, int *wide_out) {
  int wide = width >= height;
  double lng = wide ? width : height;
  double shrt = wide ? height : width;
  double a = lng / (2 * v->halfLong), b = shrt / (2 * v->halfShort);
  *wide_out = wide;
  return a < b ? a : b;
}

/* ──────────────────────────── artwork.ts ────────────────────────────── */

#define STATEMENT \
    "Gravity is not what pulls a galaxy apart. A galaxy falling freely toward another feels " \
    "nothing at all, as a whole. What it feels is the difference: its near side is pulled a " \
    "little more than its centre, its far side a little less, and seen from the centre both are " \
    "being drawn away. That difference is the tide. On the Earth it lifts the sea by a metre, " \
    "twice a day. Between galaxies it has a few hundred million years in which to work, and the " \
    "photographs in the atlases of peculiar galaxies — filaments a hundred thousand light-years " \
    "long, one galaxy joined to the next by a thread — had by 1970 persuaded many people that " \
    "something more than gravity must be at work, since gravity pulls things together and these " \
    "were thin. In 1972 the brothers Alar and Juri Toomre let two point masses pass each other " \
    "on a Kepler orbit, each surrounded by rings of particles that had no weight of their own, " \
    "and watched the rings. Bridges and tails came out of nothing but Newton, narrow because " \
    "the discs they came from were thin and cold. This work repeats their experiment with a " \
    "hundred and sixty thousand grains to a sheet. The two masses are never drawn; there are " \
    "only the grains, cinnabar for one disc and soot for the other, and what happens to them. " \
    "It is the last work in the collection, and the force in it is the oldest one: the one " \
    "whose name is the word for what the sea does."

static const char *STAR_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec4 aStar;   // position and velocity in the picture, in disc radii\n"
    "layout(location = 1) in float aHome;  // 0 the primary's disc, 1 the companion's\n"
    "uniform vec2 uAxisX;\n"
    "uniform vec2 uAxisY;\n"
    "uniform float uLead;\n"
    "uniform float uRadius;\n"
    "uniform float uDeposit;\n"
    "out vec4 vGrain; // radius (px), weight, home, shade\n"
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
    "  // Ground pigment is not sieved: grains differ in size and in depth of colour.\n"
    "  float radius = uRadius * mix(0.72, 1.4, h1 * h1);\n"
    "  float drawn = max(radius, 0.72);\n"
    "  float weight = uDeposit / (drawn * drawn);\n"
    "  vGrain = vec4(drawn, weight, aHome, h2);\n"
    "  vec2 p = aStar.xy + aStar.zw * uLead;\n"
    "  gl_Position = vec4(dot(uAxisX, p), dot(uAxisY, p), 0.0, 1.0);\n"
    "  gl_PointSize = 2.0 * drawn + 2.0;\n"
    "}\n";

static const char *STAR_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec4 vGrain;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float d = length(gl_PointCoord - 0.5) * (2.0 * vGrain.x + 2.0);\n"
    "  float m = (1.0 - smoothstep(vGrain.x - 0.6, vGrain.x + 0.6, d)) * vGrain.y;\n"
    "  o = vec4(m, m * vGrain.z, m * vGrain.w, 0.0);\n"
    "}\n";

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uAccum;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uRes;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uGain;      // buffer units -> relative surface density\n"
    "uniform float uDensity;\n"
    "uniform float uSecond;\n"
    "uniform float uDpr;\n"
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
    "float noise(vec2 p) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = fract(p);\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  return mix(mix(hash(i), hash(i + vec2(1.0, 0.0)), f.x),\n"
    "             mix(hash(i + vec2(0.0, 1.0)), hash(i + vec2(1.0, 1.0)), f.x), f.y);\n"
    "}\n"
    "\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "float luma(vec3 c) { return dot(c, vec3(0.2126, 0.7152, 0.0722)); }\n"
    "\n"
    "/* The second pigment: the same ramp with its colour taken out - soot beside\n"
    "   cinnabar on paper, ash beside ember on a dark ground. */\n"
    "vec3 second(float t) {\n"
    "  vec3 c = ramp(t);\n"
    "  float l = luma(c);\n"
    "  vec3 paper = uBackground / max(luma(uBackground), 1e-3);\n"
    "  vec3 soot = paper * pow(l, 1.45) * 0.92;\n"
    "  vec3 ash = mix(vec3(l), c, 0.15) * 0.94 + 0.02;\n"
    "  return mix(soot, ash, uDark);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 frag = gl_FragCoord.xy;\n"
    "  vec2 w = (frag - 0.5 * uRes) / max(uRes.x, uRes.y);\n"
    "  vec2 q = frag / uDpr;\n"
    "\n"
    "  /* The ground: a sheet of paper, or a dark one. */\n"
    "  float cloud = noise(q * 0.006) * 0.6 + noise(q * 0.017 + 7.3) * 0.4;\n"
    "  float fibre = noise(vec2(q.x * 0.9 + q.y * 0.12, q.y * 0.045)) - 0.5;\n"
    "  float tooth = hash(floor(q * 1.0)) - 0.5;\n"
    "  vec3 ground = uBackground;\n"
    "  ground *= 1.0 + mix(0.030, 0.10, uDark) * (cloud - 0.5);\n"
    "  ground += mix(0.012, 0.004, uDark) * fibre + mix(0.010, 0.003, uDark) * tooth;\n"
    "  ground *= 1.0 - mix(0.11, 0.42, uDark) * smoothstep(0.03, 0.62, dot(w, w) * 2.2);\n"
    "\n"
    "  /* The pigment. */\n"
    "  vec4 a0 = texture(uAccum, vUv) * uGain;\n"
    "  vec4 a1 = textureLod(uAccum, vUv, 1.4) * uGain;\n"
    "  float d3 = textureLod(uAccum, vUv, 3.2).r * uGain;\n"
    "  float d5 = textureLod(uAccum, vUv, 5.4).r * uGain;\n"
    "  float d0 = a0.r;\n"
    "  float d1 = a1.r;\n"
    "  float home = a1.r > 1e-5 ? clamp(a1.g / a1.r, 0.0, 1.0) : 0.0;\n"
    "  float shade = a0.r > 1e-5 ? clamp(a0.b / a0.r, 0.0, 1.0) : 0.5;\n"
    "\n"
    "  float k = uDensity;\n"
    "  float cover = 1.0 - exp(-4.0 * k * d0);\n"
    "  float body = 1.0 - exp(-0.85 * k * d1);\n"
    "  float t = 0.10 + mix(0.9, 0.78, uDark) * body + 0.22 * (shade - 0.5) * (1.0 - body);\n"
    "  vec3 ink = mix(ramp(t), second(t), home * uSecond);\n"
    "\n"
    "  // Fine dust carried a little way into the sheet around whatever is dense.\n"
    "  float stain = 1.0 - exp(-0.5 * k * d3);\n"
    "  float haze = 1.0 - exp(-0.7 * k * d5);\n"
    "  vec3 wash = mix(ramp(0.18), second(0.18), home * uSecond);\n"
    "  vec3 c = ground;\n"
    "  c = mix(c, mix(c * mix(wash, vec3(1.0), 0.35), c + wash * 0.9, uDark), mix(0.34, 0.20, uDark) * stain + mix(0.16, 0.10, uDark) * haze);\n"
    "  c = mix(c, ink, cover);\n"
    "\n"
    "  c += (hash(frag + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const double QUALITY_STARS[3] = {0.35, 0.6, 1};
#define GRAIN 0.62

static const ParamDef PARAMS[] = {
    {"mass", P_NUM, 1},       {"peri", P_NUM, 1.6},      {"ecc", P_NUM, 0.6},
    {"tilt", P_NUM, 30},      {"variety", P_NUM, 0.6},   {"duration", P_NUM, 90},
    {"stars", P_NUM, 160000}, {"rings", P_NUM, 0},       {"companion", P_BOOL, 1},
    {"lean", P_NUM, 0},       {"palette", P_STR, 0, "vermilion"},
    {"tint", P_NUM, 1},       {"size", P_NUM, 1},        {"density", P_NUM, 1},
};

static const RefDef REFS[] = {
    {197211, ""},
    {197211, "variety=0 tilt=60 ecc=0.5 peri=1.35"},
    {197211, "rings=12 palette=ink"},
    {197211, "tilt=180 variety=0 palette=glacier"},
    {197211, "mass=0.25 companion=false variety=0 palette=rose"},
    {197211, "lean=70 palette=gilt"},
};

typedef struct {
  int has_enc;
  Encounter enc;
  Stars stars;
  int done, active;
  float *projected;
  GLuint buffer, vao;
  int capacity;
} Flight;

typedef struct {
  const ArtCtx *ctx;
  GLuint star_prog, present_prog, home_buffer, lut, accum_tex, accum_fbo;
  float background[3];
  int dark;
  Flight flights[2];
  Settings settings;
  int count, period, overlap, lead;
  long steps;
  GLint us_axis_x, us_axis_y, us_lead, us_radius, us_deposit;
  GLint up_accum, up_lut, up_res, up_bg, up_dark, up_gain, up_density, up_second, up_dpr, up_frame;
} State;

static void stars_alloc(Stars *s, int count) {
  s->count = count;
  double *block = calloc((size_t)count * 6, sizeof(double));
  s->x = block;
  s->y = block + count;
  s->z = block + 2 * (size_t)count;
  s->vx = block + 3 * (size_t)count;
  s->vy = block + 4 * (size_t)count;
  s->vz = block + 5 * (size_t)count;
}

static void release_accumulation(State *s) {
  if (s->accum_fbo) glDeleteFramebuffers(1, &s->accum_fbo);
  if (s->accum_tex) glDeleteTextures(1, &s->accum_tex);
  s->accum_fbo = s->accum_tex = 0;
}

static void allocate_accumulation(State *s) {
  release_accumulation(s);
  s->accum_tex = ss_texture(s->ctx->w, s->ctx->h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR,
                            GL_CLAMP_TO_EDGE, NULL);
  glBindTexture(GL_TEXTURE_2D, s->accum_tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  s->accum_fbo = ss_fbo(s->accum_tex);
}

static int wanted(const State *s) {
  int n = (int)js_round(s->count * QUALITY_STARS[s->ctx->quality]);
  return n < 1 ? 1 : n;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  const Params *p = &ctx->params;
  s->ctx = ctx;
  s->star_prog = ss_program(STAR_VERTEX, STAR_FRAGMENT);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
#define US(f, n) s->f = glGetUniformLocation(s->star_prog, n)
#define UP(f, n) s->f = glGetUniformLocation(s->present_prog, n)
  US(us_axis_x, "uAxisX"); US(us_axis_y, "uAxisY"); US(us_lead, "uLead");
  US(us_radius, "uRadius"); US(us_deposit, "uDeposit");
  UP(up_accum, "uAccum"); UP(up_lut, "uLut"); UP(up_res, "uRes"); UP(up_bg, "uBackground");
  UP(up_dark, "uDark"); UP(up_gain, "uGain"); UP(up_density, "uDensity"); UP(up_second, "uSecond");
  UP(up_dpr, "uDpr"); UP(up_frame, "uFrame");
#undef US
#undef UP

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  /* reset() */
  s->settings.mass = P_num(p, "mass");
  s->settings.peri = P_num(p, "peri");
  s->settings.ecc = P_num(p, "ecc");
  s->settings.tilt = P_num(p, "tilt");
  s->settings.variety = P_num(p, "variety");
  s->settings.rings = P_num(p, "rings");
  s->settings.second = P_bool(p, "companion");
  s->settings.duration = P_num(p, "duration");
  s->count = (int)js_round(P_num(p, "stars"));
  if (s->count < 1) s->count = 1;
  Encounter first;
  encounter_of(&first, ctx->seed, 0, &s->settings);
  s->period = first.periodSteps;
  s->overlap = first.overlapSteps;
  s->lead = lead_steps(&first);
  s->steps = 0;

  uint8_t *home = malloc((size_t)s->count);
  for (int i = 0; i < s->count; i++) home[i] = (uint8_t)home_of(ctx->seed, i, first.share);
  glGenBuffers(1, &s->home_buffer);
  glBindBuffer(GL_ARRAY_BUFFER, s->home_buffer);
  glBufferData(GL_ARRAY_BUFFER, s->count, home, GL_STATIC_DRAW);
  free(home);

  for (int k = 0; k < 2; k++) {
    Flight *fl = &s->flights[k];
    fl->has_enc = 0;
    fl->done = 0;
    stars_alloc(&fl->stars, s->count);
    fl->projected = calloc((size_t)s->count * 4, sizeof(float));
    fl->capacity = 0;
    glGenBuffers(1, &fl->buffer);
    glGenVertexArrays(1, &fl->vao);
    glBindVertexArray(fl->vao);
    glBindBuffer(GL_ARRAY_BUFFER, fl->buffer);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glBindBuffer(GL_ARRAY_BUFFER, s->home_buffer);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 1, GL_UNSIGNED_BYTE, GL_FALSE, 0, 0);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  allocate_accumulation(s);
}

static void update(void *vs, const Frame *f) {
  (void)f;
  ((State *)vs)->steps++;
}

static Flight *flight_of(State *s, int index, int step, int keep) {
  Flight *fl = NULL;
  for (int k = 0; k < 2; k++)
    if (s->flights[k].has_enc && s->flights[k].enc.index == index) fl = &s->flights[k];
  if (!fl) {
    for (int k = 0; k < 2 && !fl; k++)
      if (!s->flights[k].has_enc || s->flights[k].enc.index != keep) fl = &s->flights[k];
    encounter_of(&fl->enc, s->ctx->seed, index, &s->settings);
    fl->has_enc = 1;
    fl->active = wanted(s);
    fl->done = 0;
    populate(&fl->stars, fl->active, &fl->enc, s->ctx->seed);
  }
  int w = wanted(s);
  if (fl->active > w) fl->active = w;
  if (fl->done > step) {
    fl->done = 0;
    populate(&fl->stars, fl->active, &fl->enc, s->ctx->seed);
  }
  if (fl->done < step) {
    advance(&fl->stars, fl->active, &fl->enc, fl->done, step);
    fl->done = step;
  }
  return fl;
}

static void draw(State *s, Flight *fl, int step, double weight, double alpha) {
  const ArtCtx *c = s->ctx;
  const Encounter *enc = &fl->enc;
  View v;
  frame_at(enc, time_at(enc, step), P_num(&c->params, "lean"), &v);
  int wide;
  double scale = fit(&v, c->w, c->h, &wide);

  int n = fl->active;
  const Stars *st = &fl->stars;
  float *out = fl->projected;
  double lx = v.lng[0], ly = v.lng[1], lz = v.lng[2];
  double sx = v.shrt[0], sy = v.shrt[1], sz = v.shrt[2];
  for (int i = 0, j = 0; i < n; i++, j += 4) {
    double dx = st->x[i] - v.cx, dy = st->y[i] - v.cy, dz = st->z[i];
    double ux = st->vx[i] - v.cvx, uy = st->vy[i] - v.cvy, uz = st->vz[i];
    out[j] = (float)(lx * dx + ly * dy + lz * dz);
    out[j + 1] = (float)(sx * dx + sy * dy + sz * dz);
    out[j + 2] = (float)(lx * ux + ly * uy + lz * uz);
    out[j + 3] = (float)(sx * ux + sy * uy + sz * uz);
  }
  glBindBuffer(GL_ARRAY_BUFFER, fl->buffer);
  int len = 4 * fl->stars.count;
  if (fl->capacity != len) {
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)len * 4, out, GL_DYNAMIC_DRAW);
    fl->capacity = len;
  } else {
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)n * 16, out);
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  float kx = (float)(2 * scale / c->w), ky = (float)(2 * scale / c->h);
  if (wide) {
    glUniform2f(s->us_axis_x, kx, 0);
    glUniform2f(s->us_axis_y, 0, ky);
  } else {
    glUniform2f(s->us_axis_x, 0, -kx);
    glUniform2f(s->us_axis_y, ky, 0);
  }
  glUniform1f(s->us_lead, (float)(alpha * enc->frameTime));
  glUniform1f(s->us_radius, (float)(GRAIN * P_num(&c->params, "size") * c->dpr));
  glUniform1f(s->us_deposit, (float)((weight * scale * scale) / n));
  glBindVertexArray(fl->vao);
  glDrawArrays(GL_POINTS, 0, n);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  Moment m = moment_at(s->steps, s->period, s->overlap, s->lead);
  Flight *current = flight_of(s, m.index, m.step, m.previous);
  Flight *previous = m.previous >= 0 ? flight_of(s, m.previous, m.previousStep, m.index) : NULL;

  glBindFramebuffer(GL_FRAMEBUFFER, s->accum_fbo);
  glViewport(0, 0, c->w, c->h);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ONE, GL_ONE);
  glEnable(GL_PROGRAM_POINT_SIZE);
  glUseProgram(s->star_prog);
  if (previous) draw(s, previous, m.previousStep, 1 - m.weight, f->alpha);
  draw(s, current, m.step, m.weight, f->alpha);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDisable(GL_PROGRAM_POINT_SIZE);

  glBindTexture(GL_TEXTURE_2D, s->accum_tex);
  glGenerateMipmap(GL_TEXTURE_2D);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->accum_tex);
  glUniform1i(s->up_accum, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->up_lut, 1);
  glUniform2f(s->up_res, (float)c->w, (float)c->h);
  glUniform3fv(s->up_bg, 1, s->background);
  glUniform1f(s->up_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->up_gain, 1.0f);
  glUniform1f(s->up_density, (float)P_num(p, "density"));
  glUniform1f(s->up_second, (float)P_num(p, "tint"));
  glUniform1f(s->up_dpr, (float)c->dpr);
  glUniform1f(s->up_frame, (float)(f->frame % 61));
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  allocate_accumulation(s);
}

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->star_prog);
  glDeleteProgram(s->present_prog);
  glDeleteBuffers(1, &s->home_buffer);
  glDeleteTextures(1, &s->lut);
  for (int k = 0; k < 2; k++) {
    Flight *fl = &s->flights[k];
    glDeleteBuffers(1, &fl->buffer);
    glDeleteVertexArrays(1, &fl->vao);
    free(fl->stars.x);
    free(fl->projected);
  }
  release_accumulation(s);
}

const ArtDesc ART = {
    .id = "024",
    .slug = "tides",
    .title = "Tides",
    .title_ko = "조석",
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
