/*
 * 001 Strange Attractor — port of gallery/src/artworks/001-strange-attractor (v1.0.0).
 * Renderer: three.js in the gallery, rebuilt on ss3d.h. Lorenz trajectories
 * integrated with RK4 in double precision on the CPU; trails are instanced
 * screen-space quads drawn additively into a half-float target, then
 * Compress → UnrealBloom → OutputPass (ACES filmic, sRGB) → Finish.
 */
#include "../core/ss.h"
#include "../core/ss3d.h"

#include <stdlib.h>
#include <string.h>

#define MAX_H 0.004
#define TIME_PER_FRAME 0.008
#define FADE_IN_FRAMES 90
#define FADE_OUT_FRAMES 240

static const double QUALITY_TRACERS[3] = {0.45, 0.7, 1};

static const char *TRAIL_VERTEX =
    "in vec2 corner;\n"
    "in vec3 posA;\n"
    "in vec3 posB;\n"
    "\n"
    "uniform int uN;\n"
    "uniform int uM;\n"
    "uniform int uHead;\n"
    "uniform int uFilled;\n"
    "uniform int uDust;\n"
    "uniform int uColorMode;\n"
    "uniform vec2 uHalfRes;\n"
    "uniform float uWidth;\n"
    "uniform float uRefDepth;\n"
    "uniform float uIntensity;\n"
    "uniform float uFade;\n"
    "uniform float uSpeedRef;\n"
    "uniform float uWingRef;\n"
    "uniform float uHeightRef;\n"
    "uniform sampler2D uLut;\n"
    "\n"
    "out vec3 vColor;\n"
    "out vec2 vEdge;   // x: signed distance across (px), y: half width (px)\n"
    "out vec2 vDisc;\n"
    "\n"
    "void main() {\n"
    "  int slot = gl_InstanceID / uN;\n"
    "  int tracer = gl_InstanceID - slot * uN;\n"
    "  int age = (uHead - slot - 1 + 2 * uM) % uM;\n"
    "  vColor = vec3(0.0);\n"
    "  vEdge = vec2(0.0, 1.0);\n"
    "  vDisc = vec2(0.0);\n"
    "  gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "  // The segment that would join the newest point to the oldest, and\n"
    "  // segments that have not been written yet, are discarded.\n"
    "  if (slot == uHead || age >= uFilled - 1) return;\n"
    "\n"
    "  vec4 a = projectionMatrix * modelViewMatrix * vec4(posA, 1.0);\n"
    "  vec4 b = projectionMatrix * modelViewMatrix * vec4(posB, 1.0);\n"
    "  if (a.w < 0.05 || b.w < 0.05) return;\n"
    "\n"
    "  float life = 1.0 - float(age) / float(uM - 1);\n"
    "\n"
    "  float t;\n"
    "  if (uColorMode == 0) {\n"
    "    t = float(tracer) / float(max(1, uN - 1));\n"
    "  } else if (uColorMode == 1) {\n"
    "    t = pow(clamp(length(posB - posA) / uSpeedRef, 0.0, 1.0), 0.7);\n"
    "  } else if (uColorMode == 2) {\n"
    "    t = smoothstep(-uWingRef, uWingRef, posA.x);\n"
    "  } else {\n"
    "    t = clamp(posA.z / uHeightRef, 0.0, 1.0);\n"
    "  }\n"
    "  vec3 tint = texture(uLut, vec2(mix(0.06, 0.97, t), 0.5)).rgb;\n"
    "\n"
    "  vec4 p = mix(a, b, corner.x);\n"
    "  float depth = p.w / uRefDepth;\n"
    "  float w = uWidth * clamp(1.0 / depth, 0.55, 2.6);\n"
    "  float envelope = pow(life, 1.7) + 1.6 * smoothstep(0.965, 1.0, life);\n"
    "  float haze = mix(1.3, 0.5, smoothstep(0.72, 1.3, depth));\n"
    "  vColor = tint * (uIntensity * uFade * envelope * haze);\n"
    "\n"
    "  if (uDust == 1) {\n"
    "    float r = w * 0.9 + 0.75;\n"
    "    vec2 d = vec2(corner.x * 2.0 - 1.0, corner.y);\n"
    "    vDisc = d;\n"
    "    vEdge = vec2(0.0, 1.0);\n"
    "    a.xy += d * r / uHalfRes * a.w;\n"
    "    gl_Position = a;\n"
    "    return;\n"
    "  }\n"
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
    "uniform int uDust;\n"
    "in vec3 vColor;\n"
    "in vec2 vEdge;\n"
    "in vec2 vDisc;\n"
    "out vec4 outColor;\n"
    "\n"
    "void main() {\n"
    "  float mask;\n"
    "  if (uDust == 1) {\n"
    "    float r = length(vDisc);\n"
    "    mask = smoothstep(1.0, 0.35, r);\n"
    "  } else {\n"
    "    // Lines thinner than a pixel keep their energy instead of aliasing.\n"
    "    float coverage = min(1.0, vEdge.y * 2.0);\n"
    "    mask = coverage * (1.0 - smoothstep(max(vEdge.y, 0.5) - 0.5, max(vEdge.y, 0.5) + 0.5, abs(vEdge.x)));\n"
    "  }\n"
    "  outColor = vec4(vColor * mask, 1.0);\n"
    "}\n";

static const char *HEAD_VERTEX =
    "uniform int uN;\n"
    "uniform float uSize;\n"
    "uniform float uRefDepth;\n"
    "uniform float uIntensity;\n"
    "uniform float uFade;\n"
    "uniform sampler2D uLut;\n"
    "out vec3 vColor;\n"
    "\n"
    "void main() {\n"
    "  vec4 p = projectionMatrix * modelViewMatrix * vec4(position, 1.0);\n"
    "  float t = float(gl_VertexID) / float(max(1, uN - 1));\n"
    "  vec3 tint = texture(uLut, vec2(mix(0.06, 0.97, t), 0.5)).rgb;\n"
    "  float depth = max(0.05, p.w / uRefDepth);\n"
    "  vColor = mix(tint, vec3(1.0), 0.45) * uIntensity * uFade * mix(1.3, 0.5, smoothstep(0.72, 1.3, depth));\n"
    "  gl_PointSize = uSize * clamp(1.0 / depth, 0.55, 2.6);\n"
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
    {"sigma", P_NUM, 10},     {"rho", P_NUM, 28},         {"beta", P_NUM, 2.667},
    {"tracers", P_NUM, 480},  {"spread", P_NUM, 0.02},    {"trail", P_NUM, 520},
    {"style", P_STR, 0, "silk"}, {"color", P_STR, 0, "velocity"}, {"palette", P_STR, 0, "ember"},
    {"width", P_NUM, 1.1},    {"glow", P_NUM, 0.6},       {"speed", P_NUM, 1},
    {"orbit", P_NUM, 3},      {"cycle", P_NUM, 150},
};

static const RefDef REFS[] = {
    {196312, ""},
    {271828, "rho=99.65 palette=glacier tracers=240 trail=900 width=1.3"},
    {314159, "color=wing palette=prism tracers=900 trail=360 glow=0.45"},
    {161803, "style=dust palette=silver tracers=2000 trail=60 glow=0.4 width=1.6"},
    {141421, "rho=22.4 palette=gilt spread=1.2 tracers=700 trail=700 cycle=90"},
    {577215, "color=thread palette=rose spread=0.08 tracers=600 trail=700 cycle=20"},
};
/* Each reference's curated view {az, el, dist, frame} (meta.references[].view
 * and .frame). The gallery applies the view at that frame, so the orbit is
 * wound back to frame 0 to arrive at the curated camera on time. */
static const double REF_VIEWS[][4] = {
    {-1.3, 0.15, 4.2, 2400}, {-1.25, 0.22, 4.2, 2600}, {-0.9, 0.5, 4.4, 2700},
    {-1.3, 0.2, 3.9, 3000},  {-1.2, 0.18, 3.6, 4200},  {-1.0, 0.3, 4.0, 800},
};
static const double DEFAULT_VIEW[4] = {-1.15, 0.24, 4.2, 0};

typedef struct {
  const ArtCtx *ctx;
  Quality quality;
  int w, h;

  /* simulation */
  double sigma, rho, beta;
  int n, m;
  double *state;
  float *trail;
  int head, filled;
  double model_time;
  int cycle_index, cycle_frame;
  double fade;
  double origin[3];
  double az, el, dist;

  /* look */
  int dust, comets, color_mode, bloom_on;
  double intensity, head_intensity, speed_ref, wing_ref, height_ref, bloom_strength;
  double radius, group_z;
  float bg[3];

  /* GL */
  GLuint lut;
  GLuint trail_prog, head_prog, compress_prog, finish_prog;
  GLuint trail_vao, corner_vbo, corner_ibo, trail_vbo;
  GLuint head_vao, head_vbo;
  S3Target scene, ping, pong;
  S3Bloom bloom;
  S3Output output;
} State;

/* ───────────────────────────── simulation ─────────────────────────────── */

static void lz_derivative(const State *s, double x, double y, double z, double *o) {
  o[0] = s->sigma * (y - x);
  o[1] = x * (s->rho - z) - y;
  o[2] = x * y - s->beta * z;
}

static void lz_step(const State *s, double *st, int count, double h) {
  double half = h * 0.5, sixth = h / 6, k1[3], k2[3], k3[3], k4[3];
  for (int i = 0; i < count; i++) {
    double *p = st + i * 3;
    double x = p[0], y = p[1], z = p[2];
    lz_derivative(s, x, y, z, k1);
    lz_derivative(s, x + half * k1[0], y + half * k1[1], z + half * k1[2], k2);
    lz_derivative(s, x + half * k2[0], y + half * k2[1], z + half * k2[2], k3);
    lz_derivative(s, x + h * k3[0], y + h * k3[1], z + h * k3[2], k4);
    p[0] = x + sixth * (k1[0] + 2 * k2[0] + 2 * k3[0] + k4[0]);
    p[1] = y + sixth * (k1[1] + 2 * k2[1] + 2 * k3[1] + k4[1]);
    p[2] = z + sixth * (k1[2] + 2 * k2[2] + 2 * k3[2] + k4[2]);
  }
}

static double framing_radius(double rho, double beta) {
  double r = fmax(1.5, rho - 1);
  return fmax(2.4 * sqrt(fmax(0.1, beta) * r), 0.95 * r);
}

static int is_chaotic(const State *s) {
  if (s->sigma <= s->beta + 1) return 0;
  return s->rho > (s->sigma * (s->sigma + s->beta + 3)) / (s->sigma - s->beta - 1);
}

static void upload_all(State *s) {
  glBindBuffer(GL_ARRAY_BUFFER, s->trail_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, (GLsizeiptr)(s->m + 1) * s->n * 3 * sizeof(float), s->trail);
}

static void write_slot(State *s, int upload) {
  int stride = s->n * 3, base = s->head * stride;
  for (int i = 0; i < stride; i++) s->trail[base + i] = (float)s->state[i];
  if (s->head == 0) memcpy(s->trail + s->m * stride, s->trail, stride * sizeof(float));
  if (upload) {
    glBindBuffer(GL_ARRAY_BUFFER, s->trail_vbo);
    glBufferSubData(GL_ARRAY_BUFFER, (GLsizeiptr)base * sizeof(float), stride * sizeof(float), s->trail + base);
    if (s->head == 0)
      glBufferSubData(GL_ARRAY_BUFFER, (GLsizeiptr)s->m * stride * sizeof(float), stride * sizeof(float),
                      s->trail + s->m * stride);
  }
  glBindBuffer(GL_ARRAY_BUFFER, s->head_vbo);
  glBufferSubData(GL_ARRAY_BUFFER, 0, stride * sizeof(float), s->trail + base);
}

static void begin_cycle(State *s) {
  Rng rng;
  rng_init(&rng, ss_hash32(s->ctx->seed + (uint32_t)s->cycle_index * 0x9e3779b9u));
  double a = sqrt(fmax(0.1, s->beta) * fmax(1, s->rho - 1));
  double start[3];
  start[0] = rng_range(&rng, -1, 1) * a;
  start[1] = rng_range(&rng, -1, 1) * a;
  start[2] = (s->rho - 1) * rng_range(&rng, 0.55, 1.25);
  int burn = is_chaotic(s) ? rng_int(&rng, 700, 3200) : rng_int(&rng, 20, 120);
  for (int i = 0; i < burn; i++) lz_step(s, start, 1, MAX_H);
  if (!isfinite(start[0] + start[1] + start[2])) {
    start[0] = a;
    start[1] = a + 1;
    start[2] = s->rho - 1;
  }
  memcpy(s->origin, start, sizeof start);

  double u = rng_range(&rng, -1, 1);
  double phi = rng_range(&rng, 0, M_PI * 2);
  double sn = sqrt(1 - u * u);
  double dir[3] = {sn * cos(phi), sn * sin(phi), u};
  double spread = P_num(&s->ctx->params, "spread");
  for (int i = 0; i < s->n; i++) {
    double offset = s->n > 1 ? ((double)i / (s->n - 1) - 0.5) * spread : 0;
    for (int k = 0; k < 3; k++) s->state[i * 3 + k] = start[k] + dir[k] * offset;
  }
  s->head = 0;
  s->filled = 1;
  s->cycle_frame = 0;
  s->fade = 0;
  write_slot(s, 0);
  upload_all(s);
}

static void release_geometry(State *s) {
  if (s->trail_vbo) glDeleteBuffers(1, &s->trail_vbo);
  if (s->head_vbo) glDeleteBuffers(1, &s->head_vbo);
  if (s->trail_vao) glDeleteVertexArrays(1, &s->trail_vao);
  if (s->head_vao) glDeleteVertexArrays(1, &s->head_vao);
  s->trail_vbo = s->head_vbo = s->trail_vao = s->head_vao = 0;
  free(s->state);
  free(s->trail);
  s->state = NULL;
  s->trail = NULL;
}

static void allocate(State *s, int n, int m) {
  release_geometry(s);
  s->n = n;
  s->m = m;
  s->state = calloc((size_t)n * 3, sizeof(double));
  s->trail = calloc((size_t)(m + 1) * n * 3, sizeof(float));

  glGenVertexArrays(1, &s->trail_vao);
  glBindVertexArray(s->trail_vao);
  glBindBuffer(GL_ARRAY_BUFFER, s->corner_vbo);
  GLint lc = glGetAttribLocation(s->trail_prog, "corner");
  glEnableVertexAttribArray(lc);
  glVertexAttribPointer(lc, 2, GL_FLOAT, GL_FALSE, 0, (void *)0);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, s->corner_ibo);
  glGenBuffers(1, &s->trail_vbo);
  glBindBuffer(GL_ARRAY_BUFFER, s->trail_vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(m + 1) * n * 3 * sizeof(float), NULL, GL_DYNAMIC_DRAW);
  GLint la = glGetAttribLocation(s->trail_prog, "posA"), lb = glGetAttribLocation(s->trail_prog, "posB");
  glEnableVertexAttribArray(la);
  glVertexAttribPointer(la, 3, GL_FLOAT, GL_FALSE, 12, (void *)0);
  glVertexAttribDivisor(la, 1);
  glEnableVertexAttribArray(lb);
  glVertexAttribPointer(lb, 3, GL_FLOAT, GL_FALSE, 12, (void *)((size_t)n * 12));
  glVertexAttribDivisor(lb, 1);

  glGenVertexArrays(1, &s->head_vao);
  glBindVertexArray(s->head_vao);
  glGenBuffers(1, &s->head_vbo);
  glBindBuffer(GL_ARRAY_BUFFER, s->head_vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)n * 3 * sizeof(float), NULL, GL_DYNAMIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 12, (void *)0);
  glBindVertexArray(0);
}

/* this.reset() */
static void reset(State *s) {
  const Params *p = &s->ctx->params;
  s->sigma = P_num(p, "sigma");
  s->rho = P_num(p, "rho");
  s->beta = P_num(p, "beta");
  int n = (int)fmax(1, floor(P_num(p, "tracers") * QUALITY_TRACERS[s->quality] + 0.5));
  int m = (int)fmax(8, floor(P_num(p, "trail") + 0.5));
  if (n != s->n || m != s->m) allocate(s, n, m);
  s->cycle_index = 0;
  s->model_time = 0;
  begin_cycle(s);
}

/* applyLook() */
static void apply_look(State *s) {
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s3_hex_linear(pal->background, s->bg);
  s->dust = P_is(p, "style", "dust");
  s->comets = P_is(p, "style", "comets");
  static const char *MODES[] = {"thread", "velocity", "wing", "height"};
  s->color_mode = 0;
  for (int i = 0; i < 4; i++)
    if (P_is(p, "color", MODES[i])) s->color_mode = i;
  int n = s->n > 1 ? s->n : 1;
  double energy = pow(480.0 / n, 0.62);
  s->intensity = (s->dust ? 0.06 : 0.055) * energy;
  double rho = P_num(p, "rho");
  s->speed_ref = 1.5 * pow(rho, 1.5) * TIME_PER_FRAME * P_num(p, "speed");
  s->wing_ref = 0.6 * sqrt(fmax(0.1, P_num(p, "beta")) * fmax(1, rho - 1));
  s->height_ref = 1.85 * rho;
  s->head_intensity = 0.35 * pow(480.0 / n, 0.4);
  s->bloom_strength = 0.42 * P_num(p, "glow");
  s->bloom_on = P_num(p, "glow") > 0.001 && s->quality != Q_LOW;
  s->radius = framing_radius(rho, P_num(p, "beta"));
  s->group_z = (-0.9 * (rho - 1)) / s->radius;
}

static void make_targets(State *s) {
  s3_target_init(&s->scene, s->w, s->h, 0, 0);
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
  s->az = s3_orbit_step(view[0], -P_num(&ctx->params, "orbit"), view[3] * ctx->timestep);
  s->el = view[1];
  s->dist = view[2];

  const Palette *pal = ss_palette(P_str(&ctx->params, "palette"));
  s->lut = s3_srgb_lut(pal->stops, pal->nstops);
  s->trail_prog = s3_program(TRAIL_VERTEX, TRAIL_FRAGMENT, 1);
  s->head_prog = s3_program(HEAD_VERTEX, HEAD_FRAGMENT, 1);
  s->compress_prog = s3_pass_program(COMPRESS_FRAGMENT);
  s->finish_prog = s3_pass_program(FINISH_FRAGMENT);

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
  apply_look(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  const Params *p = &s->ctx->params;
  double total = TIME_PER_FRAME * P_num(p, "speed");
  int substeps = (int)fmax(1, ceil(total / MAX_H));
  double h = total / substeps;
  for (int k = 0; k < substeps; k++) lz_step(s, s->state, s->n, h);
  s->model_time += total;

  for (int i = 0; i < s->n * 3; i += 3) {
    double mag = fabs(s->state[i]) + fabs(s->state[i + 1]) + fabs(s->state[i + 2]);
    if (!(mag < 1e5)) memcpy(s->state + i, s->origin, sizeof s->origin);
  }

  s->head = (s->head + 1) % s->m;
  s->filled = s->filled + 1 < s->m ? s->filled + 1 : s->m;
  write_slot(s, 1);
  s->cycle_frame++;

  double cycle_seconds = P_num(p, "cycle");
  long cycle_frames = (long)floor(cycle_seconds / f->dt + 0.5);
  double fade = fmin(1, (double)s->cycle_frame / FADE_IN_FRAMES);
  if (cycle_seconds > 0) {
    fade = fmin(fade, fmax(0, (double)(cycle_frames - s->cycle_frame) / FADE_OUT_FRAMES));
    if (s->cycle_frame >= cycle_frames) {
      s->cycle_index++;
      begin_cycle(s);
      fade = 0;
    }
  }
  s->fade = fade * fade * (3 - 2 * fade);

  s->az = s3_orbit_step(s->az, P_num(p, "orbit"), f->dt);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  int w = c->w, h = c->h;
  double t = f->time + f->alpha * f->dt;
  double orbit = P_num(p, "orbit") * M_PI / 180;
  double az = s->az + orbit * f->alpha * f->dt;
  double el = fmax(-1.45, fmin(1.45, s->el + (orbit != 0 ? 0.07 * sin(t * 0.045) : 0)));

  S3Camera cam;
  s3_camera_init(&cam, 30, (double)w / h, 0.05, 100);
  double fit = fmax(1, 1.05 / cam.aspect);
  double d = s->dist * fit;
  float eye[3], target[3] = {0, 0, 0}, up[3] = {0, 0, 1};
  s3_orbit_zup(az, el, d, eye);
  s3_camera_look(&cam, eye, target, up);
  S3Mat model = s3_mul(s3_translate(0, 0, s->group_z), s3_scale(1 / s->radius, 1 / s->radius, 1 / s->radius));

  /* RenderPass */
  s3_target_begin(&s->scene, s->bg);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glDisable(GL_CULL_FACE);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ONE, GL_ONE);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);

  GLuint tp = s->trail_prog;
  glUseProgram(tp);
  s3_set_matrices(tp, &cam, model);
#define U1I(prog, name, v) glUniform1i(glGetUniformLocation(prog, name), v)
#define U1F(prog, name, v) glUniform1f(glGetUniformLocation(prog, name), (float)(v))
  U1I(tp, "uN", s->n);
  U1I(tp, "uM", s->m);
  U1I(tp, "uHead", s->head);
  U1I(tp, "uFilled", s->filled);
  U1I(tp, "uDust", s->dust);
  U1I(tp, "uColorMode", s->color_mode);
  glUniform2f(glGetUniformLocation(tp, "uHalfRes"), w / 2.0f, h / 2.0f);
  U1F(tp, "uWidth", P_num(p, "width") * c->dpr);
  U1F(tp, "uRefDepth", d);
  U1F(tp, "uIntensity", s->intensity);
  U1F(tp, "uFade", s->fade);
  U1F(tp, "uSpeedRef", s->speed_ref);
  U1F(tp, "uWingRef", s->wing_ref);
  U1F(tp, "uHeightRef", s->height_ref);
  U1I(tp, "uLut", 0);
  glBindVertexArray(s->trail_vao);
  glDrawElementsInstanced(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0, s->n * s->m);

  if (s->comets) {
    GLuint hp = s->head_prog;
    glUseProgram(hp);
    s3_set_matrices(hp, &cam, model);
    U1I(hp, "uN", s->n);
    U1F(hp, "uSize", P_num(p, "width") * c->dpr * 5.5);
    U1F(hp, "uRefDepth", d);
    U1F(hp, "uIntensity", s->head_intensity);
    U1F(hp, "uFade", s->fade);
    U1I(hp, "uLut", 0);
    glEnable(GL_PROGRAM_POINT_SIZE);
    glBindVertexArray(s->head_vao);
    glDrawArrays(GL_POINTS, 0, s->n);
    glDisable(GL_PROGRAM_POINT_SIZE);
  }
  glBindVertexArray(0);
  glDisable(GL_BLEND);

  /* Compress → Bloom → Output → Finish */
  glUseProgram(s->compress_prog);
  U1F(s->compress_prog, "uKnee", 1.25);
  s3_pass(s->compress_prog, glGetUniformLocation(s->compress_prog, "tDiffuse"), s->scene.tex, s->ping.fbo, w, h);
  if (s->bloom_on) s3_bloom_apply(&s->bloom, s->ping.tex, s->ping.fbo, w, h, s->bloom_strength, 0.55, 0.0);
  s3_output(&s->output, s->ping.tex, s->pong.fbo, w, h, S3_TONE_ACES, 1.0);
  glUseProgram(s->finish_prog);
  U1F(s->finish_prog, "uVignette", 0.32);
  U1F(s->finish_prog, "uFrame", (double)f->frame);
  s3_pass(s->finish_prog, glGetUniformLocation(s->finish_prog, "tDiffuse"), s->pong.tex, ss_screen_fbo, w, h);
#undef U1I
#undef U1F
  glDepthMask(GL_TRUE);
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  if (ctx->quality != s->quality) {   /* onQuality → reset() */
    s->quality = ctx->quality;
    reset(s);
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
  glDeleteBuffers(1, &s->corner_vbo);
  glDeleteBuffers(1, &s->corner_ibo);
  glDeleteProgram(s->trail_prog);
  glDeleteProgram(s->head_prog);
  glDeleteProgram(s->compress_prog);
  glDeleteProgram(s->finish_prog);
  glDeleteTextures(1, &s->lut);
  s3_target_free(&s->scene);
  s3_target_free(&s->ping);
  s3_target_free(&s->pong);
  s3_bloom_destroy(&s->bloom);
  s3_output_destroy(&s->output);
}

const ArtDesc ART = {
    .id = "001",
    .slug = "strange-attractor",
    .title = "Strange Attractor",
    .title_ko = "기이한 끌개",
    .statement =
        "In 1963 the meteorologist Edward Lorenz reduced convection in the atmosphere to three ordinary "
        "equations and found that he could not predict them. Two states that differ by less than anything "
        "measurable end up in entirely different places \xe2\x80\x94 and yet both remain, forever, on the same "
        "delicate surface. This work lets that surface draw itself. Nothing in it is random after the first "
        "instant; what looks like freedom is arithmetic.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
