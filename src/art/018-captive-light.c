/*
 * 018 Captive Light — port of gallery/src/artworks/018-captive-light.
 * Renderer: three.js in the gallery, rebuilt on ss3d.h. Charged particles in
 * a magnetic dipole (Boris scheme, double precision, on the CPU); trails are
 * instanced screen-space quads drawn additively with depth against the dark
 * body, an optically thin aurora layer is ray-marched over a hemispheric
 * map, then Compress → UnrealBloom → OutputPass (ACES, sRGB) → Finish.
 */
#include "../core/ss.h"
#include "../core/ss3d.h"

#include <stdlib.h>
#include <string.h>

#define TAU SS_TAU

/* aurora.ts */
#define MAP_SIZE 128
#define RISE 0.9
#define FADE 30.0
#define ARC_STAMPS 7
#define ARC_STEP (3 * M_PI / 180)
#define STAMP_SIGMA (2.4 * M_PI / 180)

/* lorentz.ts */
#define R_LOSS 1.0
#define R_ESCAPE 14.0
#define TRANSIT 4.5
#define MAX_ANGLE 0.2
#define MAX_SUBSTEPS 256
#define L_MIN 1.5
#define EPSILON_SPREAD 0.3
#define PITCH_MAX 86.0
#define LIFE_SPREAD 0.5
#define R_LAUNCH 1.08
#define STRIDE 6

/* artwork.ts */
#define PREROLL_SECONDS 20.0
#define PREROLL_STEP 0.05
#define POINT 5
#define FOV 30.0
#define TILT 0.34
#define SKY_TOP 1.09
#define HULL_LATITUDES 7
#define HULL_LONGITUDES 24
#define HULL_REACH 0.9
#define FILL 0.94
#define BLOOM_STRENGTH 0.5
#define BLOOM_RADIUS 0.6
#define AURORA_EVERY 3
static const double QUALITY_DRAWN[3] = {0.6, 1, 1};

static const char *TRAIL_VERTEX =
    "in vec2 corner;\n"
    "in vec3 posA;\n"
    "in vec2 auxA;\n"
    "in vec3 posB;\n"
    "in vec2 auxB;\n"
    "\n"
    "uniform int uN;\n"
    "uniform int uM;\n"
    "uniform int uHead;\n"
    "uniform int uFilled;\n"
    "uniform int uDrawN;\n"
    "uniform int uColorMode;\n"
    "uniform vec2 uHalfRes;\n"
    "uniform float uWidth;\n"
    "uniform float uRefDepth;\n"
    "uniform float uIntensity;\n"
    "uniform float uFieldLo;\n"
    "uniform float uFieldSpan;\n"
    "uniform sampler2D uLut;\n"
    "\n"
    "out vec3 vColor;\n"
    "out vec2 vEdge;   // x: signed distance across (px), y: half width (px)\n"
    "\n"
    "void main() {\n"
    "  int slot = gl_InstanceID / uN;\n"
    "  int tracer = gl_InstanceID - slot * uN;\n"
    "  int age = (uHead - slot - 1 + 2 * uM) % uM;\n"
    "  vColor = vec3(0.0);\n"
    "  vEdge = vec2(0.0, 1.0);\n"
    "  gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "  // Discarded: the segment that would join the newest point to the oldest,\n"
    "  // segments not written yet, and the jump from a particle's end to the\n"
    "  // birth of the one that replaced it.\n"
    "  if (slot == uHead || age >= uFilled - 1 || tracer >= uDrawN || auxB.x < 0.0) return;\n"
    "\n"
    "  vec4 a = projectionMatrix * modelViewMatrix * vec4(posA, 1.0);\n"
    "  vec4 b = projectionMatrix * modelViewMatrix * vec4(posB, 1.0);\n"
    "  if (a.w < 0.05 || b.w < 0.05) return;\n"
    "\n"
    "  float life = 1.0 - float(age) / float(uM - 1);\n"
    "  float pitch = auxA.x < 0.0 ? -auxA.x - 1.0 : auxA.x;\n"
    "  float charge = step(1.5, auxA.y);\n"
    "  float shell = auxA.y - 2.0 * charge;\n"
    "\n"
    "  float t;\n"
    "  if (uColorMode == 0) {\n"
    "    float r2 = dot(posA, posA);\n"
    "    float field = sqrt(1.0 + 3.0 * posA.z * posA.z / r2) / (r2 * sqrt(r2));\n"
    "    t = clamp((log(field) - uFieldLo) / uFieldSpan, 0.0, 1.0);\n"
    "  } else if (uColorMode == 1) {\n"
    "    t = pitch;\n"
    "  } else if (uColorMode == 2) {\n"
    "    t = mix(0.2, 0.74, charge) + 0.2 * (pitch - 0.5);\n"
    "  } else {\n"
    "    t = shell;\n"
    "  }\n"
    "  vec3 tint = texture(uLut, vec2(mix(0.05, 0.97, t), 0.5)).rgb;\n"
    "\n"
    "  vec4 p = mix(a, b, corner.x);\n"
    "  float depth = p.w / uRefDepth;\n"
    "  float w = uWidth * clamp(1.0 / depth, 0.6, 2.2);\n"
    "  float envelope = pow(life, 1.6) + 1.4 * smoothstep(0.97, 1.0, life);\n"
    "  float haze = mix(1.35, 0.45, smoothstep(0.7, 1.3, depth));\n"
    "  vColor = tint * (uIntensity * envelope * haze);\n"
    "\n"
    "  vec2 sa = a.xy / a.w * uHalfRes;\n"
    "  vec2 sb = b.xy / b.w * uHalfRes;\n"
    "  vec2 dir = sb - sa;\n"
    "  float len = length(dir);\n"
    "  dir = len > 1e-4 ? dir / len : vec2(1.0, 0.0);\n"
    "  vec2 normal = vec2(-dir.y, dir.x);\n"
    "  float halfW = 0.5 * w;\n"
    "  float reach = halfW + 1.0;\n"
    "  p.xy += normal * corner.y * reach / uHalfRes * p.w;\n"
    "  vEdge = vec2(corner.y * reach, halfW);\n"
    "  gl_Position = p;\n"
    "}\n";

static const char *TRAIL_FRAGMENT =
    "precision highp float;\n"
    "in vec3 vColor;\n"
    "in vec2 vEdge;\n"
    "out vec4 outColor;\n"
    "\n"
    "void main() {\n"
    "  // Lines thinner than a pixel keep their energy instead of aliasing.\n"
    "  float coverage = min(1.0, vEdge.y * 2.0);\n"
    "  float e = max(vEdge.y, 0.5);\n"
    "  float mask = coverage * (1.0 - smoothstep(e - 0.5, e + 0.5, abs(vEdge.x)));\n"
    "  outColor = vec4(vColor * mask, 1.0);\n"
    "}\n";

static const char *HEAD_VERTEX =
    "uniform float uSize;\n"
    "uniform float uRefDepth;\n"
    "uniform float uIntensity;\n"
    "uniform vec3 uTint;\n"
    "out vec3 vColor;\n"
    "\n"
    "void main() {\n"
    "  vec4 p = projectionMatrix * modelViewMatrix * vec4(position, 1.0);\n"
    "  float depth = max(0.05, p.w / uRefDepth);\n"
    "  vColor = uTint * uIntensity * mix(1.35, 0.45, smoothstep(0.7, 1.3, depth));\n"
    "  gl_PointSize = uSize * clamp(1.0 / depth, 0.6, 2.2);\n"
    "  gl_Position = p;\n"
    "}\n";

static const char *HEAD_FRAGMENT =
    "precision highp float;\n"
    "in vec3 vColor;\n"
    "out vec4 outColor;\n"
    "void main() {\n"
    "  float r = length(gl_PointCoord * 2.0 - 1.0);\n"
    "  float mask = smoothstep(1.0, 0.0, r);\n"
    "  outColor = vec4(vColor * mask * mask, 1.0);\n"
    "}\n";

static const char *BODY_VERTEX =
    "out vec3 vWorld;\n"
    "void main() {\n"
    "  vec4 world = modelMatrix * vec4(position, 1.0);\n"
    "  vWorld = world.xyz;\n"
    "  gl_Position = projectionMatrix * viewMatrix * world;\n"
    "}\n";

#define AURORA_GLSL                                                              \
  "uniform sampler2D uMap;\n"                                                    \
  "float aurora(vec3 d) {\n"                                                     \
  "  float south = d.z < 0.0 ? 1.0 : 0.0;\n"                                     \
  "  vec2 u = d.xy / (1.0 + abs(d.z));\n"                                        \
  "  // Keep half a texel away from the seam between the two hemispheres.\n"     \
  "  float m = 0.5 - 0.5 / 128.0;\n"                                             \
  "  vec2 uv = vec2((clamp(u.x * 0.5, -m, m) + 0.5 + south) * 0.5, u.y * 0.5 + 0.5);\n" \
  "  float e = texture(uMap, uv).r;\n"                                           \
  "  return e * e;\n"                                                            \
  "}\n"

static const char *BODY_FRAGMENT =
    "precision highp float;\n"
    AURORA_GLSL
    "uniform vec3 uBody;\n"
    "uniform vec3 uRim;\n"
    "uniform vec3 uGround;\n"
    "uniform float uGain;\n"
    "in vec3 vWorld;\n"
    "out vec4 outColor;\n"
    "void main() {\n"
    "  vec3 n = normalize(vWorld);\n"
    "  vec3 v = normalize(cameraPosition - vWorld);\n"
    "  float mu = max(dot(n, v), 0.0);\n"
    "  float rim = pow(1.0 - mu, 5.0);\n"
    "  outColor = vec4(uBody + uRim * rim + uGround * (uGain * aurora(n)), 1.0);\n"
    "}\n";

static const char *SKY_FRAGMENT =
    "precision highp float;\n"
    AURORA_GLSL
    "uniform vec3 uLow;\n"
    "uniform vec3 uHigh;\n"
    "uniform float uGain;\n"
    "uniform float uTop;\n"
    "in vec3 vWorld;\n"
    "out vec4 outColor;\n"
    "\n"
    "float noise(vec2 p) {\n"
    "  return fract(52.9829189 * fract(dot(p, vec2(0.06711056, 0.00583715))));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  // The layer is optically thin: what is seen is the light gathered along\n"
    "  // the line of sight, from where it enters the layer to where it leaves\n"
    "  // it or meets the ground.\n"
    "  vec3 ro = vWorld;\n"
    "  vec3 rd = normalize(vWorld - cameraPosition);\n"
    "  float b = dot(ro, rd);\n"
    "  float disc = b * b - (dot(ro, ro) - 1.0);\n"
    "  float end = -2.0 * b;\n"
    "  if (disc > 0.0) end = min(end, -b - sqrt(disc));\n"
    "  const int STEPS = 14;\n"
    "  float dt = max(end, 0.0) / float(STEPS);\n"
    "  float jitter = noise(gl_FragCoord.xy);\n"
    "  vec3 sum = vec3(0.0);\n"
    "  for (int i = 0; i < STEPS; i++) {\n"
    "    vec3 p = ro + rd * ((float(i) + jitter) * dt);\n"
    "    float r = length(p);\n"
    "    float h = clamp((r - 1.0) / (uTop - 1.0), 0.0, 1.0);\n"
    "    float profile = smoothstep(0.0, 0.14, h) * (1.0 - h) * (1.0 - h);\n"
    "    sum += mix(uLow, uHigh, smoothstep(0.1, 0.8, h)) * (profile * aurora(p / r));\n"
    "  }\n"
    "  outColor = vec4(sum * (dt * uGain), 1.0);\n"
    "}\n";

static const char *COMPRESS_FRAGMENT =
    "uniform sampler2D tDiffuse;\n"
    "uniform float uKnee;\n"
    "varying vec2 vUv;\n"
    "void main() {\n"
    "  vec3 c = max(texture2D(tDiffuse, vUv).rgb, 0.0);\n"
    "  float peak = max(c.r, max(c.g, c.b));\n"
    "  gl_FragColor = vec4(c / (1.0 + peak / uKnee), 1.0);\n"
    "}\n";

static const char *FINISH_FRAGMENT =
    "uniform sampler2D tDiffuse;\n"
    "uniform float uVignette;\n"
    "uniform float uFrame;\n"
    "varying vec2 vUv;\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "void main() {\n"
    "  vec3 c = texture2D(tDiffuse, vUv).rgb;\n"
    "  vec2 d = vUv - 0.5;\n"
    "  c *= 1.0 - uVignette * smoothstep(0.25, 0.95, dot(d, d) * 2.0);\n"
    "  float n = hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5;\n"
    "  gl_FragColor = vec4(c + n / 255.0, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"particles", P_NUM, 240}, {"epsilon", P_NUM, 0.025}, {"shell", P_NUM, 3.4},
    {"spread", P_NUM, 0.6},    {"pitch", P_NUM, 28},      {"charge", P_NUM, 0.5},
    {"life", P_NUM, 90},       {"scatter", P_NUM, 2},     {"speed", P_NUM, 1},
    {"orbit", P_NUM, 1},       {"trail", P_NUM, 900},     {"color", P_STR, 0, "field"},
    {"palette", P_STR, 0, "aurora"}, {"aurora", P_NUM, 1},
};

static const RefDef REFS[] = {
    {195801, ""},
    {271828, "pitch=86 epsilon=0.05 color=charge palette=prism particles=160"},
    {314159, "pitch=15 epsilon=0.015 palette=glacier particles=320"},
    {141421, "epsilon=0.14 shell=4.4 palette=ember color=pitch particles=160 trail=1200"},
    {161803, "palette=rose shell=3"},
    {299792, "palette=gilt epsilon=0.04 pitch=40"},
};
/* {az, el, dist, frame}: a reference with a curated view gets it at its frame
 * (the orbit is wound back to frame 0); the others start from the default. */
static const double REF_VIEWS[][4] = {
    {0.6, 0.3, 1, 0}, {0.6, 0.3, 1, 0},     {0.6, 0.3, 1, 0},
    {0.6, 0.3, 1, 0}, {0.6, 1.15, 1, 2000}, {-0.4, 0.45, 0.42, 1000},
};
static const double DEFAULT_VIEW[4] = {0.6, 0.3, 1, 0};

/* ─────────────────────────────── aurora map ─────────────────────────────── */

typedef struct {
  float pending[MAP_SIZE * MAP_SIZE * 2];
  float glow[MAP_SIZE * MAP_SIZE * 2];
  int lit;
} AuroraMap;

static void aurora_clear(AuroraMap *a) {
  memset(a->pending, 0, sizeof a->pending);
  memset(a->glow, 0, sizeof a->glow);
  a->lit = 0;
}

static void aurora_deposit(AuroraMap *a, double x, double y, double z, double energy) {
  double r = sqrt(x * x + y * y + z * z);
  if (!(r > 0) || !(energy > 0)) return;
  double dx = x / r, dy = y / r, dz = z / r;
  const int size = MAP_SIZE;
  int south = dz < 0 ? size : 0;
  double scale = (0.5 * size) / (1 + fabs(dz));
  double sigma = fmax(0.6, STAMP_SIGMA * scale);
  double reach = ceil(3 * sigma);
  double inv = 1 / (2 * sigma * sigma);
  int width = size * 2;
  double norm = 0;
  for (int k = -ARC_STAMPS; k <= ARC_STAMPS; k++) norm += exp(-(double)(k * k) / (0.5 * ARC_STAMPS * ARC_STAMPS));
  for (int k = -ARC_STAMPS; k <= ARC_STAMPS; k++) {
    double weight = (energy * exp(-(double)(k * k) / (0.5 * ARC_STAMPS * ARC_STAMPS))) / norm;
    double c = cos(k * ARC_STEP), s = sin(k * ARC_STEP);
    double px = 0.5 * size + ((dx * c - dy * s) * scale);
    double py = 0.5 * size + ((dx * s + dy * c) * scale);
    int x0 = (int)fmax(0, floor(px - reach)), x1 = (int)fmin(size - 1, ceil(px + reach));
    int y0 = (int)fmax(0, floor(py - reach)), y1 = (int)fmin(size - 1, ceil(py + reach));
    for (int j = y0; j <= y1; j++) {
      double ey = j + 0.5 - py;
      for (int i = x0; i <= x1; i++) {
        double ex = i + 0.5 - px;
        float *cell = &a->pending[j * width + south + i];
        *cell = (float)(*cell + weight * exp(-(ex * ex + ey * ey) * inv));
      }
    }
  }
  a->lit = 1;
}

static void aurora_step(AuroraMap *a, double dt) {
  if (!a->lit || !(dt > 0)) return;
  double pass = 1 - exp(-dt / RISE), keep = exp(-dt / FADE), peak = 0;
  for (int i = 0; i < MAP_SIZE * MAP_SIZE * 2; i++) {
    double moved = a->pending[i] * pass;
    a->pending[i] = (float)(a->pending[i] - moved);
    double g = a->glow[i] * keep + moved;
    a->glow[i] = (float)g;
    if (g > peak) peak = g;
    if (a->pending[i] > peak) peak = a->pending[i];
  }
  if (peak < 1e-6) aurora_clear(a);
}

static void aurora_encode(const AuroraMap *a, uint8_t *out) {
  for (int i = 0; i < MAP_SIZE * MAP_SIZE * 2; i++) {
    double g = a->glow[i];
    out[i] = g >= 1 ? 255 : (uint8_t)floor(255 * sqrt(g) + 0.5);
  }
}

/* ───────────────────────────────── lorentz ──────────────────────────────── */

static void dipole(double x, double y, double z, double *out) {
  double r2 = x * x + y * y + z * z;
  double k = 1 / (r2 * r2 * sqrt(r2));
  out[0] = -3 * z * x * k;
  out[1] = -3 * z * y * k;
  out[2] = (r2 - 3 * z * z) * k;
}

static double field_strength(double x, double y, double z) {
  double r2 = x * x + y * y + z * z;
  return sqrt(1 + (3 * z * z) / r2) / (r2 * sqrt(r2));
}

static double field_ratio(double latitude) {
  double s = sin(latitude), c = cos(latitude);
  return sqrt(1 + 3 * s * s) / (c * c * c * c * c * c);
}

static double mirror_latitude(double alpha_eq) {
  double target = 1 / (sin(alpha_eq) * sin(alpha_eq));
  if (!(target < INFINITY)) return M_PI / 2;
  double lo = 0, hi = M_PI / 2 - 1e-9;
  for (int i = 0; i < 60; i++) {
    double mid = 0.5 * (lo + hi);
    if (field_ratio(mid) < target) lo = mid;
    else hi = mid;
  }
  return 0.5 * (lo + hi);
}

static double hypot3(double a, double b, double c) { return sqrt(a * a + b * b + c * c); }

static void boris(double *s, double kappa, double h) {
  double half = 0.5 * h, B[3];
  double vx = s[3], vy = s[4], vz = s[5];
  double x = s[0] + vx * half, y = s[1] + vy * half, z = s[2] + vz * half;
  dipole(x, y, z, B);
  double b = hypot3(B[0], B[1], B[2]);
  if (b > 0) {
    double bx = B[0] / b, by = B[1] / b, bz = B[2] / b;
    double angle = -kappa * b * h;
    double c = cos(angle), sn = sin(angle);
    double along = (bx * vx + by * vy + bz * vz) * (1 - c);
    double cx = by * vz - bz * vy, cy = bz * vx - bx * vz, cz = bx * vy - by * vx;
    vx = vx * c + cx * sn + bx * along;
    vy = vy * c + cy * sn + by * along;
    vz = vz * c + cz * sn + bz * along;
  }
  s[0] = x + vx * half;
  s[1] = y + vy * half;
  s[2] = z + vz * half;
  s[3] = vx;
  s[4] = vy;
  s[5] = vz;
}

static int substeps(double kappa, double b, double dt) {
  double n = ceil((fabs(kappa) * b * dt) / MAX_ANGLE);
  return n < 1 ? 1 : n > MAX_SUBSTEPS ? MAX_SUBSTEPS : (int)n;
}

static double pitch_squared(const double *s) {
  double B[3];
  dipole(s[0], s[1], s[2], B);
  double vx = s[3], vy = s[4], vz = s[5];
  double v2 = vx * vx + vy * vy + vz * vz;
  double b2 = B[0] * B[0] + B[1] * B[1] + B[2] * B[2];
  double dot = vx * B[0] + vy * B[1] + vz * B[2];
  double value = 1 - (dot * dot) / (v2 * b2);
  return value > 0 ? value : 0;
}

static void deflect(double *s, double angle, double azimuth) {
  double vx = s[3], vy = s[4], vz = s[5];
  double v = hypot3(vx, vy, vz);
  if (!(v > 0)) return;
  double ux = vx / v, uy = vy / v, uz = vz / v;
  double ax = 0, ay = 0, az = 0;
  if (fabs(ux) < 0.6) ax = 1;
  else ay = 1;
  double px = uy * az - uz * ay, py = uz * ax - ux * az, pz = ux * ay - uy * ax;
  double pn = hypot3(px, py, pz);
  px /= pn;
  py /= pn;
  pz /= pn;
  double qx = uy * pz - uz * py, qy = uz * px - ux * pz, qz = ux * py - uy * px;
  double ca = cos(azimuth), sa = sin(azimuth);
  double nx = px * ca + qx * sa, ny = py * ca + qy * sa, nz = pz * ca + qz * sa;
  double c = cos(angle) * v, sn = sin(angle) * v;
  s[3] = ux * c + nx * sn;
  s[4] = uy * c + ny * sn;
  s[5] = uz * c + nz * sn;
}

static double uniform01(uint32_t seed, uint32_t a, uint32_t b) {
  return ss_hash32(ss_hash32(ss_hash32(seed ^ 0x51ed270bu) + a) + b) / 4294967296.0;
}

typedef struct {
  double count, epsilon, shell, spread, pitch, life, positive;
} BeltSettings;

typedef struct {
  uint32_t seed;
  BeltSettings set;
  int n;
  double *state, *kappa, *speed, *shell, *life;
  uint32_t *generation;
  uint8_t *born;
  uint32_t tick;
} Belt;

static void belt_shell_range(const Belt *b, double *lo, double *hi) {
  *lo = fmax(L_MIN, b->set.shell - 1.5 * b->set.spread);
  *hi = fmax(L_MIN, b->set.shell + 1.5 * b->set.spread);
}

static void belt_launch(Belt *bt, int i) {
  const BeltSettings *st = &bt->set;
  Rng rng;
  rng_init(&rng, ss_hash32(ss_hash32(bt->seed + (uint32_t)(i + 1) * 0x9e3779b9u) + bt->generation[i]));
  double bell = rng_next(&rng) + rng_next(&rng) + rng_next(&rng) - 1.5;
  double L = fmax(L_MIN, st->shell + st->spread * bell);
  double epsilon = st->epsilon * (1 + EPSILON_SPREAD * (2 * rng_next(&rng) - 1));
  double sign = rng_next(&rng) < st->positive ? 1 : -1;
  double alpha = (fmin(PITCH_MAX, st->pitch) * (0.02 + 0.98 * rng_next(&rng)) * TAU) / 360;
  double life = st->life * (1 + LIFE_SPREAD * (2 * rng_next(&rng) - 1));
  double ceiling = acos(sqrt(fmin(1, R_LAUNCH / L)));
  double latitude = fmin(mirror_latitude(alpha) * 0.98, ceiling) * (2 * rng_next(&rng) - 1);
  double longitude = TAU * rng_next(&rng);
  double phase = TAU * rng_next(&rng);
  double direction = rng_next(&rng) < 0.5 ? 1 : -1;

  double speed = L / TRANSIT;
  double kappa = (sign * speed * L * L) / epsilon;

  double gc[3], B[3], e1[3];
  double cl = cos(latitude);
  double r = L * cl * cl;
  gc[0] = r * cl * cos(longitude);
  gc[1] = r * cl * sin(longitude);
  gc[2] = r * sin(latitude);
  dipole(gc[0], gc[1], gc[2], B);
  double b = hypot3(B[0], B[1], B[2]);
  double bx = B[0] / b, by = B[1] / b, bz = B[2] / b;
  double sa = sin(alpha);
  double sin2 = fmin(1, sa * sa * field_ratio(latitude));
  double v_perp = speed * sqrt(sin2);
  double v_par = direction * speed * sqrt(1 - sin2);
  e1[0] = -sin(longitude);
  e1[1] = cos(longitude);
  e1[2] = 0;
  double fx = by * e1[2] - bz * e1[1], fy = bz * e1[0] - bx * e1[2], fz = bx * e1[1] - by * e1[0];
  double cp = cos(phase), sp = sin(phase);
  double vx = v_par * bx + v_perp * (e1[0] * cp + fx * sp);
  double vy = v_par * by + v_perp * (e1[1] * cp + fy * sp);
  double vz = v_par * bz + v_perp * (e1[2] * cp + fz * sp);
  double k = 1 / (kappa * b);
  double *s = bt->state + i * STRIDE;
  s[0] = gc[0] - (vy * bz - vz * by) * k;
  s[1] = gc[1] - (vz * bx - vx * bz) * k;
  s[2] = gc[2] - (vx * by - vy * bx) * k;
  s[3] = vx;
  s[4] = vy;
  s[5] = vz;
  bt->kappa[i] = kappa;
  bt->speed[i] = speed;
  bt->shell[i] = L;
  bt->life[i] = life;
}

static void belt_free(Belt *b) {
  free(b->state); free(b->kappa); free(b->speed); free(b->shell); free(b->life);
  free(b->generation); free(b->born);
  memset(b, 0, sizeof *b);
}

static void belt_init(Belt *b, uint32_t seed, const BeltSettings *set) {
  belt_free(b);
  b->seed = seed;
  b->set = *set;
  int n = (int)fmax(1, floor(set->count + 0.5));
  b->n = n;
  b->state = calloc((size_t)n * STRIDE, sizeof(double));
  b->kappa = calloc(n, sizeof(double));
  b->speed = calloc(n, sizeof(double));
  b->shell = calloc(n, sizeof(double));
  b->life = calloc(n, sizeof(double));
  b->generation = calloc(n, sizeof(uint32_t));
  b->born = calloc(n, 1);
  b->tick = 0;
  for (int i = 0; i < n; i++) {
    belt_launch(b, i);
    if (isfinite(b->life[i])) b->life[i] *= uniform01(seed, (uint32_t)i, 0x7fffffffu);
  }
}

/* Belt.step with the onLoss callback depositing precipitation into the aurora. */
static void belt_step(Belt *bt, double dt, double scatter, AuroraMap *aurora) {
  uint32_t tick = bt->tick;
  double kick = scatter > 0 && dt > 0 ? scatter * sqrt(dt) : 0;
  for (int i = 0; i < bt->n; i++) {
    double *s = bt->state + i * STRIDE;
    bt->born[i] = 0;
    if (kick > 0) {
      double u = 1 - uniform01(bt->seed, (uint32_t)i, 3 * tick);
      double w = uniform01(bt->seed, (uint32_t)i, 3 * tick + 1);
      double angle = kick * sqrt(-2 * log(u)) * cos(TAU * w);
      deflect(s, angle, TAU * uniform01(bt->seed, (uint32_t)i, 3 * tick + 2));
    }
    int count = substeps(bt->kappa[i], field_strength(s[0], s[1], s[2]), dt);
    double h = dt / count;
    int loss = 0; /* 1 precipitated, 2 escaped, 3 withdrawn */
    bt->life[i] -= dt;
    if (bt->life[i] <= 0) loss = 3;
    for (int k = 0; k < count && !loss; k++) {
      boris(s, bt->kappa[i], h);
      double r2 = s[0] * s[0] + s[1] * s[1] + s[2] * s[2];
      if (r2 < R_LOSS * R_LOSS) loss = 1;
      else if (!(r2 < R_ESCAPE * R_ESCAPE)) loss = 2;
    }
    if (loss) {
      if (loss == 1) aurora_deposit(aurora, s[0], s[1], s[2], 1);
      bt->generation[i]++;
      belt_launch(bt, i);
      bt->born[i] = 1;
      continue;
    }
    double v = hypot3(s[3], s[4], s[5]);
    double f = bt->speed[i] / v;
    s[3] *= f;
    s[4] *= f;
    s[5] *= f;
  }
  bt->tick = (tick + 1) % 0x40000000u;
}

/* ──────────────────────────────── artwork ───────────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  Quality quality;
  int w, h;

  Belt belt;
  AuroraMap aurora;
  uint8_t map_bytes[MAP_SIZE * MAP_SIZE * 2];
  int map_dirty;
  int n, m;
  float *trail, *heads;
  int head, filled;
  double model_time, aurora_debt;
  int aurora_count;
  double extent, pad;
  double az, el, dist;

  /* look */
  int drawn, color_mode, bloom_on;
  double intensity;
  float bg[3], head_tint[3], body[3], rim[3], ground[3], low[3], high[3];
  double body_gain, sky_gain;

  /* GL */
  GLuint lut, map_tex;
  GLuint trail_prog, head_prog, body_prog, sky_prog, compress_prog, finish_prog;
  GLuint corner_vbo, corner_ibo, trail_vao, trail_vbo, head_vao, head_vbo;
  S3Mesh sphere;
  S3Target scene, ping, pong;
  S3Bloom bloom;
  S3Output output;
} State;

static double scatter_rate(const State *s) { return (P_num(&s->ctx->params, "scatter") * TAU) / 360; }
static double model_step(const State *s) { return s->ctx->timestep * P_num(&s->ctx->params, "speed"); }

static void advance(State *s, double dt, double scatter) {
  belt_step(&s->belt, dt, scatter, &s->aurora);
  s->aurora_debt += dt;
  if (++s->aurora_count >= AURORA_EVERY) {
    aurora_step(&s->aurora, s->aurora_debt);
    s->aurora_debt = 0;
    s->aurora_count = 0;
  }
}

static void write_slot(State *s, int upload) {
  int n = s->n, m = s->m, stride = n * POINT, base = s->head * stride;
  const Belt *b = &s->belt;
  double lo, hi;
  belt_shell_range(b, &lo, &hi);
  double span = hi > lo ? hi - lo : 1;
  for (int i = 0; i < n; i++) {
    const double *st = b->state + i * STRIDE;
    float *t = s->trail + base + i * POINT;
    t[0] = (float)st[0];
    t[1] = (float)st[1];
    t[2] = (float)st[2];
    double pitch = pitch_squared(st);
    t[3] = (float)(b->born[i] ? -1 - pitch : pitch);
    double shell = fmin(0.999, fmax(0, (b->shell[i] - lo) / span));
    t[4] = (float)(shell + (b->kappa[i] > 0 ? 2 : 0));
  }
  if (s->head == 0) memcpy(s->trail + m * stride, s->trail, stride * sizeof(float));
  for (int i = 0; i < n; i++) memcpy(s->heads + i * 3, s->trail + base + i * POINT, 3 * sizeof(float));
  glBindBuffer(GL_ARRAY_BUFFER, s->head_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)n * 3 * sizeof(float), s->heads);
  if (!upload) return;
  glBindBuffer(GL_ARRAY_BUFFER, s->trail_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, (GLsizeiptr)base * sizeof(float), stride * sizeof(float), s->trail + base);
  if (s->head == 0)
    glBufferSubData(GL_ARRAY_BUFFER, (GLsizeiptr)m * stride * sizeof(float), stride * sizeof(float),
                    s->trail + m * stride);
}

static void release_geometry(State *s) {
  if (s->trail_vbo) glDeleteBuffers(1, &s->trail_vbo);
  if (s->head_vbo) glDeleteBuffers(1, &s->head_vbo);
  if (s->trail_vao) glDeleteVertexArrays(1, &s->trail_vao);
  if (s->head_vao) glDeleteVertexArrays(1, &s->head_vao);
  s->trail_vbo = s->head_vbo = s->trail_vao = s->head_vao = 0;
  free(s->trail);
  free(s->heads);
  s->trail = s->heads = NULL;
}

static void allocate(State *s, int n, int m) {
  release_geometry(s);
  s->n = n;
  s->m = m;
  s->trail = calloc((size_t)(m + 1) * n * POINT, sizeof(float));
  s->heads = calloc((size_t)n * 3, sizeof(float));

  GLuint p = s->trail_prog;
  glGenVertexArrays(1, &s->trail_vao);
  glBindVertexArray(s->trail_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->corner_vbo);
  GLint lc = glGetAttribLocation(p, "corner");
  glEnableVertexAttribArray(lc);
  glVertexAttribPointer(lc, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->corner_ibo);
  glGenBuffers(1, &s->trail_vbo);
  glBindBuffer(GL_ARRAY_BUFFER, s->trail_vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(m + 1) * n * POINT * sizeof(float), NULL, GL_DYNAMIC_DRAW);
  static const char *NAMES[4] = {"posA", "auxA", "posB", "auxB"};
  static const int SIZES[4] = {3, 2, 3, 2};
  size_t offsets[4] = {0, 3, (size_t)n * POINT, (size_t)n * POINT + 3};
  for (int k = 0; k < 4; k++) {
    GLint loc = glGetAttribLocation(p, NAMES[k]);
    if (loc < 0) continue;
    glEnableVertexAttribArray(loc);
    glVertexAttribPointer(loc, SIZES[k], GL_FLOAT, GL_FALSE, POINT * sizeof(float),
                          (void *)(offsets[k] * sizeof(float)));
    glVertexAttribDivisor(loc, 1);
  }

  glGenVertexArrays(1, &s->head_vao);
  glBindVertexArray(s->head_vao);
  glGenBuffers(1, &s->head_vbo);
  glBindBuffer(GL_ARRAY_BUFFER, s->head_vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)n * 3 * sizeof(float), NULL, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void *)0);
  glBindVertexArray(0);
}

static void apply_look(State *s) {
  const Params *p = &s->ctx->params;
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s3_hex_linear(pal->background, s->bg);
  s->bloom_on = s->quality != Q_LOW;
  int n = s->n > 1 ? s->n : 1;
  s->drawn = (int)fmax(1, floor(n * QUALITY_DRAWN[s->quality] + 0.5));
  static const char *MODES[] = {"field", "pitch", "charge", "shell"};
  s->color_mode = 0;
  for (int i = 0; i < 4; i++)
    if (P_is(p, "color", MODES[i])) s->color_mode = i;
  double length = s->drawn * fmax(8, s->m) * P_num(p, "speed");
  s->intensity = (s->bloom_on ? 0.26 : 0.32) * pow(216000 / length, 0.55);
  s3_ramp_linear(pal, 0.9, s->head_tint);
  double gain = P_num(p, "aurora");
  float bgs[3];
  ss_hex(pal->background, bgs);
  for (int i = 0; i < 3; i++) s->body[i] = (float)(ss_srgb_to_linear(bgs[i]) * 0.45);
  s3_ramp_linear(pal, 0.25, s->rim);
  for (int i = 0; i < 3; i++) s->rim[i] *= 0.05f;
  s3_ramp_linear(pal, 0.7, s->ground);
  s->body_gain = 0.5 * gain;
  s3_ramp_linear(pal, 0.82, s->low);
  s3_ramp_linear(pal, 0.28, s->high);
  s->sky_gain = 9 * gain;
}

static void reset(State *s) {
  const Params *p = &s->ctx->params;
  BeltSettings set = {P_num(p, "particles"), P_num(p, "epsilon"), P_num(p, "shell"), P_num(p, "spread"),
                      P_num(p, "pitch"),     P_num(p, "life"),    P_num(p, "charge")};
  belt_init(&s->belt, s->ctx->seed, &set);
  int m = (int)fmax(8, floor(P_num(p, "trail") + 0.5));
  if (s->belt.n != s->n || m != s->m) allocate(s, s->belt.n, m);
  aurora_clear(&s->aurora);
  s->aurora_debt = 0;
  s->aurora_count = 0;
  s->extent = set.shell + 0.8 * set.spread;
  s->pad = set.epsilon * s->extent;
  s->model_time = 0;

  double scatter = scatter_rate(s);
  int quiet = (int)floor(PREROLL_SECONDS / PREROLL_STEP + 0.5);
  for (int k = 0; k < quiet; k++) advance(s, PREROLL_STEP, scatter);
  s->head = 0;
  s->filled = 1;
  write_slot(s, 0);
  double dt = model_step(s);
  for (int k = 1; k < m; k++) {
    advance(s, dt, scatter);
    s->head = k;
    s->filled = k + 1;
    write_slot(s, 0);
  }
  glBindBuffer(GL_ARRAY_BUFFER, s->trail_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(m + 1) * s->n * POINT * sizeof(float), s->trail);
  s->map_dirty = 1;
  apply_look(s);
}

static void make_targets(State *s) {
  s3_target_init(&s->scene, s->w, s->h, 1, 0);
  s3_target_init(&s->ping, s->w, s->h, 0, 0);
  s3_target_init(&s->pong, s->w, s->h, 0, 0);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->quality = ctx->quality;
  s->w = ctx->w;
  s->h = ctx->h;
  const double *view = ctx->ref >= 0 && ctx->ref < SS_COUNT(REF_VIEWS) ? REF_VIEWS[ctx->ref] : DEFAULT_VIEW;
  s->az = s3_wrap_angle(s3_orbit_step(view[0], -P_num(&ctx->params, "orbit"), view[3] * ctx->timestep));
  s->el = view[1];
  s->dist = view[2];

  const Palette *pal = ss_palette(P_str(&ctx->params, "palette"));
  s->lut = s3_srgb_lut(pal->stops, pal->nstops);
  s->map_tex = ss_texture(MAP_SIZE * 2, MAP_SIZE, GL_R8, GL_RED, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->trail_prog = s3_program(TRAIL_VERTEX, TRAIL_FRAGMENT, 1);
  s->head_prog = s3_program(HEAD_VERTEX, HEAD_FRAGMENT, 1);
  s->body_prog = s3_program(BODY_VERTEX, BODY_FRAGMENT, 1);
  s->sky_prog = s3_program(BODY_VERTEX, SKY_FRAGMENT, 1);
  s->compress_prog = s3_pass_program(COMPRESS_FRAGMENT);
  s->finish_prog = s3_pass_program(FINISH_FRAGMENT);
  s3_sphere(&s->sphere, 1, 96, 64);

  static const float CORNERS[8] = {0, -1, 0, 1, 1, -1, 1, 1};
  static const uint16_t INDEX[6] = {0, 2, 1, 1, 2, 3};
  glGenBuffers(1, &s->corner_vbo);
  glBindBuffer(GL_ARRAY_BUFFER, s->corner_vbo);
  glBufferData(GL_ARRAY_BUFFER, sizeof CORNERS, CORNERS, GL_STATIC_DRAW);
  glGenBuffers(1, &s->corner_ibo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->corner_ibo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof INDEX, INDEX, GL_STATIC_DRAW);

  make_targets(s);
  s3_bloom_init(&s->bloom, s->w, s->h);
  s3_output_init(&s->output);
  reset(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  double dt = model_step(s);
  advance(s, dt, scatter_rate(s));
  s->model_time += dt;
  s->head = (s->head + 1) % s->m;
  s->filled = s->filled + 1 < s->m ? s->filled + 1 : s->m;
  write_slot(s, 1);
  s->map_dirty = 1;
  s->az = s3_wrap_angle(s3_orbit_step(s->az, P_num(&s->ctx->params, "orbit"), f->dt));
}

static double smooth01(double x) {
  double t = fmax(0, fmin(1, x));
  return t * t * (3 - 2 * t);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  int w = c->w, h = c->h;
  double t = f->time + f->alpha * f->dt;
  double orbit = P_num(p, "orbit") * M_PI / 180;
  int moving = orbit != 0;
  double az = s->az + orbit * f->alpha * f->dt;

  S3Camera cam;
  s3_camera_init(&cam, FOV, (double)w / h, 0.1, 400);
  double aspect = cam.aspect;
  double upright = smooth01((1.3 - aspect) / 0.6);
  double wide = smooth01((aspect - 2) / 1.5);
  double sway = moving ? 0.22 * sin(TAU * fmod(t / 233, 1)) : 0;
  double el = fmax(-1.45, fmin(1.45, (s->el + sway) * (1 - 0.6 * upright)));
  double roll = TILT * (1 - 0.45 * wide) + (M_PI / 2 - 2 * TILT) * upright +
                (moving ? 0.035 * sin(TAU * fmod(t / 377, 1)) : 0);

  double tn = tan(FOV * M_PI / 360);
  double ce = cos(el), se = sin(el), cr = cos(roll), sr = sin(roll);
  double R = s->extent, pad = s->pad, fit = 0;
  for (int j = 0; j < HULL_LATITUDES; j++) {
    double lat = (HULL_REACH * j) / (HULL_LATITUDES - 1);
    double cl = cos(lat);
    double rho = R * cl * cl * cl;
    double z = R * cl * cl * sin(lat);
    for (int k = 0; k < HULL_LONGITUDES; k++) {
      double phi = (TAU * k) / HULL_LONGITUDES;
      double along = rho * cos(phi), side = rho * sin(phi);
      for (int sign = -1; sign <= 1; sign += 2) {
        double zz = sign * z;
        double toward = along * ce + zz * se;
        double up = zz * ce - along * se;
        double sx = fabs(side * cr + up * sr) + pad;
        double sy = fabs(up * cr - side * sr) + pad;
        fit = fmax(fit, toward + fmax(sx / (tn * aspect), sy / tn) / FILL);
      }
    }
  }
  double d = s->dist * fit;
  float eye[3], target[3] = {0, 0, 0}, upv[3] = {0, 0, 1};
  s3_orbit_zup(az, el, d, eye);
  s3_camera_look(&cam, eye, target, upv);
  s3_camera_roll(&cam, roll);

  if (s->map_dirty) {
    aurora_encode(&s->aurora, s->map_bytes);
    glBindTexture(GL_TEXTURE_2D, s->map_tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, MAP_SIZE * 2, MAP_SIZE, GL_RED, GL_UNSIGNED_BYTE, s->map_bytes);
    s->map_dirty = 0;
  }

  S3Mat identity = s3_identity();
  s3_target_begin(&s->scene, s->bg);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glFrontFace(GL_CCW);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->map_tex);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);

#define U1I(prog, name, v) glUniform1i(glGetUniformLocation(prog, name), v)
#define U1F(prog, name, v) glUniform1f(glGetUniformLocation(prog, name), (float)(v))
#define U3V(prog, name, v) glUniform3fv(glGetUniformLocation(prog, name), 1, v)

  /* body: opaque, renderOrder 0 */
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  GLuint bp = s->body_prog;
  glUseProgram(bp);
  s3_set_matrices(bp, &cam, identity);
  U1I(bp, "uMap", 0);
  U3V(bp, "uBody", s->body);
  U3V(bp, "uRim", s->rim);
  U3V(bp, "uGround", s->ground);
  U1F(bp, "uGain", s->body_gain);
  s3_mesh_draw(&s->sphere);

  /* additive layers: sky (1), trails (2), heads (3) */
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ONE, GL_ONE);
  glDepthMask(GL_FALSE);
  GLuint kp = s->sky_prog;
  glUseProgram(kp);
  s3_set_matrices(kp, &cam, s3_scale(SKY_TOP, SKY_TOP, SKY_TOP));
  U1I(kp, "uMap", 0);
  U3V(kp, "uLow", s->low);
  U3V(kp, "uHigh", s->high);
  U1F(kp, "uGain", s->sky_gain);
  U1F(kp, "uTop", SKY_TOP);
  s3_mesh_draw(&s->sphere);

  double scale = fmin(1, fmax(0.6, fmin(w, h) / (c->dpr * 700)));
  GLuint tp = s->trail_prog;
  glUseProgram(tp);
  s3_set_matrices(tp, &cam, identity);
  U1I(tp, "uN", s->n);
  U1I(tp, "uM", s->m);
  U1I(tp, "uHead", s->head);
  U1I(tp, "uFilled", s->filled);
  U1I(tp, "uDrawN", s->drawn);
  U1I(tp, "uColorMode", s->color_mode);
  glUniform2f(glGetUniformLocation(tp, "uHalfRes"), w / 2.0f, h / 2.0f);
  U1F(tp, "uWidth", 1.25 * c->dpr * scale);
  U1F(tp, "uRefDepth", d);
  U1F(tp, "uIntensity", s->intensity);
  U1F(tp, "uFieldLo", -3 * log(s->extent));
  U1F(tp, "uFieldSpan", 3 * log(s->extent) + 0.25);
  U1I(tp, "uLut", 1);
  glBindVertexArray(s->trail_vao);
  glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0, s->n * s->m);

  GLuint hp = s->head_prog;
  glUseProgram(hp);
  s3_set_matrices(hp, &cam, identity);
  U1F(hp, "uSize", 5.5 * c->dpr * scale);
  U1F(hp, "uRefDepth", d);
  U1F(hp, "uIntensity", 0.55);
  U3V(hp, "uTint", s->head_tint);
  glEnable(GL_PROGRAM_POINT_SIZE);
  glBindVertexArray(s->head_vao);
  glDrawArrays(GL_POINTS, 0, s->drawn);
  glDisable(GL_PROGRAM_POINT_SIZE);
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDisable(GL_CULL_FACE);
  glDisable(GL_DEPTH_TEST);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);

  glUseProgram(s->compress_prog);
  U1F(s->compress_prog, "uKnee", 1.1);
  s3_pass(s->compress_prog, glGetUniformLocation(s->compress_prog, "tDiffuse"), s->scene.tex, s->ping.fbo, w, h);
  if (s->bloom_on) s3_bloom_apply(&s->bloom, s->ping.tex, s->ping.fbo, w, h, BLOOM_STRENGTH, BLOOM_RADIUS, 0.0);
  s3_output(&s->output, s->ping.tex, s->pong.fbo, w, h, S3_TONE_ACES, 1.0);
  glUseProgram(s->finish_prog);
  U1F(s->finish_prog, "uVignette", 0.3);
  U1F(s->finish_prog, "uFrame", (double)f->frame);
  s3_pass(s->finish_prog, glGetUniformLocation(s->finish_prog, "tDiffuse"), s->pong.tex, ss_screen_fbo, w, h);
#undef U1I
#undef U1F
#undef U3V
  glDepthMask(GL_TRUE);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  if (ctx->quality != s->quality) {   /* onQuality → applyLook() */
    s->quality = ctx->quality;
    apply_look(s);
  }
  if (ctx->w != s->w || ctx->h != s->h) {
    s->w = ctx->w;
    s->h = ctx->h;
    make_targets(s);
    s3_bloom_resize(&s->bloom, s->w, s->h);
  }
}

static void destroy(void *vs) {
  State *s = vs;
  release_geometry(s);
  belt_free(&s->belt);
  glDeleteBuffers(1, &s->corner_vbo);
  glDeleteBuffers(1, &s->corner_ibo);
  GLuint progs[6] = {s->trail_prog, s->head_prog, s->body_prog, s->sky_prog, s->compress_prog, s->finish_prog};
  for (int i = 0; i < 6; i++) glDeleteProgram(progs[i]);
  glDeleteTextures(1, &s->lut);
  glDeleteTextures(1, &s->map_tex);
  s3_mesh_free(&s->sphere);
  s3_target_free(&s->scene);
  s3_target_free(&s->ping);
  s3_target_free(&s->pong);
  s3_bloom_destroy(&s->bloom);
  s3_output_destroy(&s->output);
}

const ArtDesc ART = {
    .id = "018",
    .slug = "captive-light",
    .title = "Captive Light",
    .title_ko = "붙잡힌 빛",
    .statement =
        "A magnetic field does no work. It cannot speed a particle up or slow it down; all it can do is turn "
        "it, always sideways, and so a charged particle that tries to cross the field is bent into a circle "
        "and ends up winding along it instead. Around a magnetised planet that is enough to make a prison. "
        "The lines of the field converge towards the poles; as they converge the coil tightens and the "
        "particle\xe2\x80\x99s forward motion is spent, until it stops and is sent back to the other hemisphere, "
        "where the same thing happens. Nothing in the picture shows the field. There is a dark body, and "
        "there are the paths of things that were let go near it: every arc, every tightening spring and "
        "every turning point is drawn by a particle that at each instant knows only the field where it "
        "stands. The ones that are not turned back in time reach the air, and what they leave there is the "
        "only light the planet has.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
