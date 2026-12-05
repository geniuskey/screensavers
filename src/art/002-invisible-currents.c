/*
 * 002 Invisible Currents — port of gallery/src/artworks/002-invisible-currents.
 * Renderer: transform-feedback particle advection through a curl-noise field,
 * deposited as instanced line segments into a decaying RGBA16F exposure buffer.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#define MAX_VORTICES 6
#define Z_PERIOD 64
#define STEP 0.004
#define MARGIN 1.08
#define LIFE_MIN 240.0
#define LIFE_MAX 660.0

#define FIELD_GLSL \
    "\n" \
    "uniform uint uSeed;\n" \
    "uniform float uScale;\n" \
    "uniform float uDetail;\n" \
    "uniform float uZ;\n" \
    "uniform vec2 uOffset;\n" \
    "uniform int uVortexCount;\n" \
    "uniform vec4 uVortex[6];\n" \
    "uniform vec2 uStirPos;\n" \
    "uniform vec2 uStirVel;\n" \
    "\n" \
    "uvec3 pcg3d(uvec3 v) {\n" \
    "  v = v * 1664525u + 1013904223u;\n" \
    "  v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;\n" \
    "  v ^= v >> 16u;\n" \
    "  v.x += v.y * v.z; v.y += v.z * v.x; v.z += v.x * v.y;\n" \
    "  return v;\n" \
    "}\n" \
    "\n" \
    "vec3 lattice(ivec3 c) {\n" \
    "  c.z = c.z % 64;\n" \
    "  if (c.z < 0) c.z += 64;\n" \
    "  uvec3 h = pcg3d(uvec3(c) + uvec3(uSeed, uSeed * 3u + 7u, uSeed * 5u + 13u));\n" \
    "  return vec3(h >> 8u) * (2.0 / 16777215.0) - 1.0;\n" \
    "}\n" \
    "\n" \
    "// Gradient noise with exact derivatives: returns (value, d/dx, d/dy, d/dz).\n" \
    "vec4 noised(vec3 x) {\n" \
    "  vec3 i = floor(x);\n" \
    "  vec3 f = x - i;\n" \
    "  vec3 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n" \
    "  vec3 du = 30.0 * f * f * (f * (f - 2.0) + 1.0);\n" \
    "  ivec3 c = ivec3(i);\n" \
    "  vec3 ga = lattice(c);\n" \
    "  vec3 gb = lattice(c + ivec3(1, 0, 0));\n" \
    "  vec3 gc = lattice(c + ivec3(0, 1, 0));\n" \
    "  vec3 gd = lattice(c + ivec3(1, 1, 0));\n" \
    "  vec3 ge = lattice(c + ivec3(0, 0, 1));\n" \
    "  vec3 gf = lattice(c + ivec3(1, 0, 1));\n" \
    "  vec3 gg = lattice(c + ivec3(0, 1, 1));\n" \
    "  vec3 gh = lattice(c + ivec3(1, 1, 1));\n" \
    "  float va = dot(ga, f);\n" \
    "  float vb = dot(gb, f - vec3(1.0, 0.0, 0.0));\n" \
    "  float vc = dot(gc, f - vec3(0.0, 1.0, 0.0));\n" \
    "  float vd = dot(gd, f - vec3(1.0, 1.0, 0.0));\n" \
    "  float ve = dot(ge, f - vec3(0.0, 0.0, 1.0));\n" \
    "  float vf = dot(gf, f - vec3(1.0, 0.0, 1.0));\n" \
    "  float vg = dot(gg, f - vec3(0.0, 1.0, 1.0));\n" \
    "  float vh = dot(gh, f - vec3(1.0, 1.0, 1.0));\n" \
    "  float value = va + u.x * (vb - va) + u.y * (vc - va) + u.z * (ve - va)\n" \
    "    + u.x * u.y * (va - vb - vc + vd) + u.y * u.z * (va - vc - ve + vg)\n" \
    "    + u.z * u.x * (va - vb - ve + vf) + u.x * u.y * u.z * (-va + vb + vc - vd + ve - vf - vg + vh);\n" \
    "  vec3 deriv = ga + u.x * (gb - ga) + u.y * (gc - ga) + u.z * (ge - ga)\n" \
    "    + u.x * u.y * (ga - gb - gc + gd) + u.y * u.z * (ga - gc - ge + gg)\n" \
    "    + u.z * u.x * (ga - gb - ge + gf) + u.x * u.y * u.z * (-ga + gb + gc - gd + ge - gf - gg + gh)\n" \
    "    + du * (vec3(vb, vc, ve) - va\n" \
    "      + u.yzx * vec3(va - vb - vc + vd, va - vc - ve + vg, va - vb - ve + vf)\n" \
    "      + u.zxy * vec3(va - vb - ve + vf, va - vb - vc + vd, va - vc - ve + vg)\n" \
    "      + u.yzx * u.zxy * (-va + vb + vc - vd + ve - vf - vg + vh));\n" \
    "  return vec4(value, deriv);\n" \
    "}\n" \
    "\n" \
    "// v = curl(psi): exactly divergence-free.\n" \
    "vec2 velocity(vec2 p, float z) {\n" \
    "  vec2 q = p * uScale + uOffset;\n" \
    "  vec4 n1 = noised(vec3(q, z));\n" \
    "  vec4 n2 = noised(vec3(q * 2.07 + 31.7, z + 17.0));\n" \
    "  vec2 g = n1.yz + uDetail * n2.yz;\n" \
    "  vec2 v = vec2(g.y, -g.x) * 1.7;\n" \
    "  for (int i = 0; i < 6; i++) {\n" \
    "    if (i >= uVortexCount) break;\n" \
    "    vec2 r = p - uVortex[i].xy;\n" \
    "    v += uVortex[i].z * vec2(-r.y, r.x) / (dot(r, r) + uVortex[i].w);\n" \
    "  }\n" \
    "  vec2 rs = p - uStirPos;\n" \
    "  v += uStirVel * exp(-dot(rs, rs) / 0.045);\n" \
    "  return v;\n" \
    "}\n" \
    "\n" \
    ""

static const char *UPDATE_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec4 aState; // x, y, age, life\n"
    "uniform float uStep;\n"
    "uniform float uDz;\n"
    "uniform vec2 uBounds;\n"
    "uniform vec2 uLife;\n"
    "uniform uint uFrame;\n"
    "out vec4 vState;\n"
    FIELD_GLSL
    "float rand(uint a, uint b) {\n"
    "  return float(pcg3d(uvec3(a, b, uSeed)).x >> 8u) / 16777216.0;\n"
    "}\n"
    "void main() {\n"
    "  vec2 p = aState.xy;\n"
    "  float age = aState.z + 1.0;\n"
    "  float life = aState.w;\n"
    "  // Midpoint rule (RK2).\n"
    "  vec2 v1 = velocity(p, uZ);\n"
    "  vec2 v2 = velocity(p + 0.5 * uStep * v1, uZ + 0.5 * uDz);\n"
    "  p += uStep * v2;\n"
    "  if (age >= life || abs(p.x) > uBounds.x || abs(p.y) > uBounds.y) {\n"
    "    uint id = uint(gl_VertexID);\n"
    "    p = (vec2(rand(id, uFrame), rand(id ^ 0x9e3779b9u, uFrame)) * 2.0 - 1.0) * uBounds;\n"
    "    age = 0.0;\n"
    "    life = mix(uLife.x, uLife.y, rand(id, uFrame ^ 0x5bd1e995u));\n"
    "  }\n"
    "  vState = vec4(p, age, life);\n"
    "}\n";

static const char *UPDATE_FRAGMENT =
    "#version 300 es\n"
    "precision mediump float;\n"
    "out vec4 o;\n"
    "void main() { o = vec4(0.0); }\n";

static const char *DRAW_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "layout(location = 0) in vec4 aPrev;\n"
    "layout(location = 1) in vec4 aCur;\n"
    "uniform vec2 uView;\n"
    "uniform vec2 uHalfRes;\n"
    "uniform float uWidth;\n"
    "uniform float uSpeedRef;\n"
    "uniform float uDeposit;\n"
    "uniform int uColorMode;\n"
    "out vec2 vEdge;\n"
    "out vec2 vWeight;\n"
    "\n"
    "float hash(uint n) {\n"
    "  n = (n ^ 61u) ^ (n >> 16u); n *= 9u; n ^= n >> 4u; n *= 0x27d4eb2du; n ^= n >> 15u;\n"
    "  return float(n >> 8u) / 16777216.0;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vEdge = vec2(0.0, 1.0);\n"
    "  vWeight = vec2(0.0);\n"
    "  gl_Position = vec4(2.0, 2.0, 2.0, 1.0);\n"
    "  if (aCur.z < aPrev.z) return; // reborn this step: no segment\n"
    "\n"
    "  float along = float(gl_VertexID >> 1);\n"
    "  float side = float(gl_VertexID & 1) * 2.0 - 1.0;\n"
    "  vec2 a = aPrev.xy * uView * uHalfRes;\n"
    "  vec2 b = aCur.xy * uView * uHalfRes;\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 dir = len > 1e-5 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 normal = vec2(-dir.y, dir.x);\n"
    "  float halfW = 0.5 * uWidth;\n"
    "  float reach = max(halfW, 0.5) + 1.0;\n"
    "  vec2 pos = mix(a, b, along) + normal * side * reach;\n"
    "  gl_Position = vec4(pos / uHalfRes, 0.0, 1.0);\n"
    "  vEdge = vec2(side * reach, halfW);\n"
    "\n"
    "  float phase = aCur.z / aCur.w;\n"
    "  float envelope = smoothstep(0.0, 0.14, phase) * (1.0 - smoothstep(0.78, 1.0, phase));\n"
    "  float speed = length(aCur.xy - aPrev.xy) / uSpeedRef;\n"
    "  // Every particle carries its own brightness, so single strands stay legible.\n"
    "  float strand = hash(uint(gl_InstanceID) * 747796405u + 2891336453u);\n"
    "  float weight = envelope * (0.15 + 0.85 * smoothstep(0.0, 0.5, speed)) * mix(0.18, 1.0, strand * strand);\n"
    "\n"
    "  float attr;\n"
    "  if (uColorMode == 0) {\n"
    "    attr = pow(clamp(speed * 0.42, 0.0, 1.0), 0.85);\n"
    "  } else if (uColorMode == 1) {\n"
    "    float turn = atan(d.y, d.x) / 6.2831853 + 0.5;\n"
    "    attr = abs(fract(turn + 0.25) * 2.0 - 1.0);\n"
    "  } else {\n"
    "    attr = hash(uint(gl_InstanceID));\n"
    "  }\n"
    "  vWeight = vec2(weight, weight * attr) * uDeposit;\n"
    "}\n";

static const char *DRAW_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vEdge;\n"
    "in vec2 vWeight;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float h = max(vEdge.y, 0.5);\n"
    "  float mask = min(1.0, vEdge.y * 2.0) * (1.0 - smoothstep(h - 0.5, h + 0.5, abs(vEdge.x)));\n"
    "  o = vec4(vWeight * mask, 0.0, 0.0);\n"
    "}\n";

static const char *FILL_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec4 uColor;\n"
    "out vec4 o;\n"
    "void main() { o = uColor; }\n";

static const char *PRESENT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uAccum;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uGain;\n"
    "uniform float uDark;\n"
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
    "void main() {\n"
    "  vec4 acc = texture(uAccum, vUv);\n"
    "  float density = acc.r * uGain;\n"
    "  float attr = acc.r > 1e-6 ? clamp(acc.g / acc.r, 0.0, 1.0) : 0.0;\n"
    "  float coverage = 1.0 - exp(-density);\n"
    "  // Thin exposure keeps the hue of the ramp; only dense bundles reach its\n"
    "  // most intense end.\n"
    "  float t = clamp(attr * 0.82 + 0.3 * coverage * coverage, 0.0, 1.0);\n"
    "  vec3 ink = texture(uLut, vec2(mix(0.03, 0.97, t), 0.5)).rgb;\n"
    "  vec3 c = mix(uBackground, ink, coverage);\n"
    "  vec2 d = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.2, 0.95, dot(d, d) * 2.0);\n"
    "  c *= 1.0 - mix(0.10, 0.34, uDark) * vignette;\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"scale", P_NUM, 1.15},     {"detail", P_NUM, 0.4},   {"vortices", P_NUM, 2},
    {"evolution", P_NUM, 0.35}, {"particles", P_NUM, 110000}, {"speed", P_NUM, 1},
    {"trail", P_NUM, 0.45},     {"width", P_NUM, 1},      {"color", P_STR, 0, "speed"},
    {"palette", P_STR, 0, "glacier"}, {"exposure", P_NUM, 1},
};

static const RefDef REFS[] = {
    {480217, ""},
    {730114, "palette=ink color=strand scale=0.8 detail=0.25 trail=0.62 vortices=1"},
    {902561, "palette=ember scale=2.1 detail=0.7 vortices=0 speed=1.4 trail=0.55"},
    {155823, "palette=prism color=direction scale=0.7 detail=0.15 vortices=4 particles=80000"},
    {618034, "palette=gilt color=strand scale=1.6 detail=0.55 particles=60000 width=0.8 trail=0.5"},
    {660173, "palette=aurora particles=60000 trail=0.3 scale=1.0 vortices=3"},
};

typedef struct { double fx, fy, px, py, strength, core; } Vortex;

typedef struct {
  const ArtCtx *ctx;
  GLuint update_prog, draw_prog, fill_prog, present_prog;
  GLuint buffers[2], update_vaos[2], draw_vaos[2], feedbacks[2];
  GLuint accum_tex, accum_fbo, lut;
  int count, source;
  double z_time;
  uint32_t field_seed;
  double offset[2];
  Vortex vortices[MAX_VORTICES];
  float vortex_data[MAX_VORTICES * 4];
  float background[3];
  int dark;
  /* update program */
  GLint uu_seed, uu_scale, uu_detail, uu_z, uu_offset, uu_vcount, uu_vortex, uu_stir_pos, uu_stir_vel,
      uu_step, uu_dz, uu_bounds, uu_life, uu_frame;
  /* draw program */
  GLint ud_view, ud_half_res, ud_width, ud_speed_ref, ud_deposit, ud_color_mode;
  GLint uf_color;
  GLint up_accum, up_lut, up_bg, up_gain, up_dark, up_frame;
} State;

static double aspect(const State *s) { return (double)s->ctx->w / s->ctx->h; }

static double decay(const State *s, double dt) {
  double half_life = 0.15 * pow(40, P_num(&s->ctx->params, "trail"));
  return pow(0.5, dt / half_life);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  static const char *const VARYINGS[] = {"vState"};
  s->update_prog = ss_program_tf(UPDATE_VERTEX, UPDATE_FRAGMENT, VARYINGS, 1);
  s->draw_prog = ss_program(DRAW_VERTEX, DRAW_FRAGMENT);
  s->fill_prog = ss_program(SS_FULLSCREEN_VERTEX, FILL_FRAGMENT);
  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(uu_seed, update_prog, "uSeed"); U(uu_scale, update_prog, "uScale");
  U(uu_detail, update_prog, "uDetail"); U(uu_z, update_prog, "uZ");
  U(uu_offset, update_prog, "uOffset"); U(uu_vcount, update_prog, "uVortexCount");
  U(uu_vortex, update_prog, "uVortex[0]"); U(uu_stir_pos, update_prog, "uStirPos");
  U(uu_stir_vel, update_prog, "uStirVel"); U(uu_step, update_prog, "uStep");
  U(uu_dz, update_prog, "uDz"); U(uu_bounds, update_prog, "uBounds");
  U(uu_life, update_prog, "uLife"); U(uu_frame, update_prog, "uFrame");
  U(ud_view, draw_prog, "uView"); U(ud_half_res, draw_prog, "uHalfRes");
  U(ud_width, draw_prog, "uWidth"); U(ud_speed_ref, draw_prog, "uSpeedRef");
  U(ud_deposit, draw_prog, "uDeposit"); U(ud_color_mode, draw_prog, "uColorMode");
  U(uf_color, fill_prog, "uColor");
  U(up_accum, present_prog, "uAccum"); U(up_lut, present_prog, "uLut");
  U(up_bg, present_prog, "uBackground"); U(up_gain, present_prog, "uGain");
  U(up_dark, present_prog, "uDark"); U(up_frame, present_prog, "uFrame");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  /* reset() */
  Rng rng;
  rng_init(&rng, ctx->seed);
  s->field_seed = (uint32_t)(uint64_t)(rng_next(&rng) * 4294967296.0);
  s->offset[0] = rng_range(&rng, -40, 40);
  s->offset[1] = rng_range(&rng, -40, 40);
  s->z_time = rng_range(&rng, 0, Z_PERIOD);
  Rng vr = rng_fork_str(&rng, "vortices");
  for (int i = 0; i < MAX_VORTICES; i++) {
    Vortex *v = &s->vortices[i];
    v->fx = rng_range(&vr, 0.35, 1.1);
    v->fx *= rng_next(&vr) < 0.5 ? -1 : 1;
    v->fy = rng_range(&vr, 0.35, 1.1);
    v->fy *= rng_next(&vr) < 0.5 ? -1 : 1;
    v->px = rng_range(&vr, 0, M_PI * 2);
    v->py = rng_range(&vr, 0, M_PI * 2);
    v->strength = rng_range(&vr, 0.22, 0.5) * (i % 2 == 0 ? 1 : -1);
    v->core = rng_range(&vr, 0.02, 0.06);
  }

  static const double QUALITY_PARTICLES[3] = {0.35, 0.6, 1};
  double want = floor(P_num(p, "particles") * QUALITY_PARTICLES[ctx->quality] + 0.5);
  int count = want > 1000 ? (int)want : 1000;
  float *data = malloc((size_t)count * 4 * sizeof(float));
  double bx = aspect(s) * MARGIN, by = MARGIN;
  Rng pr = rng_fork_str(&rng, "particles");
  for (int i = 0; i < count; i++) {
    double life = rng_range(&pr, LIFE_MIN, LIFE_MAX);
    data[i * 4] = (float)rng_range(&pr, -bx, bx);
    data[i * 4 + 1] = (float)rng_range(&pr, -by, by);
    data[i * 4 + 2] = (float)floor(rng_next(&pr) * life);
    data[i * 4 + 3] = (float)life;
  }
  s->count = count;

  /* allocateParticles() */
  glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0);
  glGenBuffers(2, s->buffers);
  for (int i = 0; i < 2; i++) {
    glBindBuffer(GL_ARRAY_BUFFER, s->buffers[i]);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)count * 4 * sizeof(float), data, GL_DYNAMIC_COPY);
  }
  free(data);
  glGenVertexArrays(2, s->update_vaos);
  glGenVertexArrays(2, s->draw_vaos);
  for (int i = 0; i < 2; i++) {
    glBindVertexArray(s->update_vaos[i]);
    glBindBuffer(GL_ARRAY_BUFFER, s->buffers[i]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
  }
  for (int i = 0; i < 2; i++) {
    /* Draw i: previous state from buffer i, current state from the other. */
    glBindVertexArray(s->draw_vaos[i]);
    glBindBuffer(GL_ARRAY_BUFFER, s->buffers[i]);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glVertexAttribDivisor(0, 1);
    glBindBuffer(GL_ARRAY_BUFFER, s->buffers[1 - i]);
    glEnableVertexAttribArray(1);
    glVertexAttribPointer(1, 4, GL_FLOAT, GL_FALSE, 0, 0);
    glVertexAttribDivisor(1, 1);
  }
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glGenTransformFeedbacks(2, s->feedbacks);
  for (int i = 0; i < 2; i++) {
    glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, s->feedbacks[i]);
    glBindBufferBase(GL_TRANSFORM_FEEDBACK_BUFFER, 0, s->buffers[i]);
  }
  glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0);
  glBindBuffer(GL_TRANSFORM_FEEDBACK_BUFFER, 0);
  s->source = 0;

  /* allocateAccumulation() — RGBA16F is always colour-renderable on GL 3.3. */
  s->accum_tex = ss_texture(ctx->w, ctx->h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_NEAREST,
                            GL_CLAMP_TO_EDGE, NULL);
  s->accum_fbo = ss_fbo(s->accum_tex);
  glBindFramebuffer(GL_FRAMEBUFFER, s->accum_fbo);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double asp = aspect(s);
  double bx = asp * MARGIN, by = MARGIN;
  double dz = f->dt * P_num(p, "evolution") * 0.11;
  double step = STEP * P_num(p, "speed");
  double tau = s->z_time;

  /* Vortices wander on seeded Lissajous paths, in double precision. */
  int vortex_count = (int)floor(P_num(p, "vortices") + 0.5);
  for (int i = 0; i < MAX_VORTICES; i++) {
    const Vortex *v = &s->vortices[i];
    s->vortex_data[i * 4] = (float)(asp * 0.82 * sin(v->fx * tau * 0.9 + v->px));
    s->vortex_data[i * 4 + 1] = (float)(0.82 * sin(v->fy * tau * 0.9 + v->py));
    s->vortex_data[i * 4 + 2] = (float)v->strength;
    s->vortex_data[i * 4 + 3] = (float)v->core;
  }

  int src = s->source, dst = 1 - src;

  /* 1 — advect every particle on the GPU. */
  glUseProgram(s->update_prog);
  glUniform1ui(s->uu_seed, s->field_seed);
  glUniform1f(s->uu_scale, (float)P_num(p, "scale"));
  glUniform1f(s->uu_detail, (float)P_num(p, "detail"));
  glUniform1f(s->uu_z, (float)fmod(tau, Z_PERIOD));
  glUniform2f(s->uu_offset, (float)s->offset[0], (float)s->offset[1]);
  glUniform1i(s->uu_vcount, vortex_count);
  glUniform4fv(s->uu_vortex, MAX_VORTICES, s->vortex_data);
  glUniform2f(s->uu_stir_pos, 0, 0);
  glUniform2f(s->uu_stir_vel, 0, 0);
  glUniform1f(s->uu_step, (float)step);
  glUniform1f(s->uu_dz, (float)dz);
  glUniform2f(s->uu_bounds, (float)bx, (float)by);
  glUniform2f(s->uu_life, (float)LIFE_MIN, (float)LIFE_MAX);
  glUniform1ui(s->uu_frame, (GLuint)f->frame);
  glBindVertexArray(s->update_vaos[src]);
  glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, s->feedbacks[dst]);
  glEnable(GL_RASTERIZER_DISCARD);
  glBeginTransformFeedback(GL_POINTS);
  glDrawArrays(GL_POINTS, 0, s->count);
  glEndTransformFeedback();
  glDisable(GL_RASTERIZER_DISCARD);
  glBindTransformFeedback(GL_TRANSFORM_FEEDBACK, 0);

  /* 2 — fade the exposure, then add this step's path segments. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->accum_fbo);
  glViewport(0, 0, c->w, c->h);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ZERO, GL_SRC_COLOR);
  glUseProgram(s->fill_prog);
  float k = (float)decay(s, f->dt);
  glUniform4f(s->uf_color, k, k, k, k);
  glBindVertexArray(ss_empty_vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);

  glBlendFunc(GL_ONE, GL_ONE);
  glUseProgram(s->draw_prog);
  glUniform2f(s->ud_view, (float)(1 / asp), 1);
  glUniform2f(s->ud_half_res, c->w / 2.0f, c->h / 2.0f);
  glUniform1f(s->ud_width, (float)(P_num(p, "width") * c->dpr));
  glUniform1f(s->ud_speed_ref, (float)step);
  glUniform1f(s->ud_deposit, 1);
  int mode = P_is(p, "color", "direction") ? 1 : P_is(p, "color", "strand") ? 2 : 0;
  glUniform1i(s->ud_color_mode, mode);
  glBindVertexArray(s->draw_vaos[src]);
  glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, s->count);
  glBindVertexArray(0);
  glDisable(GL_BLEND);

  s->source = dst;
  s->z_time += dz;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  /* Normalise so that the mean exposure does not depend on particle count,
     persistence, line weight, speed or resolution. */
  double per_step = (s->count * P_num(p, "width") * c->dpr * STEP * P_num(p, "speed") * 0.3) / 2;
  double mean_density = per_step / ((1 - decay(s, f->dt)) * c->w);
  double gain = (P_num(p, "exposure") * 0.42) / fmax(1e-6, mean_density);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->accum_tex);
  glUniform1i(s->up_accum, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->up_lut, 1);
  glUniform3fv(s->up_bg, 1, s->background);
  glUniform1f(s->up_gain, (float)gain);
  glUniform1f(s->up_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->up_frame, (float)f->frame);
  ss_fullscreen();
  glActiveTexture(GL_TEXTURE0);
}

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->update_prog);
  glDeleteProgram(s->draw_prog);
  glDeleteProgram(s->fill_prog);
  glDeleteProgram(s->present_prog);
  glDeleteBuffers(2, s->buffers);
  glDeleteVertexArrays(2, s->update_vaos);
  glDeleteVertexArrays(2, s->draw_vaos);
  glDeleteTransformFeedbacks(2, s->feedbacks);
  glDeleteFramebuffers(1, &s->accum_fbo);
  glDeleteTextures(1, &s->accum_tex);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "002",
    .slug = "invisible-currents",
    .title = "Invisible Currents",
    .title_ko = "보이지 않는 흐름",
    .statement =
        "Wind, tide and magnetism are known to us only through what they move \xe2\x80\x94 leaves, sand, "
        "iron filings. This work begins from that old method of seeing. A field is defined everywhere "
        "on the canvas, but it is never drawn. Particles too small to see are let go inside it, and the "
        "long exposure of their passing is all that appears: the field revealed by its own consequences.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    /* Particle bounds follow the aspect and quality changes re-seed the
       particles (onQuality → reset), so let the runner restart the piece. */
    .resize = NULL,
    .destroy = destroy,
};
