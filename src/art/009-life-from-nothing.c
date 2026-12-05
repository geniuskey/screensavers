/*
 * 009 Life from Nothing — port of gallery/src/artworks/009-life-from-nothing (v1.0.0).
 * Simulation: the integer Life world of life.ts on the CPU (bit-exact).
 * Renderer: one fragment shader reading a cell texture and a mipmapped field texture.
 */
#include "../core/ss.h"

#include <string.h>

#define GRID_WIDTH 384
#define GRID_HEIGHT 216
#define GRID_SIZE (GRID_WIDTH * GRID_HEIGHT)
#define BLOCK 12
#define BLOCKS_X (GRID_WIDTH / BLOCK)
#define BLOCKS_Y (GRID_HEIGHT / BLOCK)
#define NBLOCKS (BLOCKS_X * BLOCKS_Y)

#define PREROLL 48
#define SOUP_DENSITY 0.36
#define CANDIDATES 12
#define QUIET 60
#define DROUGHT 1500
#define MAX_CLEARINGS 8
#define ERASE_PACE 2
#define FALLOW 18
#define RAGGED 0.4
#define GRACE 360
#define GRACE_RADIUS 30
#define FIRST_LIGHTS 7
#define TRACE_GAIN 6

/* View drift at `drift` = 1, in cells per second. */
#define DRIFT_SPEED 0.45

static const char *PRESENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "\n"
    "uniform sampler2D uCells;\n"
    "uniform sampler2D uField;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uGrid;\n"
    "uniform vec2 uCentre;\n"
    "uniform vec2 uSpan;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uPhase;\n"
    "uniform float uPixel;\n"
    "uniform float uExposure;\n"
    "uniform float uStain;\n"
    "uniform float uFrame;\n"
    "uniform int uForm;\n"
    "uniform int uFine;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "vec4 cell(vec2 index) {\n"
    "  return texelFetch(uCells, ivec2(mod(index, uGrid)), 0);\n"
    "}\n"
    "\n"
    "// The field through a cubic B-spline at a mip level: sixteen exact reads.\n"
    "// (Four bilinear reads would be cheaper, but the 8-bit weights of hardware\n"
    "// filtering show as a lattice once a texel is magnified thirty times.)\n"
    "vec4 cubic(vec2 p, int lod) {\n"
    "  ivec2 size = textureSize(uField, lod);\n"
    "  vec2 q = p * vec2(size) / uGrid - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 f = q - i;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  w[2] = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  vec4 sum = vec4(0.0);\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      ivec2 t = ivec2(mod(i + vec2(float(a) - 1.0, float(b) - 1.0), vec2(size)));\n"
    "      sum += w[a].x * w[b].y * texelFetch(uField, t, lod);\n"
    "    }\n"
    "  }\n"
    "  return sum;\n"
    "}\n"
    "\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "\n"
    "// Where a cell stands between the last generation and this one.\n"
    "float presence(vec4 c, float e) {\n"
    "  return mix(c.g, c.r, e);\n"
    "}\n"
    "\n"
    "// Tone of a living cell from its age level: pale at birth, the middle of the\n"
    "// ramp for most of its life, slowly deeper once it has stood still for minutes.\n"
    "float toneOf(float level) {\n"
    "  return 0.44 + 0.56 * exp(-level * 22.0) - 0.16 * smoothstep(0.3, 0.85, level);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 p = uCentre + (vUv - 0.5) * uSpan;\n"
    "  float e = uPhase * uPhase * (3.0 - 2.0 * uPhase);\n"
    "\n"
    "  /* ── what has been: long exposure and afterglow ── */\n"
    "  vec4 near = uFine > 0 ? cubic(p, 0) : texture(uField, p / uGrid);\n"
    "  vec4 wide = uFine > 0 ? cubic(p, 2) : textureLod(uField, p / uGrid, 2.0);\n"
    "  vec4 far = uFine > 0 ? cubic(p, 3) : textureLod(uField, p / uGrid, 3.0);\n"
    "  float trace = uFine > 0 ? cubic(p, 1).b : near.b;\n"
    "  float haze = wide.b;\n"
    "  float glow = mix(near.r, near.g, uPhase);\n"
    "  float aura = mix(wide.r, wide.g, uPhase);\n"
    "\n"
    "  /* ── what is: the cells, as one smooth body and one nucleus each ── */\n"
    "  vec2 q = p - 0.5;\n"
    "  vec2 base = floor(q);\n"
    "  vec2 f = q - base;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  vec2 d[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  w[2] = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  d[0] = -0.5 * (1.0 - f) * (1.0 - f);\n"
    "  d[1] = 1.5 * f2 - 2.0 * f;\n"
    "  d[2] = 0.5 + f - 1.5 * f2;\n"
    "  d[3] = 0.5 * f2;\n"
    "  float body = 0.0;\n"
    "  vec2 slope = vec2(0.0);\n"
    "  float aged = 0.0;\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      vec4 c = cell(base + vec2(float(a) - 1.0, float(b) - 1.0));\n"
    "      float m = presence(c, e);\n"
    "      float k = w[a].x * w[b].y * m;\n"
    "      body += k;\n"
    "      aged += k * c.b;\n"
    "      slope += vec2(d[a].x * w[b].y, w[a].x * d[b].y) * m;\n"
    "    }\n"
    "  }\n"
    "  float level = aged / max(body, 1e-4);\n"
    "  float tone = toneOf(level);\n"
    "  // The membrane is the contour body = 0.27 (a lone cell becomes a disc of\n"
    "  // radius 0.6, so neighbours — diagonal ones too — join), with a one-pixel edge.\n"
    "  float edge = (body - 0.27) / (length(slope) + 1e-5);\n"
    "  float membrane = clamp(edge / (uPixel * 1.5) + 0.5, 0.0, 1.0);\n"
    "  // Its wall: a thin band just inside the contour.\n"
    "  float wall = membrane * (1.0 - smoothstep(0.07, 0.07 + max(0.09, uPixel * 1.5), edge));\n"
    "\n"
    "  vec2 index = floor(p);\n"
    "  vec4 own = cell(index);\n"
    "  float mine = presence(own, e);\n"
    "  vec2 local = p - index - 0.5;\n"
    "  float twinkle = hash(index * 1.37 + 11.0);\n"
    "  float nucleus = 0.0;\n"
    "  float ownTone = toneOf(own.b);\n"
    "  if (uForm == 2) {\n"
    "    // Tile: a rounded square that grows into its cell.\n"
    "    vec2 r = abs(local) - (0.40 * mine - 0.14);\n"
    "    float sd = length(max(r, 0.0)) + min(max(r.x, r.y), 0.0) - 0.14;\n"
    "    nucleus = clamp(0.5 - sd / (uPixel * 1.5), 0.0, 1.0) * step(0.02, mine);\n"
    "  } else {\n"
    "    float radius = (uForm == 1 ? 0.40 : 0.27 + 0.05 * twinkle) * sqrt(mine);\n"
    "    nucleus = clamp(0.5 + (radius - length(local)) / (uPixel * 1.5), 0.0, 1.0) * step(0.02, mine);\n"
    "  }\n"
    "\n"
    "  vec3 c = uBackground;\n"
    "  if (uDark > 0.5) {\n"
    "    // Light is added. Stain first, then the glow of what has just died, then the living.\n"
    "    float stain = uStain * (0.55 * trace + 0.5 * haze);\n"
    "    c += ramp(0.02 + 0.2 * trace) * stain * 0.42;\n"
    "    c += ramp(0.16 + 0.4 * glow) * (0.34 * glow * glow + 0.22 * aura + 0.5 * far.g * far.g);\n"
    "    if (uForm == 0) {\n"
    "      vec3 tint = ramp(tone - 0.1);\n"
    "      c = mix(c, tint * 0.3, membrane * 0.8);\n"
    "      c += tint * wall * 0.7;\n"
    "    }\n"
    "    vec3 light = ramp(ownTone + 0.1 * (twinkle - 0.5));\n"
    "    float core = uForm == 2 ? 0.9 : 1.0;\n"
    "    c = mix(c, light, nucleus * core);\n"
    "    c += ramp(0.62) * (uForm == 1 ? 0.5 : 0.22) * wide.a;\n"
    "    c = c * uExposure;\n"
    "    c = c / (1.0 + 0.18 * max(max(c.r, c.g), c.b));\n"
    "  } else {\n"
    "    // Paper: ink is laid over. The same quantities, as coverage.\n"
    "    float stain = uStain * (0.5 * trace + 0.5 * haze);\n"
    "    c = mix(c, ramp(0.05 + 0.2 * trace), min(0.5, stain * 0.5) * uExposure);\n"
    "    c = mix(c, ramp(0.2 + 0.3 * glow), min(0.6, 0.4 * glow * glow + 0.18 * aura) * uExposure);\n"
    "    if (uForm == 0) c = mix(c, ramp(0.25 + 0.5 * tone), membrane * 0.6 * min(1.0, uExposure));\n"
    "    c = mix(c, ramp(0.3 + 0.7 * ownTone), nucleus * min(1.0, uExposure));\n"
    "  }\n"
    "\n"
    "  vec2 v = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.2, 1.0, dot(v, v) * 2.0);\n"
    "  c *= 1.0 - mix(0.07, 0.34, uDark) * vignette;\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n"
    ;

static const ParamDef PARAMS[] = {
    {"rule", P_STR, 0, "life"},       {"origin", P_STR, 0, "soup"},
    {"sowing", P_STR, 0, "mixed"},    {"tempo", P_NUM, 12},
    {"interval", P_NUM, 24},          {"clearing", P_NUM, 44},
    {"afterglow", P_NUM, 8},          {"memory", P_NUM, 1000},
    {"drift", P_NUM, 1},              {"scale", P_NUM, 2},
    {"form", P_STR, 0, "colony"},     {"stain", P_NUM, 1},
    {"palette", P_STR, 0, "aurora"},  {"exposure", P_NUM, 1},
};

static const RefDef REFS[] = {
    {197010, ""},
    {197010, "origin=nothing sowing=rpentomino interval=120 palette=ember"},
    {314159, "form=tile palette=ink scale=1.5"},
    {271828, "form=spark palette=gilt scale=1 afterglow=30"},
    {161803, "rule=drylife form=spark palette=glacier"},
    {577215, "sowing=dust palette=rose scale=3 clearing=30"},
};

/* ─────────────────────────────── patterns ─────────────────────────────── */

typedef struct { const char *rows[5]; int n; } Pattern;
enum { PAT_RPENTOMINO, PAT_ACORN, PAT_BHEPTOMINO, PAT_PIHEPTOMINO, PAT_THUNDERBIRD, PAT_DIEHARD };
static const Pattern PATTERNS[] = {
    {{".OO", "OO.", ".O."}, 3},
    {{".O.....", "...O...", "OO..OOO"}, 3},
    {{"O.OO", "OOO.", ".O.."}, 3},
    {{"OOO", "O.O", "O.O"}, 3},
    {{"OOO", "...", ".O.", ".O.", ".O."}, 5},
    {{"......O.", "OO......", ".O...OOO"}, 3},
};
/* sowing = mixed, weights out of 16 */
static const int MIXED[6][2] = {
    {PAT_RPENTOMINO, 6}, {PAT_ACORN, 3}, {PAT_PIHEPTOMINO, 2},
    {PAT_BHEPTOMINO, 2}, {PAT_THUNDERBIRD, 2}, {PAT_DIEHARD, 1},
};

static uint8_t AGE_LEVEL[65536];
static int age_level_ready;

static void build_age_level(void) {
  if (age_level_ready) return;
  int level = 0, next = 1;
  for (int age = 0; age < 65536; age++) {
    while (level < 255 && age >= next) {
      level++;
      next += (next >> 5) > 1 ? (next >> 5) : 1;
    }
    AGE_LEVEL[age] = (uint8_t)level;
  }
  age_level_ready = 1;
}

/* JS Math.round: halves toward +infinity. */
static double js_round(double x) { return floor(x + 0.5); }

static int glow_factor(double half_life) {
  int h = (int)js_round(half_life);
  if (h < 1) h = 1;
  int f = 256 - (177 + (h >> 1)) / h;
  return f > 0 ? f : 0;
}

/* ──────────────────────────────── world ───────────────────────────────── */

typedef struct { double x, y, rr; } Lobe;
typedef struct {
  int x, y, radius;
  Lobe lobes[3];
  int start, erase_length, sow_at;
  uint32_t salt;
} Clearing;

typedef struct {
  /* options */
  uint8_t table[18];
  int origin_soup, sowing; /* sowing: 0 mixed, 1 rpentomino, 2 acorn, 3 dust */
  double interval, clearing, afterglow, memory;

  uint8_t bufs[3][GRID_SIZE];
  uint8_t *alive, *previous, *previous2;
  uint16_t age[GRID_SIZE];
  uint8_t glowbufs[2][GRID_SIZE];
  uint8_t *glow, *glow_previous;
  uint8_t trace[GRID_SIZE];
  uint16_t activity[NBLOCKS];
  int32_t spoken_until[NBLOCKS];
  uint16_t block_of[GRID_SIZE];

  int generation, population, sowings;
  Clearing clearings[MAX_CLEARINGS];
  int nclearings;
  uint32_t salt;
  uint32_t looks;
  int last_sowing, trace_clock;
} World;

static uint32_t w_hash(const World *w, uint32_t a, uint32_t b) {
  return ss_hash32(w->salt ^ ((a + 1u) * 0x9e3779b1u) ^ ((b + 1u) * 0x85ebca77u));
}

static double wrap_x(double d) { return d - GRID_WIDTH * js_round(d / GRID_WIDTH); }
static double wrap_y(double d) { return d - GRID_HEIGHT * js_round(d / GRID_HEIGHT); }
static int imod(int a, int n) { return ((a % n) + n) % n; }

static void life_step(const uint8_t *src, uint8_t *dst, const uint8_t *table) {
  uint8_t rows[3][GRID_WIDTH];
  uint8_t *above = rows[0], *here = rows[1], *below = rows[2];
  const int width = GRID_WIDTH, height = GRID_HEIGHT;
#define TRIPLES(yy, out)                                                        \
  do {                                                                          \
    int r_ = (yy) * width, last_ = width - 1;                                   \
    (out)[0] = src[r_ + last_] + src[r_] + src[r_ + 1];                         \
    for (int x_ = 1; x_ < last_; x_++)                                          \
      (out)[x_] = src[r_ + x_ - 1] + src[r_ + x_] + src[r_ + x_ + 1];           \
    (out)[last_] = src[r_ + last_ - 1] + src[r_ + last_] + src[r_];             \
  } while (0)
  TRIPLES(height - 1, above);
  TRIPLES(0, here);
  for (int y = 0; y < height; y++) {
    TRIPLES(y + 1 == height ? 0 : y + 1, below);
    int r = y * width;
    for (int x = 0; x < width; x++) {
      int s = src[r + x];
      dst[r + x] = table[s * 9 + above[x] + here[x] + below[x] - s];
    }
    uint8_t *recycled = above;
    above = here;
    here = below;
    below = recycled;
  }
#undef TRIPLES
}

static void stamp(uint8_t *grid, const Pattern *pat, int cx, int cy, int orientation) {
  int w = 0, h = pat->n;
  for (int j = 0; j < h; j++) {
    int len = (int)strlen(pat->rows[j]);
    if (len > w) w = len;
  }
  int ox = (w - 1) >> 1, oy = (h - 1) >> 1;
  for (int py = 0; py < h; py++) {
    const char *row = pat->rows[py];
    for (int px = 0; row[px]; px++) {
      if (row[px] != 'O') continue;
      int x = px - ox, y = py - oy;
      if (orientation & 4) x = -x;
      for (int q = orientation & 3; q > 0; q--) {
        int t = x;
        x = -y;
        y = t;
      }
      grid[imod(cy + y, GRID_HEIGHT) * GRID_WIDTH + imod(cx + x, GRID_WIDTH)] = 1;
    }
  }
}

/* forced: pattern id, or -1 to choose by the sowing option */
static void w_sow(World *w, int x, int y, uint32_t salt, int forced) {
  uint32_t h = ss_hash32(salt ^ 0x5eed5eedu);
  int orientation = (int)(h & 7);
  int id = forced >= 0 ? forced : PAT_RPENTOMINO, dust = 0;
  if (forced < 0) {
    if (w->sowing == 3) dust = 1;
    else if (w->sowing == 2) id = PAT_ACORN;
    else if (w->sowing == 0) {
      int pick = (int)((h >> 3) & 15);
      for (int k = 0; k < 6; k++) {
        id = MIXED[k][0];
        if (pick < MIXED[k][1]) break;
        pick -= MIXED[k][1];
      }
    }
  }
  if (dust) {
    for (int j = 0; j < 6; j++)
      for (int i = 0; i < 6; i++)
        if (ss_hash32(h ^ ((uint32_t)(j * 6 + i + 1) * 0x85ebca77u)) & 0x10000u)
          w->alive[imod(y + j - 3, GRID_HEIGHT) * GRID_WIDTH + imod(x + i - 3, GRID_WIDTH)] = 1;
  } else {
    stamp(w->alive, &PATTERNS[id], x, y, orientation);
  }
  int until = w->generation + GRACE;
  for (int by = 0; by < BLOCKS_Y; by++) {
    double dy = wrap_y((by + 0.5) * BLOCK - y);
    for (int bx = 0; bx < BLOCKS_X; bx++) {
      double dx = wrap_x((bx + 0.5) * BLOCK - x);
      if (dx * dx + dy * dy <= GRACE_RADIUS * GRACE_RADIUS) w->spoken_until[by * BLOCKS_X + bx] = until;
    }
  }
  w->sowings++;
}

static double w_unrest(const World *w, double x, double y, double radius) {
  double reach = radius + BLOCK * 0.75;
  double sum = 0;
  for (int by = 0; by < BLOCKS_Y; by++) {
    double dy = wrap_y((by + 0.5) * BLOCK - y);
    if (fabs(dy) > reach) continue;
    for (int bx = 0; bx < BLOCKS_X; bx++) {
      double dx = wrap_x((bx + 0.5) * BLOCK - x);
      if (dx * dx + dy * dy > reach * reach) continue;
      int b = by * BLOCKS_X + bx;
      sum += w->activity[b] + (w->spoken_until[b] > w->generation ? 4096 : 0);
    }
  }
  return sum;
}

static int w_count_within(const World *w, int cx, int cy, int radius) {
  int n = 0;
  for (int oy = -radius; oy <= radius; oy++) {
    int y = imod(cy + oy, GRID_HEIGHT);
    for (int ox = -radius; ox <= radius; ox++) {
      if (ox * ox + oy * oy > radius * radius) continue;
      n += w->alive[y * GRID_WIDTH + imod(cx + ox, GRID_WIDTH)];
    }
  }
  return n;
}

static void w_look(World *w, int force) {
  uint32_t look = w->looks++;
  if (w->nclearings >= MAX_CLEARINGS) return;
  double base = w->clearing > 0 ? w->clearing : 0;
  int best = -1, bx = 0, by = 0, br = 0;
  double best_unrest = INFINITY;
  for (int i = 0; i < CANDIDATES; i++) {
    uint32_t h = w_hash(w, look, (uint32_t)(i * 2));
    uint32_t g = w_hash(w, look, (uint32_t)(i * 2 + 1));
    int x = (int)(h % GRID_WIDTH);
    int y = (int)(g % GRID_HEIGHT);
    int radius = (int)floor((base * (154 + ((h >> 20) & 0x7f) * 0.8)) / 256);
    double unrest = w_unrest(w, x, y, radius > 20 ? radius : 20);
    if (unrest < best_unrest) {
      best_unrest = unrest;
      best = i;
      bx = x;
      by = y;
      br = radius;
    }
  }
  if (best < 0) return;
  int overdue = w->generation - w->last_sowing >= DROUGHT;
  if (!force && !overdue && best_unrest > QUIET) return;

  uint32_t salt = w_hash(w, look, 0x7ea5);
  w->last_sowing = w->generation;
  if (br < 4 || w_count_within(w, bx, by, br) == 0) {
    w_sow(w, bx, by, salt, -1);
    return;
  }
  Clearing *c = &w->clearings[w->nclearings++];
  double r0 = br * (0.62 + 0.14 * ((salt & 0xff) / 255.0));
  c->lobes[0].x = bx;
  c->lobes[0].y = by;
  c->lobes[0].rr = r0 * r0;
  for (int k = 0; k < 2; k++) {
    uint32_t h = w_hash(w, salt, (uint32_t)k);
    double reach = br * 0.42;
    double ox = (((h & 0xffff) / 65535.0) * 2 - 1) * reach;
    double oy = ((((h >> 16) & 0xffff) / 65535.0) * 2 - 1) * reach;
    double r = br - fmax(fabs(ox), fabs(oy)) - br * 0.12 * (((h >> 8) & 0xff) / 255.0);
    c->lobes[k + 1].x = bx + ox;
    c->lobes[k + 1].y = by + oy;
    c->lobes[k + 1].rr = r * r;
  }
  int erase_length = (int)js_round(br * ERASE_PACE);
  if (erase_length < 8) erase_length = 8;
  c->x = bx;
  c->y = by;
  c->radius = br;
  c->start = w->generation;
  c->erase_length = erase_length;
  c->sow_at = w->generation + erase_length + FALLOW;
  c->salt = salt;
}

static void w_tend_clearings(World *w) {
  uint8_t *alive = w->alive;
  for (int ci = w->nclearings - 1; ci >= 0; ci--) {
    Clearing *cl = &w->clearings[ci];
    double front = fmin(1.0, (double)(w->generation - cl->start) / cl->erase_length);
    int r = cl->radius;
    for (int oy = -r; oy <= r; oy++) {
      int row = imod(cl->y + oy, GRID_HEIGHT) * GRID_WIDTH;
      for (int ox = -r; ox <= r; ox++) {
        int x = imod(cl->x + ox, GRID_WIDTH);
        if (!alive[row + x]) continue;
        double depth = 1;
        for (int l = 0; l < 3; l++) {
          double dx = cl->x + ox - cl->lobes[l].x;
          double dy = cl->y + oy - cl->lobes[l].y;
          double d = (dx * dx + dy * dy) / cl->lobes[l].rr;
          if (d < depth) depth = d;
        }
        if (depth >= 1) continue;
        double jitter =
            (ss_hash32(cl->salt ^ ((uint32_t)(row + x + 1) * 0x9e3779b1u)) & 0xffff) / 65536.0;
        double reach = (front - RAGGED * jitter) / (1 - RAGGED);
        if (reach > 0 && depth <= reach * reach) alive[row + x] = 0;
      }
    }
    if (w->generation >= cl->sow_at) {
      int x = cl->x, y = cl->y;
      uint32_t salt = cl->salt;
      w_sow(w, x, y, salt, -1);
      memmove(&w->clearings[ci], &w->clearings[ci + 1],
              (size_t)(w->nclearings - ci - 1) * sizeof(Clearing));
      w->nclearings--;
    }
  }
}

static void w_remember(World *w) {
  uint8_t *fading = w->glow;
  uint8_t *glow = w->glow_previous;
  w->glow_previous = fading;
  w->glow = glow;
  int factor = glow_factor(w->afterglow);
  int every = (int)js_round(w->memory / 255);
  if (every < 1) every = 1;
  w->trace_clock++;
  int fade = w->trace_clock >= every;
  if (fade) w->trace_clock = 0;

  for (int b = 0; b < NBLOCKS; b++) w->activity[b] -= (uint16_t)((w->activity[b] + 15) >> 4);

  int count = 0;
  const uint8_t *alive = w->alive, *previous2 = w->previous2;
  for (int i = 0; i < GRID_SIZE; i++) {
    uint8_t a = alive[i];
    if (a) {
      count++;
      if (w->age[i] < 65535) w->age[i]++;
      glow[i] = 255;
      int t = w->trace[i] + TRACE_GAIN;
      w->trace[i] = (uint8_t)(t > 255 ? 255 : t);
    } else {
      w->age[i] = 0;
      glow[i] = (uint8_t)((fading[i] * factor) >> 8);
      if (fade && w->trace[i] > 0) w->trace[i]--;
    }
    if (a != previous2[i]) {
      int b = w->block_of[i];
      if (w->activity[b] < 65535) w->activity[b]++;
    }
  }
  w->population = count;
}

static void w_step(World *w) {
  uint8_t *next = w->previous2;
  life_step(w->alive, next, w->table);
  w->previous2 = w->previous;
  w->previous = w->alive;
  w->alive = next;
  w->generation++;

  w_tend_clearings(w);
  if (w->interval > 0) {
    int every = (int)js_round(w->interval);
    if (every < 1) every = 1;
    if (w->generation % every == 0) w_look(w, 0);
  }
  w_remember(w);
}

static void w_pour_soup(World *w) {
  struct { int x, y, rr; } clouds[12];
  for (int i = 0; i < 12; i++) {
    uint32_t h = w_hash(w, 0x50a9, (uint32_t)i);
    uint32_t g = w_hash(w, 0x50aa, (uint32_t)i);
    int r = 26 + (int)(g % 40);
    clouds[i].x = (int)(h % GRID_WIDTH);
    clouds[i].y = (int)((h >> 12) % GRID_HEIGHT);
    clouds[i].rr = r * r;
  }
  double threshold = floor(SOUP_DENSITY * 65536);
  for (int y = 0; y < GRID_HEIGHT; y++) {
    for (int x = 0; x < GRID_WIDTH; x++) {
      double cover = 0;
      for (int i = 0; i < 12; i++) {
        double dx = wrap_x(x - clouds[i].x);
        double dy = wrap_y(y - clouds[i].y);
        double d = dx * dx + dy * dy;
        if (d < clouds[i].rr) cover = fmax(cover, 1 - d / clouds[i].rr);
      }
      if (cover == 0) continue;
      double density = fmin(1, cover * 3) * threshold;
      if ((w_hash(w, 0x50ab, (uint32_t)(y * GRID_WIDTH + x)) & 0xffff) < density)
        w->alive[y * GRID_WIDTH + x] = 1;
    }
  }
}

static void w_init(World *w, uint32_t seed, const Params *p) {
  /* World is part of calloc'd State; reset everything explicitly anyway. */
  memset(w, 0, sizeof(*w));
  int drylife = P_is(p, "rule", "drylife");
  int birth = drylife ? ((1 << 3) | (1 << 7)) : (1 << 3), survival = (1 << 2) | (1 << 3);
  for (int n = 0; n <= 8; n++) {
    w->table[n] = (uint8_t)((birth >> n) & 1);
    w->table[9 + n] = (uint8_t)((survival >> n) & 1);
  }
  w->origin_soup = !P_is(p, "origin", "nothing");
  w->sowing = P_is(p, "sowing", "rpentomino") ? 1 : P_is(p, "sowing", "acorn") ? 2
            : P_is(p, "sowing", "dust") ? 3 : 0;
  w->interval = P_num(p, "interval");
  w->clearing = P_num(p, "clearing");
  w->afterglow = P_num(p, "afterglow");
  w->memory = P_num(p, "memory");
  w->salt = ss_hash32(seed ^ 0x51f15e1du);

  w->alive = w->bufs[0];
  w->previous = w->bufs[1];
  w->previous2 = w->bufs[2];
  w->glow = w->glowbufs[0];
  w->glow_previous = w->glowbufs[1];
  for (int b = 0; b < NBLOCKS; b++) w->spoken_until[b] = -1;
  for (int y = 0; y < GRID_HEIGHT; y++)
    for (int x = 0; x < GRID_WIDTH; x++)
      w->block_of[y * GRID_WIDTH + x] = (uint16_t)((y / BLOCK) * BLOCKS_X + x / BLOCK);

  if (w->origin_soup) {
    w_pour_soup(w);
    for (int i = 0; i < PREROLL; i++) w_step(w);
    w->generation = 0;
    w->last_sowing = 0;
    for (int c = 0; c < w->nclearings; c++) {
      w->clearings[c].start -= PREROLL;
      w->clearings[c].sow_at -= PREROLL;
    }
    for (int b = 0; b < NBLOCKS; b++) w->spoken_until[b] -= PREROLL;
  } else {
    uint32_t h = w_hash(w, 0x0f1257, 0);
    w_sow(w, (GRID_WIDTH >> 1) + (int)(h % 9) - 4, (GRID_HEIGHT >> 1) + (int)((h >> 8) % 9) - 4,
          h >> 16, PAT_RPENTOMINO);
    for (int i = 1; i < FIRST_LIGHTS; i++) w_look(w, 1);
  }
  int n = 0;
  for (int i = 0; i < GRID_SIZE; i++) n += w->alive[i];
  w->population = n;
}

/* ─────────────────────────────── artwork ──────────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  World world;
  uint8_t cell_data[GRID_SIZE * 4];
  uint8_t field_data[GRID_SIZE * 4];
  GLuint prog, cell_tex, field_tex, lut;
  int tick, frames_per_generation, stale, dark, form;
  double drift_angle;
  float background[3];
  GLint u_cells, u_field, u_lut, u_grid, u_centre, u_span, u_bg, u_dark, u_phase, u_pixel,
      u_exposure, u_stain, u_frame, u_form, u_fine;
} State;

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  build_age_level();

  Rng r;
  rng_init(&r, ctx->seed);
  s->drift_angle = rng_range(&r, 0, M_PI * 2);
  w_init(&s->world, ctx->seed, p);
  int fpg = (int)js_round(1.0 / (P_num(p, "tempo") * ctx->timestep));
  s->frames_per_generation = fpg > 1 ? fpg : 1;
  s->tick = 0;
  s->stale = 1;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_cells, "uCells"); U(u_field, "uField"); U(u_lut, "uLut"); U(u_grid, "uGrid");
  U(u_centre, "uCentre"); U(u_span, "uSpan"); U(u_bg, "uBackground"); U(u_dark, "uDark");
  U(u_phase, "uPhase"); U(u_pixel, "uPixel"); U(u_exposure, "uExposure"); U(u_stain, "uStain");
  U(u_frame, "uFrame"); U(u_form, "uForm"); U(u_fine, "uFine");
#undef U

  s->cell_tex = ss_texture(GRID_WIDTH, GRID_HEIGHT, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST,
                           GL_REPEAT, NULL);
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

  static const char *FORMS[] = {"colony", "spark", "tile"};
  s->form = 0;
  for (int i = 0; i < 3; i++)
    if (P_is(p, "form", FORMS[i])) s->form = i;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->tick++;
  if (s->tick < s->frames_per_generation) return;
  s->tick = 0;
  w_step(&s->world);
  s->stale = 1;
}

static void upload(State *s) {
  const World *w = &s->world;
  uint8_t *cells = s->cell_data, *field = s->field_data;
  for (int i = 0, o = 0; i < GRID_SIZE; i++, o += 4) {
    uint8_t a = (uint8_t)(w->alive[i] * 255);
    cells[o] = a;
    cells[o + 1] = (uint8_t)(w->previous[i] * 255);
    cells[o + 2] = AGE_LEVEL[w->age[i]];
    cells[o + 3] = 0;
    field[o] = w->glow_previous[i];
    field[o + 1] = w->glow[i];
    field[o + 2] = w->trace[i];
    field[o + 3] = a;
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->cell_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_WIDTH, GRID_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, cells);
  glBindTexture(GL_TEXTURE_2D, s->field_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_WIDTH, GRID_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, field);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->stale = 0;
}

static double pmod(double x, double n) { return fmod(fmod(x, n) + n, n); }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->stale) upload(s);

  double aspect = (double)c->w / c->h;
  double portrait = sqrt(fmax(1, 0.75 / aspect));
  double rows = fmin(fmin((GRID_HEIGHT / P_num(p, "scale")) * portrait, GRID_HEIGHT),
                     GRID_WIDTH / aspect);
  double span[2] = {rows * aspect, rows};
  double seconds = f->time + f->alpha * f->dt;
  double distance = seconds * DRIFT_SPEED * P_num(p, "drift");
  double centre[2] = {pmod(GRID_WIDTH / 2.0 + distance * cos(s->drift_angle), GRID_WIDTH),
                      pmod(GRID_HEIGHT / 2.0 + distance * sin(s->drift_angle), GRID_HEIGHT)};
  double phase = fmin(1, (s->tick + f->alpha) / s->frames_per_generation);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->cell_tex);
  glUniform1i(s->u_cells, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->field_tex);
  glUniform1i(s->u_field, 1);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform1i(s->u_lut, 2);
  glUniform2f(s->u_grid, GRID_WIDTH, GRID_HEIGHT);
  glUniform2f(s->u_centre, (float)centre[0], (float)centre[1]);
  glUniform2f(s->u_span, (float)span[0], (float)span[1]);
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_phase, (float)phase);
  glUniform1f(s->u_pixel, (float)(span[1] / c->h));
  glUniform1f(s->u_exposure, (float)P_num(p, "exposure"));
  glUniform1f(s->u_stain, (float)P_num(p, "stain"));
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform1i(s->u_form, s->form);
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->cell_tex);
  glDeleteTextures(1, &s->field_tex);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "009",
    .slug = "life-from-nothing",
    .title = "Life from Nothing",
    .title_ko = "무에서 생명으로",
    .statement =
        "In 1970 John Conway, playing with counters on a Go board, settled on a rule so small it is "
        "usually given as four sentences: a living cell with fewer than two living neighbours dies; "
        "with two or three it lives on; with more than three it dies; and an empty cell with exactly "
        "three becomes alive. Nothing in those sentences mentions movement, growth or death by old "
        "age, yet the grid fills with things that crawl, bloom, collide and leave ruins. Five cells "
        "set down in the dark take more than a thousand generations to finish what they started. "
        "This work runs that rule and adds only a gardener: where the world has come to rest, the "
        "lights are put out and a handful of cells is planted again. Everything that looks alive "
        "between two plantings is the four sentences, repeated.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the view span is computed from ctx->w/h every frame */
    .destroy = destroy,
};
