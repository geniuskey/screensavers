/*
 * 016 Spontaneous Order — port of gallery/src/artworks/016-spontaneous-order.
 * Renderer: 2D Ising model (heat-bath, checkerboard) on the CPU, bit-identical
 * to ising.ts; one present shader over an RGBA8 field texture with mipmaps.
 */
#include "../core/ss.h"
#include "gen/016-spontaneous-order.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <stdlib.h>
#include <string.h>

#define GRID_WIDTH 768
#define GRID_HEIGHT 432
#define T_CRITICAL 2.269185314213022
#define LN2 0.6931471805599453
#define LN2_HIGH 0.6931471803691238
#define LN2_LOW 1.9082149292705877e-10
#define TWO_32 4294967296.0
#define PHASE_ONE (1 << 24)
#define TAU_MIN 0.08
/* View drift at `drift` = 1, in sites per second. */
#define DRIFT_SPEED 0.55
#define ACC_ONE (1 << 10)

/* ─────────────────────────────── ising.ts ─────────────────────────────── */

static double js_round(double x) { return floor(x + 0.5); }

/* eˣ from +, −, × and ÷ alone (as ising.ts expExact). */
static double exp_exact(double x) {
  if (x > 700) return INFINITY;
  if (x < -700) return 0;
  double k = js_round(x / LN2);
  double r = x - k * LN2_HIGH - k * LN2_LOW;
  double term = 1, sum = 1;
  for (int n = 1; n <= 13; n++) {
    term = (term * r) / n;
    sum += term;
  }
  if (k > 0) for (double i = 0; i < k; i++) sum *= 2;
  else for (double i = 0; i < -k; i++) sum *= 0.5;
  return sum;
}

static void up_thresholds(double beta, double field, double out[5]) {
  for (int c = 0; c <= 4; c++) {
    double p = 1 / (1 + exp_exact(-2 * beta * (2 * c - 4 + field)));
    out[c] = floor(p * TWO_32);
  }
}

static const double JOURNEY[8][2] = {
    {0.0, 0.034}, {0.5, -0.008}, {0.56, -0.2}, {0.63, -0.22},
    {0.7, 0.24},  {0.76, 0.15},  {0.92, 0.04}, {1.0, 0.034},
};

static double journey_deviation(double u) {
  u -= floor(u);
  for (int i = 1; i < 8; i++) {
    double u1 = JOURNEY[i][0], d1 = JOURNEY[i][1];
    if (u <= u1) {
      double u0 = JOURNEY[i - 1][0], d0 = JOURNEY[i - 1][1];
      double t = (u - u0) / (u1 - u0);
      return d0 + (d1 - d0) * t * t * (3 - 2 * t);
    }
  }
  return JOURNEY[0][1];
}

typedef struct {
  double temperature, journey, cycle, stray, balance;
} IsingOptions;

typedef enum { START_CRITICAL, START_RANDOM, START_UP } Start;

typedef struct {
  int width, height, size;
  uint8_t *spins, *heat;
  uint16_t *fast, *slow;
  int magnetisation, bonds;
  uint32_t half_sweeps;
  int phase;
  double tau, field;
  IsingOptions o;
  uint32_t seed;
  double thr[5];
  int rows_done, stride;
  uint32_t key;
  int dM, dB;
} Lattice;

static int gcd(int a, int b) { return b ? gcd(b, a % b) : a; }

static double temperature_now(const Lattice *L) {
  double tau = L->o.temperature + L->o.journey * journey_deviation((double)L->phase / PHASE_ONE);
  return tau < TAU_MIN ? TAU_MIN : tau;
}

static void recount(const Lattice *L, int *magnetisation, int *bonds) {
  int w = L->width, h = L->height;
  const uint8_t *s = L->spins;
  int m = 0, b = 0;
  for (int y = 0; y < h; y++) {
    int down = (y == h - 1 ? 0 : y + 1) * w;
    for (int x = 0; x < w; x++) {
      int a = s[y * w + x] * 2 - 1;
      m += a;
      b += a * (s[y * w + (x == w - 1 ? 0 : x + 1)] * 2 - 1);
      b += a * (s[down + x] * 2 - 1);
    }
  }
  *magnetisation = m;
  *bonds = b;
}

static void advance_rows(Lattice *L, int count) {
  int w = L->width, h = L->height, size = L->size;
  uint8_t *s = L->spins, *heat = L->heat;
  uint16_t *fast = L->fast, *slow = L->slow;
  const IsingOptions *o = &L->o;
  while (count > 0) {
    if (L->rows_done == 0) {
      double tau = temperature_now(L);
      double field = -o->stray * ((double)L->magnetisation / size - o->balance);
      up_thresholds(1 / (tau * T_CRITICAL), field, L->thr);
      L->tau = tau;
      L->field = field;
      L->key = ss_hash32(L->seed ^ ss_hash32(L->half_sweeps + 0x9e3779b9u));
      L->dM = 0;
      L->dB = 0;
    }
    const double *thr = L->thr;
    uint32_t key = L->key;
    int parity = (int)(L->half_sweeps & 1);
    int end = L->rows_done + count < h ? L->rows_done + count : h;
    count -= end - L->rows_done;
    int dM = 0, dB = 0;
    for (int j = L->rows_done; j < end; j++) {
      int y = (j * L->stride) % h;
      int row = y * w;
      int up = (y == 0 ? h - 1 : y - 1) * w;
      int down = (y == h - 1 ? 0 : y + 1) * w;
      for (int x = (y + parity) & 1; x < w; x += 2) {
        int i = row + x;
        int c = s[row + (x == 0 ? w - 1 : x - 1)] + s[row + (x == w - 1 ? 0 : x + 1)] + s[up + x] +
                s[down + x];
        uint32_t r = (uint32_t)i ^ key;
        r = (r ^ (r >> 16)) * 0x85ebca6bu;
        r = (r ^ (r >> 13)) * 0xc2b2ae35u;
        r = r ^ (r >> 16);
        int next = (double)r < thr[c] ? 1 : 0;
        int warmth = heat[i];
        warmth -= (warmth + 7) >> 3;
        if (next != s[i]) {
          int d = next ? 2 : -2;
          dM += d;
          dB += d * (2 * c - 4);
          s[i] = (uint8_t)next;
          warmth += 72;
          if (warmth > 255) warmth = 255;
        }
        heat[i] = (uint8_t)warmth;
        int level = next ? 65535 : 0;
        int f = fast[i];
        fast[i] = (uint16_t)(f + ((level - f) >> 2));
        int g = slow[i];
        slow[i] = (uint16_t)(g + ((level - g) >> 6));
      }
    }
    L->dM += dM;
    L->dB += dB;
    L->rows_done = end;
    if (end == h) {
      L->magnetisation += L->dM;
      L->bonds += L->dB;
      L->rows_done = 0;
      L->half_sweeps = L->half_sweeps + 1;
      double cyc = js_round(o->cycle * 2);
      if (cyc < 16) cyc = 16;
      double step = js_round(PHASE_ONE / cyc);
      if (step < 1) step = 1;
      L->phase = (int)(((long long)L->phase + (long long)step) % PHASE_ONE);
    }
  }
}

static void half_sweep(Lattice *L) { advance_rows(L, L->height - L->rows_done); }
static void sweep(Lattice *L) {
  half_sweep(L);
  half_sweep(L);
}

static void lattice_free(Lattice *L) {
  free(L->spins);
  free(L->heat);
  free(L->fast);
  free(L->slow);
  memset(L, 0, sizeof *L);
}

static void lattice_init(Lattice *L, uint32_t seed, const IsingOptions *o, int width, int height,
                         Start start);

/* The opening state, grown by inverse block-spin steps (ising.ts compose). */
static void compose(Lattice *L) {
  double tau = temperature_now(L);
  IsingOptions still = L->o;
  still.temperature = tau;
  still.journey = 0;
  int level = 0;
  while (level < 3 && (L->width >> (level + 1)) % 2 == 0 && (L->height >> (level + 1)) % 2 == 0)
    level++;
  while (level > 0 && ((L->width >> level) < 8 || (L->height >> level) < 8)) level--;
  Lattice coarse;
  lattice_init(&coarse, ss_hash32(L->seed ^ 0x0c0a75eu), &still, L->width >> level,
               L->height >> level, START_RANDOM);
  static const int SWEEPS[4] = {240, 40, 24, 0};
  for (int i = 0; i < SWEEPS[0]; i++) sweep(&coarse);
  for (int l = level - 1; l >= 0; l--) {
    int w = L->width >> l, h = L->height >> l;
    Lattice tmp;
    Lattice *fine = L;
    if (l != 0) {
      lattice_init(&tmp, ss_hash32(L->seed ^ (0x0c0a75eu + (uint32_t)l)), &still, w, h, START_UP);
      fine = &tmp;
    }
    for (int y = 0; y < h; y++) {
      int row = (y >> 1) * coarse.width;
      for (int x = 0; x < w; x++) fine->spins[y * w + x] = coarse.spins[row + (x >> 1)];
    }
    if (l == 0) {
      lattice_free(&coarse);
      return;
    }
    recount(fine, &fine->magnetisation, &fine->bonds);
    for (int i = 0; i < SWEEPS[level - l]; i++) sweep(fine);
    lattice_free(&coarse);
    coarse = tmp;
  }
  if (level == 0) memcpy(L->spins, coarse.spins, (size_t)L->size);
  lattice_free(&coarse);
}

static void lattice_init(Lattice *L, uint32_t seed, const IsingOptions *o, int width, int height,
                         Start start) {
  memset(L, 0, sizeof *L);
  L->seed = seed;
  L->o = *o;
  L->width = width;
  L->height = height;
  L->size = width * height;
  L->phase = (int)js_round(0.12 * PHASE_ONE);
  L->tau = 1;
  L->spins = calloc((size_t)L->size, 1);
  L->heat = calloc((size_t)L->size, 1);
  L->fast = calloc((size_t)L->size, sizeof(uint16_t));
  L->slow = calloc((size_t)L->size, sizeof(uint16_t));
  int stride = (int)js_round(height * 0.382);
  if (stride < 1) stride = 1;
  while (gcd(stride, height) != 1) stride++;
  L->stride = stride;

  if (start == START_CRITICAL) compose(L);
  else if (start == START_RANDOM) {
    uint32_t key = ss_hash32(L->seed ^ 0x51ed270bu);
    for (int i = 0; i < L->size; i++) L->spins[i] = (uint8_t)(ss_hash32((uint32_t)i ^ key) & 1);
  } else memset(L->spins, 1, (size_t)L->size);

  for (int i = 0; i < L->size; i++) {
    int level = L->spins[i] ? 65535 : 0;
    L->fast[i] = (uint16_t)level;
    L->slow[i] = (uint16_t)(start == START_CRITICAL ? (level + 32768) >> 1 : level);
  }
  recount(L, &L->magnetisation, &L->bonds);
  L->tau = temperature_now(L);

  if (start == START_CRITICAL) {
    int phase = L->phase;
    for (int i = 0; i < 8; i++) sweep(L);
    L->phase = phase;
    L->half_sweeps = 0;
  }
}

/* ────────────────────────────── artwork.ts ────────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, field_tex, lut;
  uint8_t *field;
  Lattice lattice;
  int owed, stale, dark, view;
  double drift_angle;
  float background[3];
  GLint u_field, u_lut, u_grid, u_centre, u_span, u_bg, u_dark, u_pixel, u_exposure, u_walls,
      u_shimmer, u_frame, u_view, u_fine;
} State;

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_field, "uField"); U(u_lut, "uLut"); U(u_grid, "uGrid"); U(u_centre, "uCentre");
  U(u_span, "uSpan"); U(u_bg, "uBackground"); U(u_dark, "uDark"); U(u_pixel, "uPixel");
  U(u_exposure, "uExposure"); U(u_walls, "uWalls"); U(u_shimmer, "uShimmer");
  U(u_frame, "uFrame"); U(u_view, "uView"); U(u_fine, "uFine");
#undef U

  s->field = calloc((size_t)GRID_WIDTH * GRID_HEIGHT * 4, 1);
  s->field_tex = ss_texture(GRID_WIDTH, GRID_HEIGHT, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR,
                            GL_REPEAT, NULL);
  glBindTexture(GL_TEXTURE_2D, s->field_tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  static const char *VIEWS[] = {"domains", "walls", "memory"};
  s->view = 0;
  for (int i = 0; i < 3; i++)
    if (P_is(p, "reading", VIEWS[i])) s->view = i;

  /* reset() */
  Rng r;
  rng_init(&r, ctx->seed);
  s->drift_angle = rng_range(&r, 0, M_PI * 2);
  IsingOptions o = {
      .temperature = P_num(p, "temperature"),
      .journey = P_num(p, "journey"),
      .cycle = P_num(p, "period") * P_num(p, "tempo"),
      .stray = P_num(p, "stray"),
      .balance = P_num(p, "balance"),
  };
  lattice_init(&s->lattice, ctx->seed, &o, GRID_WIDTH, GRID_HEIGHT, START_CRITICAL);
  s->owed = 0;
  s->stale = 1;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  s->owed += (int)js_round(P_num(&s->ctx->params, "tempo") * 2 * GRID_HEIGHT * f->dt * ACC_ONE);
  int rows = s->owed >> 10;
  s->owed -= rows << 10;
  if (rows > 0) {
    advance_rows(&s->lattice, rows);
    s->stale = 1;
  }
}

static void upload(State *s) {
  const Lattice *L = &s->lattice;
  uint8_t *field = s->field;
  for (int i = 0, o = 0; i < L->size; i++, o += 4) {
    field[o] = (uint8_t)(L->fast[i] >> 8);
    field[o + 1] = (uint8_t)(L->slow[i] >> 8);
    field[o + 2] = L->heat[i];
    field[o + 3] = (uint8_t)(L->spins[i] * 255);
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->field_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_WIDTH, GRID_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, field);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->stale = 0;
}

static double wrap(double x, double n) { return fmod(fmod(x, n) + n, n); }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->stale) upload(s);

  double seconds = f->time + f->alpha * f->dt;
  double distance = seconds * DRIFT_SPEED * P_num(p, "drift");
  double cx = wrap(GRID_WIDTH / 2.0 + distance * cos(s->drift_angle), GRID_WIDTH);
  double cy = wrap(GRID_HEIGHT / 2.0 + distance * sin(s->drift_angle), GRID_HEIGHT);

  double aspect = (double)c->w / c->h;
  double portrait = sqrt(fmax(1, 0.75 / aspect));
  double rows = fmin(fmin((GRID_HEIGHT / P_num(p, "scale")) * portrait, GRID_HEIGHT),
                     GRID_WIDTH / aspect);
  double span_w = rows * aspect, span_h = rows;

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->field_tex);
  glUniform1i(s->u_field, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->u_lut, 1);
  glUniform2f(s->u_grid, GRID_WIDTH, GRID_HEIGHT);
  glUniform2f(s->u_centre, (float)cx, (float)cy);
  glUniform2f(s->u_span, (float)span_w, (float)span_h);
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_pixel, (float)(span_h / c->h));
  glUniform1f(s->u_exposure, (float)P_num(p, "exposure"));
  glUniform1f(s->u_walls, (float)P_num(p, "walls"));
  glUniform1f(s->u_shimmer, (float)P_num(p, "shimmer"));
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform1i(s->u_view, s->view);
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->field_tex);
  glDeleteTextures(1, &s->lut);
  free(s->field);
  lattice_free(&s->lattice);
}

const ArtDesc ART = {
    .id = "016",
    .slug = "spontaneous-order",
    .title = "Spontaneous Order",
    .title_ko = "저절로 생긴 질서",
    .statement =
        "Nothing in this piece knows about anything more than one step away. A spin consults four "
        "neighbours and the temperature, and turns or does not. Yet at one temperature \xe2\x80\x94 a "
        "number Lars Onsager wrote down exactly in 1944 \xe2\x80\x94 the lattice becomes correlated "
        "across its whole width, and structure appears at every scale between a single site and the "
        "entire surface. That is the moment a magnet becomes a magnet, and also the moment water stops "
        "being distinguishable from steam: different substances, the same picture. The piece spends "
        "most of its time there, lets the order set into continents, melts it, and comes back.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* view span is recomputed from ctx->w/h every frame */
    .destroy = destroy,
};
