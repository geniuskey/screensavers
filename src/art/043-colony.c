/*
 * 043 Colony — port of gallery/src/artworks/043-colony.
 * Renderer: Kawasaki et al. (1997) bacteria/nutrient reaction-diffusion on a
 * 1024² RG32F lattice (ping-pong), presented as a photographed Petri dish.
 * The CPU fallback of the original (no float render targets) is not needed:
 * desktop GL 3.3 always renders to RG32F.
 */
#include "../core/ss.h"
#include "gen/043-colony.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define GRID 1024
#define CELL 0.5
#define WALL_MARGIN 2
#define STEP_NUMBER 0.3
#define FRONT_PRODUCT 0.4
#define SPEED_A 0.28
#define SPEED_B 0.04
#define SPEED_C 0.11
#define SIGMA_MIN 0.5
#define MAX_RATE 16
#define GROWTH_MARGIN 1.1
#define PRELUDE_SHARE 0.14
#define PRELUDE_WINDOW 448
#define FADE_FRAMES 300
#define DISH_RADIUS 0.44

/* ───────────────────────────── growth.ts ───────────────────────────── */

typedef struct { double n0, sigma0; } Conditions;

static const Conditions TOUR[7] = {
    {0.75, 0.55}, {0.85, 0.6}, {0.9, 1}, {0.85, 1.6}, {1, 2.4}, {0.75, 4}, {1, 6},
};

/* JS `hash32(<double>)`: ToInt32 keeps the low 32 bits of an exact integer. */
static uint32_t h32d(uint64_t x) { return ss_hash32((uint32_t)x); }

static double unit_of(uint32_t seed, uint32_t salt) {
  return (double)(ss_hash32(seed ^ salt) >> 8) / 16777216.0;
}

static double stable_step(double h, double n0, double sigma0, double noise) {
  double diffusion = FRONT_PRODUCT * sigma0 * (1 + noise) * n0 * n0;
  if (diffusion < 1) diffusion = 1;
  return (STEP_NUMBER * h * h) / diffusion;
}

static double front_speed(double n0, double sigma0) {
  double s = sigma0 * n0 * n0;
  return ((SPEED_A * s) / (1 + SPEED_B * s) / (1 + pow(SPEED_C / s, 2.5))) * sqrt(n0);
}

static double growth_steps(int size, double h, double n0, double sigma0, double noise) {
  double radius = (size / 2.0 - WALL_MARGIN) * h;
  return ceil(radius / front_speed(n0, sigma0) / stable_step(h, n0, sigma0, noise));
}

static long steps_in_frame(long frame, double rate) {
  return (long)floor(frame * rate) - (long)floor((frame - 1) * rate);
}

static void tour_order(uint32_t seed, long r, int list[7]) {
  for (int i = 0; i < 7; i++) list[i] = i;
  for (int i = 6; i > 0; i--) {
    uint32_t j = ss_hash32(seed ^ h32d((uint64_t)r * 0x9e3779b1u + (uint64_t)i * 0x85ebca77u + 1)) %
                 (uint32_t)(i + 1);
    int t = list[i]; list[i] = list[j]; list[j] = t;
  }
}

static double to_precision3(double x) {
  char buf[64];
  snprintf(buf, sizeof buf, "%.3g", x);
  return strtod(buf, NULL);
}

static Conditions tour_conditions(uint32_t seed, long index) {
  long round = (index - 1) / 7;
  int slot = (int)((index - 1) % 7);
  int list[7];
  tour_order(seed, round, list);
  if (round > 0) {
    int before[7];
    tour_order(seed, round - 1, before);
    if (list[0] == before[6]) { int t = list[0]; list[0] = list[1]; list[1] = t; }
  }
  Conditions plate = TOUR[list[slot]];
  double jitter = (double)(ss_hash32(seed ^ h32d((uint64_t)index * 0x27d4eb2fu + 7)) >> 8) / 16777216.0;
  double s = to_precision3(plate.sigma0 * (0.88 + 0.24 * jitter));
  Conditions c = {plate.n0, s < SIGMA_MIN ? SIGMA_MIN : s};
  return c;
}

/* ───────────────────────────── artwork.ts ──────────────────────────── */

typedef struct {
  long index;
  Conditions cond;
  uint32_t seed;
  uint32_t salt[2];
  double drop[2];
  double place[2];
  double turn;
  double dt, rate;
  long frames, grow_frames;
} Plan;

typedef struct {
  const ArtCtx *ctx;
  GLuint lay_prog, step_prog, present_prog;
  GLuint tex[3], fbo[3];
  int cur, other, prev;
  GLuint lut;
  float background[3];
  int dark;
  Plan plan, before;
  int have_before;
  long local, steps_done;
  GLint ul_n0, ul_drop;
  GLint us_state, us_dt, us_sigma, us_noise, us_n0, us_salt, us_touch;
  GLint up_now, up_before, up_lut, up_grid, up_cells, up_radius, up_res, up_now_place,
      up_before_place, up_n0, up_fade, up_bg, up_dark, up_gain, up_relief, up_halo, up_grain;
} State;

static Plan make_plan(State *s, long index) {
  const Params *p = &s->ctx->params;
  Plan pl;
  memset(&pl, 0, sizeof pl);
  pl.index = index;
  if (index > 0 && P_bool(p, "tour")) pl.cond = tour_conditions(s->ctx->seed, index);
  else { pl.cond.n0 = P_num(p, "nutrient"); pl.cond.sigma0 = P_num(p, "softness"); }
  double noise = P_num(p, "noise");
  uint32_t seed = ss_hash32(s->ctx->seed ^ h32d((uint64_t)index + 0x6d2b79f5u));
  pl.seed = seed;
  pl.salt[0] = ss_hash32(seed ^ 0x9e3779b9u);
  pl.salt[1] = ss_hash32(seed ^ 0x7f4a7c15u);
  /* inoculumOffset(seed, GRID) */
  double a = unit_of(seed, 0x51ed270bu), r = unit_of(seed, 0x2545f491u);
  double radius = 0.06 * (GRID / 2.0 - WALL_MARGIN) * sqrt(r);
  pl.drop[0] = radius * cos(6.283185307179586 * a);
  pl.drop[1] = radius * sin(6.283185307179586 * a);
  pl.place[0] = 0.022 * (2 * unit_of(seed, 0x1b873593u) - 1);
  pl.place[1] = 0.022 * (2 * unit_of(seed, 0x3c6ef372u) - 1);
  pl.turn = SS_TAU * unit_of(seed, 0x632be59bu);
  pl.dt = stable_step(CELL, pl.cond.n0, pl.cond.sigma0, noise);
  double grow = GROWTH_MARGIN * growth_steps(GRID, CELL, pl.cond.n0, pl.cond.sigma0, noise);
  double rate = grow / (P_num(p, "pace") * 60);
  pl.rate = rate < MAX_RATE ? rate : MAX_RATE;
  pl.grow_frames = (long)ceil(grow / pl.rate);
  pl.frames = pl.grow_frames + (long)floor(P_num(p, "rest") * 60 + 0.5);
  return pl;
}

static void begin(void) {
  glDisable(GL_BLEND);
  glBindVertexArray(ss_empty_vao);
  glActiveTexture(GL_TEXTURE0);
  glViewport(0, 0, GRID, GRID);
}

static void end(void) {
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

static void lay(State *s, int target) {
  glUseProgram(s->lay_prog);
  glUniform1f(s->ul_n0, (float)s->plan.cond.n0);
  glUniform2f(s->ul_drop, (float)(GRID / 2 + s->plan.drop[0]), (float)(GRID / 2 + s->plan.drop[1]));
  glBindFramebuffer(GL_FRAMEBUFFER, s->fbo[target]);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void run(State *s, long steps) {
  if (steps <= 0) return;
  const Plan *pl = &s->plan;
  glUseProgram(s->step_prog);
  glUniform1i(s->us_state, 0);
  glUniform1f(s->us_dt, (float)pl->dt);
  glUniform1f(s->us_sigma, (float)pl->cond.sigma0);
  glUniform1f(s->us_noise, (float)P_num(&s->ctx->params, "noise"));
  glUniform1f(s->us_n0, (float)pl->cond.n0);
  glUniform2ui(s->us_salt, pl->salt[0], pl->salt[1]);
  glUniform3f(s->us_touch, 0, 0, 0);
  for (long k = 0; k < steps; k++) {
    glBindFramebuffer(GL_FRAMEBUFFER, s->fbo[s->other]);
    glBindTexture(GL_TEXTURE_2D, s->tex[s->cur]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    int t = s->cur; s->cur = s->other; s->other = t;
  }
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->present_prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT_FRAGMENT);
  s->lay_prog = ss_program(SS_FULLSCREEN_VERTEX, LAY_FRAGMENT);
  s->step_prog = ss_program(SS_FULLSCREEN_VERTEX, STEP_FRAGMENT);
#define U(prog, name, str) s->name = glGetUniformLocation(s->prog, str)
  U(lay_prog, ul_n0, "uN0"); U(lay_prog, ul_drop, "uDrop");
  U(step_prog, us_state, "uState"); U(step_prog, us_dt, "uDt"); U(step_prog, us_sigma, "uSigma");
  U(step_prog, us_noise, "uNoise"); U(step_prog, us_n0, "uN0"); U(step_prog, us_salt, "uSalt");
  U(step_prog, us_touch, "uTouch");
  U(present_prog, up_now, "uNow"); U(present_prog, up_before, "uBefore"); U(present_prog, up_lut, "uLut");
  U(present_prog, up_grid, "uGrid"); U(present_prog, up_cells, "uCells");
  U(present_prog, up_radius, "uRadius"); U(present_prog, up_res, "uResolution");
  U(present_prog, up_now_place, "uNowPlace"); U(present_prog, up_before_place, "uBeforePlace");
  U(present_prog, up_n0, "uN0"); U(present_prog, up_fade, "uFade");
  U(present_prog, up_bg, "uBackground"); U(present_prog, up_dark, "uDark");
  U(present_prog, up_gain, "uGain"); U(present_prog, up_relief, "uRelief");
  U(present_prog, up_halo, "uHalo"); U(present_prog, up_grain, "uGrain");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  for (int k = 0; k < 3; k++) {
    s->tex[k] = ss_texture(GRID, GRID, GL_RG32F, GL_RG, GL_FLOAT, GL_NEAREST, GL_CLAMP_TO_EDGE, NULL);
    s->fbo[k] = ss_fbo(s->tex[k]);
  }

  /* reset() */
  s->have_before = 0;
  s->plan = make_plan(s, 0);
  s->cur = 0; s->other = 1; s->prev = 2;
  s->local = (long)ceil(PRELUDE_SHARE * s->plan.grow_frames);
  long prelude = (long)floor(s->local * s->plan.rate);
  s->steps_done = prelude;
  begin();
  lay(s, s->cur);
  lay(s, s->other);
  int lo = (GRID - PRELUDE_WINDOW) / 2;
  glEnable(GL_SCISSOR_TEST);
  glScissor(lo, lo, PRELUDE_WINDOW, PRELUDE_WINDOW);
  run(s, prelude);
  glDisable(GL_SCISSOR_TEST);
  end();
}

static void next_dish(State *s) {
  s->before = s->plan;
  s->have_before = 1;
  s->plan = make_plan(s, s->plan.index + 1);
  s->local = 0;
  s->steps_done = 0;
  int t = s->cur; s->cur = s->prev; s->prev = t;
  begin();
  lay(s, s->cur);
  end();
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->local++;
  long steps = steps_in_frame(s->local, s->plan.rate);
  s->steps_done += steps;
  begin();
  run(s, steps);
  end();
  if (s->local >= s->plan.frames) next_dish(s);
}

static void centre(const State *s, const Plan *pl, double seconds, double out[2]) {
  double w = s->ctx->w, h = s->ctx->h;
  double side = w < h ? w : h;
  double drift = 0.012 * P_num(&s->ctx->params, "drift") * side;
  out[0] = w / 2 + pl->place[0] * side + drift * sin((SS_TAU * fmod(seconds, 173)) / 173);
  out[1] = h / 2 + pl->place[1] * side + drift * sin((SS_TAU * fmod(seconds, 127)) / 127 + 1.3);
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double seconds = f->time + f->alpha * f->dt;
  const Plan *now = &s->plan;
  const Plan *before = s->have_before ? &s->before : now;
  double at = (s->local + f->alpha) / FADE_FRAMES;
  if (at > 1) at = 1;
  double fade = s->have_before ? at * at * (3 - 2 * at) : 1;
  double cn[2], cb[2];
  centre(s, now, seconds, cn);
  centre(s, before, seconds, cb);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->present_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->tex[s->cur]);
  glUniform1i(s->up_now, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->tex[s->have_before ? s->prev : s->cur]);
  glUniform1i(s->up_before, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->up_lut, 2);
  glUniform1i(s->up_grid, GRID);
  glUniform1f(s->up_cells, (float)(GRID / 2 - WALL_MARGIN));
  glUniform1f(s->up_radius, (float)(DISH_RADIUS * (c->w < c->h ? c->w : c->h)));
  glUniform2f(s->up_res, (float)c->w, (float)c->h);
  glUniform4f(s->up_now_place, (float)cn[0], (float)cn[1], (float)cos(now->turn), (float)sin(now->turn));
  glUniform4f(s->up_before_place, (float)cb[0], (float)cb[1], (float)cos(before->turn),
              (float)sin(before->turn));
  glUniform2f(s->up_n0, (float)now->cond.n0, (float)before->cond.n0);
  glUniform1f(s->up_fade, (float)fade);
  glUniform3fv(s->up_bg, 1, s->background);
  glUniform1f(s->up_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->up_gain, (float)P_num(p, "exposure"));
  glUniform1f(s->up_relief, (float)P_num(p, "relief"));
  glUniform1f(s->up_halo, (float)P_num(p, "halo"));
  glUniform1f(s->up_grain, (float)P_num(p, "grain"));
  ss_fullscreen();
  for (int u = 2; u >= 0; u--) {
    glActiveTexture(GL_TEXTURE0 + u);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->lay_prog);
  glDeleteProgram(s->step_prog);
  glDeleteProgram(s->present_prog);
  glDeleteFramebuffers(3, s->fbo);
  glDeleteTextures(3, s->tex);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "043",
    .slug = "colony",
    .title = "Colony",
    .title_ko = "군체",
    .statement =
        "A bacterium knows nothing of the colony it belongs to. It takes up what food there is where it "
        "lies, divides when it has taken enough, and is jostled a little by its neighbours as long as "
        "they too are fed. In the 1980s and 90s Mitsugu Matsushita and his colleagues grew Bacillus "
        "subtilis on plates in which they changed two things only, how much nutrient the agar held and "
        "how hard it was, and photographed what came of it: discs, rings, dense fans of branches, and "
        "thin ragged trees like the ones that form when dust settles on dust. The cells were the same on"
        " every plate. This work computes one of the models written to explain those photographs, and "
        "photographs the result in the same way. A branch here is not a plan. It is the part of an edge "
        "that happened to be ahead, reached the food first, and so stayed ahead; and the dark lanes "
        "between branches are agar that was eaten empty from both sides before anyone could move into "
        "it.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the lattice is resolution independent; present reads ctx->w/h */
    .destroy = destroy,
};
