/*
 * 023 Least Area — port of gallery/src/artworks/023-least-area.
 * Renderer: three.js in the gallery, rebuilt on ss3d.h. A triangulated soap
 * film moved by semi-implicit mean-curvature flow (cotangent Laplacian,
 * conjugate gradients, double precision) with gravity drainage of its
 * thickness; drawn with a thin-film interference table into a 4× MSAA
 * half-float target, then UnrealBloom → Finish (own tone curve + sRGB).
 */
#include "../core/ss.h"
#include "../core/ss3d.h"

#include <stdlib.h>
#include <string.h>

#define TAU SS_TAU

/* film.ts */
#define COT_MAX 30.0
#define CG_MAX 12
#define CG_TOL 1e-4
#define SLIDE 0.2
#define PINCH_RADIUS 0.1
#define CUT_SMOOTHING 12
#define CUT_SPREAD 80.0
#define NECK_WATCH 0.45
#define NECK_SUBSTEPS 4
#define BOUND 8.0
#define THICK_MIN 0.006
#define THICK_MAX 1.6
#define DRAIN_RATE 0.08
#define THICK_DIFFUSION 0.003
#define WEDGE_TOP 0.5
#define WEDGE_BOTTOM 1.5
#define DRAIN_CFL 0.4
#define SEP_MIN 0.55
#define RISE_END 0.74
#define HOLD_END 0.82
#define FALL_END 0.97
#define PRE_RELAX 16
#define START_PHASE 0.25
#define SUPER_CYCLES 12
#define LEAN_MEAN 0.75
#define LEAN_SWING 0.25
#define TILT_MAX 0.22
#define OFFSET_MAX 0.1
#define BEND_MIN 0.2
#define BEND_PER_REACH 0.62
#define STRIP_HALF 0.85
#define STRIP_LENGTH 1.9
#define TWIST_MIN 0.3
#define TWIST_PER_REACH 1.9
#define FADE_IN 70.0
#define FADE_OUT 50.0

/* optics.ts */
#define FILM_INDEX 1.33
#define FILM_PATH_MAX 4400.0
#define TABLE_WIDTH 1024
#define TABLE_HEIGHT 32
#define LAMBDA_MIN 380
#define LAMBDA_MAX 730
#define LAMBDA_STEP 5
#define SODIUM 589.3

/* artwork.ts */
#define FOV 24.0
#define FILL 0.8
#define WIRE_RADIUS 0.013
#define WIRE_SIDES 8
#define SWAY_AZ 187.0
#define SWAY_EL 251.0
#define SWIRL_LOOP 150.0
#define SWIRL_DRIFT 420.0
#define CAP_SETTLE 90.0
static const float GROUND[3] = {0.0052f, 0.0056f, 0.0075f};

enum { CURVE_RING_A = 0, CURVE_RING_B = 1, CURVE_SADDLE = 2, CURVE_STRIP = 3 };
enum { K_ANNULUS, K_DISC, K_PATCH };
enum { F_RINGS, F_SADDLE, F_HELIX };

static const char *FILM_VERTEX =
    "in float thick;\n"
    "in vec3 material;\n"
    "out vec3 vWorld;\n"
    "out vec3 vNormal;\n"
    "out vec3 vMaterial;\n"
    "out float vThick;\n"
    "void main() {\n"
    "  vWorld = position;\n"
    "  vNormal = normal;\n"
    "  vMaterial = material;\n"
    "  vThick = thick;\n"
    "  gl_Position = projectionMatrix * viewMatrix * vec4(position, 1.0);\n"
    "}\n";

#define ROOM_GLSL                                                                                       \
  "float room(vec3 r) {\n"                                                                              \
  "  // A tent that is brightest on the viewer's side and overhead, and dark behind the film.\n"        \
  "  float front = smoothstep(-0.4, 0.7, r.z);\n"                                                       \
  "  float tent = 0.035 + 0.6 * front + 0.18 * smoothstep(0.0, 1.0, r.y) * smoothstep(-0.7, 0.1, r.z);\n" \
  "  // A tall window up and to the left, with its glazing bars.\n"                                     \
  "  vec3 w = normalize(vec3(-0.52, 0.42, 0.74));\n"                                                    \
  "  vec3 wu = normalize(cross(w, vec3(1.0, 0.0, 0.0)));\n"                                             \
  "  vec3 wr = cross(wu, w);\n"                                                                         \
  "  float f = max(dot(r, w), 1e-3);\n"                                                                 \
  "  vec2 q = vec2(dot(r, wr), dot(r, wu)) / f;\n"                                                      \
  "  vec2 pane = smoothstep(vec2(0.62, 0.86), vec2(0.5, 0.74), abs(q));\n"                              \
  "  float bars = smoothstep(0.012, 0.05, abs(q.x)) * smoothstep(0.012, 0.05, abs(q.y - 0.12));\n"      \
  "  float window = step(0.0, dot(r, w)) * pane.x * pane.y * (0.35 + 0.65 * bars);\n"                   \
  "  // A long low strip to the right.\n"                                                               \
  "  vec3 s = normalize(vec3(0.8, -0.1, 0.58));\n"                                                      \
  "  float g = max(dot(r, s), 1e-3);\n"                                                                 \
  "  vec2 qs = vec2(dot(r, normalize(cross(vec3(0.0, 1.0, 0.0), s))), r.y + 0.1) / g;\n"                \
  "  float strip = step(0.0, dot(r, s)) * smoothstep(0.2, 0.1, abs(qs.x)) * smoothstep(1.3, 0.9, abs(qs.y));\n" \
  "  return tent + 1.0 * window + 0.6 * strip;\n"                                                       \
  "}\n"

static const char *FILM_FRAGMENT =
    "precision highp float;\n"
    "precision highp int;\n"
    "uniform sampler2D uTable;\n"
    "uniform float uPathMax;\n"
    "uniform float uIndex;\n"
    "uniform float uPresence;\n"
    "uniform float uGain;\n"
    "uniform float uSwirl;\n"
    "uniform float uDetail;\n"
    "uniform vec4 uTurn;     // time, as points on two circles\n"
    "uniform vec3 uOffset;   // where in the noise this seed lives\n"
    "uniform int uOctaves;\n"
    "in vec3 vWorld;\n"
    "in vec3 vNormal;\n"
    "in vec3 vMaterial;\n"
    "in float vThick;\n"
    "out vec4 outColor;\n"
    "\n"
    ROOM_GLSL
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float lattice(ivec3 p) {\n"
    "  uint h = pcg(uint(p.x) + pcg(uint(p.y) + pcg(uint(p.z))));\n"
    "  return float(h >> 8u) * (1.0 / 16777216.0);\n"
    "}\n"
    "float noise(vec3 p) {\n"
    "  vec3 i = floor(p);\n"
    "  vec3 f = p - i;\n"
    "  vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n"
    "  ivec3 c = ivec3(i);\n"
    "  float a = mix(lattice(c), lattice(c + ivec3(1, 0, 0)), u.x);\n"
    "  float b = mix(lattice(c + ivec3(0, 1, 0)), lattice(c + ivec3(1, 1, 0)), u.x);\n"
    "  float d = mix(lattice(c + ivec3(0, 0, 1)), lattice(c + ivec3(1, 0, 1)), u.x);\n"
    "  float e = mix(lattice(c + ivec3(0, 1, 1)), lattice(c + ivec3(1, 1, 1)), u.x);\n"
    "  return mix(mix(a, b, u.y), mix(d, e, u.y), u.z);\n"
    "}\n"
    "float fbm(vec3 p, int octaves) {\n"
    "  float sum = 0.0;\n"
    "  float amp = 0.5;\n"
    "  for (int k = 0; k < octaves; k++) {\n"
    "    sum += amp * (noise(p) - 0.5);\n"
    "    p = p * 2.03 + vec3(17.1, 3.7, 9.2);\n"
    "    amp *= 0.5;\n"
    "  }\n"
    "  return sum;\n"
    "}\n"
    "float swirls(vec3 p) {\n"
    "  vec3 warp = vec3(\n"
    "    noise(p * 0.7 + uTurn.xyy * 1.3 + vec3(31.0, 7.0, 3.0)),\n"
    "    noise(p * 0.7 + uTurn.yxy * 1.3 + vec3(5.0, 43.0, 11.0)),\n"
    "    noise(p * 0.7 + uTurn.yyx * 1.3 + vec3(13.0, 2.0, 59.0))) - 0.5;\n"
    "  return fbm(p + 1.6 * warp + vec3(uTurn.zw, 0.0), uOctaves);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec3 n = normalize(vNormal);\n"
    "  vec3 v = normalize(cameraPosition - vWorld);\n"
    "  float cosI = abs(dot(n, v));\n"
    "  if (dot(n, v) < 0.0) n = -n;\n"
    "\n"
    "  // Thickness: the computed one, with the drawn swirls laid over it.\n"
    "  float d = vThick * exp(uSwirl * 1.6 * swirls(vMaterial * uDetail + uOffset));\n"
    "\n"
    "  // Path difference between the two reflections, then the table.\n"
    "  float cosT = sqrt(1.0 - (1.0 - cosI * cosI) / (uIndex * uIndex));\n"
    "  float path = 2000.0 * uIndex * d * cosT;\n"
    "  vec3 c = texture(uTable, vec2(clamp(path / uPathMax, 0.0, 1.0), cosI)).rgb;\n"
    "\n"
    "  vec3 r = reflect(-v, n);\n"
    "  outColor = vec4(max(c, 0.0) * (room(r) * uGain * uPresence), 1.0);\n"
    "}\n";

static const char *WIRE_VERTEX =
    "out vec3 vWorld;\n"
    "out vec3 vNormal;\n"
    "void main() {\n"
    "  vWorld = position;\n"
    "  vNormal = normal;\n"
    "  gl_Position = projectionMatrix * viewMatrix * vec4(position, 1.0);\n"
    "}\n";

static const char *WIRE_FRAGMENT =
    "precision highp float;\n"
    "uniform vec3 uMetal;\n"
    "uniform vec3 uLight;\n"
    "in vec3 vWorld;\n"
    "in vec3 vNormal;\n"
    "out vec4 outColor;\n"
    ROOM_GLSL
    "void main() {\n"
    "  vec3 n = normalize(vNormal);\n"
    "  vec3 v = normalize(cameraPosition - vWorld);\n"
    "  vec3 r = reflect(-v, n);\n"
    "  float rim = pow(1.0 - max(dot(n, v), 0.0), 3.0);\n"
    "  // A round wire gathers the whole room into a line; its reflection is blurred accordingly.\n"
    "  float glow = 0.6 * room(r) + 0.4 * room(normalize(r + 0.6 * n));\n"
    "  outColor = vec4(uMetal * uLight * glow * (0.05 + 0.1 * rim), 1.0);\n"
    "}\n";

static const char *FINISH_FRAGMENT =
    "uniform sampler2D tDiffuse;\n"
    "uniform vec3 uGround;\n"
    "uniform float uAspect;\n"
    "uniform float uVignette;\n"
    "uniform float uFrame;\n"
    "varying vec2 vUv;\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "vec3 encode(vec3 c) {\n"
    "  return mix(c * 12.92, 1.055 * pow(c, vec3(1.0 / 2.4)) - 0.055, step(0.0031308, c));\n"
    "}\n"
    "void main() {\n"
    "  vec3 c = max(texture2D(tDiffuse, vUv).rgb, 0.0);\n"
    "  vec2 d = (vUv - 0.5) * vec2(max(uAspect, 1.0), max(1.0 / uAspect, 1.0));\n"
    "  float r2 = dot(d, d);\n"
    "  // The ground: a little light behind the film, falling away.\n"
    "  c += uGround * (0.55 + 1.6 * exp(-r2 * 5.0));\n"
    "  float peak = max(c.r, max(c.g, c.b));\n"
    "  c *= (1.0 - exp(-peak)) / max(peak, 1e-5);\n"
    "  // Highlights past the shoulder go to white rather than to a flat colour.\n"
    "  c = mix(c, vec3(1.0), smoothstep(0.82, 1.0, 1.0 - exp(-peak)) * 0.5);\n"
    "  c *= 1.0 - uVignette * smoothstep(0.2, 1.0, r2 * 2.0);\n"
    "  c = encode(c);\n"
    "  float n = hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5;\n"
    "  gl_FragColor = vec4(c + n / 255.0, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"frame", P_STR, 0, "rings"}, {"reach", P_NUM, 1.42},   {"ratio", P_NUM, 1},
    {"tilt", P_NUM, 0.5},         {"period", P_NUM, 90},    {"flow", P_NUM, 1.2},
    {"mesh", P_NUM, 96},          {"thickness", P_NUM, 600}, {"drain", P_NUM, 1},
    {"swirl", P_NUM, 0.3},        {"light", P_STR, 0, "day"}, {"exposure", P_NUM, 9},
    {"sway", P_NUM, 10},
};

static const RefDef REFS[] = {
    {187301, ""},
    {174401, ""},
    {177601, "tilt=0"},
    {174400, "frame=saddle"},
    {177601, "frame=helix"},
    {183101, "light=sodium thickness=1500 drain=0.3 exposure=3.5"},
};

/* ─────────────────────────────────── optics ─────────────────────────────── */

typedef struct { int n; double lambda[80], x[80], y[80], z[80]; } Spectrum;

static double cos_inside(double cos_i) { return sqrt(1 - (1 - cos_i * cos_i) / (FILM_INDEX * FILM_INDEX)); }
static void fresnel(double cos_i, double *rs2, double *rp2) {
  double ct = cos_inside(cos_i), n = FILM_INDEX;
  double rs = (cos_i - n * ct) / (cos_i + n * ct), rp = (n * cos_i - ct) / (n * cos_i + ct);
  *rs2 = rs * rs;
  *rp2 = rp * rp;
}
static double airy(double r2, double phase) {
  double c = cos(phase);
  return (2 * r2 * (1 - c)) / (1 + r2 * r2 - 2 * r2 * c);
}
static double lobe(double x, double mu, double s1, double s2) {
  double t = (x - mu) / (x < mu ? s1 : s2);
  return exp(-0.5 * t * t);
}
static void cie1931(double l, double *o) {
  o[0] = 1.056 * lobe(l, 599.8, 37.9, 31.0) + 0.362 * lobe(l, 442.0, 16.0, 26.7) - 0.065 * lobe(l, 501.1, 20.4, 26.2);
  o[1] = 0.821 * lobe(l, 568.8, 46.9, 40.5) + 0.286 * lobe(l, 530.9, 16.3, 31.1);
  o[2] = 1.217 * lobe(l, 437.0, 11.8, 36.0) + 0.681 * lobe(l, 459.0, 26.0, 13.8);
}
static double planck(double l, double kelvin) {
  return 1 / (pow(l / 560, 5) * (exp(1.438777e7 / (l * kelvin)) - 1));
}
static void xyz_to_srgb(double x, double y, double z, double *o) {
  o[0] = 3.2404542 * x - 1.5371385 * y - 0.4985314 * z;
  o[1] = -0.969266 * x + 1.8760108 * y + 0.041556 * z;
  o[2] = 0.0556434 * x - 0.2040259 * y + 1.0572252 * z;
}
static void into_gamut(double *rgb, double luminance) {
  double low = fmin(rgb[0], fmin(rgb[1], rgb[2]));
  if (low >= 0) return;
  double grey = fmax(luminance, 0), k = grey / (grey - low);
  for (int i = 0; i < 3; i++) rgb[i] = fmax(0, grey + (rgb[i] - grey) * k);
}
static void spectrum_of(const char *light, Spectrum *s) {
  memset(s, 0, sizeof *s);
  if (strcmp(light, "sodium") == 0) {
    double c[3];
    cie1931(SODIUM, c);
    s->n = 1;
    s->lambda[0] = SODIUM;
    s->x[0] = c[0] / c[1];
    s->y[0] = 1;
    s->z[0] = c[2] / c[1];
    return;
  }
  double kelvin = strcmp(light, "lamp") == 0 ? 3600 : 6500, norm = 0;
  for (int l = LAMBDA_MIN; l <= LAMBDA_MAX; l += LAMBDA_STEP) {
    double p = planck(l, kelvin), c[3];
    cie1931(l, c);
    s->lambda[s->n] = l;
    s->x[s->n] = p * c[0];
    s->y[s->n] = p * c[1];
    s->z[s->n] = p * c[2];
    s->n++;
    norm += p * c[1];
  }
  for (int i = 0; i < s->n; i++) {
    s->x[i] /= norm;
    s->y[i] /= norm;
    s->z[i] /= norm;
  }
}
static void film_colour(const Spectrum *sp, double path, double cos_i, double *rgb) {
  double rs, rp, x = 0, y = 0, z = 0;
  fresnel(cos_i, &rs, &rp);
  for (int i = 0; i < sp->n; i++) {
    double phase = (2 * M_PI * path) / sp->lambda[i];
    double r = 0.5 * (airy(rs, phase) + airy(rp, phase));
    x += r * sp->x[i];
    y += r * sp->y[i];
    z += r * sp->z[i];
  }
  xyz_to_srgb(x, y, z, rgb);
  into_gamut(rgb, y);
}
static void light_colour(const char *light, double *rgb) {
  Spectrum s;
  spectrum_of(light, &s);
  double x = 0, y = 0, z = 0;
  for (int i = 0; i < s.n; i++) {
    x += s.x[i];
    y += s.y[i];
    z += s.z[i];
  }
  xyz_to_srgb(x, y, z, rgb);
  into_gamut(rgb, y);
}

/* ──────────────────────────────────── mesh ──────────────────────────────── */

typedef struct {
  int kind, nu, nv, n, ntri; /* ntri = index count */
  double *pos;
  uint32_t *tri;
  uint8_t *fixed;
  float *uv;
  double *thick;
  int nloops, loop_len[2];
  uint32_t *loops[2];
  int nb;
  uint32_t *b_index;
  uint8_t *b_curve;
  double *b_param;
  uint32_t *adj_start, *adj;
  double *cot, *mass, *mass_prev, *normal, *grad;
  double area;
  double *w, *diag, *x, *r, *z, *p, *q, *s, *out;
} FMesh;

static void mesh_free(FMesh *m) {
  if (!m) return;
  void *ptrs[] = {m->pos, m->tri, m->fixed, m->uv, m->thick, m->loops[0], m->loops[1], m->b_index, m->b_curve,
                  m->b_param, m->adj_start, m->adj, m->cot, m->mass, m->mass_prev, m->normal, m->grad, m->w,
                  m->diag, m->x, m->r, m->z, m->p, m->q, m->s, m->out};
  for (size_t i = 0; i < sizeof ptrs / sizeof ptrs[0]; i++) free(ptrs[i]);
  free(m);
}

/* Growable index list. */
typedef struct { uint32_t *v; int n, cap; } UList;
static void ul_push(UList *l, uint32_t x) {
  if (l->n == l->cap) {
    l->cap = l->cap ? l->cap * 2 : 64;
    l->v = realloc(l->v, l->cap * sizeof(uint32_t));
  }
  l->v[l->n++] = x;
}

static FMesh *finalize(int kind, int nu, int nv, int n, UList *tri, int nloops, UList *loops, UList *b_index,
                       const uint8_t *b_curve, const double *b_param) {
  FMesh *m = calloc(1, sizeof *m);
  m->kind = kind;
  m->nu = nu;
  m->nv = nv;
  m->n = n;
  m->ntri = tri->n;
  m->tri = tri->v;
  m->fixed = calloc(n, 1);
  for (int i = 0; i < b_index->n; i++) m->fixed[b_index->v[i]] = 1;
  /* adjacency in insertion order, as `sets[a].push(b)` */
  enum { CAP = 16 };
  uint32_t *sets = malloc((size_t)n * CAP * sizeof(uint32_t));
  int *cnt = calloc(n, sizeof(int));
#define LINK1(a, b)                                                          \
  do {                                                                       \
    int found_ = 0;                                                          \
    for (int q_ = 0; q_ < cnt[a]; q_++) if (sets[(a) * CAP + q_] == (b)) found_ = 1; \
    if (!found_ && cnt[a] < CAP) sets[(a) * CAP + cnt[a]++] = (b);           \
  } while (0)
  for (int t = 0; t < tri->n; t += 3) {
    uint32_t a = tri->v[t], b = tri->v[t + 1], c = tri->v[t + 2];
    LINK1(a, b); LINK1(b, a);
    LINK1(b, c); LINK1(c, b);
    LINK1(c, a); LINK1(a, c);
  }
#undef LINK1
  m->adj_start = calloc(n + 1, sizeof(uint32_t));
  for (int i = 0; i < n; i++) m->adj_start[i + 1] = m->adj_start[i] + cnt[i];
  m->adj = malloc((m->adj_start[n] + 1) * sizeof(uint32_t));
  for (int i = 0; i < n; i++) memcpy(m->adj + m->adj_start[i], sets + i * CAP, cnt[i] * sizeof(uint32_t));
  free(sets);
  free(cnt);
  m->pos = calloc(3 * n, sizeof(double));
  m->uv = calloc(2 * n, sizeof(float));
  m->thick = calloc(n, sizeof(double));
  m->nloops = nloops;
  for (int l = 0; l < nloops; l++) {
    m->loops[l] = loops[l].v;
    m->loop_len[l] = loops[l].n;
  }
  m->nb = b_index->n;
  m->b_index = b_index->v;
  m->b_curve = malloc(m->nb);
  memcpy(m->b_curve, b_curve, m->nb);
  m->b_param = malloc(2 * m->nb * sizeof(double));
  memcpy(m->b_param, b_param, 2 * m->nb * sizeof(double));
  m->cot = calloc(tri->n, sizeof(double));
  m->w = calloc(tri->n, sizeof(double));
  m->mass = calloc(n, sizeof(double));
  m->mass_prev = calloc(n, sizeof(double));
  m->diag = calloc(n, sizeof(double));
  m->s = calloc(n, sizeof(double));
  m->out = calloc(n, sizeof(double));
  m->normal = calloc(3 * n, sizeof(double));
  m->grad = calloc(3 * n, sizeof(double));
  m->x = calloc(3 * n, sizeof(double));
  m->r = calloc(3 * n, sizeof(double));
  m->z = calloc(3 * n, sizeof(double));
  m->p = calloc(3 * n, sizeof(double));
  m->q = calloc(3 * n, sizeof(double));
  return m;
}

static FMesh *build_annulus(int nu, int nv) {
  UList tri = {0}, loops[2] = {{0}, {0}}, bi = {0};
  for (int j = 0; j < nv - 1; j++)
    for (int i = 0; i < nu; i++) {
      uint32_t a = j * nu + i, b = j * nu + ((i + 1) % nu), c = a + nu, d = b + nu;
      ul_push(&tri, a); ul_push(&tri, b); ul_push(&tri, d);
      ul_push(&tri, a); ul_push(&tri, d); ul_push(&tri, c);
    }
  uint8_t *bc = malloc(2 * nu);
  double *bp = malloc(4 * nu * sizeof(double));
  for (int i = 0; i < nu; i++) {
    ul_push(&loops[0], i);
    ul_push(&bi, i);
    bc[i] = CURVE_RING_A;
    bp[2 * i] = (TAU * i) / nu;
    bp[2 * i + 1] = 0;
  }
  for (int i = 0; i < nu; i++) {
    uint32_t k = (nv - 1) * nu + i;
    ul_push(&loops[1], k);
    ul_push(&bi, k);
    bc[nu + i] = CURVE_RING_B;
    bp[2 * (nu + i)] = (TAU * i) / nu;
    bp[2 * (nu + i) + 1] = 0;
  }
  FMesh *m = finalize(K_ANNULUS, nu, nv, nu * nv, &tri, 2, loops, &bi, bc, bp);
  free(bc);
  free(bp);
  for (int j = 0; j < nv; j++)
    for (int i = 0; i < nu; i++) {
      m->uv[2 * (j * nu + i)] = (float)((double)i / nu);
      m->uv[2 * (j * nu + i) + 1] = (float)((double)j / (nv - 1));
    }
  return m;
}

static int disc_ring(int k) { return k == 0 ? 0 : 1 + 3 * k * (k - 1); }

static FMesh *build_disc(int rings, int curve) {
  UList tri = {0}, loop = {0}, bi = {0};
  for (int k = 1; k <= rings; k++) {
    int outer = disc_ring(k), inner = disc_ring(k - 1), no = 6 * k, ni = 6 * (k - 1) > 1 ? 6 * (k - 1) : 1;
    for (int s = 0; s < 6; s++)
      for (int i = 0; i < k; i++) {
        uint32_t o0 = outer + ((s * k + i) % no), o1 = outer + ((s * k + i + 1) % no);
        uint32_t i0 = inner + ((s * (k - 1) + i) % ni);
        ul_push(&tri, o0); ul_push(&tri, o1); ul_push(&tri, i0);
        if (i < k - 1) {
          uint32_t i1 = inner + ((s * (k - 1) + i + 1) % ni);
          ul_push(&tri, i0); ul_push(&tri, o1); ul_push(&tri, i1);
        }
      }
  }
  int n = disc_ring(rings) + 6 * rings, nb = 6 * rings;
  size_t nbs = nb > 0 ? (size_t)nb : 1;
  uint8_t *bc = malloc(nbs);
  double *bp = malloc(2 * nbs * sizeof(double));
  for (int i = 0; i < nb; i++) {
    ul_push(&loop, disc_ring(rings) + i);
    ul_push(&bi, disc_ring(rings) + i);
    bc[i] = (uint8_t)curve;
    bp[2 * i] = (TAU * i) / nb;
    bp[2 * i + 1] = 0;
  }
  FMesh *m = finalize(K_DISC, nb, rings, n, &tri, 1, &loop, &bi, bc, bp);
  free(bc);
  free(bp);
  return m;
}

static FMesh *build_patch(int nu, int nv) {
  UList tri = {0}, loop = {0}, bi = {0};
  for (int j = 0; j < nv - 1; j++)
    for (int i = 0; i < nu - 1; i++) {
      uint32_t a = j * nu + i, b = a + 1, c = a + nu, d = c + 1;
      ul_push(&tri, a); ul_push(&tri, b); ul_push(&tri, d);
      ul_push(&tri, a); ul_push(&tri, d); ul_push(&tri, c);
    }
  for (int i = 0; i < nu; i++) ul_push(&loop, i);
  for (int j = 1; j < nv; j++) ul_push(&loop, j * nu + nu - 1);
  for (int i = nu - 2; i >= 0; i--) ul_push(&loop, (nv - 1) * nu + i);
  for (int j = nv - 2; j >= 1; j--) ul_push(&loop, j * nu);
  uint8_t *bc = malloc(loop.n);
  double *bp = malloc(2 * loop.n * sizeof(double));
  for (int q = 0; q < loop.n; q++) {
    uint32_t k = loop.v[q];
    int i = k % nu, j = (k - i) / nu;
    ul_push(&bi, k);
    bc[q] = CURVE_STRIP;
    bp[2 * q] = -1 + (2.0 * i) / (nu - 1);
    bp[2 * q + 1] = (double)j / (nv - 1) - 0.5;
  }
  FMesh *m = finalize(K_PATCH, nu, nv, nu * nv, &tri, 1, &loop, &bi, bc, bp);
  free(bc);
  free(bp);
  for (int j = 0; j < nv; j++)
    for (int i = 0; i < nu; i++) {
      m->uv[2 * (j * nu + i)] = (float)((0.5 * i) / (nu - 1));
      m->uv[2 * (j * nu + i) + 1] = (float)((double)j / (nv - 1));
    }
  return m;
}

/* ─────────────────────────────── the operator ─────────────────────────────── */

static double assemble(FMesh *m) {
  const double *pos = m->pos;
  const uint32_t *tri = m->tri;
  double *cot = m->cot, *mass = m->mass, *normal = m->normal, *grad = m->grad;
  int n = m->n;
  memset(mass, 0, n * sizeof(double));
  memset(normal, 0, 3 * n * sizeof(double));
  memset(grad, 0, 3 * n * sizeof(double));
  double total = 0;
  for (int t = 0; t < m->ntri; t += 3) {
    int a = 3 * tri[t], b = 3 * tri[t + 1], c = 3 * tri[t + 2];
    double abx = pos[b] - pos[a], aby = pos[b + 1] - pos[a + 1], abz = pos[b + 2] - pos[a + 2];
    double acx = pos[c] - pos[a], acy = pos[c + 1] - pos[a + 1], acz = pos[c + 2] - pos[a + 2];
    double bcx = acx - abx, bcy = acy - aby, bcz = acz - abz;
    double nx = aby * acz - abz * acy, ny = abz * acx - abx * acz, nz = abx * acy - aby * acx;
    double twice = sqrt(nx * nx + ny * ny + nz * nz);
    double inv = 1 / fmax(twice, 1e-300);
    double ca = (abx * acx + aby * acy + abz * acz) * inv;
    double cb = -(abx * bcx + aby * bcy + abz * bcz) * inv;
    double cc = (acx * bcx + acy * bcy + acz * bcz) * inv;
    double big = fmax(fabs(ca), fmax(fabs(cb), fabs(cc)));
    if (big > COT_MAX) {
      double k = COT_MAX / big;
      ca *= k;
      cb *= k;
      cc *= k;
    }
    cot[t] = ca;
    cot[t + 1] = cb;
    cot[t + 2] = cc;
    double third = twice / 6;
    total += twice * 0.5;
    mass[tri[t]] += third;
    mass[tri[t + 1]] += third;
    mass[tri[t + 2]] += third;
    normal[a] += nx; normal[a + 1] += ny; normal[a + 2] += nz;
    normal[b] += nx; normal[b + 1] += ny; normal[b + 2] += nz;
    normal[c] += nx; normal[c + 1] += ny; normal[c + 2] += nz;
    double wa = 0.5 * ca, wb = 0.5 * cb, wc = 0.5 * cc;
    grad[b] -= wa * bcx; grad[b + 1] -= wa * bcy; grad[b + 2] -= wa * bcz;
    grad[c] += wa * bcx; grad[c + 1] += wa * bcy; grad[c + 2] += wa * bcz;
    grad[a] -= wb * acx; grad[a + 1] -= wb * acy; grad[a + 2] -= wb * acz;
    grad[c] += wb * acx; grad[c + 1] += wb * acy; grad[c + 2] += wb * acz;
    grad[a] -= wc * abx; grad[a + 1] -= wc * aby; grad[a + 2] -= wc * abz;
    grad[b] += wc * abx; grad[b + 1] += wc * aby; grad[b + 2] += wc * abz;
  }
  for (int i = 0; i < n; i++) {
    int o = 3 * i;
    double l = sqrt(normal[o] * normal[o] + normal[o + 1] * normal[o + 1] + normal[o + 2] * normal[o + 2]);
    double s = l > 1e-300 ? 1 / l : 0;
    normal[o] *= s;
    normal[o + 1] *= s;
    normal[o + 2] *= s;
  }
  m->area = total;
  return total;
}

static void apply_operator(FMesh *m, const double *v, double *out) {
  const uint32_t *tri = m->tri;
  const double *w = m->w, *mass = m->mass;
  int n = m->n;
  for (int i = 0; i < n; i++) {
    int o = 3 * i;
    double mi = mass[i];
    out[o] = mi * v[o];
    out[o + 1] = mi * v[o + 1];
    out[o + 2] = mi * v[o + 2];
  }
  for (int t = 0; t < m->ntri; t += 3) {
    int a = 3 * tri[t], b = 3 * tri[t + 1], c = 3 * tri[t + 2];
    double wa = w[t], wb = w[t + 1], wc = w[t + 2], d;
    for (int k = 0; k < 3; k++) {
      d = wa * (v[b + k] - v[c + k]);
      out[b + k] += d;
      out[c + k] -= d;
    }
    for (int k = 0; k < 3; k++) {
      d = wb * (v[c + k] - v[a + k]);
      out[c + k] += d;
      out[a + k] -= d;
    }
    for (int k = 0; k < 3; k++) {
      d = wc * (v[a + k] - v[b + k]);
      out[a + k] += d;
      out[b + k] -= d;
    }
  }
  for (int i = 0; i < n; i++)
    if (m->fixed[i]) out[3 * i] = out[3 * i + 1] = out[3 * i + 2] = 0;
}

/* The JS updates the three coordinates of one corner pair in the order
 * (b,c x),(b,c y),(b,c z),(c,a x)… — per-coordinate sums are independent,
 * so grouping by coordinate as above gives the same results. */

static int flow_step(FMesh *m, double dt, int max_iter, double tol) {
  const uint32_t *tri = m->tri;
  double *cot = m->cot, *w = m->w, *diag = m->diag, *mass = m->mass, *grad = m->grad, *pos = m->pos;
  double *x = m->x, *r = m->r, *z = m->z, *p = m->p, *q = m->q;
  int n = m->n;
  double half = 0.5 * dt;
  for (int i = 0; i < n; i++) diag[i] = mass[i];
  for (int t = 0; t < m->ntri; t += 3) {
    double wa = half * cot[t], wb = half * cot[t + 1], wc = half * cot[t + 2];
    w[t] = wa;
    w[t + 1] = wb;
    w[t + 2] = wc;
    diag[tri[t]] += wb + wc;
    diag[tri[t + 1]] += wa + wc;
    diag[tri[t + 2]] += wa + wb;
  }
  double bb = 0, rz = 0;
  for (int i = 0; i < n; i++) {
    int o = 3 * i;
    double fr = m->fixed[i] ? 0 : 1;
    double d = 1 / fmax(fmax(diag[i], mass[i]), 1e-300);
    diag[i] = d;
    for (int k = 0; k < 3; k++) {
      double b = -dt * grad[o + k] * fr;
      x[o + k] = 0;
      r[o + k] = b;
      z[o + k] = b * d;
      p[o + k] = z[o + k];
      bb += b * b;
      rz += b * z[o + k];
    }
  }
  if (!(bb > 0)) return 0;
  double stop = tol * tol * bb;
  int iterations = 0, n3 = 3 * n;
  while (iterations < max_iter) {
    apply_operator(m, p, q);
    double pq = 0;
    for (int i = 0; i < n3; i++) pq += p[i] * q[i];
    if (!(pq > 0)) break;
    double alpha = rz / pq, rr = 0;
    for (int i = 0; i < n3; i++) {
      x[i] += alpha * p[i];
      r[i] -= alpha * q[i];
      rr += r[i] * r[i];
    }
    iterations++;
    if (rr <= stop) break;
    double rz_next = 0;
    for (int i = 0; i < n; i++) {
      int o = 3 * i;
      double d = diag[i];
      z[o] = r[o] * d;
      z[o + 1] = r[o + 1] * d;
      z[o + 2] = r[o + 2] * d;
      rz_next += r[o] * z[o] + r[o + 1] * z[o + 1] + r[o + 2] * z[o + 2];
    }
    double beta = rz_next / rz;
    rz = rz_next;
    for (int i = 0; i < n3; i++) p[i] = z[i] + beta * p[i];
  }
  for (int i = 0; i < n3; i++) pos[i] += x[i];
  return iterations;
}

static void slide_mesh(FMesh *m, double amount) {
  if (amount <= 0) return;
  double *pos = m->pos, *normal = m->normal, *x = m->x;
  for (int i = 0; i < m->n; i++) {
    int o = 3 * i;
    if (m->fixed[i]) {
      x[o] = pos[o];
      x[o + 1] = pos[o + 1];
      x[o + 2] = pos[o + 2];
      continue;
    }
    double cx = 0, cy = 0, cz = 0;
    uint32_t from = m->adj_start[i], to = m->adj_start[i + 1];
    for (uint32_t k = from; k < to; k++) {
      int j = 3 * m->adj[k];
      cx += pos[j];
      cy += pos[j + 1];
      cz += pos[j + 2];
    }
    double inv = 1.0 / (to - from);
    cx = cx * inv - pos[o];
    cy = cy * inv - pos[o + 1];
    cz = cz * inv - pos[o + 2];
    double along = cx * normal[o] + cy * normal[o + 1] + cz * normal[o + 2];
    x[o] = pos[o] + amount * (cx - along * normal[o]);
    x[o + 1] = pos[o + 1] + amount * (cy - along * normal[o + 1]);
    x[o + 2] = pos[o + 2] + amount * (cz - along * normal[o + 2]);
  }
  memcpy(pos, x, 3 * m->n * sizeof(double));
}

static void conserve_volume(FMesh *m) {
  double *thick = m->thick, *mass = m->mass, *prev = m->mass_prev, *s = m->s, *out = m->out;
  int n = m->n;
  for (int i = 0; i < n; i++) {
    double before = prev[i];
    double ratio = before > 0 && mass[i] > 0 ? before / mass[i] : 1;
    s[i] = ratio > 2 ? 2 : ratio < 0.5 ? 0.5 : ratio;
    prev[i] = mass[i];
  }
  for (int pass = 0; pass < 2; pass++) {
    for (int i = 0; i < n; i++) {
      double sum = s[i];
      uint32_t from = m->adj_start[i], to = m->adj_start[i + 1];
      for (uint32_t k = from; k < to; k++) sum += s[m->adj[k]];
      out[i] = m->fixed[i] ? s[i] : sum / (to - from + 1);
    }
    memcpy(s, out, n * sizeof(double));
  }
  for (int i = 0; i < n; i++) {
    double t = thick[i] * s[i];
    thick[i] = t > THICK_MAX ? THICK_MAX : t < THICK_MIN ? THICK_MIN : t;
  }
}

static void drain_step(FMesh *m, double rate, double diffusion) {
  const double *pos = m->pos, *cot = m->cot, *mass = m->mass;
  const uint32_t *tri = m->tri;
  double *thick = m->thick, *s = m->s, *out = m->out;
  int n = m->n;
  memset(out, 0, n * sizeof(double));
  if (rate > 0) {
    for (int t = 0; t < m->ntri; t += 3)
      for (int k = 0; k < 3; k++) {
        double wgt = 0.5 * cot[t + k];
        if (!(wgt > 0)) continue;
        uint32_t a = tri[t + (k + 1) % 3], b = tri[t + (k + 2) % 3];
        double dy = pos[3 * a + 1] - pos[3 * b + 1];
        if (dy > 0) out[a] += rate * wgt * dy * thick[a] * thick[a] * thick[a];
        else out[b] -= rate * wgt * dy * thick[b] * thick[b] * thick[b];
      }
  }
  for (int i = 0; i < n; i++) {
    double has = DRAIN_CFL * mass[i] * thick[i];
    s[i] = out[i] > has ? has / out[i] : 1;
  }
  memset(out, 0, n * sizeof(double));
  for (int t = 0; t < m->ntri; t += 3)
    for (int k = 0; k < 3; k++) {
      double wgt = 0.5 * cot[t + k];
      if (!(wgt > 0)) continue;
      uint32_t a = tri[t + (k + 1) % 3], b = tri[t + (k + 2) % 3];
      double dy = pos[3 * a + 1] - pos[3 * b + 1];
      double flux = 0;
      if (rate > 0) {
        if (dy > 0) flux = rate * wgt * dy * thick[a] * thick[a] * thick[a] * s[a];
        else flux = rate * wgt * dy * thick[b] * thick[b] * thick[b] * s[b];
      }
      if (diffusion > 0) flux += fmin(diffusion * wgt, 0.08 * fmin(mass[a], mass[b])) * (thick[a] - thick[b]);
      out[a] -= flux;
      out[b] += flux;
    }
  for (int i = 0; i < n; i++) {
    if (!(mass[i] > 0)) continue;
    double t = thick[i] + out[i] / mass[i];
    if (t > THICK_MAX) t = THICK_MAX;
    else if (t < THICK_MIN) t = THICK_MIN;
    thick[i] = t;
  }
}

/* ──────────────────────────────── the journey ─────────────────────────────── */

typedef struct { double c[3], e1[3], e2[3], r; } Ring;
typedef struct {
  double ex[3], ey[3], ez[3];
  Ring rings[2];
  double sep, bend, twist;
} Pose;

typedef struct {
  int frame;
  double reach, ratio, tilt, period, flow, mesh, thickness, drain;
} Settings;

static double stretch(double phase) {
  if (phase < RISE_END) return sin((0.5 * M_PI * phase) / RISE_END);
  if (phase < HOLD_END) return 1;
  if (phase < FALL_END) return 0.5 + 0.5 * cos((M_PI * (phase - HOLD_END)) / (FALL_END - HOLD_END));
  return 0;
}

static void journey_phases(uint32_t seed, double *out) {
  uint32_t h = seed ^ 0x9e3779b9u;
  for (int k = 0; k < 8; k++) {
    h = (h ^ (h >> 16)) * 0x85ebca6bu;
    h = (h ^ (h >> 13)) * 0xc2b2ae35u;
    h = h ^ (h >> 16);
    out[k] = h / 4294967296.0;
    h = h + 0x6d2b79f5u;
  }
}

static void pose_at(const Settings *st, const double *ph, double cycles, Pose *p) {
  double phase = cycles - floor(cycles);
  double s = stretch(phase);
  double gamma = TAU * (ph[0] + cycles / 6);
  double beta = 0.5 * M_PI + LEAN_MEAN + LEAN_SWING * sin(TAU * (ph[1] + cycles / 4));
  double spin = TAU * (ph[2] + cycles / 12);
  double cg = cos(gamma), sg = sin(gamma), cb = cos(beta), sb = sin(beta), cs = cos(spin), ss = sin(spin);
#define COL(out, X, Y, Z)                         \
  do {                                            \
    double x1 = cs * (X) - ss * (Y);              \
    double y1 = ss * (X) + cs * (Y);              \
    double x2 = cb * x1 + sb * (Z);               \
    double z2 = -sb * x1 + cb * (Z);              \
    out[0] = cg * x2 - sg * y1;                   \
    out[1] = sg * x2 + cg * y1;                   \
    out[2] = z2;                                  \
  } while (0)
  COL(p->ex, 1, 0, 0);
  COL(p->ey, 0, 1, 0);
  COL(p->ez, 0, 0, 1);
#undef COL
  double sep = sqrt(st->ratio) * (SEP_MIN + (st->reach - SEP_MIN) * s);
  double tilt = st->tilt;
  for (int k = 0; k < 2; k++) {
    double side = k ? 1 : -1;
    double tx = TILT_MAX * tilt * sin(TAU * (ph[3 + k] + cycles * (k ? 1.5 : 1)));
    double ty = TILT_MAX * tilt * sin(TAU * (ph[5 + k] + cycles * (k ? 0.75 : 1.25)));
    double ox = 0.5 * OFFSET_MAX * tilt * sin(TAU * (ph[7] + cycles * 0.5));
    double oy = 0.5 * OFFSET_MAX * tilt * cos(TAU * (ph[7] + cycles * (2.0 / 3)));
    double cx = cos(tx), sx = sin(tx), cy = cos(ty), sy = sin(ty);
    double l1[3] = {cy, 0, -sy}, l2[3] = {sy * sx, cx, cy * sx}, lc[3] = {side * ox, side * oy, side * 0.5 * sep};
    Ring *r = &p->rings[k];
    for (int i = 0; i < 3; i++) {
      r->c[i] = p->ex[i] * lc[0] + p->ey[i] * lc[1] + p->ez[i] * lc[2];
      r->e1[i] = p->ex[i] * l1[0] + p->ey[i] * l1[1] + p->ez[i] * l1[2];
      r->e2[i] = p->ex[i] * l2[0] + p->ey[i] * l2[1] + p->ez[i] * l2[2];
    }
    r->r = k ? st->ratio : 1;
  }
  double sign = ph[6] < 0.5 ? -1 : 1;
  p->sep = sep;
  p->bend = BEND_MIN + (BEND_PER_REACH * st->reach - BEND_MIN) * s;
  p->twist = (sign * (TWIST_MIN + (TWIST_PER_REACH * st->reach - TWIST_MIN) * s)) / STRIP_LENGTH;
}

static void curve_point(const Pose *pose, int curve, double a, double b, double *out) {
  if (curve == CURVE_RING_A || curve == CURVE_RING_B) {
    const Ring *ring = &pose->rings[curve];
    double c = ring->r * cos(a), s = ring->r * sin(a);
    for (int i = 0; i < 3; i++) out[i] = ring->c[i] + c * ring->e1[i] + s * ring->e2[i];
    return;
  }
  double x, y, z;
  if (curve == CURVE_SADDLE) {
    double r = pose->bend;
    double k = 1 / (r + (r * r * r) / 3);
    x = k * (r * cos(a) - ((r * r * r) / 3) * cos(3 * a));
    y = k * (-r * sin(a) - ((r * r * r) / 3) * sin(3 * a));
    z = k * r * r * cos(2 * a);
  } else {
    double zl = STRIP_LENGTH * b, rho = STRIP_HALF * a;
    x = rho * cos(pose->twist * zl);
    y = rho * sin(pose->twist * zl);
    z = zl;
  }
  for (int i = 0; i < 3; i++) out[i] = pose->ex[i] * x + pose->ey[i] * y + pose->ez[i] * z;
}

static void place_boundary(FMesh *m, const Pose *pose) {
  for (int k = 0; k < m->nb; k++)
    curve_point(pose, m->b_curve[k], m->b_param[2 * k], m->b_param[2 * k + 1], m->pos + 3 * m->b_index[k]);
}

static double neck_of(const FMesh *m, int *row_out) {
  int nu = m->nu, nv = m->nv;
  const double *pos = m->pos;
  double best = INFINITY;
  int row = 0;
  for (int j = 0; j < nv; j++) {
    double cx = 0, cy = 0, cz = 0;
    for (int i = 0; i < nu; i++) {
      int o = 3 * (j * nu + i);
      cx += pos[o];
      cy += pos[o + 1];
      cz += pos[o + 2];
    }
    cx /= nu;
    cy /= nu;
    cz /= nu;
    double r2 = INFINITY;
    for (int i = 0; i < nu; i++) {
      int o = 3 * (j * nu + i);
      double dx = pos[o] - cx, dy = pos[o + 1] - cy, dz = pos[o + 2] - cz;
      double d2 = dx * dx + dy * dy + dz * dz;
      if (d2 < r2) r2 = d2;
    }
    if (r2 < best) {
      best = r2;
      row = j;
    }
  }
  if (row_out) *row_out = row;
  return sqrt(best);
}

static void loft_annulus(FMesh *m, const Pose *pose) {
  int nu = m->nu, nv = m->nv;
  double *pos = m->pos;
  place_boundary(m, pose);
  int last = (nv - 1) * nu;
  for (int j = 1; j < nv - 1; j++) {
    double t = (double)j / (nv - 1);
    for (int i = 0; i < nu; i++) {
      int o = 3 * (j * nu + i), a = 3 * i, b = 3 * (last + i);
      for (int k = 0; k < 3; k++) pos[o + k] = pos[a + k] + (pos[b + k] - pos[a + k]) * t;
    }
  }
}

static void cone_disc(FMesh *m, const Pose *pose) {
  int rings = m->nv;
  double *pos = m->pos;
  place_boundary(m, pose);
  int rim = disc_ring(rings), count = 6 * rings;
  double cx = 0, cy = 0, cz = 0;
  for (int i = 0; i < count; i++) {
    cx += pos[3 * (rim + i)];
    cy += pos[3 * (rim + i) + 1];
    cz += pos[3 * (rim + i) + 2];
  }
  cx /= count;
  cy /= count;
  cz /= count;
  pos[0] = cx;
  pos[1] = cy;
  pos[2] = cz;
  m->uv[0] = 0;
  m->uv[1] = 0;
  double cc[3] = {cx, cy, cz};
  for (int k = 1; k <= rings; k++) {
    double t = (double)k / rings;
    for (int i = 0; i < 6 * k; i++) {
      double at = ((double)i * rings) / k;
      int i0 = (int)floor(at);
      double f = at - i0;
      int a = 3 * (rim + (i0 % count)), b = 3 * (rim + ((i0 + 1) % count)), o = 3 * (disc_ring(k) + i);
      for (int q = 0; q < 3; q++) pos[o + q] = cc[q] + t * (pos[a + q] + (pos[b + q] - pos[a + q]) * f - cc[q]);
      m->uv[2 * (disc_ring(k) + i)] = (float)((double)i / (6 * k));
      m->uv[2 * (disc_ring(k) + i) + 1] = (float)t;
    }
  }
}

static void rule_patch(FMesh *m, const Pose *pose) {
  int nu = m->nu, nv = m->nv;
  for (int j = 0; j < nv; j++)
    for (int i = 0; i < nu; i++)
      curve_point(pose, CURVE_STRIP, -1 + (2.0 * i) / (nu - 1), (double)j / (nv - 1) - 0.5, m->pos + 3 * (j * nu + i));
}

static FMesh *cap_half(const FMesh *src, int row, int to_row, int curve) {
  int nu = src->nu, nv = src->nv, rings = nu / 6;
  FMesh *disc = build_disc(rings, curve);
  double cx = 0, cy = 0, cz = 0, ct = 0;
  for (int i = 0; i < nu; i++) {
    int o = row * nu + i;
    cx += src->pos[3 * o];
    cy += src->pos[3 * o + 1];
    cz += src->pos[3 * o + 2];
    ct += src->thick[o];
  }
  disc->pos[0] = cx / nu;
  disc->pos[1] = cy / nu;
  disc->pos[2] = cz / nu;
  disc->thick[0] = ct / nu;
  disc->uv[0] = 0;
  disc->uv[1] = (float)((double)row / (nv - 1));
  for (int k = 1; k <= rings; k++) {
    double r = row + ((double)(to_row - row) * k) / rings;
    for (int i = 0; i < 6 * k; i++) {
      double col = ((double)i * rings) / k;
      int kk = disc_ring(k) + i;
      int c0 = (int)floor(col);
      double fc = col - c0;
      int r0 = (int)fmin(nv - 2, fmax(0, floor(r)));
      double fr = r - r0;
      int a = r0 * nu + (c0 % nu), b = r0 * nu + ((c0 + 1) % nu), c = a + nu, d = b + nu;
      double wa = (1 - fc) * (1 - fr), wb = fc * (1 - fr), wc = (1 - fc) * fr, wd = fc * fr;
      for (int q = 0; q < 3; q++)
        disc->pos[3 * kk + q] = wa * src->pos[3 * a + q] + wb * src->pos[3 * b + q] + wc * src->pos[3 * c + q] +
                                wd * src->pos[3 * d + q];
      disc->thick[kk] = wa * src->thick[a] + wb * src->thick[b] + wc * src->thick[c] + wd * src->thick[d];
      disc->uv[2 * kk] = (float)(col / nu);
      disc->uv[2 * kk + 1] = (float)(r / (nv - 1));
    }
  }
  return disc;
}

/* ────────────────────────────────── the film ──────────────────────────────── */

typedef struct {
  Settings set;
  int cycle_ticks, super_ticks;
  double dt;
  double phases[8];
  uint32_t seed;
  FMesh *parts[2];
  int nparts;
  int generation;
  int tick;
  int since_parting;
  Pose pose;
  double neck;
} Film;

static double smooth01(double x) {
  double t = x < 0 ? 0 : x > 1 ? 1 : x;
  return t * t * (3 - 2 * t);
}

static int film_cycle_tick(const Film *f) { return f->tick % f->cycle_ticks; }
static double film_presence(const Film *f) {
  int t = film_cycle_tick(f);
  return fmin(smooth01(t / FADE_IN), smooth01((f->cycle_ticks - t) / FADE_OUT));
}
static double film_drain_rate(const Film *f) { return DRAIN_RATE * f->set.drain * f->dt; }

static void film_set_parts(Film *f, FMesh *a, FMesh *b) {
  /* the replaced meshes are freed here (they are never referenced again) */
  FMesh *old[2] = {f->parts[0], f->parts[1]};
  f->parts[0] = a;
  f->parts[1] = b;
  f->nparts = b ? 2 : 1;
  for (int i = 0; i < 2; i++)
    if (old[i] && old[i] != a && old[i] != b) mesh_free(old[i]);
}

static void film_dip(Film *f) {
  const Settings *st = &f->set;
  int nu = (int)st->mesh;
  FMesh *m;
  if (st->frame == F_RINGS) {
    m = build_annulus(nu, (int)floor(nu / 3.0 + 0.5) + 1);
    loft_annulus(m, &f->pose);
  } else if (st->frame == F_SADDLE) {
    m = build_disc(nu / 6, CURVE_SADDLE);
    cone_disc(m, &f->pose);
  } else {
    int across = (int)floor(nu / 4.0 + 0.5) + 1;
    m = build_patch(across, (int)floor(((across - 1) * STRIP_LENGTH) / (2 * STRIP_HALF) + 0.5) + 1);
    rule_patch(m, &f->pose);
  }
  int dip_index = (f->tick / f->cycle_ticks) % SUPER_CYCLES;
  double ph[8];
  journey_phases(f->seed ^ ((uint32_t)(dip_index + 1) * 0x9e3779b1u), ph);
  double d0 = st->thickness / 1000, top = -INFINITY, bottom = INFINITY;
  for (int i = 0; i < m->n; i++) {
    top = fmax(top, m->pos[3 * i + 1]);
    bottom = fmin(bottom, m->pos[3 * i + 1]);
  }
  for (int i = 0; i < m->n; i++) {
    double u = m->uv[2 * i], v = m->uv[2 * i + 1];
    double ripple = 0.5 * sin(TAU * (u + ph[0])) * sin(M_PI * (v + ph[1])) +
                    0.3 * sin(TAU * (2 * u + ph[2])) * cos(M_PI * (2 * v + ph[3])) +
                    0.2 * sin(TAU * (3 * u + ph[4])) * sin(M_PI * (3 * v + ph[5]));
    double depth = (top - m->pos[3 * i + 1]) / fmax(top - bottom, 1e-9);
    double d = d0 * (WEDGE_TOP + (WEDGE_BOTTOM - WEDGE_TOP) * depth) * (1 + 0.1 * ripple);
    m->thick[i] = fmin(THICK_MAX, fmax(THICK_MIN, d));
  }
  assemble(m);
  memcpy(m->mass_prev, m->mass, m->n * sizeof(double));
  film_set_parts(f, m, NULL);
  f->generation++;
  f->since_parting = -1;
  f->neck = INFINITY;
}

static void film_part(Film *f, FMesh *m, int neck_row) {
  int row = (int)fmin(m->nv - 3, fmax(2, neck_row));
  FMesh *a = cap_half(m, row, 0, CURVE_RING_A);
  FMesh *b = cap_half(m, row, m->nv - 1, CURVE_RING_B);
  FMesh *both[2] = {a, b};
  for (int i = 0; i < 2; i++) {
    FMesh *d = both[i];
    place_boundary(d, &f->pose);
    assemble(d);
    memcpy(d->mass_prev, d->mass, d->n * sizeof(double));
    for (int k = 0; k < CUT_SMOOTHING; k++) drain_step(d, 0, 1);
  }
  film_set_parts(f, a, b);
  f->generation++;
  f->since_parting = 0;
  f->neck = 0;
}

static void film_relax(Film *f, double dt, double drain, int budget) {
  double scale = fmin(1, f->set.ratio);
  for (int q = 0; q < f->nparts; q++) {
    FMesh *m = f->parts[q];
    int band = m->kind == K_ANNULUS;
    int sub = band && f->neck < NECK_WATCH * scale ? NECK_SUBSTEPS : 1;
    int cut = -1;
    for (int k = 0; k < sub && cut < 0; k++) {
      place_boundary(m, &f->pose);
      assemble(m);
      conserve_volume(m);
      flow_step(m, dt / sub, budget, CG_TOL);
      slide_mesh(m, SLIDE);
      if (band) {
        int row;
        double radius = neck_of(m, &row);
        double drop = isfinite(f->neck) ? f->neck - radius : 0;
        f->neck = radius;
        if (radius < PINCH_RADIUS * scale || radius < 1.6 * drop) cut = row;
      }
    }
    if (cut >= 0) {
      film_part(f, m, cut);
      break;
    }
    if (drain > 0) {
      double fresh = f->since_parting >= 0 ? 1 + CUT_SPREAD * exp(-f->since_parting / 40.0) : 1;
      drain_step(m, drain, THICK_DIFFUSION * f->dt * fresh);
    }
  }
}

static void film_free(Film *f) {
  for (int i = 0; i < 2; i++) mesh_free(f->parts[i]);
  f->parts[0] = f->parts[1] = NULL;
  f->nparts = 0;
}

static void film_init(Film *f, uint32_t seed, const Settings *st, double timestep) {
  film_free(f);
  memset(f, 0, sizeof *f);
  f->seed = seed;
  f->set = *st;
  f->dt = timestep;
  f->cycle_ticks = (int)fmax(600, floor(st->period / timestep + 0.5));
  f->super_ticks = f->cycle_ticks * SUPER_CYCLES;
  journey_phases(seed, f->phases);
  f->tick = (int)floor(START_PHASE * f->cycle_ticks + 0.5);
  f->since_parting = -1;
  f->neck = INFINITY;
  pose_at(&f->set, f->phases, (double)f->tick / f->cycle_ticks, &f->pose);
  film_dip(f);
  for (int k = 0; k < PRE_RELAX; k++) film_relax(f, 0.75, 0, 40);
  for (int q = 0; q < f->nparts; q++) {
    assemble(f->parts[q]);
    memcpy(f->parts[q]->mass_prev, f->parts[q]->mass, f->parts[q]->n * sizeof(double));
  }
  const int coarse = 4;
  for (int k = 0; k < f->tick; k += coarse)
    for (int q = 0; q < f->nparts; q++)
      drain_step(f->parts[q], coarse * film_drain_rate(f), coarse * THICK_DIFFUSION * f->dt);
  for (int q = 0; q < f->nparts; q++) assemble(f->parts[q]); /* measure(0) */
}

static void film_step(Film *f) {
  f->tick = (f->tick + 1) % f->super_ticks;
  pose_at(&f->set, f->phases, (double)f->tick / f->cycle_ticks, &f->pose);
  if (f->since_parting >= 0) f->since_parting++;
  if (f->tick % f->cycle_ticks == 0) film_dip(f);
  film_relax(f, f->set.flow * f->dt, film_drain_rate(f), CG_MAX);
  for (int q = 0; q < f->nparts; q++) {
    FMesh *m = f->parts[q];
    int ok = 1;
    for (int i = 0; i < 3 * m->n; i++)
      if (!(fabs(m->pos[i]) < BOUND)) ok = 0;
    if (!ok) {
      film_dip(f);
      break;
    }
  }
}

/* ──────────────────────────────── artwork ───────────────────────────────── */

typedef struct {
  GLuint vao, vbo, ibo;   /* film: pos(3) normal(3) thick(1) material(3) */
  int n, nidx;
  double settled;
  int nwires;
  GLuint wvao[2], wvbo[2], wibo[2];
  int wcount[2], wnidx[2];
  float *verts, *material, *wverts;
} Drawn;

typedef struct {
  const ArtCtx *ctx;
  Quality quality;
  int w, h;
  Film film;
  Drawn drawn[2];
  int ndrawn, drawn_generation, dirty;
  float swirl_offset[3];
  double az, el, dist;
  float light[3];

  GLuint table, film_prog, wire_prog, finish_prog;
  S3Target scene;
  S3Bloom bloom;
} State;

static void release_drawn(State *s) {
  for (int q = 0; q < s->ndrawn; q++) {
    Drawn *d = &s->drawn[q];
    glDeleteVertexArrays(1, &d->vao);
    glDeleteBuffers(1, &d->vbo);
    glDeleteBuffers(1, &d->ibo);
    glDeleteVertexArrays(d->nwires, d->wvao);
    glDeleteBuffers(d->nwires, d->wvbo);
    glDeleteBuffers(d->nwires, d->wibo);
    free(d->verts);
    free(d->material);
    free(d->wverts);
    memset(d, 0, sizeof *d);
  }
  s->ndrawn = 0;
}

static void rebuild(State *s) {
  release_drawn(s);
  GLint l_thick = glGetAttribLocation(s->film_prog, "thick");
  GLint l_mat = glGetAttribLocation(s->film_prog, "material");
  for (int q = 0; q < s->film.nparts; q++) {
    const FMesh *m = s->film.parts[q];
    Drawn *d = &s->drawn[q];
    d->n = m->n;
    d->nidx = m->ntri;
    d->settled = -1;
    d->verts = calloc((size_t)m->n * 7, sizeof(float));
    d->material = calloc((size_t)m->n * 3, sizeof(float));
    glGenVertexArrays(1, &d->vao);
    glBindVertexArray(d->vao);
    glGenBuffers(1, &d->vbo);
    glBindBuffer(GL_ARRAY_BUFFER, d->vbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)m->n * 10 * sizeof(float), NULL, GL_DYNAMIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 28, (void *)0);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 28, (void *)12);
    if (l_thick >= 0) {
      glEnableVertexAttribArray(l_thick);
      glVertexAttribPointer(l_thick, 1, GL_FLOAT, GL_FALSE, 28, (void *)24);
    }
    if (l_mat >= 0) {
      glEnableVertexAttribArray(l_mat);
      glVertexAttribPointer(l_mat, 3, GL_FLOAT, GL_FALSE, 12, (void *)((size_t)m->n * 28));
    }
    glGenBuffers(1, &d->ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, d->ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)m->ntri * sizeof(uint32_t), m->tri, GL_STATIC_DRAW);

    d->nwires = m->nloops;
    int maxw = 0;
    for (int l = 0; l < m->nloops; l++) maxw = m->loop_len[l] > maxw ? m->loop_len[l] : maxw;
    d->wverts = calloc((size_t)maxw * WIRE_SIDES * 6, sizeof(float));
    for (int l = 0; l < m->nloops; l++) {
      int count = m->loop_len[l];
      d->wcount[l] = count;
      glGenVertexArrays(1, &d->wvao[l]);
      glBindVertexArray(d->wvao[l]);
      glGenBuffers(1, &d->wvbo[l]);
      glBindBuffer(GL_ARRAY_BUFFER, d->wvbo[l]);
      glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * WIRE_SIDES * 24, NULL, GL_DYNAMIC_DRAW);
      glEnableVertexAttribArray(0);
      glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 24, (void *)0);
      glEnableVertexAttribArray(1);
      glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 24, (void *)12);
      uint32_t *index = malloc((size_t)count * WIRE_SIDES * 6 * sizeof(uint32_t));
      int ni = 0;
      for (int i = 0; i < count; i++) {
        int j = (i + 1) % count;
        for (int k = 0; k < WIRE_SIDES; k++) {
          int l2 = (k + 1) % WIRE_SIDES;
          uint32_t a = i * WIRE_SIDES + k, b = i * WIRE_SIDES + l2, c = j * WIRE_SIDES + k, dd = j * WIRE_SIDES + l2;
          index[ni++] = a; index[ni++] = c; index[ni++] = b;
          index[ni++] = b; index[ni++] = c; index[ni++] = dd;
        }
      }
      glGenBuffers(1, &d->wibo[l]);
      glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, d->wibo[l]);
      glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)ni * sizeof(uint32_t), index, GL_STATIC_DRAW);
      d->wnidx[l] = ni;
      free(index);
    }
    glBindVertexArray(0);
  }
  s->ndrawn = s->film.nparts;
}

static void lay_material(const FMesh *m, Drawn *d, double blend) {
  float *out = d->material;
  int polar = m->kind == K_DISC && m->b_curve[0] == CURVE_SADDLE;
  int disc = m->kind == K_DISC;
  int ring = 0;
  for (int i = 0; i < m->n; i++) {
    double a = TAU * m->uv[2 * i];
    double v = m->uv[2 * i + 1];
    double radius = 1;
    if (polar) radius = 1.5 * v;
    else if (disc) {
      while (ring < m->nv && i >= disc_ring(ring + 1)) ring++;
      radius = 1 + ((double)ring / m->nv - 1) * blend;
      if (i == 0) radius = 0;
    }
    out[3 * i] = (float)(radius * cos(a));
    out[3 * i + 1] = (float)(radius * sin(a));
    out[3 * i + 2] = (float)(polar ? 0 : 1.7 * v);
  }
  glBindBuffer(GL_ARRAY_BUFFER, d->vbo);
  glBufferSubData(GL_ARRAY_BUFFER, (GLsizeiptr)m->n * 28, (GLsizeiptr)m->n * 12, out);
}

static void lay_wire(const FMesh *m, int l, Drawn *d) {
  const uint32_t *loop = m->loops[l];
  int count = m->loop_len[l];
  const double *pos = m->pos;
  float *out = d->wverts;
  double cx = 0, cy = 0, cz = 0;
  for (int i = 0; i < count; i++) {
    cx += pos[3 * loop[i]];
    cy += pos[3 * loop[i] + 1];
    cz += pos[3 * loop[i] + 2];
  }
  cx /= count;
  cy /= count;
  cz /= count;
  for (int i = 0; i < count; i++) {
    int a = 3 * loop[(i + count - 1) % count], b = 3 * loop[(i + 1) % count], o = 3 * loop[i];
    double tx = pos[b] - pos[a], ty = pos[b + 1] - pos[a + 1], tz = pos[b + 2] - pos[a + 2];
    double tl = sqrt(tx * tx + ty * ty + tz * tz);
    if (!(tl != 0)) tl = 1;
    tx /= tl;
    ty /= tl;
    tz /= tl;
    double ux = pos[o] - cx, uy = pos[o + 1] - cy, uz = pos[o + 2] - cz;
    double along = ux * tx + uy * ty + uz * tz;
    ux -= along * tx;
    uy -= along * ty;
    uz -= along * tz;
    double ul = sqrt(ux * ux + uy * uy + uz * uz);
    if (!(ul != 0)) ul = 1;
    ux /= ul;
    uy /= ul;
    uz /= ul;
    double vx = ty * uz - tz * uy, vy = tz * ux - tx * uz, vz = tx * uy - ty * ux;
    for (int k = 0; k < WIRE_SIDES; k++) {
      double c = cos((TAU * k) / WIRE_SIDES), s = sin((TAU * k) / WIRE_SIDES);
      float *v = out + 6 * (i * WIRE_SIDES + k);
      double nx = c * ux + s * vx, ny = c * uy + s * vy, nz = c * uz + s * vz;
      v[0] = (float)(pos[o] + WIRE_RADIUS * nx);
      v[1] = (float)(pos[o + 1] + WIRE_RADIUS * ny);
      v[2] = (float)(pos[o + 2] + WIRE_RADIUS * nz);
      v[3] = (float)nx;
      v[4] = (float)ny;
      v[5] = (float)nz;
    }
  }
  glBindBuffer(GL_ARRAY_BUFFER, d->wvbo[l]);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)count * WIRE_SIDES * 24, out);
}

static void sync(State *s) {
  Film *film = &s->film;
  if (film->generation != s->drawn_generation) {
    rebuild(s);
    s->drawn_generation = film->generation;
  }
  for (int q = 0; q < film->nparts; q++) {
    const FMesh *m = film->parts[q];
    Drawn *d = &s->drawn[q];
    for (int i = 0; i < m->n; i++) {
      float *v = d->verts + 7 * i;
      v[0] = (float)m->pos[3 * i];
      v[1] = (float)m->pos[3 * i + 1];
      v[2] = (float)m->pos[3 * i + 2];
      v[3] = (float)m->normal[3 * i];
      v[4] = (float)m->normal[3 * i + 1];
      v[5] = (float)m->normal[3 * i + 2];
      v[6] = (float)m->thick[i];
    }
    glBindBuffer(GL_ARRAY_BUFFER, d->vbo);
    glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)m->n * 28, d->verts);
    int cap = m->kind == K_DISC && m->b_curve[0] != CURVE_SADDLE;
    double blend = cap ? smooth01(film->since_parting / CAP_SETTLE) : 0;
    if (blend != d->settled) {
      lay_material(m, d, blend);
      d->settled = blend;
    }
    for (int l = 0; l < m->nloops; l++) lay_wire(m, l, d);
  }
}

static void apply_look(State *s) {
  const Params *p = &s->ctx->params;
  const char *light = P_str(p, "light");
  Spectrum sp;
  spectrum_of(light, &sp);
  float *data = malloc((size_t)TABLE_WIDTH * TABLE_HEIGHT * 4 * sizeof(float));
  for (int j = 0; j < TABLE_HEIGHT; j++) {
    double cos_i = (j + 0.5) / TABLE_HEIGHT;
    for (int i = 0; i < TABLE_WIDTH; i++) {
      double rgb[3];
      film_colour(&sp, (FILM_PATH_MAX * i) / (TABLE_WIDTH - 1), cos_i, rgb);
      float *o = data + 4 * (j * TABLE_WIDTH + i);
      o[0] = (float)fmin(60000, rgb[0]);
      o[1] = (float)fmin(60000, rgb[1]);
      o[2] = (float)fmin(60000, rgb[2]);
      o[3] = 1;
    }
  }
  if (!s->table)
    s->table = ss_texture(TABLE_WIDTH, TABLE_HEIGHT, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, data);
  free(data);
  double rgb[3];
  light_colour(light, rgb);
  double peak = fmax(fmax(rgb[0], rgb[1]), fmax(rgb[2], 1e-6));
  for (int i = 0; i < 3; i++) s->light[i] = (float)(rgb[i] / peak);
}

static void make_targets(State *s) {
  s3_target_init(&s->scene, s->w, s->h, 1, 4);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->quality = ctx->quality;
  s->w = ctx->w;
  s->h = ctx->h;
  s->az = 0;
  s->el = 0.1;
  s->dist = 1;
  s->drawn_generation = -1;
  s->film_prog = s3_program(FILM_VERTEX, FILM_FRAGMENT, 1);
  s->wire_prog = s3_program(WIRE_VERTEX, WIRE_FRAGMENT, 1);
  s->finish_prog = s3_pass_program(FINISH_FRAGMENT);
  make_targets(s);
  s3_bloom_init(&s->bloom, s->w, s->h);
  apply_look(s);

  const Params *p = &ctx->params;
  Settings st;
  st.frame = P_is(p, "frame", "saddle") ? F_SADDLE : P_is(p, "frame", "helix") ? F_HELIX : F_RINGS;
  st.reach = P_num(p, "reach");
  st.ratio = P_num(p, "ratio");
  st.tilt = P_num(p, "tilt");
  st.period = P_num(p, "period");
  st.flow = P_num(p, "flow");
  st.mesh = P_num(p, "mesh");
  st.thickness = P_num(p, "thickness");
  st.drain = P_num(p, "drain");
  film_init(&s->film, ctx->seed, &st, ctx->timestep);
  uint32_t sd = ctx->seed;
  s->swirl_offset[0] = (float)((sd % 251) * 0.37);
  s->swirl_offset[1] = (float)(((sd >> 8) % 241) * 0.41);
  s->swirl_offset[2] = (float)(((sd >> 16) % 239) * 0.43);
  s->dirty = 1;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  film_step(&s->film);
  s->dirty = 1;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  int w = c->w, h = c->h;
  Film *film = &s->film;
  if (s->dirty) {
    sync(s);
    s->dirty = 0;
  }
  double t = f->time + f->alpha * f->dt;
  double sway = P_num(p, "sway") * M_PI / 180;
  double az = s->az + sway * sin(TAU * fmod(t / SWAY_AZ, 1));
  double el = fmax(-1.45, fmin(1.45, s->el + 0.3 * sway * sin(TAU * fmod(t / SWAY_EL, 1))));
  double ce = cos(el), se = sin(el), ca = cos(az), sa = sin(az);
  double ox = ce * sa, oy = se, oz = ce * ca;
  double rx = ca, rz = -sa;
  double ux = -se * sa, uy = ce, uz = -se * ca;

  S3Camera cam;
  s3_camera_init(&cam, FOV, (double)w / h, 0.1, 200);
  double aspect = cam.aspect, tn = tan(FOV * M_PI / 360), fit = 0;
  for (int q = 0; q < film->nparts; q++) {
    const FMesh *m = film->parts[q];
    for (int k = 0; k < m->nb; k += 2) {
      const double *ps = m->pos + 3 * m->b_index[k];
      double toward = ps[0] * ox + ps[1] * oy + ps[2] * oz;
      double sx = fabs(ps[0] * rx + ps[2] * rz) + 2 * WIRE_RADIUS;
      double sy = fabs(ps[0] * ux + ps[1] * uy + ps[2] * uz) + 2 * WIRE_RADIUS;
      fit = fmax(fit, toward + fmax(sx / (tn * aspect), sy / tn) / FILL);
    }
  }
  double d = s->dist * fit;
  float eye[3], target[3] = {0, 0, 0}, up[3] = {0, 1, 0};
  s3_v3_set(eye, d * ox, d * oy, d * oz);
  s3_camera_look(&cam, eye, target, up);
  S3Mat identity = s3_identity();

  static const float BLACK[3] = {0, 0, 0};
  s3_target_begin(&s->scene, BLACK);
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_LEQUAL);

  /* wires: opaque, FrontSide */
  glDisable(GL_BLEND);
  glDepthMask(GL_TRUE);
  glEnable(GL_CULL_FACE);
  glCullFace(GL_BACK);
  glFrontFace(GL_CCW);
  GLuint wp = s->wire_prog;
  glUseProgram(wp);
  s3_set_matrices(wp, &cam, identity);
  glUniform3f(glGetUniformLocation(wp, "uMetal"), 0.9f, 0.93f, 1.0f);
  glUniform3fv(glGetUniformLocation(wp, "uLight"), 1, s->light);
  for (int q = 0; q < s->ndrawn; q++)
    for (int l = 0; l < s->drawn[q].nwires; l++) {
      glBindVertexArray(s->drawn[q].wvao[l]);
      glDrawElements(GL_TRIANGLES, s->drawn[q].wnidx[l], GL_UNSIGNED_INT, 0);
    }

  /* film: DoubleSide, AdditiveBlending, no depth write */
  glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFuncSeparate(GL_SRC_ALPHA, GL_ONE, GL_ONE, GL_ONE);
  GLuint fp = s->film_prog;
  glUseProgram(fp);
  s3_set_matrices(fp, &cam, identity);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->table);
  glUniform1i(glGetUniformLocation(fp, "uTable"), 0);
  glUniform1f(glGetUniformLocation(fp, "uPathMax"), (float)FILM_PATH_MAX);
  glUniform1f(glGetUniformLocation(fp, "uIndex"), (float)FILM_INDEX);
  glUniform1f(glGetUniformLocation(fp, "uPresence"), (float)film_presence(film));
  glUniform1f(glGetUniformLocation(fp, "uGain"), (float)P_num(p, "exposure"));
  glUniform1f(glGetUniformLocation(fp, "uSwirl"), (float)P_num(p, "swirl"));
  glUniform1f(glGetUniformLocation(fp, "uDetail"), 1.5f);
  double turn_a = TAU * fmod(t / SWIRL_LOOP, 1), turn_b = TAU * fmod(t / SWIRL_DRIFT, 1);
  glUniform4f(glGetUniformLocation(fp, "uTurn"), (float)cos(turn_a), (float)sin(turn_a), (float)(1.4 * cos(turn_b)),
              (float)(1.4 * sin(turn_b)));
  glUniform3fv(glGetUniformLocation(fp, "uOffset"), 1, s->swirl_offset);
  glUniform1i(glGetUniformLocation(fp, "uOctaves"), c->quality == Q_LOW ? 1 : 2);
  for (int q = 0; q < s->ndrawn; q++) {
    glBindVertexArray(s->drawn[q].vao);
    glDrawElements(GL_TRIANGLES, s->drawn[q].nidx, GL_UNSIGNED_INT, 0);
  }
  glBindVertexArray(0);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  s3_target_end(&s->scene);

  if (c->quality != Q_LOW) s3_bloom_apply(&s->bloom, s->scene.tex, s->scene.fbo, w, h, 0.05, 0.35, 0.0);
  GLuint fin = s->finish_prog;
  glUseProgram(fin);
  glUniform3fv(glGetUniformLocation(fin, "uGround"), 1, GROUND);
  glUniform1f(glGetUniformLocation(fin, "uAspect"), (float)aspect);
  glUniform1f(glGetUniformLocation(fin, "uVignette"), 0.34f);
  glUniform1f(glGetUniformLocation(fin, "uFrame"), (float)f->frame);
  s3_pass(fin, glGetUniformLocation(fin, "tDiffuse"), s->scene.tex, ss_screen_fbo, w, h);
  glDepthMask(GL_TRUE);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->quality = ctx->quality;   /* onQuality → applyLook(): octaves and bloom, read in render */
  if (ctx->w != s->w || ctx->h != s->h) {
    s->w = ctx->w;
    s->h = ctx->h;
    make_targets(s);
    s3_bloom_resize(&s->bloom, s->w, s->h);
  }
}

static void destroy(void *vs) {
  State *s = vs;
  release_drawn(s);
  film_free(&s->film);
  glDeleteProgram(s->film_prog);
  glDeleteProgram(s->wire_prog);
  glDeleteProgram(s->finish_prog);
  glDeleteTextures(1, &s->table);
  s3_target_free(&s->scene);
  s3_bloom_destroy(&s->bloom);
}

const ArtDesc ART = {
    .id = "023",
    .slug = "least-area",
    .title = "Least Area",
    .title_ko = "가장 작은 넓이",
    .statement =
        "Surface tension has never been seen. What is seen is a film of soapy water a few hundred nanometres "
        "thick, pulled equally in every direction within itself, and therefore always trying to be less. Hung "
        "on a wire, it cannot shrink to nothing; it settles for the smallest surface the wire allows, and that "
        "surface has a strict character: at every point it curves one way exactly as much as it curves the "
        "other. Between two rings this is the catenoid, a waist. Draw the rings apart and the waist narrows, "
        "and at a separation of 1.3255 radii something happens that no gradual change announces \xe2\x80\x94 there "
        "is no longer any surface of that kind to be had. The film does not stretch; it lets go, and each ring "
        "keeps a flat disc. Nothing in the picture is the force. There is the wire, and there is the thing that "
        "the force acts on, which shows where it is by its shape and how thick it is by its colour.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
