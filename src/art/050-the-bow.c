/*
 * 050 The Bow — port of gallery/src/artworks/050-the-bow (v1.0.0).
 * Renderer: single fragment shader reading a CPU-baked Airy scattering table
 * (rainbow.ts); the sky schedule (shower.ts) is a closed-form function of t.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#define DEG (M_PI / 180.0)
#define TAU (2.0 * M_PI)

/* ───────────────────────────── rainbow.ts ───────────────────────────── */

static double refractive_index(double um) {
  static const double S[4][2] = {
      {5.684027565e-1, 5.101829712e-3},
      {1.726177391e-1, 1.821153936e-2},
      {2.086189578e-2, 2.620722293e-2},
      {1.130748688e-1, 1.069792721e1},
  };
  double l2 = um * um, s = 1;
  for (int i = 0; i < 4; i++) s += (S[i][0] * l2) / (l2 - S[i][1]);
  return sqrt(s);
}

static void fresnel(double i, double n, double *rs, double *rp) {
  if (i < 1e-9) {
    double r0 = ((n - 1) / (n + 1)) * ((n - 1) / (n + 1));
    *rs = r0; *rp = r0;
    return;
  }
  double r = asin(sin(i) / n);
  double s = sin(i - r) / sin(i + r);
  double p = tan(i - r) / tan(i + r);
  *rs = s * s; *rp = p * p;
}

typedef struct {
  double n, angle, side, h, geometric;
} Bow;

static Bow make_bow(double n, int order) {
  Bow b;
  int p = order + 1;
  double cos2 = (n * n - 1) / (p * p - 1);
  double ci = sqrt(cos2), si = sqrt(1 - cos2);
  double incidence = acos(ci);
  double refraction = asin(si / n);
  double dev = 2 * (incidence - refraction) + order * (M_PI - 2 * refraction);
  double folded = fmod(fmod(dev, TAU) + TAU, TAU);
  double angle = fabs(M_PI - folded);
  double curvature = (2 * (n * n - 1) * si) / (p * p * ci * ci * ci);
  double rs, rp;
  fresnel(incidence, n, &rs, &rp);
  double f = 0.5 * ((1 - rs) * (1 - rs) * pow(rs, order) + (1 - rp) * (1 - rp) * pow(rp, order));
  b.n = n;
  b.angle = angle;
  b.side = folded < M_PI ? 1 : -1;
  b.h = curvature / (2 * cos2);
  b.geometric = (f * si * ci * 1.4142135623730951) / (sin(angle) * sqrt(curvature));
  return b;
}

#define AI0 0.355028053887817239
#define AIP0 0.258819403792806798
#define INV_SQRT_PI 0.5641895835477563

static double airy(double x) {
  if (x > 5.5) {
    double zeta = (2.0 / 3.0) * x * sqrt(x);
    double term = 1, sum = 1;
    for (int k = 1; k < 40; k++) {
      double next = (-term * ((6.0 * k - 5) * (6.0 * k - 3) * (6.0 * k - 1))) / (216.0 * k * (2.0 * k - 1) * zeta);
      if (fabs(next) >= fabs(term)) break;
      term = next;
      sum += term;
    }
    return (0.5 * INV_SQRT_PI * exp(-zeta) * sum) / sqrt(sqrt(x));
  }
  if (x < -7) {
    double z = -x;
    double zeta = (2.0 / 3.0) * z * sqrt(z);
    double u = 1, p = 1, q = 0, last = 1;
    for (int k = 1; k < 40; k++) {
      u *= ((6.0 * k - 5) * (6.0 * k - 3) * (6.0 * k - 1)) / (216.0 * k * (2.0 * k - 1) * zeta);
      if (u >= last) break;
      last = u;
      double sign = (k >> 1) & 1 ? -1 : 1;
      if (k & 1) q += sign * u;
      else p += sign * u;
    }
    double phase = zeta + M_PI / 4;
    return (INV_SQRT_PI * (sin(phase) * p - cos(phase) * q)) / sqrt(sqrt(z));
  }
  double x3 = x * x * x;
  double f = 1, g = x, tf = 1, tg = x;
  for (int k = 1; k < 200; k++) {
    tf *= x3 / ((3.0 * k - 1) * (3.0 * k));
    tg *= x3 / (3.0 * k * (3.0 * k + 1));
    f += tf;
    g += tg;
    if (fabs(tf) + fabs(tg) < 1e-18 * (fabs(f) + fabs(g))) break;
  }
  return AI0 * f - AIP0 * g;
}

static double size_parameter(double radius_mm, double um) { return (TAU * radius_mm * 1000) / um; }
static double airy_scale(const Bow *b, double x) { return cbrt((x * x) / b->h); }

static double reflection_gain(double theta, double n) {
  double rs, rp;
  fresnel(theta / 2, n, &rs, &rp);
  return (rs + rp) / 8;
}

static double lobe(double x, double mu, double s1, double s2) {
  double t = (x - mu) * (x < mu ? s1 : s2);
  return exp(-0.5 * t * t);
}

static void colour_match(double nm, double out[3]) {
  out[0] = 1.056 * lobe(nm, 599.8, 0.0264, 0.0323) + 0.362 * lobe(nm, 442.0, 0.0624, 0.0374) -
           0.065 * lobe(nm, 501.1, 0.049, 0.0382);
  out[1] = 0.821 * lobe(nm, 568.8, 0.0213, 0.0247) + 0.286 * lobe(nm, 530.9, 0.0613, 0.0322);
  out[2] = 1.217 * lobe(nm, 437.0, 0.0845, 0.0278) + 0.681 * lobe(nm, 459.0, 0.0385, 0.0725);
}

static void xyz_to_linear_srgb(double x, double y, double z, double out[3]) {
  out[0] = 3.2404542 * x - 1.5371385 * y - 0.4985314 * z;
  out[1] = -0.969266 * x + 1.8760108 * y + 0.041556 * z;
  out[2] = 0.0556434 * x - 0.2040259 * y + 1.0572252 * z;
}

static const double D65[3] = {0.95047, 1, 1.08883};
#define SUN_TEMPERATURE 5778.0
#define SUN_DIAMETER 0.533

static double planck(double um, double kelvin) { return 1 / (pow(um, 5) * (exp(14387.77 / (um * kelvin)) - 1)); }

static double rayleigh_depth(double um) {
  double l2 = um * um;
  return (0.008569 / (l2 * l2)) * (1 + 0.0113 / l2 + 0.00013 / (l2 * l2));
}

static double air_mass(double h) {
  double deg = fmax(0, h / DEG);
  return 1 / (sin(deg * DEG) + 0.50572 * pow(deg + 6.07995, -1.6364));
}

static double sunlight(double um, double mass) {
  return planck(um, SUN_TEMPERATURE) * exp(-rayleigh_depth(um) * mass);
}

#define LAMBDA_MIN 0.38
#define LAMBDA_STEP 0.005
#define LAMBDA_COUNT 73
#define TABLE_WIDTH 1024
#define THETA_MIN (24 * DEG)
#define THETA_MAX (64 * DEG)
#define TABLE_ROWS 40
#define RADIUS_MIN 0.012
#define RADIUS_MAX 1.2
static const double AIR_MASSES[] = {2.4, 4.1, 7, 12, 20.5};
#define TABLE_LAYERS 5
#define ATLAS_HEIGHT (TABLE_ROWS * TABLE_LAYERS)
#define REFERENCE_RADIUS 0.3
#define SUPER 2
#define FINE (TABLE_WIDTH * SUPER)
#define FINE_STEP ((THETA_MAX - THETA_MIN) / FINE)
#define MEAN_CELLS 5
#define Z_MIN (-12)
#define Z_MAX 90
#define Z_PER 128
#define ROW_SAMPLES 4
#define ADAPTED_AIR_MASS 2.4

static double row_radius(double row) {
  return RADIUS_MIN * exp((row / (TABLE_ROWS - 1)) * log(RADIUS_MAX / RADIUS_MIN));
}

static double radius_row(double radius_mm) {
  double r = ((TABLE_ROWS - 1) * log(radius_mm / RADIUS_MIN)) / log(RADIUS_MAX / RADIUS_MIN);
  return fmin(TABLE_ROWS - 1, fmax(0, r));
}

static double air_mass_layer(double mass) {
  int last = TABLE_LAYERS - 1;
  if (mass <= AIR_MASSES[0]) return 0;
  if (mass >= AIR_MASSES[last]) return last;
  int l = 0;
  while (mass > AIR_MASSES[l + 1]) l++;
  return l + (mass - AIR_MASSES[l]) / (AIR_MASSES[l + 1] - AIR_MASSES[l]);
}

static const double BRADFORD[9] = {0.8951, 0.2664, -0.1614, -0.7502, 1.7135, 0.0367, 0.0389, -0.0685, 1.0296};
static const double BRADFORD_INVERSE[9] = {0.9869929, -0.1470543, 0.1599627, 0.4323053, 0.5183603,
                                           0.0492912, -0.0085287, 0.0400428, 0.9684867};

static void apply3(const double *m, double x, double y, double z, double out[3]) {
  out[0] = m[0] * x + m[1] * y + m[2] * z;
  out[1] = m[3] * x + m[4] * y + m[5] * z;
  out[2] = m[6] * x + m[7] * y + m[8] * z;
}

static void sun_xyz(double mass, double out[3]) {
  double x = 0, y = 0, z = 0, c[3];
  for (int i = 0; i < LAMBDA_COUNT; i++) {
    double um = LAMBDA_MIN + i * LAMBDA_STEP;
    double s = sunlight(um, mass);
    colour_match(um * 1000, c);
    x += c[0] * s;
    y += c[1] * s;
    z += c[2] * s;
  }
  out[0] = x / y; out[1] = 1; out[2] = z / y;
}

static void adaptation(const double from[3], const double to[3], double m[9]) {
  double s[3], d[3];
  apply3(BRADFORD, from[0], from[1], from[2], s);
  apply3(BRADFORD, to[0], to[1], to[2], d);
  for (int r = 0; r < 3; r++)
    for (int c = 0; c < 3; c++) {
      double v = 0;
      for (int k = 0; k < 3; k++) v += BRADFORD_INVERSE[r * 3 + k] * (d[k] / s[k]) * BRADFORD[k * 3 + c];
      m[r * 3 + c] = v;
    }
}

static void spectral_weights(double mass, double *w) {
  double sx[3], adapt[9];
  sun_xyz(ADAPTED_AIR_MASS, sx);
  adaptation(sx, D65, adapt);
  double total = 0;
  for (int i = 0; i < LAMBDA_COUNT; i++) {
    double um = LAMBDA_MIN + i * LAMBDA_STEP;
    double s = sunlight(um, mass);
    double c[3], a[3], rgb[3];
    colour_match(um * 1000, c);
    apply3(adapt, c[0] * s, c[1] * s, c[2] * s, a);
    xyz_to_linear_srgb(a[0], a[1], a[2], rgb);
    w[i * 3] = rgb[0];
    w[i * 3 + 1] = rgb[1];
    w[i * 3 + 2] = rgb[2];
    total += c[1] * s;
  }
  for (int i = 0; i < LAMBDA_COUNT * 3; i++) w[i] /= total;
}

static void sun_colour(double mass, double c[3]) {
  double w[LAMBDA_COUNT * 3];
  spectral_weights(mass, w);
  c[0] = c[1] = c[2] = 0;
  for (int i = 0; i < LAMBDA_COUNT; i++) {
    c[0] += w[i * 3];
    c[1] += w[i * 3 + 1];
    c[2] += w[i * 3 + 2];
  }
}

static int sun_kernel(double *k) {
  double radius = (0.5 * SUN_DIAMETER * DEG) / FINE_STEP;
  int half = (int)ceil(radius + 0.5);
  int len = 2 * half + 1;
  const int SUB = 8;
  double sum = 0;
  for (int j = -half; j <= half; j++) {
    double v = 0;
    for (int s = 0; s < SUB; s++) {
      double t = j - 0.5 + (s + 0.5) / SUB;
      double d = radius * radius - t * t;
      if (d > 0) v += sqrt(d);
    }
    k[j + half] = v;
    sum += v;
  }
  for (int j = 0; j < len; j++) k[j] /= sum;
  return len;
}

#define CHANNELS (TABLE_LAYERS * 3)
#define AI2_LEN ((Z_MAX - Z_MIN) * Z_PER + 2)

static void bake_atlas(float *atlas) {
  static double weights[TABLE_LAYERS][LAMBDA_COUNT * 3];
  static Bow bows[LAMBDA_COUNT][2];
  for (int l = 0; l < TABLE_LAYERS; l++) spectral_weights(AIR_MASSES[l], weights[l]);
  for (int i = 0; i < LAMBDA_COUNT; i++) {
    double n = refractive_index(LAMBDA_MIN + i * LAMBDA_STEP);
    bows[i][0] = make_bow(n, 1);
    bows[i][1] = make_bow(n, 2);
  }
  double *ai2 = malloc(sizeof(double) * AI2_LEN);
  for (int j = 0; j < AI2_LEN; j++) {
    double a = airy(-(Z_MIN + (double)j / Z_PER));
    ai2[j] = a * a;
  }
  double disc[64];
  int disc_len = sun_kernel(disc);
  int half = (disc_len - 1) / 2;
  int klen = disc_len + SUPER - 1;
  double kernel[80];
  memset(kernel, 0, sizeof(kernel));
  for (int k = 0; k < disc_len; k++)
    for (int s = 0; s < SUPER; s++) kernel[k + s] += disc[k] / SUPER;

  double *reflected = calloc((size_t)CHANNELS * FINE, sizeof(double));
  for (int i = 0; i < LAMBDA_COUNT; i++) {
    double n = bows[i][0].n;
    for (int j = 0; j < FINE; j++) {
      double g = reflection_gain(THETA_MIN + (j + 0.5) * FINE_STEP, n);
      for (int c = 0; c < CHANNELS; c++) reflected[c * FINE + j] += weights[c / 3][i * 3 + (c % 3)] * g;
    }
  }
  double *acc = malloc(sizeof(double) * CHANNELS * FINE);
  double *profile = malloc(sizeof(double) * FINE);

  for (int row = 0; row < TABLE_ROWS; row++) {
    memcpy(acc, reflected, sizeof(double) * CHANNELS * FINE);
    for (int i = 0; i < LAMBDA_COUNT; i++) {
      double um = LAMBDA_MIN + i * LAMBDA_STEP;
      int lo = FINE, hi = 0;
      memset(profile, 0, sizeof(double) * FINE);
      for (int sub = 0; sub < ROW_SAMPLES; sub++) {
        double x = size_parameter(row_radius(row + (sub + 0.5) / ROW_SAMPLES - 0.5), um);
        for (int bi = 0; bi < 2; bi++) {
          const Bow *b = &bows[i][bi];
          double kappa = airy_scale(b, x);
          double amplitude = (TAU * b->geometric * sqrt(kappa)) / ROW_SAMPLES;
          double zh = M_PI / (MEAN_CELLS * FINE_STEP * kappa);
          double z_high = fmin(Z_MAX - 1, zh * zh);
          double z_low = 0.7 * z_high;
          double edge = (b->angle + (b->side * -Z_MIN) / kappa - THETA_MIN) / FINE_STEP - 0.5;
          int from = b->side > 0 ? 0 : (int)fmax(0, ceil(edge));
          int to = b->side > 0 ? (int)fmin(FINE - 1, floor(edge)) : FINE - 1;
          if (from < lo) lo = from;
          if (to > hi) hi = to;
          for (int j = from; j <= to; j++) {
            double z = kappa * b->side * (b->angle - (THETA_MIN + (j + 0.5) * FINE_STEP));
            double v;
            if (z >= z_high) {
              v = 1 / (TAU * sqrt(z));
            } else {
              double f = (z - Z_MIN) * Z_PER;
              int k = (int)f;
              v = ai2[k] + (ai2[k + 1] - ai2[k]) * (f - k);
              if (z > z_low) {
                double t = (z - z_low) / (z_high - z_low);
                t = t * t * (3 - 2 * t);
                v += (1 / (TAU * sqrt(z)) - v) * t;
              }
            }
            profile[j] += amplitude * v;
          }
        }
      }
      for (int c = 0; c < CHANNELS; c++) {
        double w = weights[c / 3][i * 3 + (c % 3)];
        double *base = acc + c * FINE;
        for (int j = lo; j <= hi; j++) base[j] += w * profile[j];
      }
    }
    for (int c = 0; c < CHANNELS; c++) {
      const double *base = acc + c * FINE;
      int layer = c / 3;
      size_t out = ((size_t)(layer * TABLE_ROWS + row)) * TABLE_WIDTH * 4 + (c % 3);
      for (int j = 0; j < TABLE_WIDTH; j++) {
        int centre = j * SUPER - half;
        double s = 0;
        for (int k = 0; k < klen; k++) {
          int jj = centre + k;
          s += kernel[k] * base[jj < 0 ? 0 : jj >= FINE ? FINE - 1 : jj];
        }
        atlas[out + j * 4] = (float)s;
      }
    }
    for (int l = 0; l < TABLE_LAYERS; l++) {
      size_t out = ((size_t)(l * TABLE_ROWS + row)) * TABLE_WIDTH * 4;
      for (int j = 0; j < TABLE_WIDTH; j++) atlas[out + j * 4 + 3] = 1;
    }
  }
  free(ai2);
  free(reflected);
  free(acc);
  free(profile);
}

static double reference_peak(const float *atlas) {
  int row = (int)floor(radius_row(REFERENCE_RADIUS) + 0.5);
  double peak = 0;
  for (int j = 0; j < TABLE_WIDTH; j++) {
    const float *t = atlas + ((size_t)row * TABLE_WIDTH + j) * 4;
    double y = 0.2126729 * t[0] + 0.7151522 * t[1] + 0.072175 * t[2];
    if (y > peak) peak = y;
  }
  return peak;
}

static void spread_rows(const float *atlas, double sigma, float *out) {
  double row_step = log(RADIUS_MAX / RADIUS_MIN) / (TABLE_ROWS - 1);
  double s = sigma / row_step;
  int reach = (int)fmax(1, ceil(2.5 * s));
  double *kernel = malloc(sizeof(double) * (2 * reach + 1));
  for (int k = -reach; k <= reach; k++) kernel[k + reach] = exp((-0.5 * k * k) / (s * s));
  int stride = TABLE_WIDTH * 4;
  for (int l = 0; l < TABLE_LAYERS; l++) {
    for (int row = 0; row < TABLE_ROWS; row++) {
      size_t dst = ((size_t)(l * TABLE_ROWS + row)) * stride;
      double total = 0;
      for (int k = -reach; k <= reach; k++) {
        int r = row + k;
        if (r >= 0 && r < TABLE_ROWS) total += kernel[k + reach];
      }
      /* JS accumulates into a Float32Array; float accumulation kept. */
      for (int j = 0; j < stride; j++) out[dst + j] = 0;
      for (int k = -reach; k <= reach; k++) {
        int r = row + k;
        if (r < 0 || r >= TABLE_ROWS) continue;
        double w = kernel[k + reach] / total;
        size_t src = ((size_t)(l * TABLE_ROWS + r)) * stride;
        for (int j = 0; j < stride; j++) out[dst + j] = (float)(out[dst + j] + w * atlas[src + j]);
      }
    }
  }
  free(kernel);
}

/* ───────────────────────────── shower.ts ────────────────────────────── */

#define START 0.5
#define OVERLAP 0.07
#define RISE 0.17
#define FALL 0.27
#define FRONT_LAG 0.07
#define SUN_MIN 2.0
#define SUN_MAX 26.0
#define SUN_SWING 8.0
#define SIZE_SWING 1.25
#define SIZE_FALL 0.7
#define MIST_SHARE 0.16
#define MIST_MIN 0.022
#define MIST_MAX 0.05
#define CURTAIN_CELLS 5.0
#define CURTAIN_SPEED 0.0055
#define FALL_SPEED 0.05
#define CLOUD_PERIOD 1024.0
#define CLOUD_SPEED 0.004
#define HORIZON (-0.86)
#define BOW_SPAN 0.78

typedef struct {
  double drop, sun, variety, cycle, wind;
} Settings;

typedef struct {
  double life, ln_radius, direction, drift, fall, slant;
  int32_t seed;
} Slot;

static double unit_(uint32_t seed, int k, uint32_t salt) {
  uint32_t v = ss_hash32(seed ^ 0x9e3779b9u) + (uint32_t)k * 0x85ebca6bu + salt * 0x27d4eb2fu;
  return ss_hash32(v) / 4294967296.0;
}

static double smooth(double t) {
  double x = t < 0 ? 0 : t > 1 ? 1 : t;
  return x * x * (3 - 2 * x);
}

static double shower_sun(uint32_t seed, const Settings *s, int k) {
  double h = s->sun + s->variety * SUN_SWING * (2 * unit_(seed, k, 1) - 1);
  return fmin(SUN_MAX, fmax(SUN_MIN, h));
}

static double shower_size(uint32_t seed, const Settings *s, int k) {
  if (unit_(seed, k, 2) < MIST_SHARE * s->variety)
    return log(MIST_MIN) + unit_(seed, k, 3) * log(MIST_MAX / MIST_MIN);
  return log(s->drop) + s->variety * SIZE_SWING * (2 * unit_(seed, k, 4) - 1);
}

static void fill_slot(uint32_t seed, const Settings *s, int k, double life, Slot *out) {
  out->life = life;
  double ln = shower_size(seed, s, k) + s->variety * SIZE_FALL * (0.5 - life);
  out->ln_radius = fmin(log(RADIUS_MAX), fmax(log(RADIUS_MIN), ln));
  out->seed = (int32_t)(ss_hash32(seed ^ ((uint32_t)k * 0x9e3779b1u)) >> 1);
  out->direction = unit_(seed, k, 5) < 0.5 ? -1 : 1;
  double seconds = life * (1 + 2 * OVERLAP) * s->cycle;
  double speed = 0.6 + 0.8 * unit_(seed, k, 6);
  out->drift = -out->direction * s->wind * speed * CURTAIN_SPEED * CURTAIN_CELLS * seconds;
  out->fall = s->wind * FALL_SPEED * (0.7 + 0.6 * unit_(seed, k, 7)) * seconds;
  out->slant = out->direction * (0.3 + 1.2 * unit_(seed, k, 8));
}

typedef struct {
  double sun, air_mass, cloud[2];
  Slot slots[2];
} Sky;

static void sky_at(uint32_t seed, const Settings *s, double t, Sky *out) {
  double tau = t / s->cycle + START;
  int k = (int)floor(tau);
  double f = tau - k;
  double span = 1 + 2 * OVERLAP;
  fill_slot(seed, s, k, (f + OVERLAP) / span, &out->slots[0]);
  if (f < 0.5) fill_slot(seed, s, k - 1, (f + 1 + OVERLAP) / span, &out->slots[1]);
  else fill_slot(seed, s, k + 1, (f - 1 + OVERLAP) / span, &out->slots[1]);
  int j = f < 0.5 ? k - 1 : k;
  double u = f < 0.5 ? f + 0.5 : f - 0.5;
  double a = shower_sun(seed, s, j), b = shower_sun(seed, s, j + 1);
  out->sun = (a + (b - a) * smooth(u)) * DEG;
  out->air_mass = air_mass(out->sun);
  double c = t * CLOUD_SPEED;
  out->cloud[0] = c - CLOUD_PERIOD * floor(c / CLOUD_PERIOD);
  out->cloud[1] = 0.37 * c - CLOUD_PERIOD * floor((0.37 * c) / CLOUD_PERIOD);
}

typedef struct {
  double scale, horizon, yaw;
  float right[3], up[3], forward[3];
} Framing;

static void framing(double aspect, int side, Framing *fr) {
  double tall = smooth((1.3 - aspect) / 0.6);
  double wide = fmin(1.45, fmax(0.6, 0.9 * aspect));
  double radius = wide + (1.85 - wide) * tall;
  double scale = radius / BOW_SPAN;
  double yaw = side * tall * 2 * atan(1.5 / (2 * scale));
  double cy = cos(yaw), sy = sin(yaw);
  fr->scale = scale;
  fr->horizon = HORIZON;
  fr->yaw = yaw;
  fr->right[0] = (float)cy; fr->right[1] = 0; fr->right[2] = (float)-sy;
  fr->up[0] = 0; fr->up[1] = 1; fr->up[2] = 0;
  fr->forward[0] = (float)sy; fr->forward[1] = 0; fr->forward[2] = (float)cy;
}

/* ───────────────────────────── artwork.ts ───────────────────────────── */

#define BOW_LEVEL 0.27
#define SIZE_PATCH 0.5

static const char *FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "\n"
    "uniform vec2 uResolution;\n"
    "uniform float uInvScale;     // radians per half-height at the centre of the view\n"
    "uniform float uHorizon;\n"
    "uniform float uYaw;\n"
    "uniform vec3 uRight;\n"
    "uniform vec3 uUp;\n"
    "uniform vec3 uForward;\n"
    "uniform vec2 uSun;           // sin, cos of the sun's elevation\n"
    "uniform vec3 uLayer;         // two layers of the table and the blend between them\n"
    "uniform vec4 uSlot[2];       // life, row of the median drop, direction, slant\n"
    "uniform vec4 uFlow[2];       // curtain drift, fall, size patchiness (rows), unused\n"
    "uniform int uSeed[2];\n"
    "uniform int uGround;\n"
    "uniform vec2 uCloudFlow;\n"
    "uniform vec3 uSunTint;\n"
    "uniform float uGain;         // exposure x level / reference peak\n"
    "uniform float uRain;\n"
    "uniform float uCloud;\n"
    "uniform float uVeil;\n"
    "uniform float uGrain;\n"
    "uniform float uOctaves;\n"
    "uniform int uFrame;\n"
    "uniform sampler2D uTable;\n"
    "\n"
    "out vec4 o;\n"
    "\n"
    "const float INV24 = 1.0 / 16777216.0;\n"
    "const float THETA_MIN = 0.41887902047863906;\n"
    "const float THETA_SPAN = 0.6981317007977318;\n"
    "const float ROWS = 40.0;\n"
    "const float ATLAS = 200.0;\n"
    "const float KC = 5.0;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "\n"
    "float cell(ivec2 c, uint seed) {\n"
    "  return float(pcg(uint(c.x) + pcg(uint(c.y) + seed)) >> 8u) * INV24;\n"
    "}\n"
    "\n"
    "// Value noise on an integer lattice (the same on every GPU), 0..1.\n"
    "float vnoise(vec2 p, uint seed) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n"
    "  ivec2 c = ivec2(i);\n"
    "  float a = cell(c, seed);\n"
    "  float b = cell(c + ivec2(1, 0), seed);\n"
    "  float d = cell(c + ivec2(0, 1), seed);\n"
    "  float e = cell(c + ivec2(1, 1), seed);\n"
    "  return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);\n"
    "}\n"
    "\n"
    "// The same, on a lattice that repeats every 1024 cells, so the cloud's drift can be folded.\n"
    "float pnoise(vec2 p, uint seed) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n"
    "  ivec2 c = ivec2(i);\n"
    "  float a = cell(c & 1023, seed);\n"
    "  float b = cell((c + ivec2(1, 0)) & 1023, seed);\n"
    "  float d = cell((c + ivec2(0, 1)) & 1023, seed);\n"
    "  float e = cell((c + ivec2(1, 1)) & 1023, seed);\n"
    "  return mix(mix(a, b, f.x), mix(d, e, f.x), f.y);\n"
    "}\n"
    "\n"
    "vec3 bowAt(float u, float row) {\n"
    "  float v0 = (uLayer.x * ROWS + row + 0.5) / ATLAS;\n"
    "  float v1 = (uLayer.y * ROWS + row + 0.5) / ATLAS;\n"
    "  return mix(texture(uTable, vec2(u, v0)).rgb, texture(uTable, vec2(u, v1)).rgb, uLayer.z);\n"
    "}\n"
    "\n"
    "vec3 encode(vec3 c) {\n"
    "  c = clamp(c, 0.0, 1.0);\n"
    "  return mix(12.92 * c, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = (gl_FragCoord.xy - 0.5 * uResolution) * (2.0 / uResolution.y);\n"
    "\n"
    "  vec2 q = (p - vec2(0.0, uHorizon)) * uInvScale;\n"
    "  float r2 = dot(q, q);\n"
    "  vec3 dc = vec3(4.0 * q, 4.0 - r2) / (4.0 + r2);\n"
    "  vec3 d = uRight * dc.x + uUp * dc.y + uForward * dc.z;\n"
    "  float alt = asin(clamp(d.y, -1.0, 1.0));\n"
    "  float az = atan(d.x, d.z);\n"
    "  float theta = acos(clamp(-d.y * uSun.x + d.z * uSun.y, -1.0, 1.0));\n"
    "  float u = (theta - THETA_MIN) / THETA_SPAN;\n"
    "\n"
    "  vec2 w2 = vec2(q.x + uYaw, q.y);\n"
    "\n"
    "  vec3 bow = vec3(0.0);\n"
    "  float rain = 0.0;\n"
    "  for (int s = 0; s < 2; s++) {\n"
    "    vec4 slot = uSlot[s];\n"
    "    float life = slot.x - slot.z * 0.07 * w2.x;\n"
    "    float w = smoothstep(0.0, 0.17, life) * (1.0 - smoothstep(0.73, 1.0, life));\n"
    "    if (w <= 0.0) continue;\n"
    "    uint sd = uint(uSeed[s]);\n"
    "    vec2 c = vec2(w2.x * KC + uFlow[s].x + slot.w * w2.y, w2.y * KC * 0.3 + uFlow[s].y);\n"
    "    float n = 0.62 * vnoise(c, sd) + 0.38 * vnoise(c * vec2(2.3, 1.7) + 7.1, sd + 17u);\n"
    "    float dens = mix(1.0, 0.06 + 2.3 * smoothstep(0.3, 0.72, n), uRain);\n"
    "    float streak = vnoise(vec2(c.x * 11.0, c.y * 1.6 + 3.0 * uFlow[s].y), sd + 31u);\n"
    "    dens *= 1.0 + 0.16 * uRain * (streak - 0.5);\n"
    "    float row = slot.y + uFlow[s].z * (vnoise(c * 0.5 + 3.7, sd + 53u) - 0.5);\n"
    "    row = clamp(row, 0.0, ROWS - 1.0);\n"
    "    bow += w * dens * bowAt(u, row);\n"
    "    rain += w * dens;\n"
    "  }\n"
    "\n"
    "  vec2 cc = vec2(w2.x * 2.6 + uCloudFlow.x, w2.y * 6.0 + uCloudFlow.y);\n"
    "  float f = 0.0;\n"
    "  float amp = 0.5;\n"
    "  float total = 0.0;\n"
    "  for (int i = 0; i < 5; i++) {\n"
    "    if (float(i) >= uOctaves) break;\n"
    "    f += amp * pnoise(cc, 101u + uint(i));\n"
    "    total += amp;\n"
    "    cc = cc * 2.0 + vec2(13.0, 7.0);\n"
    "    amp *= 0.5;\n"
    "  }\n"
    "  f /= total;\n"
    "  float high = smoothstep(0.0, 0.9, alt);\n"
    "  vec3 slate = vec3(0.0060, 0.0092, 0.0155) * mix(1.5, 0.62, high);\n"
    "  vec3 cloud = slate * (0.35 + 1.9 * f * f) * mix(vec3(1.0), uSunTint, 0.12);\n"
    "  cloud += vec3(0.020, 0.023, 0.027) * mix(vec3(1.0), uSunTint, 0.3) * exp(-max(alt, 0.0) / 0.05) * (0.6 + 0.8 * f);\n"
    "  cloud *= uCloud;\n"
    "\n"
    "  vec3 veil = uVeil * vec3(0.0034, 0.0040, 0.0050) * rain * mix(vec3(1.0), uSunTint, 0.3) * (0.5 + 0.5 * uCloud);\n"
    "\n"
    "  vec3 col = cloud + veil + uGain * bow;\n"
    "\n"
    "  float px = uInvScale * 2.0 / uResolution.y;\n"
    "  uint gs = uint(uGround);\n"
    "  float ridge = 0.003 + 0.022 * pow(vnoise(vec2(az * 5.0 + 40.0, 0.5), gs), 2.0) + 0.006 * vnoise(vec2(az * 19.0, 1.5), gs + 7u) + 0.0025 * vnoise(vec2(az * 90.0, 2.5), gs + 11u);\n"
    "  float sky = smoothstep(ridge - px, ridge + px, alt);\n"
    "  float below = max(ridge - alt, 0.0);\n"
    "  vec3 land = vec3(0.0036, 0.0040, 0.0042) * uCloud * (1.0 + 1.6 * exp(-below / 0.03));\n"
    "  land += (veil + uGain * bow) * 0.45 * exp(-below / 0.035);\n"
    "  col = mix(land, col, sky);\n"
    "\n"
    "  col = 1.0 - exp(-max(col, 0.0));\n"
    "  vec2 e = gl_FragCoord.xy / uResolution - 0.5;\n"
    "  col *= 1.0 - 0.32 * smoothstep(0.12, 0.85, dot(e, e) * 2.0);\n"
    "  uint n0 = pcg(uint(gl_FragCoord.x) + pcg(uint(gl_FragCoord.y) + pcg(uint(uFrame))));\n"
    "  float tooth = float(n0 >> 8u) * INV24 - 0.5;\n"
    "  col *= 1.0 + 0.16 * uGrain * tooth;\n"
    "  col = encode(col);\n"
    "  uint n1 = pcg(n0);\n"
    "  col += (float(n1 >> 8u) * INV24 - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"drop", P_NUM, 0.3},   {"spread", P_NUM, 0.16},  {"rain", P_NUM, 0.6},  {"wind", P_NUM, 1},
    {"sun", P_NUM, 10},     {"variety", P_NUM, 0.6},  {"cycle", P_NUM, 150}, {"exposure", P_NUM, 1},
    {"cloud", P_NUM, 1},    {"veil", P_NUM, 1},       {"grain", P_NUM, 0.5},
};

static const RefDef REFS[] = {
    {500042, ""},
    {500042, "drop=0.14 spread=0.1 variety=0 rain=0.35 exposure=1.3"},
    {271828, "drop=0.02 spread=0.3 variety=0 rain=0.4 exposure=1.4 veil=1.5"},
    {314159, "sun=2.5 variety=0 drop=0.45"},
    {161803, "sun=24 variety=0 drop=0.7 rain=0.8 cloud=1.4"},
    {500042, ""},
};

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, table;
  double peak;
  int side;
  int32_t ground;
  GLint u_res, u_inv, u_hor, u_yaw, u_right, u_up, u_fwd, u_sun, u_layer, u_slot, u_flow, u_seed, u_ground,
      u_cloudflow, u_tint, u_gain, u_rain, u_cloud, u_veil, u_grain, u_oct, u_frame, u_table;
} State;

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  size_t n = (size_t)TABLE_WIDTH * ATLAS_HEIGHT * 4;
  float *atlas = calloc(n, sizeof(float));
  float *spread = calloc(n, sizeof(float));
  bake_atlas(atlas);
  s->peak = reference_peak(atlas);
  spread_rows(atlas, P_num(p, "spread"), spread);
  s->table = ss_texture(TABLE_WIDTH, ATLAS_HEIGHT, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE,
                        spread);
  free(atlas);
  free(spread);

  s->side = (ss_hash32(ctx->seed ^ 0x51ed270bu) & 1) ? 1 : -1;
  s->ground = (int32_t)(ss_hash32(ctx->seed ^ 0x2f6b3a1du) >> 1);

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_inv, "uInvScale"); U(u_hor, "uHorizon"); U(u_yaw, "uYaw");
  U(u_right, "uRight"); U(u_up, "uUp"); U(u_fwd, "uForward"); U(u_sun, "uSun"); U(u_layer, "uLayer");
  U(u_slot, "uSlot[0]"); U(u_flow, "uFlow[0]"); U(u_seed, "uSeed[0]"); U(u_ground, "uGround");
  U(u_cloudflow, "uCloudFlow"); U(u_tint, "uSunTint"); U(u_gain, "uGain"); U(u_rain, "uRain");
  U(u_cloud, "uCloud"); U(u_veil, "uVeil"); U(u_grain, "uGrain"); U(u_oct, "uOctaves");
  U(u_frame, "uFrame"); U(u_table, "uTable");
#undef U
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double t = f->time + f->alpha * f->dt;
  Settings set = {P_num(p, "drop"), P_num(p, "sun"), P_num(p, "variety"), P_num(p, "cycle"), P_num(p, "wind")};
  Sky sky;
  sky_at(c->seed, &set, t, &sky);
  Framing fr;
  framing((double)c->w / c->h, s->side, &fr);

  double row_step = log(RADIUS_MAX / RADIUS_MIN) / (TABLE_ROWS - 1);
  double patch = (set.variety * SIZE_PATCH) / row_step;
  float slots[8], flows[8];
  GLint seeds[2];
  for (int i = 0; i < 2; i++) {
    const Slot *sl = &sky.slots[i];
    slots[i * 4] = (float)sl->life;
    slots[i * 4 + 1] = (float)radius_row(exp(sl->ln_radius));
    slots[i * 4 + 2] = (float)sl->direction;
    slots[i * 4 + 3] = (float)sl->slant;
    flows[i * 4] = (float)sl->drift;
    flows[i * 4 + 1] = (float)sl->fall;
    flows[i * 4 + 2] = (float)patch;
    flows[i * 4 + 3] = 0;
    seeds[i] = sl->seed;
  }
  double layer = air_mass_layer(sky.air_mass);
  int l0 = (int)fmin(TABLE_LAYERS - 1, floor(layer));
  int l1 = l0 + 1 < TABLE_LAYERS - 1 ? l0 + 1 : TABLE_LAYERS - 1;
  double col[3];
  sun_colour(sky.air_mass, col);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->table);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1f(s->u_inv, (float)(1 / fr.scale));
  glUniform1f(s->u_hor, (float)fr.horizon);
  glUniform1f(s->u_yaw, (float)fr.yaw);
  glUniform3fv(s->u_right, 1, fr.right);
  glUniform3fv(s->u_up, 1, fr.up);
  glUniform3fv(s->u_fwd, 1, fr.forward);
  glUniform2f(s->u_sun, (float)sin(sky.sun), (float)cos(sky.sun));
  glUniform3f(s->u_layer, (float)l0, (float)l1, (float)(layer - l0));
  glUniform4fv(s->u_slot, 2, slots);
  glUniform4fv(s->u_flow, 2, flows);
  glUniform1iv(s->u_seed, 2, seeds);
  glUniform1i(s->u_ground, s->ground);
  glUniform2f(s->u_cloudflow, (float)sky.cloud[0], (float)sky.cloud[1]);
  glUniform3f(s->u_tint, (float)fmax(0, col[0]), (float)fmax(0, col[1]), (float)fmax(0, col[2]));
  glUniform1f(s->u_gain, (float)(P_num(p, "exposure") * BOW_LEVEL / s->peak));
  glUniform1f(s->u_rain, (float)P_num(p, "rain"));
  glUniform1f(s->u_cloud, (float)P_num(p, "cloud"));
  glUniform1f(s->u_veil, (float)P_num(p, "veil"));
  glUniform1f(s->u_grain, (float)P_num(p, "grain"));
  glUniform1f(s->u_oct, c->quality == Q_LOW ? 3.0f : 5.0f);
  glUniform1i(s->u_frame, (int)(f->frame % 61));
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
    .id = "050",
    .slug = "the-bow",
    .title = "The Bow",
    .title_ko = "무지개",
    .statement =
        "A rainbow has no place. Walk towards it and it walks away, because it was never in the rain: it is "
        "a direction, 42° from the point opposite the sun, and every drop that happens to lie in that direction "
        "lends it light for the instant it falls through. What a drop does is simple. Light enters, turns once on "
        "the far wall, and leaves; and as the entry point moves across the drop, the leaving angle swings out, "
        "stops, and swings back. Where it stops, the light gathers. This piece computes that turning for every "
        "colour and every size of drop and shows nothing else: no drawn arc, only the angle, and the rain passing "
        "through it.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* stateless: the shader reads ctx->w/h every frame */
    .destroy = destroy,
};
