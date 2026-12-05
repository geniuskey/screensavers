/*
 * 046 Drift — port of gallery/src/artworks/046-drift (v1.0.0).
 * Wright–Fisher population with infinite-alleles mutation on the CPU, one
 * generation per texture row; a single present shader cuts the section.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* The noise that folds and grains the stone repeats after this many generations. */
#define PERIOD 65536
/* Generations kept beyond the newest one that is shown. */
#define LEAD 4
#define JUMP 0.08
#define ADVANTAGED (1.0 / 400)
#define RESCALE 18446744073709551616.0 /* 2^64 */
#define LIGHTEN 0.3
#define DARKEN 0.5

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform sampler2D uStrata;\n"
    "uniform vec2 uRes;\n"
    "uniform vec2 uSize;        // texels: (frequency, generations)\n"
    "uniform float uVisible;    // generations across the canvas\n"
    "uniform float uRow;        // newest generation, modulo the texture\n"
    "uniform float uMat;        // newest generation, modulo the noise period\n"
    "uniform float uFrac;\n"
    "uniform float uLead;\n"
    "uniform float uFold;\n"
    "uniform float uBend;\n"
    "uniform float uSoft;\n"
    "uniform float uGrain;\n"
    "uniform float uRelief;\n"
    "uniform float uSheen;\n"
    "uniform vec3 uGround;\n"
    "uniform float uFrame;\n"
    "uniform int uFine;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "const float PERIOD = 65536.0;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float hash(ivec2 p) {\n"
    "  return float(pcg(uint(p.x) + pcg(uint(p.y)))) * (1.0 / 4294967295.0);\n"
    "}\n"
    "// Value noise whose first coordinate repeats after 'wrap' cells.\n"
    "float noise(vec2 p, float wrap) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);\n"
    "  int w = int(wrap);\n"
    "  int x0 = int(mod(i.x, wrap));\n"
    "  int x1 = (x0 + 1) % w;\n"
    "  int y0 = int(i.y);\n"
    "  return mix(mix(hash(ivec2(x0, y0)), hash(ivec2(x1, y0)), f.x),\n"
    "             mix(hash(ivec2(x0, y0 + 1)), hash(ivec2(x1, y0 + 1)), f.x), f.y);\n"
    "}\n"
    "float wave(float g, float length, float row) {\n"
    "  return noise(vec2(g / length, row), PERIOD / length) - 0.5;\n"
    "}\n"
    "\n"
    "// How far the whole stack is displaced at generation g. Every band moves by\n"
    "// the same amount (the frequency axis wraps), so no width changes.\n"
    "float fold(float g) {\n"
    "  return uFold * (0.62 * wave(g, 1024.0, 3.0) + 0.3 * wave(g, 256.0, 11.0) + 0.08 * wave(g, 64.0, 23.0));\n"
    "}\n"
    "\n"
    "vec4 layer(float y, float rel) {\n"
    "  return texture(uStrata, vec2(y, (uRow + rel + 0.5) / uSize.y));\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 uv = gl_FragCoord.xy / uRes;\n"
    "  float perPixel = uVisible / uRes.x;\n"
    "  float rel = uFrac - uLead - (1.0 - uv.x) * uVisible;\n"
    "  float g = uMat + rel;\n"
    "\n"
    "  // The layers are not laid quite flat: each is a slightly bent line.\n"
    "  float bend = 14.0 * (noise(vec2(g / 512.0, uv.y * 2.3 + 40.0), PERIOD / 512.0) - 0.5)\n"
    "             + 5.0 * (noise(vec2(g / 128.0, uv.y * 7.0 + 90.0), PERIOD / 128.0) - 0.5);\n"
    "  rel += bend * uBend;\n"
    "  g += bend * uBend;\n"
    "\n"
    "  float y = uv.y + fold(g);\n"
    "\n"
    "  // A cut through soft stone is never one generation sharp.\n"
    "  float reach = max(uSoft, perPixel) * 0.4;\n"
    "  vec4 c;\n"
    "  if (uFine > 0) {\n"
    "    c = 70.0 * layer(y, rel)\n"
    "      + 56.0 * (layer(y, rel - reach) + layer(y, rel + reach))\n"
    "      + 28.0 * (layer(y, rel - 2.0 * reach) + layer(y, rel + 2.0 * reach))\n"
    "      + 8.0 * (layer(y, rel - 3.0 * reach) + layer(y, rel + 3.0 * reach))\n"
    "      + (layer(y, rel - 4.0 * reach) + layer(y, rel + 4.0 * reach));\n"
    "    c /= 256.0;\n"
    "  } else {\n"
    "    c = 0.375 * layer(y, rel)\n"
    "      + 0.25 * (layer(y, rel - 1.6 * reach) + layer(y, rel + 1.6 * reach))\n"
    "      + 0.0625 * (layer(y, rel - 3.2 * reach) + layer(y, rel + 3.2 * reach));\n"
    "  }\n"
    "  vec3 col = c.rgb;\n"
    "\n"
    "  // Relief: harder bands stand a little proud of softer ones and catch the light.\n"
    "  float ey = 1.5 / uRes.y;\n"
    "  float et = max(1.5 * perPixel, 0.75 * uSoft);\n"
    "  float hx = layer(y, rel + et).a - layer(y, rel - et).a;\n"
    "  float hy = layer(y + ey, rel).a - layer(y - ey, rel).a;\n"
    "  float lit = clamp(-0.55 * hx + 0.83 * hy, -1.0, 1.0);\n"
    "\n"
    "  // Grain. All of it is fixed to the stone and travels with it.\n"
    "  float fine = max(1.4 * perPixel, 0.5);\n"
    "  float cells = floor(PERIOD / fine);\n"
    "  float gx = g * cells / PERIOD;\n"
    "  float gy = y * uRes.y / 1.4;\n"
    "  float speck = noise(vec2(gx, gy), cells) - 0.5;\n"
    "  float lamina = wave(g, 128.0, y * uSize.x * 0.42) + 0.6 * wave(g, 32.0, y * uSize.x * 0.17 + 300.0);\n"
    "  float cloud = noise(vec2(g / 256.0, y * 5.0 + 60.0), PERIOD / 256.0) - 0.5;\n"
    "\n"
    "  float value = dot(col, vec3(0.3, 0.55, 0.15));\n"
    "  col *= 1.0 + uGrain * (0.5 * lamina + 0.28 * speck + 0.3 * cloud);\n"
    "  col += uRelief * lit * (0.1 + 0.5 * value);\n"
    "\n"
    "  // A broad, soft light falls across the slab from the upper left.\n"
    "  vec2 v = uv - 0.5;\n"
    "  float sheen = 1.0 + uSheen * (0.16 * (v.y - 0.6 * v.x) + 0.05 * cloud);\n"
    "  col *= sheen;\n"
    "  col = col / (1.0 + 0.1 * max(max(col.r, col.g), col.b)) * 1.1;\n"
    "\n"
    "  float vignette = smoothstep(0.2, 1.05, dot(v, v) * 2.0);\n"
    "  col = mix(col, uGround, 0.42 * vignette);\n"
    "  col += (hash(ivec2(gl_FragCoord.xy) + ivec2(int(uFrame) * 17, 0)) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

/* ─────────────────────────────── stones ─────────────────────────────── */
typedef struct {
  const char *id, *ground;
  const char *stops[10];
  int n;
} Stone;

static const Stone STONES[] = {
    {"agate", "#070504",
     {"#120d0b", "#3d1c14", "#7e2f1d", "#b85a2c", "#d9a05c", "#ead9bd", "#a9b4b6", "#5d7682", "#2b3a48", "#11151c"}, 10},
    {"jasper", "#070504",
     {"#1a0d0a", "#5e1a14", "#9c3320", "#c8702f", "#dcb163", "#e6dcb4", "#8d9160", "#4a6048", "#22302a", "#0f1412"}, 10},
    {"malachite", "#020806",
     {"#02100b", "#06281d", "#0b4a35", "#11704e", "#2c9a6c", "#73c79a", "#bfe9cf", "#3f8f74", "#0d3b33", "#041a18"}, 10},
    {"lapis", "#03040a",
     {"#060a1e", "#0f1c58", "#1c3a9a", "#3f66c4", "#8aa4dc", "#ece6d2", "#d0aa48", "#7a6230", "#1a2a66", "#080c24"}, 10},
    {"onyx", "#050505",
     {"#0a0a0b", "#2c2b2d", "#5f5d5c", "#a09b93", "#dcd6c9", "#f4f0e6", "#b89878", "#6e4a34", "#2e1f18", "#0c0a09"}, 10},
    {"prism", "#060608", {"#4338d6", "#1c9fe0", "#27d3a2", "#f2d03b", "#f26a3d", "#e0338a", "#4338d6"}, 7},
};

static const Stone *get_stone(const char *id) {
  for (int i = 0; i < SS_COUNT(STONES); i++)
    if (strcmp(STONES[i].id, id) == 0) return &STONES[i];
  return &STONES[0];
}

/* ─────────────────────────── exact sampling ─────────────────────────── */
static double binomial_pmf(int n, int k, double p, const double *lf) {
  return exp(lf[n] - lf[k] - lf[n - k] + k * log(p) + (n - k) * log1p(-p));
}

/* One draw from B(n, p) by inversion from the mode. */
static int binomial(int n, double p, Rng *r, const double *lf) {
  if (n <= 0 || !(p > 0)) return 0;
  if (p >= 1) return n;
  if (p > 0.5) return n - binomial(n, 1 - p, r, lf);
  double q = 1 - p;
  int mode = (int)floor((n + 1) * p);
  if (mode > n) mode = n;
  double top = binomial_pmf(n, mode, p, lf);
  double u = rng_next(r) - top;
  if (u < 0) return mode;
  double up = p / q, down = q / p;
  int hi = mode, lo = mode;
  double fhi = top, flo = top;
  for (;;) {
    int moved = 0;
    if (hi < n && fhi > 0) {
      fhi *= ((double)(n - hi) / (hi + 1)) * up;
      hi++;
      u -= fhi;
      if (u < 0) return hi;
      moved = 1;
    }
    if (lo > 0 && flo > 0) {
      flo *= ((double)lo / (n - lo + 1)) * down;
      lo--;
      u -= flo;
      if (u < 0) return lo;
      moved = 1;
    }
    if (!moved) return mode;
  }
}

static double reflect01(double x) {
  double y = fmod(x, 2);
  if (y < 0) y += 2;
  return y > 1 ? 2 - y : y;
}

static double gaussian(Rng *r) {
  double u = 1 - rng_next(r);
  double v = rng_next(r);
  return sqrt(-2 * log(u)) * cos(2 * M_PI * v);
}

/* ───────────────────────────── population ───────────────────────────── */
/* Parallel arrays for one generation's segments (traits are float32, as in the original). */
typedef struct {
  int length, cap;
  double *allele;
  int *count;
  double *fitness;
  float *tone, *light, *hard;
} Layer;

static void layer_alloc(Layer *l, int cap) {
  l->length = 0;
  l->cap = cap;
  l->allele = malloc(sizeof(double) * cap);
  l->count = malloc(sizeof(int) * cap);
  l->fitness = malloc(sizeof(double) * cap);
  l->tone = malloc(sizeof(float) * cap);
  l->light = malloc(sizeof(float) * cap);
  l->hard = malloc(sizeof(float) * cap);
}

static void layer_free(Layer *l) {
  free(l->allele); free(l->count); free(l->fitness);
  free(l->tone); free(l->light); free(l->hard);
  memset(l, 0, sizeof(*l));
}

static void layer_push(Layer *l, double allele, int count, double fitness, double tone, double light,
                       double hard) {
  int last = l->length - 1;
  if (last >= 0 && l->allele[last] == allele) {
    l->count[last] += count;
    return;
  }
  if (l->length == l->cap) {
    l->cap *= 2;
    l->allele = realloc(l->allele, sizeof(double) * l->cap);
    l->count = realloc(l->count, sizeof(int) * l->cap);
    l->fitness = realloc(l->fitness, sizeof(double) * l->cap);
    l->tone = realloc(l->tone, sizeof(float) * l->cap);
    l->light = realloc(l->light, sizeof(float) * l->cap);
    l->hard = realloc(l->hard, sizeof(float) * l->cap);
  }
  int i = l->length++;
  l->allele[i] = allele;
  l->count[i] = count;
  l->fitness[i] = fitness;
  l->tone[i] = (float)tone;
  l->light[i] = (float)light;
  l->hard[i] = (float)hard;
}

typedef struct {
  int size;
  long generation;
  long born;
  double next_allele;
  Layer a, b;
  Layer *now, *next;
  double *lf;
  int *places;
  int nplaces;
} Population;

static void pop_init(Population *p, int size) {
  p->size = size;
  p->generation = 0;
  p->born = 0;
  p->next_allele = 0;
  p->lf = calloc((size_t)size + 1, sizeof(double));
  for (int k = 2; k <= size; k++) p->lf[k] = p->lf[k - 1] + log((double)k);
  layer_alloc(&p->a, 64);
  layer_alloc(&p->b, 64);
  p->now = &p->a;
  p->next = &p->b;
  p->nplaces = 16;
  p->places = malloc(sizeof(int) * p->nplaces);
}

static void pop_free(Population *p) {
  layer_free(&p->a);
  layer_free(&p->b);
  free(p->lf);
  free(p->places);
  p->lf = NULL;
  p->places = NULL;
}

/* Hoppe's urn: a sample of the stationary state of neutral drift with mutation. */
static void pop_found_stationary(Population *p, Rng *r, double theta) {
  int n = p->size;
  int *label = malloc(sizeof(int) * n);
  int *sizes = malloc(sizeof(int) * n);
  int nsizes = 0;
  for (int i = 0; i < n; i++) {
    if (rng_next(r) * (theta + i) < theta || i == 0) {
      label[i] = nsizes;
      sizes[nsizes++] = 1;
    } else {
      int pick = (int)floor(rng_next(r) * i);
      if (pick > i - 1) pick = i - 1;
      int from = label[pick];
      label[i] = from;
      sizes[from]++;
    }
  }
  int *order = malloc(sizeof(int) * nsizes);
  for (int k = 0; k < nsizes; k++) order[k] = k;
  for (int k = nsizes - 1; k > 0; k--) {
    int j = (int)floor(rng_next(r) * (k + 1));
    if (j > k) j = k;
    int t = order[k];
    order[k] = order[j];
    order[j] = t;
  }
  /* found(): the runs are mapped first (all trait draws), then pushed. */
  double *tone = malloc(sizeof(double) * nsizes * 3);
  for (int k = 0; k < nsizes; k++) {
    tone[k * 3] = rng_next(r);
    tone[k * 3 + 1] = 2 * rng_next(r) - 1;
    tone[k * 3 + 2] = rng_next(r);
  }
  p->now->length = 0;
  p->generation = 0;
  p->born = 0;
  int highest = -1;
  for (int k = 0; k < nsizes; k++) {
    int allele = ++highest;
    layer_push(p->now, allele, sizes[order[k]], 1, tone[k * 3], tone[k * 3 + 1], tone[k * 3 + 2]);
  }
  p->next_allele = highest + 1;
  free(tone);
  free(order);
  free(sizes);
  free(label);
}

static void pop_step(Population *p, Rng *r, double mu, double s, double kin) {
  const double advantaged = ADVANTAGED;
  Layer *from = p->now, *to = p->next;
  to->length = 0;

  double weight = 0, heaviest = 0;
  for (int k = 0; k < from->length; k++) {
    weight += from->count[k] * from->fitness[k];
    if (from->fitness[k] > heaviest) heaviest = from->fitness[k];
  }
  double scale = heaviest > RESCALE ? 1 / RESCALE : 1;

  int left = p->size;
  int last = from->length - 1;
  for (int k = 0; k <= last && left > 0; k++) {
    double w = from->count[k] * from->fitness[k];
    int c = k == last ? left : binomial(left, fmin(1, w / weight), r, p->lf);
    weight -= w;
    left -= c;
    if (c == 0) continue;

    double allele = from->allele[k];
    double fitness = from->fitness[k] * scale;
    double tone = from->tone[k], light = from->light[k], hard = from->hard[k];
    int founders = mu > 0 ? binomial(c, mu, r, p->lf) : 0;
    if (founders == 0) {
      layer_push(to, allele, c, fitness, tone, light, hard);
      continue;
    }
    if (p->nplaces < founders) {
      p->nplaces = founders * 2;
      p->places = realloc(p->places, sizeof(int) * p->nplaces);
    }
    int *places = p->places;
    for (int i = 0; i < founders; i++) {
      int place = (int)floor(rng_next(r) * (c - i));
      if (place > c - i - 1) place = c - i - 1;
      int j = 0;
      while (j < i && places[j] <= place) {
        place++;
        j++;
      }
      for (int m = i; m > j; m--) places[m] = places[m - 1];
      places[j] = place;
    }
    int at = 0;
    for (int i = 0; i < founders; i++) {
      int run = places[i] - at;
      if (run > 0) layer_push(to, allele, run, fitness, tone, light, hard);
      at = places[i] + 1;
      int favoured = s != 0 && rng_next(r) < advantaged;
      int jump = rng_next(r) < JUMP;
      double drawn = rng_next(r);
      double stepped = reflect01(tone + kin * gaussian(r));
      double nl = 2 * rng_next(r) - 1;
      double nh = rng_next(r);
      layer_push(to, p->next_allele++, 1, favoured ? fitness * (1 + s) : fitness, jump ? drawn : stepped,
                 nl, nh);
      p->born++;
    }
    if (c - at > 0) layer_push(to, allele, c - at, fitness, tone, light, hard);
  }
  p->now = to;
  p->next = from;
  p->generation++;
}

/* Write the present generation as one line of `height` RGBA texels. */
static void paint_layer(const Population *p, const uint8_t *lut, uint8_t *out, int height, float *acc) {
  double scale = (double)height / p->size;
  memset(acc, 0, sizeof(float) * height * 4);
  const Layer *l = p->now;
  double before = 0;
  for (int k = 0; k < l->length; k++) {
    long idx = lround(fmax(0, fmin(255, floor((double)l->tone[k] * 255 + 0.5))));
    int index = (int)idx * 4;
    double cr = lut[index], cg = lut[index + 1], cb = lut[index + 2];
    double light = l->light[k];
    if (light >= 0) {
      double t = LIGHTEN * light;
      cr += (255 - cr) * t;
      cg += (255 - cg) * t;
      cb += (255 - cb) * t;
    } else {
      double t = 1 + DARKEN * light;
      cr *= t;
      cg *= t;
      cb *= t;
    }
    double a = (double)l->hard[k] * 255;
    double y0 = before * scale;
    before += l->count[k];
    double y1 = before * scale;
    int first = (int)floor(y0);
    int lastt = (int)ceil(y1) - 1;
    if (lastt > height - 1) lastt = height - 1;
    for (int y = first; y <= lastt; y++) {
      double cover = fmin(y + 1, y1) - fmax(y, y0);
      if (cover <= 0) continue;
      int i = y * 4;
      acc[i] = (float)(acc[i] + cr * cover);
      acc[i + 1] = (float)(acc[i + 1] + cg * cover);
      acc[i + 2] = (float)(acc[i + 2] + cb * cover);
      acc[i + 3] = (float)(acc[i + 3] + a * cover);
    }
  }
  for (int i = 0; i < height * 4; i++) {
    double v = floor((double)acc[i] + 0.5);
    out[i] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
  }
}

static long generations_at(long steps, double pace, double dt) {
  return (long)floor(steps * pace * dt + 1e-9);
}

/* ─────────────────────────────── artwork ────────────────────────────── */
static const ParamDef PARAMS[] = {
    {"population", P_NUM, 96000}, {"theta", P_NUM, 16},       {"selection", P_NUM, 0},
    {"pace", P_NUM, 48},          {"span", P_NUM, 2400},      {"stone", P_STR, 0, "agate"},
    {"kinship", P_NUM, 0.14},     {"fold", P_NUM, 0.7},       {"soften", P_NUM, 6},
    {"grain", P_NUM, 0.5},        {"relief", P_NUM, 0.3},
};

static const RefDef REFS[] = {
    {196811, ""},
    {185901, "stone=malachite kinship=0.3"},
    {193109, "population=8000 theta=4 span=1200 stone=onyx"},
    {196811, "selection=0.006"},
    {196812, "population=200000 theta=40 stone=lapis"},
    {196811, "population=12000 theta=0.3 stone=jasper"},
};

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, tex;
  Quality quality;
  int across, rows;
  uint8_t *image;
  float *acc;
  Population pop;
  Rng rng;
  uint8_t lut[256 * 4];
  float ground[3];
  double mu;
  long steps, since, uploaded;
  double pace;
  GLint u_strata, u_res, u_size, u_visible, u_row, u_mat, u_frac, u_lead, u_fold, u_bend, u_soft,
      u_grain, u_relief, u_sheen, u_ground, u_frame, u_fine;
} State;

static void lay(State *s) {
  const Params *p = &s->ctx->params;
  pop_step(&s->pop, &s->rng, s->mu, P_num(p, "selection"), P_num(p, "kinship"));
  long row = (s->pop.generation - 1) % s->rows;
  paint_layer(&s->pop, s->lut, s->image + (size_t)row * s->across * 4, s->across, s->acc);
}

/* allocate() + reset(). */
static void build(State *s) {
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  GLint limit = 4096;
  glGetIntegerv(GL_MAX_TEXTURE_SIZE, &limit);
  s->quality = c->quality;
  s->across = c->quality == Q_LOW ? 512 : 1024;
  s->rows = c->quality == Q_LOW ? 2048 : 4096;
  if (s->rows > limit) s->rows = limit;
  s->image = calloc((size_t)s->across * s->rows * 4, 1);
  s->acc = malloc(sizeof(float) * s->across * 4);
  s->tex = ss_texture(s->across, s->rows, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_REPEAT, NULL);
  glBindTexture(GL_TEXTURE_2D, 0);

  const Stone *stone = get_stone(P_str(p, "stone"));
  ss_ramp_texture(stone->stops, stone->n, 256, s->lut);
  ss_hex(stone->ground, s->ground);
  int size = (int)P_num(p, "population");
  if (size < 1) size = 1;
  double theta = P_num(p, "theta");
  s->mu = theta / (2.0 * size);
  rng_init(&s->rng, c->seed);
  pop_init(&s->pop, size);
  pop_found_stationary(&s->pop, &s->rng, theta);
  for (int g = 0; g < s->rows; g++) lay(s);
  s->steps = 0;
  s->since = s->pop.generation;
  s->pace = P_num(p, "pace");
  s->uploaded = -1;
}

static void teardown(State *s) {
  pop_free(&s->pop);
  free(s->image);
  free(s->acc);
  s->image = NULL;
  s->acc = NULL;
  glDeleteTextures(1, &s->tex);
  s->tex = 0;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_strata, "uStrata"); U(u_res, "uRes"); U(u_size, "uSize"); U(u_visible, "uVisible");
  U(u_row, "uRow"); U(u_mat, "uMat"); U(u_frac, "uFrac"); U(u_lead, "uLead"); U(u_fold, "uFold");
  U(u_bend, "uBend"); U(u_soft, "uSoft"); U(u_grain, "uGrain"); U(u_relief, "uRelief");
  U(u_sheen, "uSheen"); U(u_ground, "uGround"); U(u_frame, "uFrame"); U(u_fine, "uFine");
#undef U
  build(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  s->steps++;
  long target = s->since + generations_at(s->steps, s->pace, f->dt);
  while (s->pop.generation < target) lay(s);
}

static void upload(State *s) {
  long done = s->pop.generation;
  if (s->uploaded == done) return;
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->tex);
  if (s->uploaded < 0 || done - s->uploaded >= s->rows / 4) {
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, s->across, s->rows, GL_RGBA, GL_UNSIGNED_BYTE, s->image);
  } else {
    for (long g = s->uploaded; g < done; g++) {
      int row = (int)(g % s->rows);
      glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row, s->across, 1, GL_RGBA, GL_UNSIGNED_BYTE,
                      s->image + (size_t)row * s->across * 4);
    }
  }
  glBindTexture(GL_TEXTURE_2D, 0);
  s->uploaded = done;
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  upload(s);
  double soft = P_num(p, "soften");
  double aspect = (double)c->w / c->h;
  double wanted = P_num(p, "span") * aspect / (16.0 / 9.0);
  double visible = fmax(32, fmin(wanted, s->rows - 2 * LEAD - 2 * soft - 160));
  double reach = fmax(soft, visible / c->w);
  double position = s->since + (s->steps + f->alpha) * s->pace * f->dt;
  double whole = floor(position);
  if (whole > s->pop.generation) whole = (double)s->pop.generation;
  double frac = fmin(1, position - whole);
  double fold = P_num(p, "fold");

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->tex);
  glUniform1i(s->u_strata, 0);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform2f(s->u_size, (float)s->across, (float)s->rows);
  glUniform1f(s->u_visible, (float)visible);
  glUniform1f(s->u_row, (float)fmod(whole, s->rows));
  glUniform1f(s->u_mat, (float)fmod(whole, PERIOD));
  glUniform1f(s->u_frac, (float)frac);
  glUniform1f(s->u_lead, (float)(LEAD + 2 * reach + 10 * fold));
  glUniform1f(s->u_fold, (float)(0.2 * fold));
  glUniform1f(s->u_bend, (float)fold);
  glUniform1f(s->u_soft, (float)soft);
  glUniform1f(s->u_grain, (float)P_num(p, "grain"));
  glUniform1f(s->u_relief, (float)P_num(p, "relief"));
  glUniform1f(s->u_sheen, 1.0f);
  glUniform3fv(s->u_ground, 1, s->ground);
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
}

/* The original resets on a quality change (the texture size depends on it); a size change needs nothing. */
static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  if (ctx->quality == s->quality) return;
  teardown(s);
  build(s);
}

static void destroy(void *vs) {
  State *s = vs;
  teardown(s);
  glDeleteProgram(s->prog);
}

const ArtDesc ART = {
    .id = "046",
    .slug = "drift",
    .title = "Drift",
    .title_ko = "부동",
    .statement =
        "Every layer here is a whole generation, and every generation is drawn by lot from the one "
        "before. No lineage is better than another; the dice have no memory and no preference. Still "
        "the bands do not stay as they are. A share that is lost by chance is not owed back, so "
        "widths wander, and a width that wanders to nothing is gone for good. Left alone, the lot "
        "would end with a single lineage holding everything. What keeps the stone banded is only that"
        " new lineages keep arising, each as one individual inside the band of its parent, most of "
        "them to vanish within a few layers as a fleck, a few to widen into beds of their own. The "
        "section moves slowly past like a core drawn from the ground, and what it records is not what"
        " was fit but what happened.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
