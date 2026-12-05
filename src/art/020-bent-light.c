/*
 * 020 Bent Light — port of gallery/src/artworks/020-bent-light.
 * Renderer: single fragment shader (ShaderArtwork); lens positions, sky
 * offsets and layer constants computed on the CPU each frame (lens.ts).
 */
#include "../core/ss.h"
#include "gen/020-bent-light.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <string.h>

#define MAX_LENSES 5
#define NL 6
#define TAU SS_TAU

/* One design pixel: the plate is exposed for a sheet 1000 pixels on a side. */
#define DESIGN_PIXEL 0.002
#define PSF 0.75
#define HALO 7.0

#define SHEAR_PERIOD 1500.0
#define HOME_REACH 0.62
#define WANDER_REACH 0.3
#define MIN_HALF 0.72
#define SKY_PERIOD 4096.0
#define BULGE_SIZE 0.3
#define BULGE_BRIGHTNESS 2.5
#define DRIFT_SPEED 0.008
#define PARALLAX 1.5
#define HAZE_CELL 0.9
#define HAZE_PERIOD 256.0

typedef struct {
  const char *kind; /* "stars" | "galaxies" */
  double cell, fill, reach, min, max, brightness, nearer;
} Layer;

static const Layer LAYERS[NL] = {
    {"stars", 0.24, 0.6, 0.5, 0.0012, 0.0022, 9, 0.42},
    {"stars", 0.09, 0.8, 0.5, 0.0006, 0.0012, 9, 0.24},
    {"stars", 0.04, 0.85, 0.5, 0.0004, 0.0008, 8, 0.12},
    {"stars", 0.017, 0.9, 1, 0.0002, 0.0004, 6, 0},
    {"galaxies", 0.26, 0.75, 1, 0.012, 0.04, 1.5, 0.32},
    {"galaxies", 0.09, 0.7, 1, 0.005, 0.012, 1.4, 0.06},
};

typedef struct {
  double x, y, weight;
  double radius[2], omegaX[2], omegaY[2], phaseX[2], phaseY[2];
} LensSeed;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut;
  LensSeed lens[MAX_LENSES];
  double shearAngle, driftAngle;
  int seeds[NL + 1];
  int count;
  float upload[MAX_LENSES * 4];
  float shear[2];
  float offsets[(NL + 1) * 4];
  float factors[NL], means[NL];
  float background[3];
  int dark;
  GLint u_res, u_time, u_unit, u_count, u_lens, u_shear, u_f, u_off, u_mean, u_seed, u_psf, u_halo,
      u_size, u_galaxies, u_haze, u_exposure, u_grain, u_px, u_dark, u_frame, u_bg, u_lut;
} State;

/* PCG output hash on 32-bit integers — identical in the shader. */
static uint32_t pcg(uint32_t v) {
  uint32_t state = v * 747796405u + 2891336453u;
  uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return (word >> 22u) ^ word;
}

static double wrap(double a) {
  double r = fmod(a, TAU);
  return r < 0 ? r + TAU : r;
}

static void half_extents(double aspect, double *hw, double *hh) {
  double w = sqrt(aspect), h = 1 / w;
  double zoom = fmax(1, MIN_HALF / fmin(w, h));
  *hw = w * zoom;
  *hh = h * zoom;
}

static void seed_sky(State *s, uint32_t seed) {
  Rng base, place, motion, sky;
  rng_init(&base, seed); place = rng_fork_str(&base, "place");
  rng_init(&base, seed); motion = rng_fork_str(&base, "motion");
  rng_init(&base, seed); sky = rng_fork_str(&base, "sky");
  for (int i = 0; i < MAX_LENSES; i++) {
    double bx = 0, by = 0;
    if (i == 0) {
      bx = rng_range(&place, -0.22, 0.22);
      by = rng_range(&place, -0.22, 0.22);
    } else {
      double best = -1;
      for (int c = 0; c < 24; c++) {
        double x = rng_range(&place, -1, 1);
        double y = rng_range(&place, -1, 1);
        double nearest = INFINITY;
        for (int j = 0; j < i; j++) nearest = fmin(nearest, hypot(x - s->lens[j].x, y - s->lens[j].y));
        if (nearest > best) { best = nearest; bx = x; by = y; }
      }
    }
    LensSeed *L = &s->lens[i];
    L->x = bx;
    L->y = by;
    L->weight = rng_range(&motion, 0.5, 1);
    L->radius[0] = rng_range(&motion, 0.6, 1);
    L->radius[1] = rng_range(&motion, 0.25, 0.45);
    L->omegaX[0] = TAU / rng_range(&motion, 140, 300);
    L->omegaX[1] = TAU / rng_range(&motion, 80, 160);
    L->omegaY[0] = TAU / rng_range(&motion, 140, 300);
    L->omegaY[1] = TAU / rng_range(&motion, 80, 160);
    L->phaseX[0] = rng_range(&motion, 0, TAU);
    L->phaseX[1] = rng_range(&motion, 0, TAU);
    L->phaseY[0] = rng_range(&motion, 0, TAU);
    L->phaseY[1] = rng_range(&motion, 0, TAU);
  }
  s->shearAngle = rng_range(&sky, 0, M_PI);
  s->driftAngle = rng_range(&sky, 0, TAU);
}

static void lenses_at(State *s, double t, double aspect) {
  const Params *p = &s->ctx->params;
  int n = (int)floor(P_num(p, "lenses") + 0.5);
  if (n < 1) n = 1;
  if (n > MAX_LENSES) n = MAX_LENSES;
  double hw, hh;
  half_extents(aspect, &hw, &hh);
  double reach = HOME_REACH * P_num(p, "spread");
  double amp = WANDER_REACH * P_num(p, "wander") * fmin(hw, hh);
  double thetaE = P_num(p, "thetaE"), m0 = thetaE * thetaE;
  double ratio = P_num(p, "ratio"), core = P_num(p, "core");
  memset(s->upload, 0, sizeof s->upload);
  for (int i = 0; i < n; i++) {
    const LensSeed *L = &s->lens[i];
    double wx = L->radius[0] * sin(wrap(L->omegaX[0] * t) + L->phaseX[0]) +
                L->radius[1] * sin(wrap(L->omegaX[1] * t) + L->phaseX[1]);
    double wy = L->radius[0] * sin(wrap(L->omegaY[0] * t) + L->phaseY[0]) +
                L->radius[1] * sin(wrap(L->omegaY[1] * t) + L->phaseY[1]);
    double m = i == 0 ? m0 : m0 * ratio * L->weight;
    s->upload[i * 4] = (float)(L->x * reach * hw + amp * wx);
    s->upload[i * 4 + 1] = (float)(L->y * reach * hh + amp * wy);
    s->upload[i * 4 + 2] = (float)m;
    s->upload[i * 4 + 3] = (float)(core * core * m);
  }
  s->count = n;
  double angle = s->shearAngle + wrap((TAU * t) / SHEAR_PERIOD) * 0.5;
  double shear = P_num(p, "shear");
  s->shear[0] = (float)(shear * cos(2 * angle));
  s->shear[1] = (float)(shear * sin(2 * angle));
}

static double fold(double v, double period) {
  double r = fmod(v, period);
  return r < 0 ? r + period : r;
}

static void sky_offsets(State *s, double drift, double t) {
  double c = cos(s->driftAngle), sn = sin(s->driftAngle);
  for (int l = 0; l <= NL; l++) {
    int haze = l == NL;
    double cell = haze ? HAZE_CELL : LAYERS[l].cell;
    double period = haze ? HAZE_PERIOD : SKY_PERIOD;
    double speed = (DRIFT_SPEED * drift * (haze ? 1 : 1 + PARALLAX * LAYERS[l].nearer)) / cell;
    double ox = fold(speed * t * c, period);
    double oy = fold(speed * t * sn, period);
    s->offsets[l * 4] = (float)floor(ox);
    s->offsets[l * 4 + 1] = (float)floor(oy);
    s->offsets[l * 4 + 2] = (float)(ox - floor(ox));
    s->offsets[l * 4 + 3] = (float)(oy - floor(oy));
  }
}

static double layer_mean(const Layer *layer, double size) {
  double d = layer->max - layer->min;
  double meanSize2 = size * size * (layer->min * layer->min + layer->min * d + (d * d) / 3);
  if (layer->kind[0] == 's') {
    double meanBrightness = layer->brightness * (0.1 + 2.9 / 5);
    return (layer->fill * TAU * meanSize2 * meanBrightness) / (layer->cell * layer->cell);
  }
  double meanBrightness = layer->brightness * (0.3 + 0.7 / 3);
  double meanAxis = 0.65;
  double flux = TAU * meanSize2 * meanAxis * meanBrightness * (1 + BULGE_BRIGHTNESS * BULGE_SIZE * BULGE_SIZE);
  return (layer->fill * flux) / (layer->cell * layer->cell);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  seed_sky(s, ctx->seed);
  for (int l = 0; l < NL + 1; l++) s->seeds[l] = (int)pcg(ctx->seed ^ pcg((uint32_t)(l + 1)));

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_time, "uTime"); U(u_unit, "uUnit"); U(u_count, "uCount");
  U(u_lens, "uLens[0]"); U(u_shear, "uShear"); U(u_f, "uF[0]"); U(u_off, "uOff[0]");
  U(u_mean, "uMean[0]"); U(u_seed, "uSeed[0]"); U(u_psf, "uPsf"); U(u_halo, "uHalo");
  U(u_size, "uSize"); U(u_galaxies, "uGalaxies"); U(u_haze, "uHaze"); U(u_exposure, "uExposure");
  U(u_grain, "uGrain"); U(u_px, "uPx"); U(u_dark, "uDark"); U(u_frame, "uFrame");
  U(u_bg, "uBackground"); U(u_lut, "uLut");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double t = f->time + f->alpha * f->dt;
  double aspect = (double)c->w / c->h;
  lenses_at(s, t, aspect);
  sky_offsets(s, P_num(p, "drift"), t);
  double size = P_num(p, "size"), depth = P_num(p, "depth");
  for (int l = 0; l < NL; l++) {
    s->factors[l] = (float)(1 - depth * LAYERS[l].nearer);
    s->means[l] = (float)layer_mean(&LAYERS[l], size);
  }
  double hw, hh;
  half_extents(aspect, &hw, &hh);
  double unit = (2 * hh) / c->h;
  /* Never finer than half a device pixel, so small canvases do not alias. */
  double psf = fmax(PSF * DESIGN_PIXEL, 0.5 * unit);
  int low = c->quality == Q_LOW;

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1f(s->u_time, (float)t);
  glUniform1f(s->u_unit, (float)unit);
  glUniform1i(s->u_count, s->count);
  glUniform4fv(s->u_lens, MAX_LENSES, s->upload);
  glUniform2fv(s->u_shear, 1, s->shear);
  glUniform1fv(s->u_f, NL, s->factors);
  glUniform4fv(s->u_off, NL + 1, s->offsets);
  glUniform1fv(s->u_mean, NL, s->means);
  glUniform1iv(s->u_seed, NL + 1, s->seeds);
  glUniform1f(s->u_psf, (float)psf);
  glUniform1f(s->u_halo, low ? 0.0f : (float)(HALO * DESIGN_PIXEL));
  glUniform1f(s->u_size, (float)size);
  glUniform1f(s->u_galaxies, (float)P_num(p, "galaxies"));
  glUniform1f(s->u_haze, low ? 0.0f : (float)P_num(p, "haze"));
  glUniform1f(s->u_exposure, (float)P_num(p, "exposure"));
  glUniform1f(s->u_grain, 0.1f);
  glUniform1f(s->u_px, (float)(DESIGN_PIXEL / unit));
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
    .id = "020",
    .slug = "bent-light",
    .title = "Bent Light",
    .title_ko = "휘어진 빛",
    .statement =
        "On 29 May 1919, during five minutes of a total eclipse, a telescope on the island of Príncipe "
        "exposed glass plates on the stars around the darkened Sun. Months later, under a measuring "
        "microscope, those stars were found a fraction of a hair’s width from where they belonged, and "
        "the displacement was the one Einstein had predicted: mass bends the path of light. The Sun moves "
        "a star by less than two seconds of arc. A galaxy, or a cluster of them, does much more — it pulls "
        "what lies behind it into arcs, shows it several times over, and, when the alignment is exact, "
        "draws it into a ring. Most of the mass that does this gives off no light at all; we know its "
        "amount and its shape only from what it does to the sky behind it. This plate is exposed on such "
        "a sky. The masses are not drawn. Only their handwriting is.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* shader reads ctx->w/h every frame; nothing to rebuild */
    .destroy = destroy,
};
