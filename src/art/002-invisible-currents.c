/*
 * 002 Invisible Currents — port of gallery/src/artworks/002-invisible-currents.
 * Renderer: transform-feedback particle advection through a curl-noise field,
 * deposited as instanced line segments into a decaying RGBA16F exposure buffer.
 */
#include "../core/ss.h"
#include "gen/002-invisible-currents.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <stdlib.h>
#include <string.h>

#define MAX_VORTICES 6
#define Z_PERIOD 64
#define STEP 0.004
#define MARGIN 1.08
#define LIFE_MIN 240.0
#define LIFE_MAX 660.0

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
