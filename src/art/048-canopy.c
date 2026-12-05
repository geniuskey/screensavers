/*
 * 048 Canopy — port of gallery/src/artworks/048-canopy (v2.0.0).
 * Renderer: Canvas 2D (core/c2d). forest.ts (the individual-based model of
 * plants competing for light) is ported operation for operation in 64-bit
 * arithmetic, so the same seed grows the same forest, plant for plant; every
 * random draw is its own statement so the draws happen in JavaScript's order.
 * artwork.ts (the woodcut: sky, earth, the fallen in the ground, the living,
 * the falling, the ground line, the paper through the ink) follows line by
 * line. Left out: getStatus, the audio.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <string.h>

#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

static const ParamDef PARAMS[] = {
    {"overhead", P_BOOL, 1},  {"tau", P_NUM, 0.84},  {"stem", P_NUM, 0.003},
    {"calm", P_NUM, 0.02},    {"storm", P_NUM, 0.07}, {"mutation", P_NUM, 0.1},
    {"era", P_NUM, 2000},     {"speed", P_NUM, 6},    {"edition", P_STR, 0, "dusk"},
    {"dusk", P_NUM, 1},       {"strata", P_NUM, 1},   {"scale", P_NUM, 1},
    {"pan", P_NUM, 0.4},
};

static const RefDef REFS[] = {
    {480611, ""},
    {480611, ""},
    {480611, "overhead=false speed=10 edition=moss"},
    {480611, "tau=0.7 edition=aizuri"},
    {480611, "stem=0.012 edition=night"},
    {480611, "storm=0 stem=0.0015 speed=10"},
};

/* Math.round: the nearest integer, halves toward +∞. */
static double jround(double x) {
  double f = floor(x);
  return x - f >= 0.5 ? f + 1 : f;
}
static uint32_t imul_(int32_t a, uint32_t b) { return (uint32_t)a * b; }

/* ─────────────────────────────────── forest.ts ───────────────────────────────── */
#define GENE_COUNT 5
#define G_HEIGHT 0
#define G_DEPTH 1
#define G_TAPER 2
#define G_MATURITY 3
#define G_SEED 4

#define FW 512 /* columns */
#define FZ 96  /* rows */
#define LEAF_BUILD 0.15
#define BRANCH_BUILD 0.015
#define STEM_BUILD 0.004
#define LEAF_COST 0.05
#define BRANCH_COST 0.006
#define DISPERSAL 14

#define HEIGHT_SHARE_MIN 0.02
#define HEIGHT_SHARE_MAX 0.98
#define DEPTH_MIN 0.05
#define DEPTH_MAX 3
#define MATURITY_MIN 1
#define MATURITY_MAX 200
#define SEEDLING_MAX_HEIGHT 16
#define MAX_SEEDS_PER_YEAR 256

typedef struct {
  double tau, stemCost, disturbance, mutation;
  int overhead;
} Climate;

typedef struct {
  double year;
  int population;
  uint8_t alive[FW];
  double h[FW], r[FW], hPrev[FW], rPrev[FW], age[FW], reserve[FW];
  double genes[FW * GENE_COUNT];
  uint32_t serial[FW];
  double income[FW], upkeep[FW], leaves[FW];

  int deaths;
  int deathColumn[FW];
  double deathHeight[FW], deathRadius[FW], deathGenes[FW * GENE_COUNT];
  uint32_t deathSerial[FW];

  uint32_t nextSerial;
  uint16_t leafCount[FW * FZ];
  double unitShare[FW * FZ];
  int arrivals[FW], candidate[FW], seedCount[FW];
  double tauPow[256];
  double tauOf;
} Forest;

/* A sum of three uniforms, scaled to mean 0 and variance 1. */
static double bell(Rng *rng) {
  double a = rng_next(rng);
  double b = rng_next(rng);
  double c = rng_next(rng);
  return 2 * (a + b + c) - 3;
}

static double clampd(double x, double lo, double hi) { return x < lo ? lo : x > hi ? hi : x; }

static double seed_min(void) { return LEAF_BUILD; }
static double seed_max(void) { return LEAF_BUILD + SEEDLING_MAX_HEIGHT * SEEDLING_MAX_HEIGHT * STEM_BUILD; }

static void clamp_genes(double *g) {
  g[G_HEIGHT] = clampd(g[G_HEIGHT], HEIGHT_SHARE_MIN, HEIGHT_SHARE_MAX);
  g[G_DEPTH] = clampd(g[G_DEPTH], DEPTH_MIN, DEPTH_MAX);
  g[G_TAPER] = clampd(g[G_TAPER], -1, 1);
  g[G_MATURITY] = clampd(g[G_MATURITY], MATURITY_MIN, MATURITY_MAX);
  g[G_SEED] = clampd(g[G_SEED], seed_min(), seed_max());
}

static void mutate(const double *parent, Rng *rng, double sigma, double *g) {
  for (int k = 0; k < GENE_COUNT; k++) g[k] = parent[k];
  if (sigma <= 0) return;
  g[G_HEIGHT] += sigma * bell(rng);
  g[G_DEPTH] *= 1 + sigma * bell(rng);
  g[G_TAPER] += 2 * sigma * bell(rng);
  g[G_MATURITY] *= 1 + sigma * bell(rng);
  g[G_SEED] *= 1 + sigma * bell(rng);
  clamp_genes(g);
}

static int crown_rows(double depth, double r, double h) {
  double d = jround(depth * (2 * r + 1));
  double room = floor(h) + 1;
  return (int)(d < 1 ? 1 : d > room ? room : d);
}

static double row_half_width(double r, double taper, double j, double rows) {
  double u = (j + 0.5) / rows;
  return taper >= 0 ? r * (1 - taper * (1 - u)) : r * (1 + taper * u);
}

static double crown_mass(double h, double r, double depth, double taper, double b0, double b1) {
  double d = depth * (2 * r + 1);
  if (d < 1) d = 1;
  if (d > h + 1) d = h + 1;
  int full = (int)ceil(d - 1e-9);
  double mass = 0;
  for (int j = 0; j < full; j++) {
    double weight = j + 1 <= d ? 1 : d - j;
    double k = row_half_width(r, taper, j, d);
    mass += weight * ((2 * k + 1) * b0 + b1 * k * (k + 1));
  }
  return mass;
}

#define ERA_CALM 0.7
#define ERA_TURN 0.06
static double smooth_(double u) { return u <= 0 ? 0 : u >= 1 ? 1 : u * u * (3 - 2 * u); }

static double disturbance_at(double year, double calm, double storm, double period) {
  if (!(period > 0)) return calm;
  double p = fmod(year, period) / period;
  if (p < 0) p += 1;
  double up = smooth_((p - ERA_CALM) / ERA_TURN);
  double down = smooth_((p - (1 - ERA_TURN)) / ERA_TURN);
  return calm + (storm - calm) * (up - down);
}

static void forest_init(Forest *f) {
  memset(f, 0, sizeof *f);
  f->nextSerial = 1;
  f->tauOf = -1;
}

static double seedling_height(double s) {
  double h = sqrt(fmax(0, s - LEAF_BUILD) / STEM_BUILD);
  return clampd(h, 0, FZ - 1);
}

static void forest_plant(Forest *f, int x, const double *genes) {
  double g[GENE_COUNT];
  for (int k = 0; k < GENE_COUNT; k++) g[k] = genes[k];
  clamp_genes(g);
  for (int k = 0; k < GENE_COUNT; k++) f->genes[x * GENE_COUNT + k] = g[k];
  if (!f->alive[x]) f->population++;
  f->alive[x] = 1;
  f->h[x] = f->hPrev[x] = seedling_height(g[G_SEED]);
  f->r[x] = f->rPrev[x] = 0;
  f->age[x] = 0;
  f->reserve[x] = 0;
  f->income[x] = 0;
  f->upkeep[x] = 0;
  f->leaves[x] = 1;
  f->serial[x] = f->nextSerial++;
  if (f->nextSerial > 0xfffffff0u) f->nextSerial = 1;
}

static void forest_sow(Forest *f, Rng *rng, int count, const double *lo, const double *hi) {
  for (int i = 0; i < count; i++) {
    int x = (int)floor(rng_next(rng) * FW);
    double g[GENE_COUNT];
    for (int k = 0; k < GENE_COUNT; k++) {
      double u = rng_next(rng);
      g[k] = lo[k] + (hi[k] - lo[k]) * u;
    }
    if (!f->alive[x]) forest_plant(f, x, g);
  }
}

static const double *powers(Forest *f, double tau) {
  if (tau != f->tauOf) {
    f->tauPow[0] = 1;
    for (int n = 1; n < 256; n++) f->tauPow[n] = f->tauPow[n - 1] * tau;
    f->tauOf = tau;
  }
  return f->tauPow;
}

static double through(const double *pw, double tau, int n) {
  if (n < 256) return pw[n];
  double pass = pw[255];
  for (int q = 255; q < n; q++) pass *= tau;
  return pass;
}

static void forest_cast(Forest *f, double tau, double stemCost, int overhead) {
  const double c0 = LEAF_COST, c1 = BRANCH_COST;
  const double *pw = powers(f, tau);
  uint16_t *leafCount = f->leafCount;
  double *unitShare = f->unitShare;
  memset(leafCount, 0, sizeof f->leafCount);

  for (int x = 0; x < FW; x++) {
    if (!f->alive[x]) continue;
    int o = x * GENE_COUNT;
    int top = (int)floor(f->h[x]);
    int rows = crown_rows(f->genes[o + G_DEPTH], f->r[x], f->h[x]);
    double taper = f->genes[o + G_TAPER];
    double count = 0;
    double cost = stemCost * f->h[x] * f->h[x];
    for (int j = 0; j < rows; j++) {
      int z = top - j;
      int k = (int)jround(row_half_width(f->r[x], taper, j, rows));
      int base = z * FW;
      for (int dx = -k; dx <= k; dx++) {
        int c = x + dx;
        if (c < 0) c += FW;
        else if (c >= FW) c -= FW;
        leafCount[base + c]++;
      }
      count += 2 * k + 1;
      cost += (2 * (double)k + 1) * c0 + c1 * k * ((double)k + 1);
    }
    f->leaves[x] = count;
    f->upkeep[x] = cost;
  }

  for (int x = 0; x < FW; x++) {
    double I = 1;
    if (overhead) {
      for (int z = FZ - 1; z >= 0; z--) {
        int i = z * FW + x;
        int n = leafCount[i];
        if (n > 0) {
          double pass = through(pw, tau, n);
          unitShare[i] = (I * (1 - pass)) / n;
          I *= pass;
        }
      }
    } else {
      int total = 0;
      for (int z = 0; z < FZ; z++) total += leafCount[z * FW + x];
      double pass = through(pw, tau, total);
      double each = total > 0 ? (1 - pass) / total : 0;
      for (int z = 0; z < FZ; z++) unitShare[z * FW + x] = each;
    }
  }

  for (int x = 0; x < FW; x++) {
    if (!f->alive[x]) continue;
    int o = x * GENE_COUNT;
    int top = (int)floor(f->h[x]);
    int rows = crown_rows(f->genes[o + G_DEPTH], f->r[x], f->h[x]);
    double taper = f->genes[o + G_TAPER];
    double gain = 0;
    for (int j = 0; j < rows; j++) {
      int k = (int)jround(row_half_width(f->r[x], taper, j, rows));
      int base = (top - j) * FW;
      for (int dx = -k; dx <= k; dx++) {
        int c = x + dx;
        if (c < 0) c += FW;
        else if (c >= FW) c -= FW;
        gain += unitShare[base + c];
      }
    }
    f->income[x] = gain;
  }
}

static void forest_kill(Forest *f, int x) {
  int d = f->deaths++;
  f->deathColumn[d] = x;
  f->deathHeight[d] = f->h[x];
  f->deathRadius[d] = f->r[x];
  f->deathSerial[d] = f->serial[x];
  for (int k = 0; k < GENE_COUNT; k++) f->deathGenes[d * GENE_COUNT + k] = f->genes[x * GENE_COUNT + k];
  f->alive[x] = 0;
  f->population--;
}

static void forest_step(Forest *f, Rng *rng, const Climate *cl) {
  const double b0 = LEAF_BUILD, b1 = BRANCH_BUILD, b2 = STEM_BUILD;
  const double top = FZ - 1;
  forest_cast(f, cl->tau, cl->stemCost, cl->overhead);
  f->deaths = 0;
  memset(f->seedCount, 0, sizeof f->seedCount);

  for (int x = 0; x < FW; x++) {
    if (!f->alive[x]) continue;
    f->hPrev[x] = f->h[x];
    f->rPrev[x] = f->r[x];
    int o = x * GENE_COUNT;
    double cost = f->upkeep[x];
    f->reserve[x] += f->income[x] - cost;
    int felled = rng_next(rng) < cl->disturbance;
    if (f->reserve[x] < 0) {
      forest_kill(f, x);
      continue;
    }
    if (felled) {
      forest_kill(f, x);
      continue;
    }
    f->age[x] += 1;
    double spare = f->reserve[x] - cost;
    if (spare <= 0) continue;
    if (f->age[x] >= f->genes[o + G_MATURITY]) {
      double s = f->genes[o + G_SEED];
      double n = floor(spare / s);
      if (n > MAX_SEEDS_PER_YEAR) n = MAX_SEEDS_PER_YEAR;
      f->reserve[x] -= n * s;
      f->seedCount[x] = (int)n;
    } else {
      f->reserve[x] = cost;
      double a = f->genes[o + G_HEIGHT];
      double depth = f->genes[o + G_DEPTH];
      double taper = f->genes[o + G_TAPER];
      double hNew = sqrt(f->h[x] * f->h[x] + (a * spare) / b2);
      if (hNew > top) hNew = top;
      const double e = 0.05;
      double m1 = crown_mass(hNew, f->r[x], depth, taper, b0, b1);
      double perWidth = (crown_mass(hNew, f->r[x] + e, depth, taper, b0, b1) - m1) / e;
      f->h[x] = hNew;
      f->r[x] += ((1 - a) * spare) / perWidth;
    }
  }

  memset(f->arrivals, 0, sizeof f->arrivals);
  for (int x = 0; x < FW; x++) {
    int n = f->seedCount[x];
    if (n == 0) continue;
    for (int q = 0; q < n; q++) {
      double b = bell(rng);
      int c = x + (int)jround(DISPERSAL * b);
      c = ((c % FW) + FW) % FW;
      double pick = rng_next(rng);
      if (f->alive[c]) continue;
      int k = ++f->arrivals[c];
      if (pick * k < 1) f->candidate[c] = x;
    }
  }
  for (int c = 0; c < FW; c++) {
    if (f->arrivals[c] == 0) continue;
    int parent = f->candidate[c];
    double pg[GENE_COUNT], g[GENE_COUNT];
    for (int k = 0; k < GENE_COUNT; k++) pg[k] = f->genes[parent * GENE_COUNT + k];
    mutate(pg, rng, cl->mutation, g);
    forest_plant(f, c, g);
  }
  f->year++;
}

/* ─────────────────────────────────── artwork.ts ──────────────────────────────── */
#define FOUNDERS 90
#define OPEN_PHASE 0.16
#define PREROLL_FROM 0.56
#define ROWS_IN_VIEW 46
#define GHOST_MIN 8
#define LOG_MIN 8
#define GHOSTS 512
#define LOGS 16384
#define FALL_SECONDS 1.5
#define FADE_SECONDS 0.9
#define TONES 6
#define LOG_BUDGET 2200
#define SPROUT 0.75
#define SAPLING 2
#define TUFT 1.9
#define LOBE 2.9

typedef struct {
  const char *id;
  uint32_t paper, ink, second, ash;
  int dark;
} Edition;

static const Edition EDITIONS[] = {
    {"dusk", 0xebe6da, 0x14110e, 0xc9502c, 0x5d5850, 0},
    {"aizuri", 0xe9e6dc, 0x172a4a, 0x4d7fb3, 0x6f7f95, 0},
    {"moss", 0xe8e4d2, 0x1a1c14, 0x7f8f3a, 0x6b6a58, 0},
    {"night", 0x191613, 0xe4dccb, 0xc9502c, 0x8a8478, 1},
};

static C2DColor rgba_(uint32_t hex, double alpha) {
  return c2d_rgba8((hex >> 16) & 255, (hex >> 8) & 255, hex & 255, alpha);
}

static uint32_t mix_hex(uint32_t x, uint32_t y, double t) {
  uint32_t out = 0;
  for (int s = 16; s >= 0; s -= 8) {
    double a = (x >> s) & 255, b = (y >> s) & 255;
    out |= (uint32_t)jround(a + (b - a) * t) << s;
  }
  return out;
}

typedef struct {
  const ArtCtx *ctx;
  Forest forest;
  Rng rng;
  Climate climate;
  double yearOffset, clock, stepped, panStart;

  int ghostHead;
  int ghostColumn[GHOSTS];
  double ghostFrame[GHOSTS];
  float ghostH[GHOSTS], ghostR[GHOSTS], ghostDepth[GHOSTS], ghostTaper[GHOSTS];
  uint32_t ghostSerial[GHOSTS];

  int logHead, logCount;
  int logColumn[LOGS];
  double logYear[LOGS];
  float logLength[LOGS];
  uint32_t logSerial[LOGS];

  double frameNow;
  const Edition *edition;
  C2D *g, *grainTile;
} State;

static double founder_lo(int k) {
  static const double LO[GENE_COUNT] = {0.1, 0.05, -0.8, 2, LEAF_BUILD};
  return LO[k];
}

static void founders(double *lo, double *hi) {
  const double H[GENE_COUNT - 1] = {0.4, 0.5, 0.8, 18};
  for (int k = 0; k < GENE_COUNT; k++) lo[k] = founder_lo(k);
  for (int k = 0; k < GENE_COUNT - 1; k++) hi[k] = H[k];
  hi[G_SEED] = seed_min() + 0.1 * (seed_max() - seed_min());
}

static double step_start(const State *s) {
  return -jround((1 - PREROLL_FROM + OPEN_PHASE) * P_num(&s->ctx->params, "era"));
}

static double weather(const State *s, double year) {
  const Params *p = &s->ctx->params;
  double calm = P_num(p, "calm");
  double storm = fmax(calm, P_num(p, "storm"));
  return disturbance_at(year - step_start(s) + s->yearOffset, calm, storm, P_num(p, "era"));
}

static void advance_year(State *s, int live) {
  Forest *f = &s->forest;
  double lo[GENE_COUNT], hi[GENE_COUNT];
  s->climate.disturbance = weather(s, s->stepped);
  forest_step(f, &s->rng, &s->climate);
  s->stepped++;
  for (int d = 0; d < f->deaths; d++) {
    double h = f->deathHeight[d];
    if (h < GHOST_MIN) continue;
    if (live && f->deathRadius[d] >= SPROUT) {
      int g = s->ghostHead;
      s->ghostHead = (g + 1) % GHOSTS;
      s->ghostColumn[g] = f->deathColumn[d];
      s->ghostFrame[g] = s->frameNow;
      s->ghostH[g] = (float)h;
      s->ghostR[g] = (float)f->deathRadius[d];
      s->ghostDepth[g] = (float)f->deathGenes[d * GENE_COUNT + G_DEPTH];
      s->ghostTaper[g] = (float)f->deathGenes[d * GENE_COUNT + G_TAPER];
      s->ghostSerial[g] = f->deathSerial[d];
    }
    if (h >= LOG_MIN) {
      int l = s->logHead;
      s->logHead = (l + 1) % LOGS;
      if (s->logCount < LOGS) s->logCount++;
      s->logColumn[l] = f->deathColumn[d];
      s->logYear[l] = s->stepped;
      s->logLength[l] = (float)h;
      s->logSerial[l] = f->deathSerial[d];
    }
  }
  if (f->population == 0) {
    founders(lo, hi);
    forest_sow(f, &s->rng, FOUNDERS, lo, hi);
  }
}

static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  const Params *p = &ctx->params;
  s->ctx = ctx;
  s->g = c2d_new_main(ctx);
  s->edition = &EDITIONS[0];
  for (int i = 0; i < SS_COUNT(EDITIONS); i++)
    if (strcmp(EDITIONS[i].id, P_str(p, "edition")) == 0) s->edition = &EDITIONS[i];

  /* reset() */
  Rng root;
  rng_init(&root, ctx->seed);
  s->rng = rng_fork_str(&root, "forest");
  Rng view = rng_fork_str(&root, "view");
  s->panStart = rng_next(&view) * FW;
  forest_init(&s->forest);
  s->climate.tau = P_num(p, "tau");
  s->climate.stemCost = P_num(p, "stem");
  s->climate.mutation = P_num(p, "mutation");
  s->climate.overhead = P_bool(p, "overhead");
  for (int g = 0; g < GHOSTS; g++) s->ghostFrame[g] = -1e9;
  s->ghostHead = 0;
  s->logHead = 0;
  s->logCount = 0;
  s->frameNow = 0;

  double era = P_num(p, "era");
  double preroll = jround((1 - PREROLL_FROM + OPEN_PHASE) * era);
  s->yearOffset = jround(PREROLL_FROM * era);
  s->clock = -preroll;
  s->stepped = -preroll;
  double lo[GENE_COUNT], hi[GENE_COUNT];
  founders(lo, hi);
  forest_sow(&s->forest, &s->rng, FOUNDERS, lo, hi);
  for (double y = 0; y < preroll; y++) advance_year(s, 0);
  s->clock = 0;
}

static void update(void *sp, const Frame *fr) {
  State *s = sp;
  s->frameNow = fr->frame + 1;
  s->clock += P_num(&s->ctx->params, "speed") * fr->dt;
  int guard = 0;
  while (s->stepped < floor(s->clock) && guard++ < 8) advance_year(s, 1);
  if (guard > 8) s->clock = s->stepped;
}

/* ─────────────────────────────── drawing ─────────────────────────────── */
static void ensure_grain(State *s) {
  if (s->grainTile) return;
  enum { SIZE = 256 };
  static uint8_t data[SIZE * SIZE * 4];
  uint32_t n = s->edition->paper;
  uint8_t pr = (n >> 16) & 255, pg = (n >> 8) & 255, pb = n & 255;
  for (int y = 0; y < SIZE; y++) {
    double row = ss_hash32((uint32_t)y * 2654435761u) / 4294967296.0;
    double streak = row > 0.82 ? (row - 0.82) * 1.6 : 0;
    for (int x = 0; x < SIZE; x++) {
      uint32_t h = ss_hash32((uint32_t)(x + y * SIZE) ^ 0x51ed270bu);
      double a = (h & 0xffff) / 65535.0;
      double b = ((h >> 16) & 0xff) / 255.0;
      double run = ss_hash32((uint32_t)((x >> 4) + y * 131) ^ 0x2545f491u) / 4294967296.0;
      double alpha = a > 0.9 ? (a - 0.9) * 5.5 : 0;
      alpha += streak * (run > 0.35 ? 1 : 0.2) * (0.5 + 0.5 * b);
      alpha += 0.035 * b;
      int i = (y * SIZE + x) * 4;
      data[i] = pr;
      data[i + 1] = pg;
      data[i + 2] = pb;
      data[i + 3] = (uint8_t)fmin(255, jround(alpha * 255));
    }
  }
  s->grainTile = c2d_new(SIZE, SIZE);
  c2d_put_image_data(s->grainTile, data, SIZE, SIZE, 0, 0);
}

static double unit_(uint32_t serial, int salt) { return ss_hash32(serial ^ imul_(salt, 0x9e3779b1u)) / 4294967296.0; }

typedef struct {
  double bow, sway;
} TAxis;
static double axis_(const TAxis *A, double v) { return 4 * v * (1 - v) * (A->bow + A->sway * (1 - 2 * v)); }

/* A pair of leaves from a point on the stem, each reaching `span` out. */
static void pair_(C2D *g, uint32_t serial, double c, double tx, double ty, double span, int salt) {
  double w = c * 0.085;
  for (int side = -1; side <= 1; side += 2) {
    double reachOut = span * (0.85 + 0.3 * unit_(serial, salt + side));
    double lift = c * (0.3 + 0.4 * unit_(serial, salt + side + 3));
    double ex = tx + side * reachOut;
    double ey = ty - lift;
    double belly = c * 0.3 + reachOut * 0.12;
    double ox = tx + side * reachOut * 0.3;
    double ux = tx + side * reachOut * 0.6;
    if (side > 0) {
      c2d_move_to(g, tx, ty + w);
      c2d_quadratic_curve_to(g, ox, ty - lift * 0.5 - belly, ex, ey);
      c2d_quadratic_curve_to(g, ux, ty + belly * 0.35, tx, ty + w);
    } else {
      c2d_move_to(g, tx, ty + w);
      c2d_quadratic_curve_to(g, ux, ty + belly * 0.35, ex, ey);
      c2d_quadratic_curve_to(g, ox, ty - lift * 0.5 - belly, tx, ty + w);
    }
    c2d_close_path(g);
  }
}

typedef struct {
  double left, right, point;
} TBough;
static double full_(const TBough *B, double x) {
  double d = fmin(x + B->left, B->right - x);
  if (d <= 0) return 0;
  if (d >= B->point) return 1;
  double q = 1 - d / B->point;
  return 1 - q * q;
}

/* Add one plant's silhouette to the current path, base at the origin. */
static void trace(C2D *g, double h, double r, double depth, double taper, uint32_t serial, double c, int limbs) {
  double reach = sqrt(h) * c;
  TAxis A;
  A.bow = (unit_(serial, 1) - 0.5) * 0.3 * reach;
  A.sway = (unit_(serial, 2) - 0.5) * 0.5 * reach;

  if (r < SPROUT) {
    double ty = -(h + 0.55) * c;
    double tx = A.bow * 0.5;
    double w = c * 0.085;
    c2d_move_to(g, -w, 0);
    c2d_quadratic_curve_to(g, tx * 1.6 - w, ty * 0.55, tx - w * 0.3, ty);
    c2d_line_to(g, tx + w * 0.3, ty);
    c2d_quadratic_curve_to(g, tx * 1.6 + w, ty * 0.55, w, 0);
    c2d_close_path(g);
    pair_(g, serial, c, tx, ty, (0.5 + r) * c, 16);
    return;
  }

  int rows = crown_rows(depth, r, h);
  double yTop = -(h + 0.3) * c;
  double foot = c * (0.1 + 0.02 * h);
  double tip = foot * 0.3 + 0.4;
#define GIRTH(v) (tip + (foot - tip) * (1 - (v)))

  double flare = fmin(0.3, 1.4 / (h + 0.5));
  int segments = h < 6 ? 4 : 9;
  double spread = foot * 1.9 + c * 0.12;
  c2d_move_to(g, -spread, 0);
  c2d_quadratic_curve_to(g, axis_(&A, flare * 0.3) - GIRTH(flare * 0.3) * 1.05, yTop * flare * 0.3,
                         axis_(&A, flare) - GIRTH(flare), yTop * flare);
  for (int i = 1; i <= segments; i++) {
    double v = flare + ((1 - flare) * i) / segments;
    c2d_line_to(g, axis_(&A, v) - GIRTH(v), yTop * v);
  }
  for (int i = segments; i >= 0; i--) {
    double v = flare + ((1 - flare) * i) / segments;
    c2d_line_to(g, axis_(&A, v) + GIRTH(v), yTop * v);
  }
  c2d_quadratic_curve_to(g, axis_(&A, flare * 0.3) + GIRTH(flare * 0.3) * 1.05, yTop * flare * 0.3, spread, 0);
  c2d_close_path(g);

  double widest = 0;
  for (int j = 0; j < rows; j++) widest = fmax(widest, row_half_width(r, taper, j, rows));
  if (widest < SAPLING) {
    for (int j = 0; j < rows; j++) {
      double v = fmin(1, (h - j + 0.3) / (h + 0.3));
      pair_(g, serial, c, axis_(&A, v), -(h - j + 0.3) * c, (row_half_width(r, taper, j, rows) + 0.5) * c, 16 + 8 * j);
    }
    return;
  }
  for (int j = 0; j < rows; j++) {
    double k = row_half_width(r, taper, j, rows);
    uint32_t cut = ss_hash32(serial ^ imul_(j + 1, 0x9e3779b1u));
    double y = -(h - j + 0.5) * c;
    TBough B;
    B.left = (k + 0.5) * (0.92 + 0.16 * ((cut & 255) / 255.0));
    B.right = (k + 0.5) * (0.92 + 0.16 * (((cut >> 8) & 255) / 255.0));
    double mean = (B.left + B.right) / 2;
    double slope = (c * 0.22 * (((cut >> 24) & 255) / 255.0 - 0.5)) / mean;
    B.point = fmin(mean, 2.2 + 0.22 * mean);

    /* Upper edge, left to right: tufts. */
    double px = -B.left;
    double py = y - slope * B.left;
    c2d_move_to(g, px * c, py);
    int first = (int)ceil((-B.left + 0.6) / TUFT);
    int last = (int)floor((B.right - 0.6) / TUFT);
    for (int i = first; i <= last + 1; i++) {
      double nx = B.right;
      double ny = y + slope * B.right;
      double lift = 0.6;
      if (i <= last) {
        uint32_t jig = ss_hash32(cut ^ imul_(i + 4096, 0x85ebca6bu));
        nx = (i + 0.5 * ((jig & 255) / 255.0 - 0.5)) * TUFT;
        ny = y + slope * nx - c * 0.5 * full_(&B, nx);
        lift = 0.45 + 0.4 * (((jig >> 8) & 255) / 255.0);
      }
      double mx = (px + nx) / 2;
      c2d_quadratic_curve_to(g, mx * c, (py + ny) / 2 - c * lift * (0.2 + 0.8 * full_(&B, mx)), nx * c, ny);
      px = nx;
      py = ny;
    }
    /* Lower edge, right to left: longer, shallower lobes. */
    int lastLobe = (int)floor((B.right - 0.9) / LOBE);
    int firstLobe = (int)ceil((-B.left + 0.9) / LOBE);
    for (int i = lastLobe; i >= firstLobe - 1; i--) {
      double nx = -B.left;
      double ny = y - slope * B.left;
      double drop = 0.3;
      if (i >= firstLobe) {
        uint32_t jig = ss_hash32(cut ^ imul_(i + 4096, 0xc2b2ae35u));
        nx = (i + 0.5 * ((jig & 255) / 255.0 - 0.5)) * LOBE;
        ny = y + slope * nx + c * 0.62 * full_(&B, nx);
        drop = 0.14 + 0.3 * (((jig >> 8) & 255) / 255.0);
      }
      double mx = (px + nx) / 2;
      c2d_quadratic_curve_to(g, mx * c, (py + ny) / 2 + c * drop * (0.2 + 0.8 * full_(&B, mx)), nx * c, ny);
      px = nx;
      py = ny;
    }
    c2d_close_path(g);
  }

  if (limbs) {
    int count = widest < 5 ? 1 : widest < 10 ? 2 : 3;
    for (int side = -1; side <= 1; side += 2) {
      for (int i = 0; i < count; i++) {
        uint32_t q = ss_hash32(serial ^ imul_(side * 8 + i + 64, 0x27d4eb2fu));
        double out = ((i + 0.7 + 0.4 * ((q & 255) / 255.0)) / (count + 0.25)) * widest;
        int j = rows - 1;
        while (j > 0 && row_half_width(r, taper, j, rows) < out - 0.2) j--;
        double ey = -(h - j + 0.5) * c + c * 0.15;
        double ex = side * out * c;
        double fy = ey + fmin(out * (0.4 + 0.3 * (((q >> 8) & 255) / 255.0)), 0.45 * h) * c;
        fy = fmin(fy, fmin(-0.3 * h * c, -0.4 * c));
        if (fy < ey + 0.4 * c) continue;
        double v = fy / yTop;
        double sx = axis_(&A, v);
        double w0 = GIRTH(v) * 0.62;
        double w1 = fmax(0.35, w0 * 0.22);
        double kx = sx + (ex - sx) * 0.3;
        double ky = fy + (ey - fy) * 0.62;
        double wm = (w0 + w1) * 0.5;
        if (side > 0) {
          c2d_move_to(g, sx - w0 * 0.4, fy - w0);
          c2d_quadratic_curve_to(g, kx - wm * 0.5, ky - wm, ex, ey - w1);
          c2d_line_to(g, ex, ey + w1);
          c2d_quadratic_curve_to(g, kx + wm * 0.5, ky + wm, sx + w0 * 0.4, fy + w0 * 1.6);
        } else {
          c2d_move_to(g, sx - w0 * 0.4, fy + w0 * 1.6);
          c2d_quadratic_curve_to(g, kx - wm * 0.5, ky + wm, ex, ey + w1);
          c2d_line_to(g, ex, ey - w1);
          c2d_quadratic_curve_to(g, kx + wm * 0.5, ky - wm, sx + w0 * 0.4, fy - w0);
        }
        c2d_close_path(g);
      }
    }
  }
#undef GIRTH
}

static double x_of(double column, double centre) {
  double d = fmod(column - centre, FW);
  if (d < -FW / 2) d += FW;
  else if (d >= FW / 2) d -= FW;
  return d;
}

static void draw_logs(State *s, double clock, double c, double centre, double half, double midX, double groundY,
                      double earth, double speed) {
  C2D *g = s->g;
  const Edition *ed = s->edition;
  const Params *p = &s->ctx->params;
  double history = (1 - PREROLL_FROM + OPEN_PHASE) * P_num(p, "era");
  double sink = earth / history;
  double settle = FALL_SECONDS * speed;
  double strength = P_num(p, "strata");
  if (strength <= 0) return;
  int within = 0;
  for (int i = 0; i < s->logCount; i++) {
    double age = clock - s->logYear[i];
    if (age >= settle && age < history) within++;
  }
  double fine = fmin(1, fmax(0.18, LOG_BUDGET / (double)(within > 1 ? within : 1)));
  for (int tone = 0; tone < TONES; tone++) {
    double lo = (double)tone / TONES;
    double hi = (double)(tone + 1) / TONES;
    double mid = (lo + hi) / 2;
    double cool = fmin(1, mid / 0.16);
    uint32_t colour = mix_hex(ed->second, ed->paper, cool);
    c2d_fill_color(g, rgba_(colour, strength * (0.95 - 0.6 * mid) * (mid > 0.85 ? (1 - mid) / 0.15 : 1)));
    c2d_begin_path(g);
    for (int i = 0; i < s->logCount; i++) {
      double age = clock - s->logYear[i];
      if (age < settle) continue;
      double a = age / history;
      if (a < lo || a >= hi) continue;
      double d = x_of(s->logColumn[i], centre);
      double len = s->logLength[i];
      if (d < -half - len || d > half + len) continue;
      uint32_t serial = s->logSerial[i];
      double side = ss_hash32(serial ^ 0x9e3779b9u) & 1 ? 1 : -1;
      double x0 = midX + d * c;
      double x1 = x0 + side * len * c;
      double y = groundY + c * 0.35 + age * sink + ((ss_hash32(serial ^ 0x85ebca6bu) & 255) / 255.0 - 0.5) * c * 0.5;
      double thick = fmax(0.5, c * (0.07 + 0.011 * len) * fine);
      double tilt = ((ss_hash32(serial ^ 0xc2b2ae35u) & 255) / 255.0 - 0.5) * c * 0.3;
      double xm = x0 + (x1 - x0) * 0.3;
      c2d_move_to(g, x0 - side * thick, y);
      c2d_line_to(g, x0, y - thick * 0.8);
      c2d_line_to(g, xm, y - thick + tilt * 0.4);
      c2d_line_to(g, x1, y + tilt);
      c2d_line_to(g, xm, y + thick + tilt * 0.4);
      c2d_line_to(g, x0, y + thick * 0.8);
    }
    c2d_fill(g);
  }
}

static void render(void *sp, const Frame *fr) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  const Params *p = &ctx->params;
  C2D *g = s->g;
  Forest *f = &s->forest;
  const Edition *ed = s->edition;
  double width = ctx->w / ctx->dpr, height = ctx->h / ctx->dpr;
  int low = ctx->quality == Q_LOW;
  double t = fr->time + fr->alpha * fr->dt;
  double speed = P_num(p, "speed");
  double clock = fmax(s->stepped, fmin(s->stepped + 1, s->clock + fr->alpha * fr->dt * speed));
  double u = clock - s->stepped;
  double frameNow = fr->frame + fr->alpha;
  double fps = 1 / fr->dt;

  double margin = jround(fmin(width, height) * 0.035);
  double bx = margin, by = margin;
  double bw = width - 2 * margin, bh = height - 2 * margin;
  int tall = bh > bw * 1.15;
  double groundY = by + bh * (tall ? 0.6 : 0.73);
  double c = fmin((groundY - by) / ROWS_IN_VIEW, bw / 46) * P_num(p, "scale");
  double earth = by + bh - groundY;
  double centre = s->panStart + P_num(p, "pan") * t;
  double half = bw / (2 * c) + 2;

  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_global_alpha(g, 1);
  c2d_fill_color(g, rgba_(ed->paper, 1));
  c2d_fill_rect(g, 0, 0, width, height);

  c2d_save(g);
  c2d_begin_path(g);
  c2d_rect(g, bx, by, bw, bh);
  c2d_clip(g);

  /* The second block: sky. The sun follows the era and is down during the storms. */
  double era = P_num(p, "era");
  double phase = fmod(fmod(clock - step_start(s) + s->yearOffset, era) + era, era) / era;
  double sunUp = fmin(1, fmax(0, 0.5 + 1.1 * cos((phase - 0.35) * M_PI * 2)));
  double glow = P_num(p, "dusk");
  c2d_save(g);
  c2d_begin_path(g);
  c2d_rect(g, bx, by, bw, groundY - by);
  c2d_clip(g);
  if (glow > 0) {
    C2DPaint sky = c2d_linear_gradient(0, groundY, 0, groundY - bh * 0.55);
    c2d_add_stop(&sky, 0, rgba_(ed->second, 0.62 * glow * (0.55 + 0.45 * sunUp)));
    c2d_add_stop(&sky, 0.45, rgba_(ed->second, 0.2 * glow * (0.55 + 0.45 * sunUp)));
    c2d_add_stop(&sky, 1, rgba_(ed->second, 0));
    c2d_fill_paint(g, &sky);
    c2d_fill_rect(g, bx, by, bw, groundY - by);
    double night = 1 - sunUp;
    double reach = bh * (0.22 + 0.26 * night);
    C2DPaint topBand = c2d_linear_gradient(0, by, 0, by + reach);
    c2d_add_stop(&topBand, 0, rgba_(ed->ink, (ed->dark ? 0.06 : 0.1) + 0.26 * night));
    c2d_add_stop(&topBand, 1, rgba_(ed->ink, 0));
    c2d_fill_paint(g, &topBand);
    c2d_fill_rect(g, bx, by, bw, reach);
    double sunR = fmin(bw, bh) * (tall ? 0.16 : 0.13);
    double sunX = bx + bw * (tall ? 0.62 : 0.7);
    double sunY = groundY + sunR * 1.25 - sunUp * (sunR * 2.5 + (groundY - by) * 0.3);
    c2d_fill_color(g, rgba_(ed->second, 0.9 * glow));
    c2d_begin_path(g);
    c2d_arc(g, sunX, sunY, sunR, 0, M_PI * 2, 0);
    c2d_fill(g);
  }
  c2d_restore(g);

  /* The earth: the key block left standing, and the fallen cut into it. */
  c2d_fill_color(g, rgba_(ed->ink, 0.88));
  c2d_fill_rect(g, bx, groundY, bw, earth);
  draw_logs(s, clock, c, centre, half, bx + bw / 2, groundY, earth, speed);

  /* The key block: the living. */
  double midX = bx + bw / 2;
  C2DColor young = rgba_(ed->ink, ed->dark ? 0.5 : 0.56);
  C2DColor old = rgba_(ed->ink, 0.9);
  for (int pass = 0; pass < 2; pass++) {
    c2d_fill_color(g, pass == 0 ? young : old);
    for (int x = 0; x < FW; x++) {
      if (!f->alive[x]) continue;
      int o = x * GENE_COUNT;
      int mature = f->age[x] >= f->genes[o + G_MATURITY];
      if (mature != (pass == 1)) continue;
      double d = x_of(x, centre);
      double r = f->rPrev[x] + (f->r[x] - f->rPrev[x]) * u;
      if (d < -half - r || d > half + r) continue;
      double h = f->hPrev[x] + (f->h[x] - f->hPrev[x]) * u;
      double grow = 1;
      if (f->age[x] == 0) grow = u;
      h = h * grow;
      c2d_save(g);
      c2d_translate(g, midX + d * c, groundY);
      if (grow < 1) c2d_scale(g, 0.3 + 0.7 * grow, 0.3 + 0.7 * grow);
      c2d_begin_path(g);
      trace(g, h, r, f->genes[o + G_DEPTH], f->genes[o + G_TAPER], f->serial[x], c, !low);
      c2d_fill(g);
      c2d_restore(g);
    }
  }

  /* The second block again: the dead, as they come down. */
  c2d_save(g);
  c2d_begin_path(g);
  c2d_rect(g, bx, by, bw, groundY - by + c * 0.2);
  c2d_clip(g);
  double fall = FALL_SECONDS * fps;
  double fade = FADE_SECONDS * fps;
  for (int k = 0; k < GHOSTS; k++) {
    double age = frameNow - s->ghostFrame[k];
    if (age < 0 || age >= fall + fade) continue;
    double d = x_of(s->ghostColumn[k], centre);
    double h = s->ghostH[k];
    if (d < -half - h - 4 || d > half + h + 4) continue;
    double pr = fmin(1, age / fall);
    double side = ss_hash32(s->ghostSerial[k] ^ 0x9e3779b9u) & 1 ? 1 : -1;
    double angle = side * (M_PI / 2) * pr * pr * (0.6 + 0.4 * pr);
    double alpha = age < fall ? 0.86 : 0.86 * (1 - (age - fall) / fade);
    c2d_save(g);
    c2d_translate(g, midX + d * c, groundY);
    c2d_rotate(g, angle);
    c2d_fill_color(g, rgba_(ed->second, alpha));
    c2d_begin_path(g);
    trace(g, h, s->ghostR[k], s->ghostDepth[k], s->ghostTaper[k], s->ghostSerial[k], c, !low);
    c2d_fill(g);
    c2d_restore(g);
  }
  c2d_restore(g);

  /* The ground line, cut by hand. */
  c2d_fill_color(g, rgba_(ed->ink, 0.9));
  c2d_begin_path(g);
  double step = fmax(6, c * 1.5);
  c2d_move_to(g, bx, groundY);
  for (double x = bx; x <= bx + bw + step; x += step) {
    double world = floor(centre + (x - midX) / c / 1.5);
    uint32_t hw = ss_hash32((uint32_t)(int32_t)world ^ 0x7f4a7c15u);
    c2d_line_to(g, x, groundY - c * 0.1 - c * 0.22 * ((hw & 255) / 255.0));
  }
  for (double x = bx + bw + step; x >= bx - step; x -= step) {
    double world = floor(centre + (x - midX) / c / 1.5);
    uint32_t hw = ss_hash32((uint32_t)(int32_t)world ^ 0x1b873593u);
    c2d_line_to(g, x, groundY + c * 0.12 + c * 0.25 * ((hw & 255) / 255.0));
  }
  c2d_close_path(g);
  c2d_fill(g);
  c2d_restore(g);

  /* Paper through the ink. */
  if (!low) {
    ensure_grain(s);
    C2DPaint grain = c2d_pattern(s->grainTile);
    c2d_fill_paint(g, &grain);
    c2d_global_alpha(g, ed->dark ? 0.55 : 0.8);
    c2d_fill_rect(g, bx, by, bw, bh);
    c2d_global_alpha(g, 1);
  }
  c2d_present(g);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
}

static void destroy(void *sp) {
  State *s = sp;
  c2d_free(s->grainTile);
  c2d_free(s->g);
}

const ArtDesc ART = {
    .id = "048",
    .slug = "canopy",
    .title = "Canopy",
    .title_ko = "숲지붕",
    .statement =
        "Natural selection needs three things and no more: individuals differ, the differences are inherited, "
        "and some leave more offspring than others because of them. Nothing has to know which difference is "
        "better. This work puts those three things in a forest, where the argument is easy to see, because a "
        "forest is a contest for something that comes from one direction. Light falls from above; whoever "
        "holds a leaf higher takes it first, and what is left goes to those below. A stem is the price of "
        "holding a leaf up, and a stem feeds nobody. So a forest stands as tall as it does for no reason that "
        "is good for the forest: every tree would catch the same light if all of them were half the height. "
        "Each plant here grows by five inherited numbers and nothing scores them. A plant that cannot pay for "
        "itself dies, a plant that waits too long to seed is felled before it does, and the seeds that happen "
        "to exist are the next forest. Over the centuries the look of the wood changes, and when the weather "
        "turns it changes back. It is cut as a woodblock print because a print, too, is made by taking away: "
        "the black that is left is what was not cut. What falls stays in the ground, layer on layer, so that "
        "the history of the wood is under it.",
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
