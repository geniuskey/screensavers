/*
 * 049 Nets of Light — port of gallery/src/artworks/049-nets-of-light.
 * Renderer: rays pass (MRT float) → ray-bundle mesh into a light map →
 * baked stone bed (MRT) → view pass. Surface spectrum and wind on the CPU.
 */
#include "../core/ss.h"
#include "gen/049-nets-of-light.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <string.h>

#define COMPONENTS 64
#define TILE 6.4
#define LENGTH_SIGMA 0.5
#define LENGTH_CUT 2.2
#define G_ACC 9.80665
#define SURFACE_TENSION 0.0728
#define DENSITY 998.2
#define SUN_RADIUS 0.004654
#define VEER_PERIOD 1373.0
#define CALM 0.4
#define SUN_AZIMUTH (135.0 * M_PI / 180.0)
#define SKY 0.2
#define LATTICE 0.125
#define BED_STEP 128
#define EXPOSURE 0.95

static const double WAVELENGTHS[3] = {0.61, 0.55, 0.465};
static const double ABSORPTION[3] = {0.2644, 0.0565, 0.0101};
static const double WIND_PERIODS[5] = {163, 71, 31, 229, 97};

typedef struct {
  const char *id;
  float palette[24];
  float sand[3];
  float density[4];
  float relief;
} Bed;

static const Bed BEDS[3] = {
    {"limestone",
     {0.8f, 0.76f, 0.67f, 0.76f, 0.7f, 0.57f, 0.7f, 0.63f, 0.5f, 0.66f, 0.62f, 0.55f,
      0.84f, 0.81f, 0.75f, 0.5f, 0.45f, 0.37f, 0.7f, 0.56f, 0.38f, 0.4f, 0.4f, 0.4f},
     {0.5f, 0.44f, 0.33f}, {0.5f, 0.72f, 0.86f, 1.0f}, 0.65f},
    {"river",
     {0.7f, 0.67f, 0.6f, 0.5f, 0.46f, 0.4f, 0.36f, 0.37f, 0.4f, 0.62f, 0.47f, 0.32f,
      0.27f, 0.27f, 0.3f, 0.6f, 0.58f, 0.54f, 0.5f, 0.33f, 0.24f, 0.78f, 0.76f, 0.71f},
     {0.46f, 0.41f, 0.32f}, {0.55f, 0.75f, 0.88f, 1.0f}, 0.7f},
    {"sand",
     {0.76f, 0.72f, 0.62f, 0.66f, 0.6f, 0.48f, 0.58f, 0.55f, 0.5f, 0.8f, 0.78f, 0.73f,
      0.5f, 0.45f, 0.38f, 0.7f, 0.62f, 0.47f, 0.42f, 0.42f, 0.43f, 0.72f, 0.68f, 0.6f},
     {0.74f, 0.67f, 0.52f}, {0.0f, 0.05f, 0.14f, 0.3f}, 0.6f},
};

static const Bed *get_bed(const char *id) {
  for (int i = 0; i < 3; i++)
    if (strcmp(BEDS[i].id, id) == 0) return &BEDS[i];
  return &BEDS[0];
}

/* ─────────────────────────────── caustics.ts ─────────────────────────────── */

static double water_index(double um) {
  static const double A[4] = {5.684027565e-1, 1.726177391e-1, 2.086189578e-2, 1.130748688e-1};
  static const double B[4] = {5.101829712e-3, 1.821153936e-2, 2.620722293e-2, 1.069792721e1};
  double l2 = um * um, s = 1;
  for (int i = 0; i < 4; i++) s += (A[i] * l2) / (l2 - B[i]);
  return sqrt(s);
}

static double omega_of(double k, double depth) {
  return sqrt((G_ACC * k + (SURFACE_TENSION / DENSITY) * k * k * k) * tanh(k * depth));
}

static void sun_direction(double elevation, double azimuth, double out[3]) {
  double c = cos(elevation);
  out[0] = -c * cos(azimuth);
  out[1] = -c * sin(azimuth);
  out[2] = -sin(elevation);
}

static int refract3(const double d[3], const double nrm[3], double n, double out[3]) {
  double r = 1 / n;
  double cosi = -(d[0] * nrm[0] + d[1] * nrm[1] + d[2] * nrm[2]);
  double c2 = 1 - r * r * (1 - cosi * cosi);
  if (c2 < 0) return 0;
  double f = r * cosi - sqrt(c2);
  for (int i = 0; i < 3; i++) out[i] = r * d[i] + f * nrm[i];
  return 1;
}

static double fresnel_t(double cosi, double n) {
  if (cosi <= 0) return 0;
  double cost = sqrt(1 - (1 - cosi * cosi) / (n * n));
  double rs = (cosi - n * cost) / (cosi + n * cost);
  double rp = (n * cosi - cost) / (n * cosi + cost);
  return 1 - 0.5 * (rs * rs + rp * rp);
}

static void floor_hit(double x, double y, double eta, double ex, double ey, const double sun[3], double n,
                      double depth, double out[3]) {
  double len = sqrt(ex * ex + ey * ey + 1);
  double nrm[3] = {-ex / len, -ey / len, 1 / len};
  double cosi = -(sun[0] * nrm[0] + sun[1] * nrm[1] + sun[2] * nrm[2]);
  double t[3] = {0, 0, -1};
  if (cosi <= 0 || !refract3(sun, nrm, n, t)) {
    out[0] = x; out[1] = y; out[2] = 0;
    return;
  }
  double s = (depth + eta) / -t[2];
  out[0] = x + t[0] * s;
  out[1] = y + t[1] * s;
  out[2] = cosi * len * fresnel_t(cosi, n);
}

static double flat_flux(const double sun[3], double n) { return -sun[2] * fresnel_t(-sun[2], n); }

static double js_round(double x) { return floor(x + 0.5); }

typedef struct {
  double kx[COMPONENTS], ky[COMPONENTS], k[COMPONENTS], heading[COMPONENTS];
  double omega[COMPONENTS], phase0[COMPONENTS], rank[COMPONENTS];
} Spectrum;

static void build_spectrum(Spectrum *sp, uint32_t seed, double ripple, double depth) {
  Rng base;
  rng_init(&base, seed);
  Rng rng = rng_fork_str(&base, "waves");
  double unit = SS_TAU / TILE;
  for (int i = 0; i < COMPONENTS; i++) {
    double g = rng_gaussian(&rng);
    if (g < -LENGTH_CUT) g = -LENGTH_CUT;
    if (g > LENGTH_CUT) g = LENGTH_CUT;
    double heading = (SS_TAU * (i + rng_next(&rng))) / COMPONENTS;
    double phase = rng_range(&rng, 0, SS_TAU);
    double k = SS_TAU / (ripple * exp(LENGTH_SIGMA * g));
    double m = js_round((k * cos(heading)) / unit);
    double n = js_round((k * sin(heading)) / unit);
    if (m == 0 && n == 0) m = 1;
    sp->kx[i] = m * unit;
    sp->ky[i] = n * unit;
    sp->k[i] = hypot(sp->kx[i], sp->ky[i]);
    sp->heading[i] = atan2(sp->ky[i], sp->kx[i]);
    sp->omega[i] = omega_of(sp->k[i], depth);
    sp->phase0[i] = phase;
    sp->rank[i] = 0.5 - g / (2 * LENGTH_CUT);
  }
}

typedef struct {
  double periods[5], phases[5], heading0, veer;
} WindSchedule;

static void build_wind(WindSchedule *w, uint32_t seed) {
  Rng base;
  rng_init(&base, seed);
  Rng rng = rng_fork_str(&base, "wind");
  for (int j = 0; j < 5; j++) w->periods[j] = WIND_PERIODS[j] * rng_range(&rng, 0.94, 1.06);
  for (int j = 0; j < 5; j++) w->phases[j] = rng_range(&rng, 0, SS_TAU);
  w->heading0 = rng_range(&rng, 0, SS_TAU);
  w->veer = rng_next(&rng) < 0.5 ? -1 : 1;
}

static void wind_at(const WindSchedule *w, double t, double gust, double turn, double *strength,
                    double *direction) {
  double s[5];
  for (int j = 0; j < 5; j++) s[j] = sin((SS_TAU * t) / w->periods[j] + w->phases[j]);
  double m = 0.5 * s[0] + 0.3 * s[1] + 0.2 * s[2];
  double lull = 0.5 - 0.5 * m;
  *strength = 1 - gust * (1 - CALM) * lull;
  *direction = w->heading0 + turn * (1.3 * s[3] + 0.8 * s[4] + (w->veer * SS_TAU * t) / VEER_PERIOD);
}

static double spread_exponent(double spread) {
  double s = spread < 0 ? 0 : spread > 1 ? 1 : spread;
  return (8 * (1 - s) * (1 - s)) / (s + 0.05);
}

static void amplitudes(const Spectrum *sp, double strength, double direction, double slope, double spread,
                       double *out) {
  double p = spread_exponent(spread), total = 0;
  for (int i = 0; i < COMPONENTS; i++) {
    double c = 0.5 + 0.5 * cos(sp->heading[i] - direction);
    double e = pow(c, p) * pow(strength, 2 * sp->rank[i]);
    out[i] = e;
    total += e;
  }
  double rms = slope * strength;
  for (int i = 0; i < COMPONENTS; i++) {
    double variance = total > 0 ? (rms * rms * out[i]) / total : 0;
    out[i] = sqrt(2 * variance) / sp->k[i];
  }
}

/* ─────────────────────────────── the artwork ─────────────────────────────── */

typedef struct {
  double viewW, viewH, ppm, mapX, mapY;
  int mapW, mapH;
  double cell;
  int gridW, gridH;
  double originX, originY, shiftX, shiftY;
  int bedW, bedH;
  double bedRes;
  int reach;
} Layout;

typedef struct {
  const ArtCtx *ctx;
  GLuint rays, mesh, bed, view, vao;
  GLuint rayTex[4], rayFbo, lightTex, lightFbo, bedTex[2], bedFbo;
  int allocated, gridW, gridH, mapW, mapH, bedW, bedH;
  int bedBaked;
  double bedOx, bedOy, bedTpm;
  int maxTexture;
  double indices[3];
  Spectrum spec;
  WindSchedule wind;
  double amp[COMPONENTS];
  float waves[COMPONENTS * 4];
  double driftHeading, driftPhase[2];
  uint32_t bedSeed;
  double clock;
} State;

static double num(State *s, const char *k) { return P_num(&s->ctx->params, k); }

static void sun_vec(State *s, double out[3]) { sun_direction(num(s, "sun") * M_PI / 180, SUN_AZIMUTH, out); }

static void centre(State *s, double t, double *cx, double *cy) {
  double v = num(s, "drift") / 1000;
  double along = v * t;
  double weave = 0.06 * fmin(1, v * 400) * sin(t / 47 + s->driftPhase[0]);
  double c = cos(s->driftHeading), sn = sin(s->driftHeading);
  *cx = along * c - weave * sn;
  *cy = along * sn + weave * c;
}

static Layout layout(State *s) {
  const ArtCtx *c = s->ctx;
  Layout l;
  double W = c->w, H = c->h, aspect = W / H;
  double depth = num(s, "depth");
  double span = num(s, "span");
  double area = span * span * (9.0 / 16.0);
  l.viewW = sqrt(area * aspect);
  l.viewH = sqrt(area / aspect);
  l.ppm = W / l.viewW;
  double reachM = 0.02 + 0.12 * depth;
  l.mapX = l.viewW / 2 + reachM;
  l.mapY = l.viewH / 2 + reachM;
  double cap = c->quality == Q_HIGH ? 2048 : c->quality == Q_MEDIUM ? 1536 : 1024;
  double mapScale = fmin(l.ppm, cap / (2 * fmax(l.mapX, l.mapY)));
  l.mapW = (int)fmax(16, ceil(2 * l.mapX * mapScale));
  l.mapH = (int)fmax(16, ceil(2 * l.mapY * mapScale));
  double sun[3], hit[3];
  sun_vec(s, sun);
  floor_hit(0, 0, 0, 0, 0, sun, s->indices[1], depth, hit);
  l.shiftX = hit[0];
  l.shiftY = hit[1];
  double margin = 0.02 + 0.25 * depth;
  double halfX = l.mapX + margin, halfY = l.mapY + margin;
  double budget = c->quality == Q_HIGH ? 190000 : c->quality == Q_MEDIUM ? 120000 : 64000;
  l.cell = sqrt((4 * halfX * halfY) / budget);
  l.gridW = (int)ceil((2 * halfX) / l.cell) + 1;
  l.gridH = (int)ceil((2 * halfY) / l.cell) + 1;
  l.reach = (int)ceil(reachM * l.ppm) + 2;
  l.bedRes = fmin(1, (double)(s->maxTexture - BED_STEP - 2) / (fmax(W, H) + 2 * l.reach));
  l.originX = -halfX - l.shiftX;
  l.originY = -halfY - l.shiftY;
  l.bedW = (int)ceil((W + 2 * l.reach) * l.bedRes) + BED_STEP + 1;
  l.bedH = (int)ceil((H + 2 * l.reach) * l.bedRes) + BED_STEP + 1;
  return l;
}

static void release(State *s) {
  if (!s->allocated) return;
  glDeleteTextures(4, s->rayTex);
  glDeleteTextures(2, s->bedTex);
  glDeleteTextures(1, &s->lightTex);
  glDeleteFramebuffers(1, &s->rayFbo);
  glDeleteFramebuffers(1, &s->lightFbo);
  glDeleteFramebuffers(1, &s->bedFbo);
  s->allocated = 0;
  s->bedBaked = 0;
}

static GLuint attach(const GLuint *tex, int n) {
  static const GLenum BUFS[4] = {GL_COLOR_ATTACHMENT0, GL_COLOR_ATTACHMENT1, GL_COLOR_ATTACHMENT2,
                                 GL_COLOR_ATTACHMENT3};
  GLuint fbo;
  glGenFramebuffers(1, &fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, fbo);
  for (int i = 0; i < n; i++)
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0 + i, GL_TEXTURE_2D, tex[i], 0);
  glDrawBuffers(n, BUFS);
  GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (st != GL_FRAMEBUFFER_COMPLETE) ss_log("049: framebuffer incomplete 0x%x", st);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  return fbo;
}

static void allocate(State *s, const Layout *l) {
  if (s->allocated && l->gridW == s->gridW && l->gridH == s->gridH && l->mapW == s->mapW &&
      l->mapH == s->mapH && l->bedW == s->bedW && l->bedH == s->bedH)
    return;
  release(s);
  s->allocated = 1;
  s->gridW = l->gridW; s->gridH = l->gridH;
  s->mapW = l->mapW; s->mapH = l->mapH;
  s->bedW = l->bedW; s->bedH = l->bedH;
  for (int i = 0; i < 4; i++) {
    int exact = i < 3;
    s->rayTex[i] = ss_texture(l->gridW, l->gridH, exact ? GL_RGBA32F : GL_RGBA16F, GL_RGBA,
                              exact ? GL_FLOAT : GL_HALF_FLOAT, i < 3 ? GL_NEAREST : GL_LINEAR,
                              GL_CLAMP_TO_EDGE, NULL);
  }
  s->rayFbo = attach(s->rayTex, 4);
  s->lightTex = ss_texture(l->mapW, l->mapH, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR,
                           GL_CLAMP_TO_EDGE, NULL);
  s->lightFbo = attach(&s->lightTex, 1);
  for (int i = 0; i < 2; i++)
    s->bedTex[i] = ss_texture(l->bedW, l->bedH, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR,
                              GL_CLAMP_TO_EDGE, NULL);
  s->bedFbo = attach(s->bedTex, 2);
  glBindTexture(GL_TEXTURE_2D, 0);
}

#define UL(prog, name) glGetUniformLocation(prog, name)

static void bake_bed(State *s, const Layout *l, double cx, double cy, double *bx_out, double *by_out) {
  const ArtCtx *c = s->ctx;
  double W = c->w, H = c->h;
  double res = l->bedRes;
  double tpm = l->ppm * res;
  double cpx = cx * tpm, cpy = cy * tpm;
  double ox = floor((cpx - (W / 2 + l->reach) * res) / BED_STEP) * BED_STEP;
  double oy = floor((cpy - (H / 2 + l->reach) * res) / BED_STEP) * BED_STEP;
  if (!s->bedBaked || ox != s->bedOx || oy != s->bedOy || tpm != s->bedTpm) {
    s->bedBaked = 1;
    s->bedOx = ox; s->bedOy = oy; s->bedTpm = tpm;
    const Bed *bed = get_bed(P_str(&c->params, "bed"));
    double unit = LATTICE * num(s, "stones");
    double lx = ox / (tpm * unit), ly = oy / (tpm * unit);
    double bx = floor(lx), by = floor(ly);
    double wx = fmod(fmod(bx, 1048576) + 1048576, 1048576);
    double wy = fmod(fmod(by, 1048576) + 1048576, 1048576);
    double sun[3], up[3] = {0, 0, 1}, light[3] = {0, 0, 1};
    sun_vec(s, sun);
    refract3(sun, up, s->indices[1], light);
    GLuint p = s->bed;
    glBindFramebuffer(GL_FRAMEBUFFER, s->bedFbo);
    glViewport(0, 0, l->bedW, l->bedH);
    glDisable(GL_BLEND);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glUseProgram(p);
    glUniform2i(UL(p, "uBase"), (int)wx, (int)wy);
    glUniform2f(UL(p, "uFrac"), (float)(lx - bx), (float)(ly - by));
    glUniform1f(UL(p, "uScale"), (float)(1 / (tpm * unit)));
    glUniform1ui(UL(p, "uSeed"), s->bedSeed);
    glUniform3f(UL(p, "uLight"), (float)-light[0], (float)-light[1], (float)-light[2]);
    glUniform3fv(UL(p, "uPalette[0]"), 8, bed->palette);
    glUniform3f(UL(p, "uSand"), bed->sand[0], bed->sand[1], bed->sand[2]);
    glUniform4f(UL(p, "uDensity"), bed->density[0], bed->density[1], bed->density[2], bed->density[3]);
    glUniform1f(UL(p, "uRelief"), bed->relief);
    glBindVertexArray(s->vao);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  *bx_out = cpx - ox;
  *by_out = cpy - oy;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  memset(s, 0, sizeof *s);
  s->ctx = ctx;
  for (int i = 0; i < 3; i++) s->indices[i] = water_index(WAVELENGTHS[i]);
  GLint mt = 4096;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &mt);
  s->maxTexture = mt;
  s->rays = ss_program(SS_FULLSCREEN_VERTEX, RAYS);
  s->mesh = ss_program(MESH_VERTEX, MESH_FRAGMENT);
  s->bed = ss_program(SS_FULLSCREEN_VERTEX, BED);
  s->view = ss_program(SS_FULLSCREEN_VERTEX, VIEW);
  glGenVertexArrays(1, &s->vao);

  /* reset() */
  Rng base;
  rng_init(&base, ctx->seed);
  Rng rng = rng_fork_str(&base, "view");
  s->driftHeading = rng_range(&rng, 0, SS_TAU);
  s->driftPhase[0] = rng_range(&rng, 0, SS_TAU);
  s->driftPhase[1] = rng_range(&rng, 0, SS_TAU);
  s->bedSeed = ss_hash32(ctx->seed ^ 0x5bd1e995u);
  build_wind(&s->wind, ctx->seed);
  build_spectrum(&s->spec, ctx->seed, P_num(&ctx->params, "ripple") / 100, P_num(&ctx->params, "depth"));
  s->clock = 0;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  s->clock += f->dt * num(s, "speed");
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  int W = c->w, H = c->h;
  Layout l = layout(s);
  allocate(s, &l);

  double t = s->clock + f->alpha * f->dt * num(s, "speed");
  double depth = num(s, "depth");
  double sun[3];
  sun_vec(s, sun);
  double cx, cy, bedX, bedY;
  centre(s, t, &cx, &cy);
  bake_bed(s, &l, cx, cy, &bedX, &bedY);
  glBindVertexArray(s->vao);
  glDisable(GL_BLEND);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);

  /* The surface now. */
  double strength, direction;
  wind_at(&s->wind, t, num(s, "gust"), num(s, "turn"), &strength, &direction);
  amplitudes(&s->spec, strength, direction, num(s, "wind"), num(s, "spread"), s->amp);
  float *w = s->waves;
  for (int i = 0; i < COMPONENTS; i++) {
    w[4 * i] = (float)s->spec.kx[i];
    w[4 * i + 1] = (float)s->spec.ky[i];
    w[4 * i + 2] = (float)s->amp[i];
    double p = fmod(s->spec.kx[i] * cx + s->spec.ky[i] * cy - s->spec.omega[i] * t + s->spec.phase0[i], SS_TAU);
    if (p < 0) p += SS_TAU;
    w[4 * i + 3] = (float)p;
  }

  /* 1. One ray per texel. */
  GLuint p = s->rays;
  glBindFramebuffer(GL_FRAMEBUFFER, s->rayFbo);
  glViewport(0, 0, l.gridW, l.gridH);
  glUseProgram(p);
  glUniform4fv(UL(p, "uWave[0]"), COMPONENTS, w);
  glUniform2f(UL(p, "uOrigin"), (float)l.originX, (float)l.originY);
  glUniform2f(UL(p, "uCell"), (float)l.cell, (float)l.cell);
  glUniform3f(UL(p, "uSun"), (float)sun[0], (float)sun[1], (float)sun[2]);
  glUniform3f(UL(p, "uIndex"), (float)s->indices[0], (float)s->indices[1], (float)s->indices[2]);
  glUniform1f(UL(p, "uDepth"), (float)depth);
  glUniform2f(UL(p, "uShift"), (float)l.shiftX, (float)l.shiftY);
  glUniform1f(UL(p, "uFlat"), (float)flat_flux(sun, s->indices[1]));
  glDrawArrays(GL_TRIANGLES, 0, 3);

  /* 2. The bundles of rays, laid on the bed and added up. */
  glBindFramebuffer(GL_FRAMEBUFFER, s->lightFbo);
  glViewport(0, 0, l.mapW, l.mapH);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendFunc(GL_ONE, GL_ONE);
  p = s->mesh;
  glUseProgram(p);
  double texel = (2 * l.mapX) / l.mapW;
  glUniform2i(UL(p, "uCells"), l.gridW - 1, l.gridH - 1);
  glUniform2f(UL(p, "uCell"), (float)l.cell, (float)l.cell);
  glUniform2f(UL(p, "uOrigin"), (float)(l.originX + l.shiftX), (float)(l.originY + l.shiftY));
  glUniform2f(UL(p, "uInvHalf"), (float)(1 / l.mapX), (float)(1 / l.mapY));
  glUniform1f(UL(p, "uMinArea"), (float)(0.12 * texel * texel));
  glUniform1i(UL(p, "uHit"), 0);
  glActiveTexture(GL_TEXTURE0);
  int vertices = 6 * (l.gridW - 1) * (l.gridH - 1);
  for (int ch = 0; ch < 3; ch++) {
    glColorMask(ch == 0, ch == 1, ch == 2, GL_FALSE);
    glBindTexture(GL_TEXTURE_2D, s->rayTex[ch]);
    glDrawArrays(GL_TRIANGLES, 0, vertices);
  }
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDisable(GL_BLEND);

  /* 3. The view. */
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  p = s->view;
  glUseProgram(p);
  GLuint texs[4] = {s->rayTex[3], s->lightTex, s->bedTex[0], s->bedTex[1]};
  const char *names[4] = {"uSlope", "uLight", "uBedSun", "uBedSky"};
  for (int i = 0; i < 4; i++) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, texs[i]);
    glUniform1i(UL(p, names[i]), i);
  }
  /* sunBlur */
  double n1 = s->indices[1];
  double cosi = -sun[2];
  double cost = sqrt(1 - (1 - cosi * cosi) / (n1 * n1));
  double path = depth / cost;
  double across = (path * SUN_RADIUS) / n1;
  double along = (path * SUN_RADIUS * cosi) / (n1 * cost * cost);
  double texelM = (2 * l.mapX) / l.mapW;
  along = fmax(along, 0.8 * texelM);
  across = fmax(across, 0.8 * texelM);
  double hx = cos(SUN_AZIMUTH), hy = sin(SUN_AZIMUTH);
  glUniform2f(UL(p, "uRes"), (float)W, (float)H);
  glUniform2f(UL(p, "uView"), (float)l.viewW, (float)l.viewH);
  glUniform2f(UL(p, "uGridOrigin"), (float)l.originX, (float)l.originY);
  glUniform2f(UL(p, "uGridInv"), (float)(1 / (l.cell * l.gridW)), (float)(1 / (l.cell * l.gridH)));
  glUniform2f(UL(p, "uGridHalfTexel"), (float)(0.5 / l.gridW), (float)(0.5 / l.gridH));
  glUniform2f(UL(p, "uMapInv"), (float)(0.5 / l.mapX), (float)(0.5 / l.mapY));
  glUniform2f(UL(p, "uBlurA"), (float)((along * hx * 0.5) / l.mapX), (float)((along * hy * 0.5) / l.mapY));
  glUniform2f(UL(p, "uBlurB"), (float)((-across * hy * 0.5) / l.mapX), (float)((across * hx * 0.5) / l.mapY));
  glUniform1f(UL(p, "uPpm"), (float)(l.ppm * l.bedRes));
  glUniform2f(UL(p, "uBedOffset"), (float)bedX, (float)bedY);
  glUniform2f(UL(p, "uBedInv"), (float)(1.0 / l.bedW), (float)(1.0 / l.bedH));
  glUniform1f(UL(p, "uDepth"), (float)depth);
  glUniform1f(UL(p, "uIndex"), (float)n1);
  double tint = num(s, "tint");
  glUniform3f(UL(p, "uAbsorb"), (float)(ABSORPTION[0] * tint), (float)(ABSORPTION[1] * tint),
              (float)(ABSORPTION[2] * tint));
  glUniform1f(UL(p, "uPathIn"), (float)path);
  glUniform3f(UL(p, "uSunColour"), 1.0f, 0.965f, 0.9f);
  glUniform3f(UL(p, "uSkyColour"), (float)(0.78 * SKY), (float)(0.92 * SKY), (float)(1.0 * SKY));
  double through = exp(-ABSORPTION[1] * tint * (path + depth));
  glUniform1f(UL(p, "uExposure"), (float)((EXPOSURE * num(s, "exposure")) / through));
  glUniform1f(UL(p, "uLit"), 1.0f);
  glUniform1f(UL(p, "uFrame"), (float)(f->frame % 251));
  glDrawArrays(GL_TRIANGLES, 0, 3);
  glBindVertexArray(0);
  for (int i = 3; i >= 0; i--) {
    glActiveTexture(GL_TEXTURE0 + i);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

/* Layout is recomputed from ctx->w/h and quality every frame; textures follow. */
static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  release(s);
  glDeleteProgram(s->rays);
  glDeleteProgram(s->mesh);
  glDeleteProgram(s->bed);
  glDeleteProgram(s->view);
  glDeleteVertexArrays(1, &s->vao);
}

const ArtDesc ART = {
    .id = "049",
    .slug = "nets-of-light",
    .title = "Nets of Light",
    .title_ko = "빛의 그물",
    .statement =
        "Nobody has seen light cross a stream. What can be seen is the bed, and on the bed an account of "
        "the surface written in brightness. The water’s face is the only thing that moves here; the sun is "
        "still and the stones are still. But the face is a lens that is never the same twice, and every "
        "change in its curvature is entered below at once: where the surface bulges the rays crowd "
        "together, where it hollows they part, and where a bundle of rays closes to nothing there is a "
        "line of light with a sharp side and a soft side. The lines join into meshes because crests do. "
        "Wind comes and the meshes tighten and multiply; it drops and they open out and fade until the "
        "stones show almost as they are. The net is not on the water and not in it. It is what the stone "
        "keeps of a light that only passed through.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
