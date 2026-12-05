/*
 * 030 The Way Down — port of gallery/src/artworks/030-the-way-down (v1.0.0).
 * Renderer: WebGL2. The swarm (descent.ts) runs on the CPU with the same
 * integer hashes; threads are instanced quads read from a ring buffer, then
 * blurred at two scales and developed onto the ground.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

static const char *THREAD_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec4 aFrom;\n"
    "layout(location = 1) in vec4 aTo;\n"
    "uniform int uWalkers;\n"
    "uniform int uKeep;\n"
    "uniform int uRowBase;\n"
    "uniform int uHead;\n"
    "uniform int uRing;\n"
    "uniform float uGrow;\n"
    "uniform vec2 uScale;\n"
    "uniform vec2 uPixels;\n"
    "uniform float uWidth;\n"
    "uniform vec2 uRelief;\n"
    "uniform int uTint;\n"
    "out float vTone;\n"
    "out float vFade;\n"
    "out float vAcross;\n"
    "void main() {\n"
    "  int row = uRowBase + gl_InstanceID / uWalkers;\n"
    "  int walker = gl_InstanceID - (gl_InstanceID / uWalkers) * uWalkers;\n"
    "  int rowTo = row + 1;\n"
    "  if (rowTo >= uRing) rowTo -= uRing;\n"
    "  int k = uHead - rowTo;\n"
    "  if (k < 0) k += uRing;\n"
    "  // A step joins two positions only if the second is the first one's successor in the same life.\n"
    "  bool joined = aFrom.w >= 0.0 && abs(aTo.w - aFrom.w - 1.0) < 0.5 && k < uRing - 1 && walker < uKeep;\n"
    "  vec2 a = aFrom.xy;\n"
    "  vec2 b = aTo.xy;\n"
    "  float fa = aFrom.z;\n"
    "  float fb = aTo.z;\n"
    "  if (k == 0) {\n"
    "    // The newest step is still being taken.\n"
    "    b = mix(a, b, uGrow);\n"
    "    fb = mix(fa, fb, uGrow);\n"
    "  }\n"
    "  vec2 pa = a * uScale * uPixels;\n"
    "  vec2 pb = b * uScale * uPixels;\n"
    "  vec2 d = pb - pa;\n"
    "  float len = length(d);\n"
    "  if (!joined || len < 1e-4) {\n"
    "    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "    vTone = 0.0; vFade = 0.0; vAcross = 0.0;\n"
    "    return;\n"
    "  }\n"
    "  vec2 t = d / len;\n"
    "  vec2 n = vec2(-t.y, t.x);\n"
    "  float along = float(gl_VertexID >> 1);\n"
    "  float side = float(gl_VertexID & 1) * 2.0 - 1.0;\n"
    "  float reach = uWidth + 1.0;\n"
    "  vec2 p = mix(pa, pb, along) + n * side * reach + t * (along * 2.0 - 1.0) * 0.35;\n"
    "  gl_Position = vec4(p / uPixels, 0.0, 1.0);\n"
    "  vAcross = side * reach;\n"
    "  float old = (float(k) + uGrow) / float(uRing - 1);\n"
    "  float life = mix(aFrom.w, aTo.w, along);\n"
    "  // Brightest where the walker is, fading along the ring; the first steps of a life come in softly.\n"
    "  vFade = pow(1.0 - old, 1.6) * (0.35 + 0.65 * smoothstep(0.0, 10.0, life));\n"
    "  float h = mix(fa, fb, along);\n"
    "  vTone = uTint == 0 ? clamp((h - uRelief.x) * uRelief.y, 0.0, 1.0) : 1.0 - old;\n"
    "}\n";

static const char *THREAD_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uWidth;\n"
    "uniform float uAlpha;\n"
    "uniform float uDark;\n"
    "in float vTone;\n"
    "in float vFade;\n"
    "in float vAcross;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float cover = clamp(uWidth + 0.5 - abs(vAcross), 0.0, 1.0) * min(1.0, uWidth * 2.0);\n"
    "  vec3 c = texture(uLut, vec2(mix(0.02, 0.98, vTone), 0.5)).rgb;\n"
    "  c *= c; // roughly linear light\n"
    "  float a = cover * vFade * uAlpha;\n"
    "  // On a dark ground light is added. On paper what is added is absorbance.\n"
    "  o = vec4((uDark > 0.5 ? c : 1.0 - c) * a, 1.0);\n"
    "}\n";

static const char *BEAD_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aFrom;\n"
    "layout(location = 1) in vec4 aTo;\n"
    "uniform float uGrow;\n"
    "uniform vec2 uScale;\n"
    "uniform float uPoint;\n"
    "uniform vec2 uRelief;\n"
    "out float vTone;\n"
    "out float vOn;\n"
    "void main() {\n"
    "  bool joined = aFrom.w >= 0.0 && abs(aTo.w - aFrom.w - 1.0) < 0.5;\n"
    "  vec2 p = mix(aFrom.xy, aTo.xy, uGrow);\n"
    "  float moved = length((aTo.xy - aFrom.xy) * uScale);\n"
    "  vOn = joined ? smoothstep(0.0002, 0.003, moved) : 0.0;\n"
    "  gl_Position = joined ? vec4(p * uScale, 0.0, 1.0) : vec4(2.0, 2.0, 2.0, 1.0);\n"
    "  gl_PointSize = uPoint;\n"
    "  vTone = clamp((mix(aFrom.z, aTo.z, uGrow) - uRelief.x) * uRelief.y, 0.0, 1.0);\n"
    "}\n";

static const char *BEAD_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uAlpha;\n"
    "uniform float uDark;\n"
    "in float vTone;\n"
    "in float vOn;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 q = gl_PointCoord - 0.5;\n"
    "  float a = smoothstep(0.25, 0.0, dot(q, q)) * uAlpha * vOn;\n"
    "  vec3 c = texture(uLut, vec2(mix(0.02, 0.98, vTone), 0.5)).rgb;\n"
    "  c = mix(c * c, vec3(1.0), 0.2);\n"
    "  o = vec4((uDark > 0.5 ? c : 1.0 - c * 0.2) * a, 1.0);\n"
    "}\n";

static const char *BLUR =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uSource;\n"
    "uniform vec2 uStep;\n"
    "uniform float uLod;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec3 c = textureLod(uSource, vUv, uLod).rgb * 0.2270270270;\n"
    "  c += (textureLod(uSource, vUv + uStep * 1.3846153846, uLod).rgb + textureLod(uSource, vUv - uStep * 1.3846153846, uLod).rgb) * 0.3162162162;\n"
    "  c += (textureLod(uSource, vUv + uStep * 3.2307692308, uLod).rgb + textureLod(uSource, vUv - uStep * 3.2307692308, uLod).rgb) * 0.0702702703;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const char *DEVELOP =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uThreads;\n"
    "uniform sampler2D uGlow;\n"
    "uniform sampler2D uHaze;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uBloom;\n"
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
    "vec3 toSrgb(vec3 c) {\n"
    "  return mix(c * 12.92, 1.055 * pow(max(c, 0.0), vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec3 a = texture(uThreads, vUv).rgb;\n"
    "  vec3 near = textureLod(uThreads, vUv, 1.5).rgb;\n"
    "  vec3 mid = texture(uGlow, vUv).rgb;\n"
    "  vec3 far = texture(uHaze, vUv).rgb;\n"
    "  vec3 bg = uBackground * uBackground;\n"
    "  vec3 c;\n"
    "  if (uDark > 0.5) {\n"
    "    vec3 light = a + uBloom * (0.3 * near + 0.4 * mid + 0.5 * far);\n"
    "    // Compress the brightness and keep the hue; only where very many threads meet does it go to white.\n"
    "    float peak = max(max(light.r, light.g), light.b);\n"
    "    float mapped = 1.0 - exp(-pow(peak, 0.8));\n"
    "    light *= mapped / max(peak, 1e-5);\n"
    "    light = mix(light, vec3(1.0), 0.5 * smoothstep(4.0, 30.0, peak));\n"
    "    c = bg + light * (1.0 - bg);\n"
    "  } else {\n"
    "    vec3 ink = 3.0 * a + uBloom * (0.5 * near + 0.5 * mid);\n"
    "    // The same compression: a hundred threads laid over one another are dark, not a hole.\n"
    "    float peak = max(max(ink.r, ink.g), ink.b);\n"
    "    ink *= 2.6 * (1.0 - exp(-pow(peak, 0.7))) / max(peak, 1e-5);\n"
    "    c = bg * exp(-ink);\n"
    "  }\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.2, 1.0, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.1, 0.42, uDark) * vignette;\n"
    "  c = toSrgb(c);\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

#define STATEMENT \
    "To go down a mountain in fog you do not need a map. You need to feel which way the ground " \
    "falls where you stand, and to take a step. That is the whole of gradient descent, the rule " \
    "by which almost every large model of the last decades has been fitted to its data, and it " \
    "is as old as 1847. Its weakness is the same as its strength: it knows nothing but the " \
    "ground underfoot, so it stops in the first hollow it finds and cannot know whether a " \
    "deeper one lay just past the rim. The later rules are ways of being less faithful to the " \
    "slope — keeping some of the last step, taking a slope that is only roughly right, trusting " \
    "its direction and not its size. Here the mountain is never shown. What is shown is every " \
    "way down it that was tried, and the land is whatever those ways have in common. Where a " \
    "ridge parts two threads that began a hair apart, each goes to its own valley and neither " \
    "learns of the other."

/* ───────────────────────────── descent.ts ──────────────────────────── */

static uint32_t d_mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}
static uint32_t d_hash3(uint32_t a, uint32_t b, uint32_t c) {
  return d_mix32(d_mix32(d_mix32(a ^ 0x9e3779b9u) + b * 0x85ebca6bu) + c * 0xc2b2ae35u);
}

#define INV32 (1.0 / 4294967296.0)
#define WINDOW 64
#define HALF_WINDOW 32
#define STRIDE 8
static const double CELL[2] = {0.56, 0.17};
#define DETAIL_GAIN 0.16
#define RADIUS_MIN 1.0
#define RADIUS_MAX 1.5
#define SLENDER_MIN 0.38
#define FREQ_MIN 3
#define FREQ_MAX 8

static double d_wave(double phase) {
  double q = 2 * (phase - floor(phase)) - 1;
  return 4 * q * (1 - (q < 0 ? -q : q));
}

typedef struct {
  double gx, gy;
  uint32_t clock;
  double scale, detail;
  uint32_t seed;
  double *tables[2];
  double scratch[STRIDE * 16];
} Land;

static double land_u(uint32_t h, uint32_t k) { return d_mix32(h + k * 0x9e3779b1u) * INV32; }

static void land_bump(const Land *L, int o, int i, int j, double *out) {
  uint32_t h = d_hash3(L->seed ^ ((uint32_t)(o + 1) * 0x632be5abu), (uint32_t)i, (uint32_t)j);
  double radius = RADIUS_MIN + (RADIUS_MAX - RADIUS_MIN) * land_u(h, 3);
  double slender = SLENDER_MIN + (1 - SLENDER_MIN) * land_u(h, 4);
  double ax = 2 * land_u(h, 5) - 1;
  double ay = 2 * land_u(h, 6) - 1;
  double n = sqrt(ax * ax + ay * ay);
  if (n < 1e-3) {
    ax = 1;
    ay = 0;
  } else {
    ax /= n;
    ay /= n;
  }
  double major = 1 / (radius * radius);
  double minor = 1 / (radius * radius * slender * slender);
  out[0] = i + land_u(h, 1);
  out[1] = j + land_u(h, 2);
  out[2] = major * ax * ax + minor * ay * ay;
  out[3] = (major - minor) * ax * ay;
  out[4] = major * ay * ay + minor * ax * ax;
  out[5] = 0.55 + 0.45 * land_u(h, 7);
  out[6] = d_mix32(h ^ 0x51ed270bu);
  out[7] = FREQ_MIN + (d_mix32(h ^ 0x2545f491u) % (FREQ_MAX - FREQ_MIN + 1));
}

static void land_init(Land *L, uint32_t seed, double scale, double detail) {
  memset(L, 0, sizeof *L);
  L->seed = seed;
  L->scale = scale;
  L->detail = detail;
  for (int o = 0; o < 2; o++) {
    L->tables[o] = malloc(sizeof(double) * WINDOW * WINDOW * STRIDE);
    for (int j = -HALF_WINDOW; j < HALF_WINDOW; j++)
      for (int i = -HALF_WINDOW; i < HALF_WINDOW; i++)
        land_bump(L, o, i, j, L->tables[o] + ((j + HALF_WINDOW) * WINDOW + (i + HALF_WINDOW)) * STRIDE);
  }
}

static double land_amplitude(const Land *L, double size, double phase, double freq) {
  double turn = (double)((uint32_t)phase + L->clock * (uint32_t)freq) * INV32;
  return size * d_wave(turn);
}

static double land_at(Land *L, double x, double y) {
  double f = 0, gx = 0, gy = 0;
  for (int o = 0; o < 2; o++) {
    double gain = o == 0 ? 1 : DETAIL_GAIN * L->detail;
    if (gain == 0) continue;
    double cell = CELL[o] * L->scale;
    double px = x / cell, py = y / cell;
    double ci = floor(px), cj = floor(py);
    double i0 = px - ci < 0.5 ? ci - 2 : ci - 1;
    double j0 = py - cj < 0.5 ? cj - 2 : cj - 1;
    int cached = i0 >= -HALF_WINDOW && i0 + 3 < HALF_WINDOW && j0 >= -HALF_WINDOW && j0 + 3 < HALF_WINDOW;
    const double *table = cached ? L->tables[o] : L->scratch;
    for (int dj = 0; dj < 4; dj++) {
      for (int di = 0; di < 4; di++) {
        int b = 0;
        if (cached) b = (((int)j0 + dj + HALF_WINDOW) * WINDOW + ((int)i0 + di + HALF_WINDOW)) * STRIDE;
        else land_bump(L, o, (int)i0 + di, (int)j0 + dj, L->scratch);
        double dx = px - table[b];
        double dy = py - table[b + 1];
        double mx = table[b + 2] * dx + table[b + 3] * dy;
        double my = table[b + 3] * dx + table[b + 4] * dy;
        double s = dx * mx + dy * my;
        if (s >= 1) continue;
        double a = gain * land_amplitude(L, table[b + 5], table[b + 6], table[b + 7]);
        double w = 1 - s;
        double w2 = w * w;
        f += a * w2 * w;
        double k = (-6 * a * w2) / cell;
        gx += k * mx;
        gy += k * my;
      }
    }
  }
  L->gx = gx;
  L->gy = gy;
  return f;
}

#define DESCENT 0
#define MOMENTUM 1
#define NESTEROV 2
#define ADAM 3
#define ADAM_BETA2 0.999
#define ADAM_EPSILON 1e-8

typedef struct { double x, y, vx, vy, sx, sy, p1, p2; } Iterate;
typedef struct {
  int rule;
  double eta, beta, sigma, scale, detail, drift;
} SwarmOptions;

static void it_place(Iterate *w, double x, double y) {
  w->x = x;
  w->y = y;
  w->vx = w->vy = w->sx = w->sy = 0;
  w->p1 = w->p2 = 1;
}

static void d_step(int rule, Land *land, Iterate *w, const SwarmOptions *h, double nx, double ny) {
  double eta = h->eta, beta = h->beta, sigma = h->sigma;
  if (rule == NESTEROV) land_at(land, w->x + beta * w->vx, w->y + beta * w->vy);
  else land_at(land, w->x, w->y);
  double gx = land->gx + sigma * nx;
  double gy = land->gy + sigma * ny;
  if (rule == DESCENT) {
    w->x -= eta * gx;
    w->y -= eta * gy;
  } else if (rule == ADAM) {
    w->vx = beta * w->vx + (1 - beta) * gx;
    w->vy = beta * w->vy + (1 - beta) * gy;
    w->sx = ADAM_BETA2 * w->sx + (1 - ADAM_BETA2) * gx * gx;
    w->sy = ADAM_BETA2 * w->sy + (1 - ADAM_BETA2) * gy * gy;
    w->p1 *= beta;
    w->p2 *= ADAM_BETA2;
    double c1 = 1 - w->p1, c2 = 1 - w->p2;
    w->x -= (eta * (w->vx / c1)) / (sqrt(w->sx / c2) + ADAM_EPSILON);
    w->y -= (eta * (w->vy / c1)) / (sqrt(w->sy / c2) + ADAM_EPSILON);
  } else {
    w->vx = beta * w->vx - eta * gx;
    w->vy = beta * w->vy - eta * gy;
    w->x += w->vx;
    w->y += w->vy;
  }
}

static double d_noise(uint32_t key, int walker, int axis) {
  uint32_t h = d_mix32(key ^ ((uint32_t)(walker + 1) * 0x9e3779b1u));
  return (2 * (axis == 0 ? h : d_mix32(h ^ 0x68bc21ebu)) * INV32 - 1) * sqrt(3.0);
}

#define RING 288
#define POINT 4
#define ARRIVE_SLOPE 0.02
#define ARRIVE_STEP 1e-4
#define ARRIVE_COUNT 4
#define LEAVE 1.2
#define SOW 1.06
#define TICKS 89478
#define ACT 1500
#define WARM RING
#define R2_X 3242174889u
#define R2_Y 2447445414u
static const int TURN[4] = {DESCENT, MOMENTUM, NESTEROV, ADAM};

typedef struct {
  Land land;
  int count;
  float *ring;
  int head;
  long step;
  uint32_t births;
  uint32_t seed;
  double halfW, halfH;
  uint8_t *rule;
  int32_t *age;
  Iterate *w;
  int32_t *wait;
  uint8_t *still, *done;
  SwarmOptions options;
  uint32_t offsetX, offsetY;
} Swarm;

static void swarm_init(Swarm *s, uint32_t seed, const SwarmOptions *o, int count) {
  memset(s, 0, sizeof *s);
  s->seed = seed;
  s->options = *o;
  s->count = count;
  land_init(&s->land, seed, o->scale, o->detail);
  s->ring = calloc((size_t)RING * count * POINT, sizeof(float));
  s->rule = calloc(count, 1);
  s->age = malloc(sizeof(int32_t) * count);
  s->wait = calloc(count, sizeof(int32_t));
  s->still = calloc(count, 1);
  s->done = calloc(count, 1);
  s->w = calloc(count, sizeof(Iterate));
  for (int i = 0; i < count; i++) {
    s->age[i] = -1;
    it_place(&s->w[i], 0, 0);
    s->wait[i] = (int32_t)(d_hash3(seed, 0x5eed, (uint32_t)i) % (RING / 3));
  }
  for (size_t k = 3; k < (size_t)RING * count * POINT; k += POINT) s->ring[k] = -1;
  s->offsetX = d_hash3(seed, 0x0ff5e7, 1);
  s->offsetY = d_hash3(seed, 0x0ff5e7, 2);
  s->head = RING - 1;
  s->halfW = s->halfH = 1;
}

static void swarm_free(Swarm *s) {
  free(s->land.tables[0]); free(s->land.tables[1]);
  free(s->ring); free(s->rule); free(s->age); free(s->wait); free(s->still); free(s->done); free(s->w);
  memset(s, 0, sizeof *s);
}

static int swarm_rule_at(const Swarm *s, long step) {
  int rule = s->options.rule;
  return rule >= 0 ? rule : TURN[(step / ACT) % 4];
}

static void swarm_birthplace(const Swarm *s, uint32_t n, Iterate *out) {
  double u = (double)(s->offsetX + n * R2_X) * INV32;
  double v = (double)(s->offsetY + n * R2_Y) * INV32;
  it_place(out, (2 * u - 1) * s->halfW * SOW, (2 * v - 1) * s->halfH * SOW);
}

static void swarm_advance(Swarm *s) {
  Land *land = &s->land;
  float *ring = s->ring;
  int count = s->count;
  const SwarmOptions *options = &s->options;
  s->step++;
  land->clock = land->clock + (uint32_t)(int32_t)floor(options->drift * TICKS + 0.5);
  s->head = (s->head + 1) % RING;
  int noisy = options->sigma > 0;
  double limitX = s->halfW * LEAVE, limitY = s->halfH * LEAVE;
  uint32_t stepKey = d_hash3(s->seed, 0x4015e, (uint32_t)s->step);
  size_t at = (size_t)s->head * count * POINT;
  for (int i = 0; i < count; i++, at += POINT) {
    Iterate *w = &s->w[i];
    if (s->wait[i] > 0) {
      s->wait[i]--;
      ring[at + 3] = -1;
      continue;
    }
    if (s->age[i] < 0 || s->done[i]) {
      swarm_birthplace(s, s->births++, w);
      s->rule[i] = (uint8_t)swarm_rule_at(s, s->step);
      s->age[i] = 0;
      s->still[i] = 0;
      s->done[i] = 0;
      ring[at] = (float)w->x;
      ring[at + 1] = (float)w->y;
      ring[at + 2] = (float)land_at(land, w->x, w->y);
      ring[at + 3] = 0;
      continue;
    }
    double x0 = w->x, y0 = w->y;
    double nx = 0, ny = 0;
    if (noisy) {
      nx = d_noise(stepKey, i, 0);
      ny = d_noise(stepKey, i, 1);
    }
    d_step(s->rule[i], land, w, options, nx, ny);
    int age = ++s->age[i];
    double f = land_at(land, w->x, w->y);
    double dx = w->x - x0, dy = w->y - y0;
    int over = age >= RING - 2;
    if (!(f == f) || !(dx * dx + dy * dy < 1)) {
      it_place(w, x0, y0);
      over = 1;
    } else if (w->x > limitX || w->x < -limitX || w->y > limitY || w->y < -limitY) {
      over = 1;
    } else if (dx * dx + dy * dy < ARRIVE_STEP * ARRIVE_STEP &&
               land->gx * land->gx + land->gy * land->gy < ARRIVE_SLOPE * ARRIVE_SLOPE) {
      if (++s->still[i] >= ARRIVE_COUNT) over = 1;
    } else {
      s->still[i] = 0;
    }
    if (over) s->done[i] = 1;
    ring[at] = (float)w->x;
    ring[at + 1] = (float)w->y;
    ring[at + 2] = (float)(f == f ? f : 0);
    ring[at + 3] = (float)age;
  }
}

/* ───────────────────────────── artwork.ts ──────────────────────────── */

#define VIEW_AREA (16.0 / 9.0)
#define RELIEF 0.8
#define BYTES (POINT * 4)

static const ParamDef PARAMS[] = {
    {"rule", P_STR, 0, "turn"}, {"eta", P_NUM, 0.004},     {"beta", P_NUM, 0.9},
    {"sigma", P_NUM, 0},        {"walkers", P_NUM, 2800},  {"scale", P_NUM, 1},
    {"detail", P_NUM, 1},       {"drift", P_NUM, 1},       {"tempo", P_NUM, 0.5},
    {"palette", P_STR, 0, "prism"}, {"tint", P_STR, 0, "height"}, {"weight", P_NUM, 1},
    {"beads", P_NUM, 0.5},      {"bloom", P_NUM, 0.5},
};

static const RefDef REFS[] = {
    {271828, ""},
    {1847, "rule=descent palette=ink bloom=0 beads=0 drift=0.5"},
    {1964, "rule=momentum eta=0.0015 beta=0.95 detail=0 palette=rose bloom=0.25 beads=0"},
    {271828, "rule=descent eta=0.028 palette=gilt tint=age"},
    {2014, "rule=adam palette=glacier"},
    {1951, "rule=descent sigma=0.8 palette=aurora"},
};

typedef struct { GLuint texture, fbo; int width, height; } Layer;

typedef struct {
  const ArtCtx *ctx;
  GLuint threadProg, beadProg, developProg, blurProg, lut;
  GLuint ringBuffer, bodyVao, seamVao, beadVao;
  GLuint target, targetFbo;
  int targetWidth, targetHeight;
  Layer soft[4];
  Swarm swarm;
  long uploaded;
  double laid[RING];
  long owed;
  float background[3];
  int dark;
  GLint t_lut, t_walkers, t_keep, t_head, t_ring, t_grow, t_scale, t_pixels, t_width, t_relief, t_tint,
      t_alpha, t_dark, t_rowbase;
  GLint b_lut, b_grow, b_scale, b_point, b_relief, b_alpha, b_dark;
  GLint x_source, x_lod, x_step;
  GLint v_threads, v_glow, v_haze, v_bg, v_dark, v_bloom, v_frame;
} State;

static SwarmOptions options_of(const Params *p) {
  static const char *RULES[4] = {"descent", "momentum", "nesterov", "adam"};
  SwarmOptions o;
  o.rule = -1;
  for (int i = 0; i < 4; i++)
    if (P_is(p, "rule", RULES[i])) o.rule = i;
  o.eta = P_num(p, "eta");
  o.beta = P_num(p, "beta");
  o.sigma = P_num(p, "sigma");
  o.scale = P_num(p, "scale");
  o.detail = P_num(p, "detail");
  o.drift = P_num(p, "drift");
  return o;
}

static void extent(const ArtCtx *c, double *halfW, double *halfH) {
  double aspect = (double)c->w / c->h;
  double hh = 0.5 * sqrt(VIEW_AREA / aspect);
  *halfW = hh * aspect;
  *halfH = hh;
}

static void wire(GLuint vao, GLuint buf, int count, int from, int to, int divisor) {
  glBindVertexArray(vao);
  glBindBuffer(GL_ARRAY_BUFFER, buf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, BYTES, (void *)((size_t)from * count * BYTES));
  glVertexAttribDivisor(0, divisor);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, BYTES, (void *)((size_t)to * count * BYTES));
  glVertexAttribDivisor(1, divisor);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->threadProg = ss_program(THREAD_VERTEX, THREAD_FRAGMENT);
  s->beadProg = ss_program(BEAD_VERTEX, BEAD_FRAGMENT);
  s->developProg = ss_program(SS_FULLSCREEN_VERTEX, DEVELOP);
  s->blurProg = ss_program(SS_FULLSCREEN_VERTEX, BLUR);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(t_lut, threadProg, "uLut"); U(t_walkers, threadProg, "uWalkers"); U(t_keep, threadProg, "uKeep");
  U(t_head, threadProg, "uHead"); U(t_ring, threadProg, "uRing"); U(t_grow, threadProg, "uGrow");
  U(t_scale, threadProg, "uScale"); U(t_pixels, threadProg, "uPixels"); U(t_width, threadProg, "uWidth");
  U(t_relief, threadProg, "uRelief"); U(t_tint, threadProg, "uTint"); U(t_alpha, threadProg, "uAlpha");
  U(t_dark, threadProg, "uDark"); U(t_rowbase, threadProg, "uRowBase");
  U(b_lut, beadProg, "uLut"); U(b_grow, beadProg, "uGrow"); U(b_scale, beadProg, "uScale");
  U(b_point, beadProg, "uPoint"); U(b_relief, beadProg, "uRelief"); U(b_alpha, beadProg, "uAlpha");
  U(b_dark, beadProg, "uDark");
  U(x_source, blurProg, "uSource"); U(x_lod, blurProg, "uLod"); U(x_step, blurProg, "uStep");
  U(v_threads, developProg, "uThreads"); U(v_glow, developProg, "uGlow"); U(v_haze, developProg, "uHaze");
  U(v_bg, developProg, "uBackground"); U(v_dark, developProg, "uDark"); U(v_bloom, developProg, "uBloom");
  U(v_frame, developProg, "uFrame");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);

  /* reset */
  int count = (int)P_num(p, "walkers");
  if (count < 1) count = 1;
  SwarmOptions o = options_of(p);
  swarm_init(&s->swarm, ctx->seed, &o, count);
  double halfW, halfH;
  extent(ctx, &halfW, &halfH);
  s->swarm.halfW = halfW;
  s->swarm.halfH = halfH;
  for (int i = 0; i < WARM; i++) swarm_advance(&s->swarm);
  s->owed = 0;
  s->uploaded = -1;

  glGenBuffers(1, &s->ringBuffer);
  glBindBuffer(GL_ARRAY_BUFFER, s->ringBuffer);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)RING * count * BYTES, NULL, GL_DYNAMIC_DRAW);
  glGenVertexArrays(1, &s->bodyVao);
  glGenVertexArrays(1, &s->seamVao);
  glGenVertexArrays(1, &s->beadVao);
  wire(s->bodyVao, s->ringBuffer, count, 0, 1, 1);
  wire(s->seamVao, s->ringBuffer, count, RING - 1, 0, 1);
  wire(s->beadVao, s->ringBuffer, count, 0, 1, 0);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->owed += (long)floor(P_num(&s->ctx->params, "tempo") * 1024 + 0.5);
  long steps = s->owed >> 10;
  s->owed -= steps << 10;
  for (long i = 0; i < steps; i++) swarm_advance(&s->swarm);
}

static double measure(const State *s, int r) {
  const float *ring = s->swarm.ring;
  int count = s->swarm.count;
  size_t to = (size_t)r * count * POINT;
  size_t from = (size_t)((r + RING - 1) % RING) * count * POINT;
  double sum = 0;
  for (int i = 0; i < count; i++, to += POINT, from += POINT) {
    if (ring[from + 3] < 0 || (double)ring[to + 3] != (double)ring[from + 3] + 1) continue;
    double dx = (double)ring[to] - ring[from];
    double dy = (double)ring[to + 1] - ring[from + 1];
    sum += sqrt(dx * dx + dy * dy);
  }
  return sum;
}

static void upload(State *s) {
  Swarm *sw = &s->swarm;
  long behind = s->uploaded < 0 ? RING : sw->step - s->uploaded;
  if (behind <= 0) return;
  glBindBuffer(GL_ARRAY_BUFFER, s->ringBuffer);
  size_t row = (size_t)sw->count * POINT;
  int full = behind >= RING / 2;
  if (full) glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(row * RING * 4), sw->ring);
  for (long k = (full ? RING : behind) - 1; k >= 0; k--) {
    int r = (int)((sw->head - k + RING) % RING);
    if (!full) glBufferSubData(GL_ARRAY_BUFFER, (GLintptr)(r * row * 4), (GLsizeiptr)(row * 4), sw->ring + r * row);
    s->laid[r] = measure(s, r);
  }
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  s->uploaded = sw->step;
}

static double exposure(const State *s) {
  double total = 0;
  for (int r = 0; r < RING; r++) total += s->laid[r];
  total -= s->laid[(s->swarm.head + 1) % RING];
  double each = total / s->swarm.count;
  if (each > 2) return sqrt(sqrt(8 / (each * each * each)));
  if (each < 0.5) return fmin(2, sqrt(0.5 / fmax(each, 1e-6)));
  return 1;
}

static void release_target(State *s) {
  if (s->target) glDeleteTextures(1, &s->target);
  if (s->targetFbo) glDeleteFramebuffers(1, &s->targetFbo);
  for (int i = 0; i < 4; i++) {
    if (s->soft[i].texture) glDeleteTextures(1, &s->soft[i].texture);
    if (s->soft[i].fbo) glDeleteFramebuffers(1, &s->soft[i].fbo);
  }
  memset(s->soft, 0, sizeof s->soft);
  s->target = s->targetFbo = 0;
}

static void ensure_target(State *s) {
  int pw = s->ctx->w, ph = s->ctx->h;
  if (s->target && s->targetWidth == pw && s->targetHeight == ph) return;
  release_target(s);
  s->targetWidth = pw;
  s->targetHeight = ph;
  s->target = ss_texture(pw, ph, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->targetFbo = ss_fbo(s->target);
  static const int DIVIDE[4] = {4, 4, 16, 16};
  for (int i = 0; i < 4; i++) {
    int w = (pw + DIVIDE[i] - 1) / DIVIDE[i], h = (ph + DIVIDE[i] - 1) / DIVIDE[i];
    if (w < 2) w = 2;
    if (h < 2) h = 2;
    s->soft[i].width = w;
    s->soft[i].height = h;
    s->soft[i].texture = ss_texture(w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
    glBindTexture(GL_TEXTURE_2D, 0);
    s->soft[i].fbo = ss_fbo(s->soft[i].texture);
  }
}

static void blur_pass(State *s, GLuint source, int to, float lod, float dx, float dy) {
  Layer *layer = &s->soft[to];
  glBindFramebuffer(GL_FRAMEBUFFER, layer->fbo);
  glViewport(0, 0, layer->width, layer->height);
  glBindTexture(GL_TEXTURE_2D, source);
  glUniform1f(s->x_lod, lod);
  glUniform2f(s->x_step, dx / layer->width, dy / layer->height);
  ss_fullscreen();
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  Swarm *sw = &s->swarm;
  upload(s);
  ensure_target(s);
  int pw = c->w, ph = c->h;
  double dpr = c->dpr;
  double halfW, halfH;
  extent(c, &halfW, &halfH);
  double tempo = P_num(p, "tempo");
  float grow = (float)fmin(1, (s->owed + f->alpha * tempo * 1024) / 1024);
  int count = sw->count;
  int keep = c->quality == Q_LOW ? (int)ceil(count * 0.6) : count;
  double density = ((2800.0 / keep) * sqrt((double)pw * ph / (1920.0 * 1080.0)) * exposure(s)) / dpr;
  double weight = P_num(p, "weight");
  double width = 0.5 * weight * dpr;
  double relief = RELIEF * (1 + 0.1 * P_num(p, "detail"));
  float scaleX = (float)(1 / halfW), scaleY = (float)(1 / halfH);
  float dark = s->dark ? 1.0f : 0.0f;

  glBindFramebuffer(GL_FRAMEBUFFER, s->targetFbo);
  glViewport(0, 0, pw, ph);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);

  glUseProgram(s->threadProg);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->t_lut, 0);
  glUniform1i(s->t_walkers, count);
  glUniform1i(s->t_keep, keep);
  glUniform1i(s->t_head, sw->head);
  glUniform1i(s->t_ring, RING);
  glUniform1f(s->t_grow, grow);
  glUniform2f(s->t_scale, scaleX, scaleY);
  glUniform2f(s->t_pixels, pw / 2.0f, ph / 2.0f);
  glUniform1f(s->t_width, (float)width);
  glUniform2f(s->t_relief, (float)-relief, (float)(1 / (2 * relief)));
  glUniform1i(s->t_tint, P_is(p, "tint", "age") ? 1 : 0);
  glUniform1f(s->t_alpha, (float)(0.16 * density * (s->dark ? 1 : 0.8)));
  glUniform1f(s->t_dark, dark);
  glBindVertexArray(s->bodyVao);
  glUniform1i(s->t_rowbase, 0);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count * (RING - 1));
  glBindVertexArray(s->seamVao);
  glUniform1i(s->t_rowbase, RING - 1);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, count);

  double beads = P_num(p, "beads");
  if (beads > 0) {
    int prev = (sw->head + RING - 1) % RING;
    glUseProgram(s->beadProg);
    glBindVertexArray(s->beadVao);
    glBindBuffer(GL_ARRAY_BUFFER, s->ringBuffer);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, BYTES, (void *)((size_t)prev * count * BYTES));
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, BYTES, (void *)((size_t)sw->head * count * BYTES));
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glUniform1i(s->b_lut, 0);
    glUniform1f(s->b_grow, grow);
    glUniform2f(s->b_scale, scaleX, scaleY);
    glUniform1f(s->b_point, (float)((1.6 + 1.0 * weight) * dpr));
    glUniform2f(s->b_relief, (float)-relief, (float)(1 / (2 * relief)));
    glUniform1f(s->b_alpha, (float)(beads * (s->dark ? 0.9 : 0.5)));
    glUniform1f(s->b_dark, dark);
    glEnable(GL_PROGRAM_POINT_SIZE);
    glDrawArrays(GL_POINTS, 0, keep);
    glDisable(GL_PROGRAM_POINT_SIZE);
  }
  glDisable(GL_BLEND);

  glBindTexture(GL_TEXTURE_2D, s->target);
  glGenerateMipmap(GL_TEXTURE_2D);
  glUseProgram(s->blurProg);
  glUniform1i(s->x_source, 0);
  blur_pass(s, s->target, 0, 2, 1, 0);
  blur_pass(s, s->soft[0].texture, 1, 0, 0, 1);
  blur_pass(s, s->soft[1].texture, 2, 0, 1, 0);
  blur_pass(s, s->soft[2].texture, 3, 0, 0, 1);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, pw, ph);
  glUseProgram(s->developProg);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->soft[1].texture);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->soft[3].texture);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->target);
  glUniform1i(s->v_glow, 1);
  glUniform1i(s->v_haze, 2);
  glUniform1i(s->v_threads, 0);
  glUniform3fv(s->v_bg, 1, s->background);
  glUniform1f(s->v_dark, dark);
  glUniform1f(s->v_bloom, (float)P_num(p, "bloom"));
  glUniform1f(s->v_frame, (float)(f->frame % 61));
  ss_fullscreen();
  glBindVertexArray(0);
  for (int unit = 2; unit >= 0; unit--) {
    glActiveTexture(GL_TEXTURE0 + unit);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  double halfW, halfH;
  extent(ctx, &halfW, &halfH);
  s->swarm.halfW = halfW;
  s->swarm.halfH = halfH;
  /* ensure_target() rebuilds the render targets at the new size. */
}

static void destroy(void *vs) {
  State *s = vs;
  release_target(s);
  glDeleteProgram(s->threadProg);
  glDeleteProgram(s->beadProg);
  glDeleteProgram(s->developProg);
  glDeleteProgram(s->blurProg);
  glDeleteTextures(1, &s->lut);
  glDeleteBuffers(1, &s->ringBuffer);
  glDeleteVertexArrays(1, &s->bodyVao);
  glDeleteVertexArrays(1, &s->seamVao);
  glDeleteVertexArrays(1, &s->beadVao);
  swarm_free(&s->swarm);
}

const ArtDesc ART = {
    .id = "030",
    .slug = "the-way-down",
    .title = "The Way Down",
    .title_ko = "내려가는 길",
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
