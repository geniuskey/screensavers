/*
 * 013 Lines of Force — port of gallery/src/artworks/013-lines-of-force.
 * Renderer: single fragment shader (ShaderArtwork); charge positions and
 * values computed on the CPU from field.ts.
 */
#include "../core/ss.h"
#include "gen/013-lines-of-force.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <stdlib.h>
#include <string.h>

#define MAX_CHARGES 9

typedef struct {
  double x, y;
  double radius[2], omegaX[2], omegaY[2], phaseX[2], phaseY[2];
  double weight, coin;
} ChargeSeed;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut;
  ChargeSeed seeds[MAX_CHARGES];
  int count;
  float pos[MAX_CHARGES * 2], q[MAX_CHARGES];
  float background[3];
  int dark, mode;
  GLint u_res, u_count, u_pos, u_q, u_unit, u_px, u_spacing, u_weight, u_e0, u_hatch, u_perunit,
      u_cores, u_mode, u_samples, u_dark, u_frame, u_bg, u_lut;
} State;

static int js_round(double x) { return (int)floor(x + 0.5); }
static int sgn(int v) { return (v > 0) - (v < 0); }

static void seed_charges(State *s, uint32_t seed) {
  Rng r0, r1, r2;
  rng_init(&r0, seed);
  Rng place = rng_fork_str(&r0, "place");
  rng_init(&r1, seed);
  Rng motion = rng_fork_str(&r1, "motion");
  rng_init(&r2, seed);
  Rng value = rng_fork_str(&r2, "value");
  for (int i = 0; i < MAX_CHARGES; i++) {
    double bx = 0, by = 0, best = -1;
    int candidates = i == 0 ? 1 : 24;
    for (int c = 0; c < candidates; c++) {
      double x = rng_range(&place, -1, 1);
      double y = rng_range(&place, -1, 1);
      double nearest = INFINITY;
      for (int j = 0; j < i; j++) {
        double d = hypot(x - s->seeds[j].x, y - s->seeds[j].y);
        if (d < nearest) nearest = d;
      }
      double edge = 2.2 * (1 - fmax(fabs(x), fabs(y))) + 0.35;
      if (edge < nearest) nearest = edge;
      if (nearest > best) {
        best = nearest;
        bx = x;
        by = y;
      }
    }
    ChargeSeed *cs = &s->seeds[i];
    cs->x = bx;
    cs->y = by;
    /* Evaluation order matches the object literal in seedCharges. */
    cs->radius[0] = rng_range(&motion, 0.6, 1);
    cs->radius[1] = rng_range(&motion, 0.25, 0.45);
    cs->omegaX[0] = SS_TAU / rng_range(&motion, 110, 260);
    cs->omegaX[1] = SS_TAU / rng_range(&motion, 70, 150);
    cs->omegaY[0] = SS_TAU / rng_range(&motion, 110, 260);
    cs->omegaY[1] = SS_TAU / rng_range(&motion, 70, 150);
    cs->phaseX[0] = rng_range(&motion, 0, SS_TAU);
    cs->phaseX[1] = rng_range(&motion, 0, SS_TAU);
    cs->phaseY[0] = rng_range(&motion, 0, SS_TAU);
    cs->phaseY[1] = rng_range(&motion, 0, SS_TAU);
    cs->weight = rng_next(&value);
    cs->coin = rng_next(&value);
  }
}

static int clamp_count(double count) {
  int n = js_round(count);
  if (n < 1) n = 1;
  if (n > MAX_CHARGES) n = MAX_CHARGES;
  return n;
}

static void assign_charges(const State *s, int n, double magnitude, const char *polarity, int *q) {
  int top = js_round(magnitude);
  if (top < 1) top = 1;
#define SIZE(i) (1 + (top - 1 < (int)floor(s->seeds[i].weight * top) ? top - 1 : (int)floor(s->seeds[i].weight * top)))
  if (!strcmp(polarity, "like")) {
    for (int i = 0; i < n; i++) q[i] = SIZE(i);
    return;
  }
  if (!strcmp(polarity, "mixed")) {
    int allpos = 1, allneg = 1;
    for (int i = 0; i < n; i++) q[i] = s->seeds[i].coin < 0.5 ? SIZE(i) : -SIZE(i);
    for (int i = 0; i < n; i++) allpos &= q[i] > 0;
    if (n > 1 && allpos) q[n - 1] = -q[n - 1];
    for (int i = 0; i < n; i++) allneg &= q[i] < 0;
    if (n > 1 && allneg) q[0] = -q[0];
    return;
  }
  for (int i = 0; i < n; i++) q[i] = i % 2 == 0 ? SIZE(i) : -SIZE(i);
#undef SIZE
  if (n < 2) return;
  int sum = 0;
  for (int i = 0; i < n; i++) sum += q[i];
  for (int pass = 0; sum != 0 && pass < 64; pass++) {
    int want = sum > 0 ? -1 : 1;
    int moved = 0;
    for (int j = 0; j < n && !moved; j++) {
      int i = (pass + j) % n;
      if (sgn(q[i]) == -want && abs(q[i]) > 1) { q[i] += want; moved = 1; }
    }
    for (int j = 0; j < n && !moved; j++) {
      int i = (pass + j) % n;
      if (sgn(q[i]) == want && abs(q[i]) < top) { q[i] += want; moved = 1; }
    }
    for (int j = 0; j < n && !moved; j++) {
      int i = (pass + j) % n;
      if (sgn(q[i]) == want) { q[i] += want; moved = 1; }
    }
    if (!moved) break;
    sum += want;
  }
}

static double typical_gap(const Params *p, double aspect) {
  int n = clamp_count(P_num(p, "charges"));
  double half = 0.86 * P_num(p, "spread");
  return sqrt((4 * half * half * aspect) / n);
}

static double wrap(double a) { return a - SS_TAU * floor(a / SS_TAU); }

static void charges_at(State *s, double t, double aspect) {
  const Params *p = &s->ctx->params;
  int n = clamp_count(P_num(p, "charges"));
  int q[MAX_CHARGES];
  assign_charges(s, n, P_num(p, "magnitude"), P_str(p, "polarity"), q);
  double spread = P_num(p, "spread");
  double halfW = 0.86 * spread * aspect, halfH = 0.86 * spread;
  double reach = 0.42 * P_num(p, "drift") * typical_gap(p, aspect);
  double time = t * P_num(p, "speed");
  for (int i = 0; i < n; i++) {
    const ChargeSeed *cs = &s->seeds[i];
    double x = cs->x * halfW, y = cs->y * halfH;
    for (int h = 0; h < 2; h++) {
      x += reach * cs->radius[h] * cos(wrap(cs->omegaX[h] * time + cs->phaseX[h]));
      y += reach * cs->radius[h] * sin(wrap(cs->omegaY[h] * time + cs->phaseY[h]));
    }
    s->pos[i * 2] = (float)x;
    s->pos[i * 2 + 1] = (float)y;
    s->q[i] = (float)q[i];
  }
  for (int i = n; i < MAX_CHARGES; i++) {
    s->pos[i * 2] = s->pos[i * 2 + 1] = 0;
    s->q[i] = 0;
  }
  s->count = n;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  seed_charges(s, ctx->seed);

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_count, "uCount"); U(u_pos, "uPos[0]"); U(u_q, "uQ[0]");
  U(u_unit, "uUnit"); U(u_px, "uPx"); U(u_spacing, "uSpacing"); U(u_weight, "uWeight");
  U(u_e0, "uE0"); U(u_hatch, "uHatch"); U(u_perunit, "uPerUnit"); U(u_cores, "uCores");
  U(u_mode, "uMode"); U(u_samples, "uSamples"); U(u_dark, "uDark"); U(u_frame, "uFrame");
  U(u_bg, "uBackground"); U(u_lut, "uLut");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  static const char *READINGS[] = {"engraving", "net", "potential", "filings", "faraday"};
  s->mode = 0;
  for (int i = 0; i < 5; i++)
    if (P_is(p, "reading", READINGS[i])) s->mode = i;
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  static const int SAMPLES[3] = {1, 2, 2}; /* low, medium, high */
  double aspect = (double)c->w / c->h;
  charges_at(s, f->time + f->alpha * f->dt, aspect);
  /* One design pixel in device pixels: the plate is ruled for a 1000-pixel sheet. */
  double px = fmin(4, fmax(0.5, sqrt((double)c->w * c->h) / 1000));

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1i(s->u_count, s->count);
  glUniform2fv(s->u_pos, MAX_CHARGES, s->pos);
  glUniform1fv(s->u_q, MAX_CHARGES, s->q);
  glUniform1f(s->u_unit, (float)(2.0 / c->h));
  glUniform1f(s->u_px, (float)px);
  glUniform1f(s->u_spacing, (float)(P_num(p, "spacing") * px));
  glUniform1f(s->u_weight, (float)P_num(p, "weight"));
  glUniform1f(s->u_e0, (float)(P_num(p, "exposure") / typical_gap(p, aspect)));
  glUniform1f(s->u_hatch, (float)P_num(p, "hatch"));
  glUniform1f(s->u_perunit, (float)js_round(P_num(p, "perUnit")));
  glUniform1f(s->u_cores, P_bool(p, "cores") ? 1.0f : 0.0f);
  glUniform1i(s->u_mode, s->mode);
  glUniform1i(s->u_samples, SAMPLES[c->quality]);
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_frame, (float)(f->frame % 61));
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
    .id = "013",
    .slug = "lines-of-force",
    .title = "Lines of Force",
    .title_ko = "역선",
    .statement =
        "Michael Faraday could not follow the mathematics of his day, so he drew. Around "
        "magnets and charged bodies he saw lines \xe2\x80\x94 curves that a small test charge would "
        "be pushed along \xe2\x80\x94 and he came to believe that the lines, not the bodies, were "
        "the real thing: that empty space near a charge is not empty but strained, and "
        "has a grain like wood. Maxwell later turned the drawings into equations and "
        "found that Faraday had lost nothing by drawing. This plate is ruled the way an "
        "engraver rules a banknote, with one difference: no hand decides where a line "
        "goes. Each one is a place where a single function of position takes a "
        "whole-number value.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* shader reads ctx->w/h every frame; nothing to rebuild */
    .destroy = destroy,
};
