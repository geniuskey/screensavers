/*
 * 004 Golden Growth — port of gallery/src/artworks/004-golden-growth (v1.0.0).
 * Renderer: Canvas 2D (core/c2d). Geometry from phyllotaxis.ts, closed form.
 *
 * The browser version keeps one sprite canvas per (mip, tone); here the
 * sprites of one mip level share an atlas canvas (8×8 cells) so the florets
 * of a frame batch into a few draw calls. The pixels are the same.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdlib.h>
#include <string.h>

#define TAU_ SS_TAU
#define MAX_FLORETS 3000
#define WANDER_LENGTH 240.0
#define WANDER_AMPLITUDE (5 * M_PI / 180)
#define RING_LENGTH 70.0
#define TONES 64
#define NMIPS 4
#define START_CLOCK (2.0 * MAX_FLORETS)
#define BREATH_PERIOD 96.0
#define GRAIN_SIZE 128
#define GLOW_FROM 0.42
#define GLOW_REACH 3.4
#define GLOW_STRENGTH 0.3
#define GLOW_SPRITE 64
#define ATLAS_PAD 4
static const int MIPS[NMIPS] = {160, 80, 40, 20};

static const ParamDef PARAMS[] = {
    {"angle", P_NUM, 137.508},    {"wander", P_NUM, 0.3},       {"count", P_NUM, 1200},
    {"gradient", P_NUM, 4},       {"fill", P_NUM, 0.82},        {"rate", P_NUM, 5},
    {"spin", P_NUM, 0.4},         {"shape", P_STR, 0, "pearl"}, {"color", P_STR, 0, "age"},
    {"spirals", P_STR, 0, "21"},  {"variation", P_NUM, 0.5},    {"palette", P_STR, 0, "aurora"},
    {"scale", P_NUM, 0.92},
};

static const RefDef REFS[] = {
    {137508, ""},
    {608112, "shape=petal palette=rose gradient=6 count=700"},
    {137300, "angle=137.3 wander=0 palette=gilt"},
    {340021, "color=spirals spirals=34 palette=glacier gradient=3 wander=0"},
    {271828, "color=rings palette=ember scale=2"},
    {135100, "angle=135.1 wander=0 gradient=2 shape=ring palette=vermilion"},
};

typedef struct {
  int chirality;
  double phase;
  uint32_t wander_salt, ring_salt, jitter_salt;
} Identity;

typedef struct {
  const ArtCtx *ctx;
  Identity id;
  double clock, rotation;
  const Palette *pal;
  /* florets (structure of arrays, oldest first) */
  float x[MAX_FLORETS + 1], y[MAX_FLORETS + 1], size[MAX_FLORETS + 1], angle[MAX_FLORETS + 1],
      tone[MAX_FLORETS + 1], alpha[MAX_FLORETS + 1];
  C2DColor fills[TONES], edges[TONES], lights[TONES];
  C2D *g;
  C2D *pearls[NMIPS]; /* atlas per mip: 8×8 cells of (size + 2·pad) */
  C2D *glows;         /* atlas of the glow sprites */
  C2D *grain_tile;
  C2DPaint grain;
} State;

/* ───────────────────────────── phyllotaxis.ts ─────────────────────────── */
static const double GOLDEN_ANGLE = 180 * (3 - 2.2360679774997896964);

static double head_radius(double m, double count, double gradient) {
  if (m <= 0) return 0;
  if (gradient <= 1.0005) return sqrt(m / count);
  double M = count / (2 * log(gradient));
  return sqrt(expm1(m / M) / (gradient * gradient - 1));
}

static double cell_radius(double m, double count, double gradient) {
  if (gradient <= 1.0005) return 1 / sqrt(count);
  double M = count / (2 * log(gradient));
  return exp(m / (2 * M)) / sqrt(M * (gradient * gradient - 1));
}

static double lattice(uint32_t salt, double j) {
  uint32_t ij = (uint32_t)(int32_t)j;
  return ss_hash32((ij * 0x9e3779b1u) ^ salt) / 2147483648.0 - 1;
}

static double smooth_noise(uint32_t salt, double x) {
  double j = floor(x), f = x - j;
  double a = lattice(salt, j), b = lattice(salt, j + 1);
  double s = f * f * f * (f * (f * 6 - 15) + 10);
  return a + (b - a) * s;
}

static double floret_jitter(uint32_t salt, double index) {
  uint32_t i = (uint32_t)(int32_t)index;
  return ss_hash32((i * 0x85ebca6bu) ^ salt ^ 0x5bd1e995u) / 2147483648.0 - 1;
}

static double wander_shape(uint32_t salt, double index) {
  double v = smooth_noise(salt, index / WANDER_LENGTH);
  double a = fabs(v);
  double t = fmin(1, fmax(0, (a - 0.45) / 0.55));
  double sg = v > 0 ? 1 : v < 0 ? -1 : 0;
  return sg * t * t * (3 - 2 * t);
}

static Identity head_identity(uint32_t seed) {
  uint32_t a = ss_hash32(seed ^ 0x68bc21ebu);
  uint32_t b = ss_hash32(a ^ 0x02e5be93u);
  Identity id;
  id.chirality = (a & 1) ? 1 : -1;
  id.phase = (b / 4294967296.0) * TAU_;
  id.wander_salt = ss_hash32(b ^ 0x1b873593u);
  id.ring_salt = ss_hash32(b ^ 0xcc9e2d51u);
  id.jitter_salt = ss_hash32(b ^ 0x27d4eb2fu);
  return id;
}

static double smoothstep_(double a, double b, double x) {
  double t = fmin(1, fmax(0, (x - a) / (b - a)));
  return t * t * (3 - 2 * t);
}
static double frac_(double x) { return x - floor(x); }

static double floret_angle(double index, double clock, double angle, double wander, const Identity *id) {
  double age = clock - index;
  double turns = frac_(index * (GOLDEN_ANGLE / 360)) - (age * (angle - GOLDEN_ANGLE)) / 360;
  double slip = wander > 0 ? wander * WANDER_AMPLITUDE * wander_shape(id->wander_salt, index) : 0;
  return id->phase + id->chirality * (TAU_ * turns + slip);
}

static double bloom_curve(double rho, double bloom) {
  double d = rho - bloom;
  double w = d < 0 ? 0.3 : 0.36;
  return 0.07 + 0.93 * exp(-(d * d) / (w * w));
}

static int layout(State *s, double clock, double rotation, double bloom_at) {
  const Params *p = &s->ctx->params;
  double count = P_num(p, "count"), gradient = P_num(p, "gradient"), angle = P_num(p, "angle");
  double fill = P_num(p, "fill"), wander = P_num(p, "wander"), variation = P_num(p, "variation");
  int rings = P_is(p, "color", "rings"), spirals = P_is(p, "color", "spirals");
  double newest = floor(clock);
  int oldest = (int)fmin(ceil(count), MAX_FLORETS);
  int arms = (int)fmax(1, floor(atof(P_str(p, "spirals")) + 0.5));
  double youth = fmax(3, count * 0.004);
  int n = 0;
  for (int k = oldest; k >= 0; k--) {
    double index = newest - k;
    double m = clock - index;
    double u = m / count;
    if (u >= 1) continue;
    double rho = head_radius(m, count, gradient);
    double theta = floret_angle(index, clock, angle, wander, &s->id) + rotation;
    double jitter = floret_jitter(s->id.jitter_salt, index);
    double tint = floret_jitter(s->id.jitter_salt ^ 0x3c6ef372u, index);
    double born = smoothstep_(0, youth, m);
    double shed = 1 - smoothstep_(0.86, 1, u);
    double size = fill * cell_radius(m, count, gradient) * born * (0.25 + 0.75 * shed) *
                  (1 + 0.16 * variation * jitter);
    double bloom = bloom_curve(rho, bloom_at);
    double ring = smooth_noise(s->id.ring_salt, index / RING_LENGTH);
    double tone;
    if (rings) {
      tone = (0.5 + 0.62 * ring) * (0.45 + 0.55 * bloom);
    } else if (spirals) {
      double ii = fmod(fmod(index, arms) + arms, arms);
      double phase = ii / arms;
      tone = (1 - fabs(2 * phase - 1)) * (0.5 + 0.5 * bloom) + 0.04;
    } else {
      tone = bloom * (0.82 + 0.3 * ring);
    }
    tone += 0.05 * variation * tint;
    s->x[n] = (float)(rho * cos(theta));
    s->y[n] = (float)(rho * sin(theta));
    s->size[n] = (float)size;
    s->angle[n] = (float)theta;
    s->tone[n] = (float)fmin(1, fmax(0, tone));
    s->alpha[n] = (float)(sqrt(shed) * smoothstep_(0, youth * 0.5, m));
    n++;
  }
  return n;
}

/* ─────────────────────────────── resources ────────────────────────────── */
static void mix3(const float *a, const float *b, double t, float *out) {
  for (int i = 0; i < 3; i++) out[i] = (float)(a[i] + (b[i] - a[i]) * t);
}
/* css(c, alpha): `rgb(R G B / a)` with rounded channels */
static C2DColor css(const float *c, double alpha) {
  return c2d_rgba8((int)floor(c[0] * 255 + 0.5), (int)floor(c[1] * 255 + 0.5), (int)floor(c[2] * 255 + 0.5),
                   alpha);
}

static int cell_of(int mip) { return (mip < 0 ? GLOW_SPRITE : MIPS[mip]) + 2 * ATLAS_PAD; }

static void release_sprites(State *s) {
  for (int i = 0; i < NMIPS; i++) { c2d_free(s->pearls[i]); s->pearls[i] = NULL; }
  c2d_free(s->glows);
  s->glows = NULL;
}

static void apply_palette(State *s) {
  const Params *p = &s->ctx->params;
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->pal = pal;
  float ground[3], deepest[3], white[3] = {1, 1, 1};
  ss_hex(pal->background, ground);
  ss_hex(pal->stops[pal->nstops - 1], deepest);
  release_sprites(s);
  for (int m = 0; m < NMIPS; m++) s->pearls[m] = c2d_new(cell_of(m) * 8, cell_of(m) * 8);
  s->glows = c2d_new(cell_of(-1) * 8, cell_of(-1) * 8);

  for (int t = 0; t < TONES; t++) {
    float base[3], light[3], shade[3], tmp[3];
    ss_sample_ramp(pal->stops, pal->nstops, (double)t / (TONES - 1), base);
    if (pal->dark) mix3(base, white, 0.42, light); else mix3(base, ground, 0.45, light);
    if (pal->dark) mix3(base, ground, 0.62, shade); else mix3(base, deepest, 0.45, shade);
    s->fills[t] = css(base, 1);
    mix3(base, ground, pal->dark ? 0.7 : 0.55, tmp);
    s->edges[t] = css(tmp, 0.9);
    s->lights[t] = css(light, 0.5);

    int col = t % 8, row = t / 8;
    {
      C2D *gg = s->glows;
      int cell = cell_of(-1);
      c2d_save(gg);
      c2d_translate(gg, col * cell + ATLAS_PAD, row * cell + ATLAS_PAD);
      double c = GLOW_SPRITE / 2.0;
      C2DPaint halo = c2d_radial_gradient(c, c, 0, c, c, c);
      c2d_add_stop(&halo, 0, css(base, 0.55));
      c2d_add_stop(&halo, 0.35, css(base, 0.22));
      c2d_add_stop(&halo, 1, css(base, 0));
      c2d_fill_paint(gg, &halo);
      c2d_fill_rect(gg, 0, 0, GLOW_SPRITE, GLOW_SPRITE);
      c2d_restore(gg);
    }
    for (int level = 0; level < NMIPS; level++) {
      C2D *g = s->pearls[level];
      int size = MIPS[level], cell = cell_of(level);
      c2d_save(g);
      c2d_translate(g, col * cell + ATLAS_PAD, row * cell + ATLAS_PAD);
      double c = size / 2.0, r = size / 2.0 - 0.5;
      C2DPaint gradient = c2d_radial_gradient(c - r * 0.3, c - r * 0.34, r * 0.04, c, c, r);
      c2d_add_stop(&gradient, 0, css(light, 1));
      c2d_add_stop(&gradient, 0.42, css(base, 1));
      mix3(base, shade, 0.7, tmp);
      c2d_add_stop(&gradient, 0.86, css(tmp, 1));
      c2d_add_stop(&gradient, 1, css(shade, 1));
      c2d_fill_paint(g, &gradient);
      c2d_begin_path(g);
      c2d_arc(g, c, c, r, 0, TAU_, 0);
      c2d_fill(g);
      c2d_restore(g);
    }
  }
}

static void build_grain(State *s) {
  static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
  uint32_t h = 0x9e3779b9u;
  for (int i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
    h = (h ^ (h >> 15)) * 0x2c1b3c6du;
    h = (h ^ (h >> 12)) * 0x297a2d39u;
    h ^= h >> 15;
    uint8_t v = (h & 1) ? 255 : 0;
    data[i * 4] = v;
    data[i * 4 + 1] = v;
    data[i * 4 + 2] = v;
    data[i * 4 + 3] = 3;
    h = h + 0x9e3779b9u;
  }
  s->grain_tile = c2d_new(GRAIN_SIZE, GRAIN_SIZE);
  c2d_put_image_data(s->grain_tile, data, GRAIN_SIZE, GRAIN_SIZE, 0, 0);
  s->grain = c2d_pattern(s->grain_tile);
}

/* ─────────────────────────────── lifecycle ────────────────────────────── */
static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  apply_palette(s);
  build_grain(s);
  s->id = head_identity(ctx->seed);
  s->clock = START_CLOCK;
  s->rotation = 0;
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  const Params *p = &s->ctx->params;
  s->clock += P_num(p, "rate") * f->dt;
  s->rotation = fmod(s->rotation + (P_num(p, "spin") * M_PI / 180) * f->dt, TAU_);
}

static int tone_index(float t) {
  int i = (int)floor(t * TONES);
  return i > TONES - 1 ? TONES - 1 : i;
}

static void draw_bed(State *s, double cx, double cy, double R) {
  C2D *g = s->g;
  float ground[3], tint[3], c[3];
  ss_hex(s->pal->background, ground);
  ss_sample_ramp(s->pal->stops, s->pal->nstops, s->pal->dark ? 0.3 : 0.12, tint);
  C2DPaint gradient = c2d_radial_gradient(cx, cy, 0, cx, cy, R * 1.04);
  double strength = s->pal->dark ? 0.26 : 0.2;
  mix3(ground, tint, strength * 0.55, c); c2d_add_stop(&gradient, 0, css(c, 1));
  mix3(ground, tint, strength, c);        c2d_add_stop(&gradient, 0.5, css(c, 1));
  mix3(ground, tint, strength * 0.45, c); c2d_add_stop(&gradient, 0.82, css(c, 1));
  c2d_add_stop(&gradient, 1, css(ground, 1));
  c2d_fill_paint(g, &gradient);
  c2d_begin_path(g);
  c2d_arc(g, cx, cy, R * 1.04, 0, TAU_, 0);
  c2d_fill(g);
}

static void draw_glow(State *s, int count, double cx, double cy, double R, double width, double height) {
  C2D *g = s->g;
  int cell = cell_of(-1);
  c2d_composite(g, C2D_LIGHTER);
  for (int i = 0; i < count; i++) {
    double lit = (s->tone[i] - GLOW_FROM) / (1 - GLOW_FROM);
    if (lit <= 0) continue;
    double sz = s->size[i] * R * GLOW_REACH;
    double x = cx + s->x[i] * R, y = cy + s->y[i] * R;
    if (x + sz < 0 || x - sz > width || y + sz < 0 || y - sz > height) continue;
    c2d_global_alpha(g, GLOW_STRENGTH * lit * s->alpha[i]);
    int t = tone_index(s->tone[i]);
    c2d_draw_image_sub(g, s->glows, (t % 8) * cell + ATLAS_PAD, (t / 8) * cell + ATLAS_PAD, GLOW_SPRITE,
                       GLOW_SPRITE, x - sz, y - sz, 2 * sz, 2 * sz);
  }
  c2d_composite(g, C2D_SOURCE_OVER);
}

static void draw_pearls(State *s, int count, double cx, double cy, double R, double width, double height,
                        double dpr) {
  C2D *g = s->g;
  c2d_image_smoothing(g, 1);
  for (int i = 0; i < count; i++) {
    double sz = s->size[i] * R;
    if (sz < 0.2) continue;
    double x = cx + s->x[i] * R, y = cy + s->y[i] * R;
    if (x + sz < 0 || x - sz > width || y + sz < 0 || y - sz > height) continue;
    int t = tone_index(s->tone[i]);
    double pixels = 2 * sz * dpr;
    int mip = NMIPS - 1;
    while (mip > 0 && MIPS[mip] < pixels) mip--;
    int cell = cell_of(mip);
    c2d_global_alpha(g, s->alpha[i]);
    c2d_draw_image_sub(g, s->pearls[mip], (t % 8) * cell + ATLAS_PAD, (t / 8) * cell + ATLAS_PAD, MIPS[mip],
                       MIPS[mip], x - sz, y - sz, 2 * sz, 2 * sz);
  }
}

static void draw_rings(State *s, int count, double cx, double cy, double R, double width, double height,
                       double dpr) {
  C2D *g = s->g;
  for (int i = 0; i < count; i++) {
    double sz = s->size[i] * R;
    if (sz < 0.2) continue;
    double x = cx + s->x[i] * R, y = cy + s->y[i] * R;
    if (x + sz < 0 || x - sz > width || y + sz < 0 || y - sz > height) continue;
    int t = tone_index(s->tone[i]);
    double line = fmin(sz * 0.5, fmax(0.75 / dpr, sz * 0.17));
    c2d_global_alpha(g, s->alpha[i]);
    c2d_stroke_color(g, s->fills[t]);
    c2d_line_width(g, line);
    c2d_begin_path(g);
    c2d_arc(g, x, y, sz - line / 2, 0, TAU_, 0);
    c2d_stroke(g);
    if (sz > 2.5) {
      c2d_fill_color(g, s->fills[t]);
      c2d_begin_path(g);
      c2d_arc(g, x, y, sz * 0.2, 0, TAU_, 0);
      c2d_fill(g);
    }
  }
}

static void draw_petals(State *s, int count, double cx, double cy, double R, double width, double height) {
  C2D *g = s->g;
  int detail = s->ctx->quality != Q_LOW;
  c2d_line_join(g, C2D_ROUND_JOIN);
  for (int i = 0; i < count; i++) {
    double sz = s->size[i] * R;
    if (sz < 0.25) continue;
    double x = cx + s->x[i] * R, y = cy + s->y[i] * R;
    double reach = sz * 3.2;
    if (x + reach < 0 || x - reach > width || y + reach < 0 || y - reach > height) continue;
    int t = tone_index(s->tone[i]);
    double ux = cos(s->angle[i]), uy = sin(s->angle[i]);
    double px = -uy, py = ux;
    double bx = x - ux * sz * 0.9, by = y - uy * sz * 0.9;
    double tx = x + ux * sz * 2.1, ty = y + uy * sz * 2.1;
    double w = sz * 1.28;
    c2d_global_alpha(g, s->alpha[i]);
    c2d_begin_path(g);
    c2d_move_to(g, bx, by);
    c2d_bezier_curve_to(g, bx + ux * sz * 0.5 + px * w, by + uy * sz * 0.5 + py * w,
                        tx - ux * sz * 1.0 + px * w * 0.72, ty - uy * sz * 1.0 + py * w * 0.72, tx, ty);
    c2d_bezier_curve_to(g, tx - ux * sz * 1.0 - px * w * 0.72, ty - uy * sz * 1.0 - py * w * 0.72,
                        bx + ux * sz * 0.5 - px * w, by + uy * sz * 0.5 - py * w, bx, by);
    c2d_fill_color(g, s->fills[t]);
    c2d_fill(g);
    c2d_stroke_color(g, s->edges[t]);
    c2d_line_width(g, fmax(0.5, sz * 0.1));
    c2d_stroke(g);
    if (detail && sz > 3) {
      c2d_stroke_color(g, s->lights[t]);
      c2d_line_width(g, fmax(0.5, sz * 0.09));
      c2d_begin_path(g);
      c2d_move_to(g, x - ux * sz * 0.2, y - uy * sz * 0.2);
      c2d_line_to(g, x + ux * sz * 1.5, y + uy * sz * 1.5);
      c2d_stroke(g);
    }
  }
}

static void draw_grain(State *s) {
  if (s->ctx->quality == Q_LOW) return;
  C2D *g = s->g;
  c2d_save(g);
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_fill_paint(g, &s->grain);
  c2d_fill_rect(g, 0, 0, s->ctx->w, s->ctx->h);
  c2d_restore(g);
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  C2D *g = s->g;
  double dpr = ctx->dpr, width = ctx->w / dpr, height = ctx->h / dpr;
  double sub = f->alpha * f->dt;
  double time = f->time + sub;

  int count = layout(s, s->clock + P_num(p, "rate") * sub,
                     s->rotation + (P_num(p, "spin") * M_PI / 180) * sub,
                     0.5 + 0.07 * sin((TAU_ * time) / BREATH_PERIOD));

  double cx = width / 2, cy = height / 2;
  double R = P_num(p, "scale") * 0.5 * fmin(width, height);

  c2d_global_alpha(g, 1);
  c2d_fill_css(g, s->pal->background);
  c2d_fill_rect(g, 0, 0, width, height);
  draw_bed(s, cx, cy, R);

  if (s->pal->dark && ctx->quality != Q_LOW) draw_glow(s, count, cx, cy, R, width, height);
  if (P_is(p, "shape", "petal")) draw_petals(s, count, cx, cy, R, width, height);
  else if (P_is(p, "shape", "ring")) draw_rings(s, count, cx, cy, R, width, height, dpr);
  else draw_pearls(s, count, cx, cy, R, width, height, dpr);

  c2d_global_alpha(g, 1);
  draw_grain(s);
  c2d_present(g);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
}

static void destroy(void *sp) {
  State *s = sp;
  release_sprites(s);
  c2d_free(s->grain_tile);
  c2d_free(s->g);
}

const ArtDesc ART = {
    .id = "004",
    .slug = "golden-growth",
    .title = "Golden Growth",
    .title_ko = "황금의 성장",
    .statement =
        "A sunflower does not know the Fibonacci numbers. It does one thing: it places each new floret a fixed "
        "angle round from the last, and lets growth carry the older ones away. If that angle is the golden "
        "angle, no two florets ever line up, no gap is ever left, and the spirals that the eye counts — 21 one "
        "way, 34 the other — fall out as a consequence that nobody put there. This work is that single act, "
        "repeated five times a second, for as long as you care to watch. What you are looking at is also a "
        "clock. The centre is the present; every ring outward is older; and whatever happened to the angle on "
        "the way is still written in the head as it drifts toward the rim.",
    .timestep = 0,
    .params = PARAMS,
    .nparams = SS_COUNT(PARAMS),
    .refs = REFS,
    .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
