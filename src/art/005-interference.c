/*
 * 005 Interference — port of gallery/src/artworks/005-interference.
 * Renderer: single fragment shader; source positions computed on the CPU.
 */
#include "../core/ss.h"
#include "gen/005-interference.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "2.0.0" /* the gallery version this port follows */

#include <string.h>

#define MAX_SOURCES 12

typedef struct { double a, b, c, d, tone; } SourceSeed;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut;
  SourceSeed seeds[MAX_SOURCES];
  float pos[MAX_SOURCES * 2], k[MAX_SOURCES], phase[MAX_SOURCES];
  float background[3];
  int dark, mode, samples;
  GLint u_res, u_count, u_pos, u_k, u_phase, u_falloff, u_gain, u_mode, u_bands, u_samples, u_dark,
      u_frame, u_bg, u_lut;
} State;

static void sources_at(State *s, double t) {
  const Params *p = &s->ctx->params;
  int n = (int)floor(P_num(p, "sources") + 0.5);
  if (n < 1) n = 1;
  if (n > MAX_SOURCES) n = MAX_SOURCES;
  double spread = P_num(p, "spread"), drift = P_num(p, "drift");
  double wavelength = P_num(p, "wavelength"), detune = P_num(p, "detune");
  double phase_step = P_num(p, "phase"), flow = P_num(p, "flow");
  double k0 = SS_TAU / wavelength;
  double tilt = s->seeds[0].a * SS_TAU;
  int ring = P_is(p, "arrangement", "ring"), line = P_is(p, "arrangement", "line");

  for (int i = 0; i < n; i++) {
    const SourceSeed *sd = &s->seeds[i];
    double x, y;
    if (ring) {
      double turn = tilt + drift * 0.035 * t;
      double radius = spread * (1 + 0.12 * drift * sin(0.11 * t + s->seeds[1].b * SS_TAU));
      double angle = turn + ((double)i / n) * SS_TAU;
      x = radius * cos(angle);
      y = radius * sin(angle);
    } else if (line) {
      double turn = tilt + drift * 0.02 * t;
      double u = n > 1 ? ((double)i / (n - 1) - 0.5) * 2 * spread : 0;
      x = u * cos(turn);
      y = u * sin(turn);
    } else {
      double hx = (sd->a * 2 - 1) * spread * 1.4;
      double hy = (sd->b * 2 - 1) * spread;
      double wx = 0.05 + 0.09 * sd->c;
      double wy = 0.05 + 0.09 * sd->d;
      x = hx + drift * 0.45 * spread * sin(wx * t + sd->c * SS_TAU);
      y = hy + drift * 0.45 * spread * sin(wy * t + sd->d * SS_TAU);
    }
    s->pos[i * 2] = (float)x;
    s->pos[i * 2 + 1] = (float)y;
    double k = k0 / (1 + detune * sd->tone);
    s->k[i] = (float)k;
    double omega = SS_TAU * flow * (k / k0);
    double ph = (i * phase_step * M_PI) / 180 - omega * t;
    s->phase[i] = (float)fmod(fmod(ph, SS_TAU) + SS_TAU, SS_TAU);
  }
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  Rng r;
  rng_init(&r, ctx->seed);
  for (int i = 0; i < MAX_SOURCES; i++) {
    s->seeds[i].a = rng_next(&r);
    s->seeds[i].b = rng_next(&r);
    s->seeds[i].c = rng_next(&r);
    s->seeds[i].d = rng_next(&r);
    s->seeds[i].tone = rng_range(&r, -1, 1);
  }

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_count, "uCount"); U(u_pos, "uPos[0]"); U(u_k, "uK[0]");
  U(u_phase, "uPhase[0]"); U(u_falloff, "uFalloff"); U(u_gain, "uGain"); U(u_mode, "uMode");
  U(u_bands, "uBands"); U(u_samples, "uSamples"); U(u_dark, "uDark"); U(u_frame, "uFrame");
  U(u_bg, "uBackground"); U(u_lut, "uLut");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  static const char *MODES[] = {"field", "intensity", "lines", "moire"};
  s->mode = 0;
  for (int i = 0; i < 4; i++)
    if (P_is(p, "render", MODES[i])) s->mode = i;
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  static const int SAMPLES[3] = {1, 2, 3};
  sources_at(s, f->time + f->alpha * f->dt);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1i(s->u_count, (int)floor(P_num(p, "sources") + 0.5));
  glUniform2fv(s->u_pos, MAX_SOURCES, s->pos);
  glUniform1fv(s->u_k, MAX_SOURCES, s->k);
  glUniform1fv(s->u_phase, MAX_SOURCES, s->phase);
  glUniform1f(s->u_falloff, (float)P_num(p, "falloff"));
  glUniform1f(s->u_gain, (float)P_num(p, "amplitude"));
  glUniform1i(s->u_mode, s->mode);
  glUniform1f(s->u_bands, (float)P_num(p, "bands"));
  glUniform1i(s->u_samples, SAMPLES[c->quality]);
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_frame, (float)f->frame);
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1i(s->u_lut, 0);
  ss_fullscreen();
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "005",
    .slug = "interference",
    .title = "Interference",
    .title_ko = "간섭",
    .statement =
        "Superposition is among the simplest laws in physics: when waves share a medium, their "
        "displacements add. From that single line of arithmetic come the colours of a soap film, the "
        "dead spots in a concert hall, the bands of Young\xe2\x80\x99s double slit \xe2\x80\x94 and, when five or "
        "seven waves meet, patterns ordered like crystals that nonetheless never repeat. This work is "
        "nothing but that addition, performed at every point of the canvas, sixty times a second.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* shader reads ctx->w/h every frame; nothing to rebuild */
    .destroy = destroy,
};
