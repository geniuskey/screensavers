/*
 * 045 Three Rivals — port of gallery/src/artworks/045-three-rivals.
 * Renderer: the Reichenbach–Mobilia–Frey lattice runs on the CPU (bit-exact
 * integer model); one fragment shader paints the running means as marbling.
 */
#include "../core/ss.h"
#include "gen/045-three-rivals.h" /* shaders, PARAMS, REFS: tools/gallery-sync.mjs */

#define PORTED_FROM "1.0.0" /* the gallery version this port follows */

#include <stdlib.h>
#include <string.h>

#define GRID_WIDTH 320
#define GRID_HEIGHT 180
#define GRID_SIZE (GRID_WIDTH * GRID_HEIGHT)
#define TICKS_PER_UNIT 32
#define MEAN_SHIFT 6
#define PREROLL 60
#define DROP_SPAN 14
#define EXCHANGE_MAX 256.0
#define TANGLE 0
#define REST 1
#define DROPS 2
#define TWO_32 4294967296.0
#define TWO_30 1073741824.0
#define LN2 0.6931471805599453
#define DRIFT_SPEED 0.42
#define EVENT_CAP 240000

typedef struct {
  const char *id, *paper, *pigments[3];
  int dark;
} PigmentSet;

static const PigmentSet PIGMENT_SETS[] = {
    {"ebru", "#ece4d0", {"#283a58", "#a04a39", "#d6b472"}, 0},
    {"suminagashi", "#f0ece2", {"#23211f", "#6c8296", "#c9bfae"}, 0},
    {"hanji", "#eee6d2", {"#2f4a4a", "#86a58f", "#bf6f3a"}, 0},
    {"florentine", "#f1e9d8", {"#7a2f45", "#5f7f86", "#d9b36a"}, 0},
    {"prism", "#08080c", {"#3a43c4", "#1fb08e", "#e2643c"}, 1},
};

static const PigmentSet *get_pigments(const char *id) {
  for (int i = 0; i < SS_COUNT(PIGMENT_SETS); i++)
    if (strcmp(PIGMENT_SETS[i].id, id) == 0) return &PIGMENT_SETS[i];
  return &PIGMENT_SETS[0];
}

/* ───────────────────────────── the model (rivals.ts) ───────────────────── */

typedef struct {
  double selection, reproduction, exchange, peak, dwell, doubling, rest, drops;
} RivalOptions;

typedef struct { double x, y, radius; int species; } Drop;

typedef struct {
  uint8_t cells[GRID_SIZE];
  uint16_t mean[GRID_SIZE * 3];
  int32_t counts[4];
  RivalOptions o;
  long ticks;
  int phase;
  long clock;
  int cycle;
  double exchange;
  int winner;
  double events;
  uint32_t seed;
  long left, cursor;
  uint32_t key_site, key_move;
  uint32_t thr_exchange, thr_selection;
  double owed;
  int dropped;
  int tracing;
} Sheet;

static uint32_t mix32(uint32_t x) { return ss_hash32(x); }

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

static double exp2_exact(double x) {
  if (x > 1000) return INFINITY;
  if (x < -1000) return 0;
  double n = floor(x);
  double r = (x - n) * LN2;
  double term = 1, sum = 1;
  for (int k = 1; k <= 18; k++) {
    term = (term * r) / k;
    sum += term;
  }
  if (n > 0) for (int i = 0; i < n; i++) sum *= 2;
  else for (int i = 0; i < -n; i++) sum *= 0.5;
  return sum;
}

static double exchange_at(double time, const RivalOptions *o) {
  double ceiling = fmin(EXCHANGE_MAX, fmax(o->exchange, o->peak));
  if (time <= o->dwell || ceiling <= o->exchange) return fmin(o->exchange, EXCHANGE_MAX);
  double grown = o->exchange * exp2_exact((time - o->dwell) / fmax(o->doubling, 1e-6));
  return grown < ceiling ? grown : ceiling;
}

static int sheet_alive(const Sheet *s) {
  return (s->counts[1] > 0) + (s->counts[2] > 0) + (s->counts[3] > 0);
}

static double sheet_exchange_now(const Sheet *s) {
  if (s->phase != TANGLE || sheet_alive(s) < 3) return fmin(s->o.exchange, EXCHANGE_MAX);
  return exchange_at((double)s->clock / TICKS_PER_UNIT, &s->o);
}

static double sheet_events_per_unit(const Sheet *s) {
  return GRID_SIZE * (s->o.selection + s->o.reproduction + s->exchange);
}

static void sheet_recount(Sheet *s) {
  memset(s->counts, 0, sizeof s->counts);
  for (int i = 0; i < GRID_SIZE; i++) s->counts[s->cells[i]]++;
}

static void sheet_settle_means(Sheet *s) {
  for (int i = 0, o = 0; i < GRID_SIZE; i++, o += 3) {
    int c = s->cells[i];
    s->mean[o] = c == 1 ? 65535 : 0;
    s->mean[o + 1] = c == 2 ? 65535 : 0;
    s->mean[o + 2] = c == 3 ? 65535 : 0;
  }
}

static Drop sheet_drop_of(const Sheet *s, int cycle, int index, int count) {
  uint32_t base = mix32(s->seed ^ mix32(((uint32_t)cycle + 0x1234567u) * 0x9e3779b1u ^
                                        ((uint32_t)index + 1u) * 0x85ebca77u));
  uint32_t h1 = mix32(base ^ 0x2545f491u);
  uint32_t h2 = mix32(base ^ 0x6c8e9cf5u);
  uint32_t h3 = mix32(base ^ 0x1b873593u);
  double shorter = GRID_HEIGHT < GRID_WIDTH ? GRID_HEIGHT : GRID_WIDTH;
  double order = count > 1 ? (double)index / (count - 1) : 0;
  double u = h3 / TWO_32;
  double radius = shorter * (0.035 + 0.165 * (1 - order) * (1 - order)) * (0.7 + 0.6 * u);
  Drop d = {(h1 / TWO_32) * GRID_WIDTH, (h2 / TWO_32) * GRID_HEIGHT, radius, 1 + (index % 3)};
  return d;
}

static void sheet_place(Sheet *s, Drop d) {
  const int w = GRID_WIDTH, h = GRID_HEIGHT;
  double r = fmax(0.5, d.radius);
  int cx = (int)floor(d.x), cy = (int)floor(d.y);
  int reach = (int)ceil(r);
  int species = d.species;
  for (int dy = -reach; dy <= reach; dy++) {
    int y = (((cy + dy) % h) + h) % h;
    for (int dx = -reach; dx <= reach; dx++) {
      if (dx * dx + dy * dy > r * r) continue;
      int i = y * w + ((((cx + dx) % w) + w) % w);
      int was = s->cells[i];
      if (was != species) {
        s->counts[was]--;
        s->counts[species]++;
        s->cells[i] = (uint8_t)species;
      }
    }
  }
}

static void sheet_begin_tick(Sheet *s) {
  const RivalOptions *o = &s->o;
  double exchange = sheet_exchange_now(s);
  s->exchange = exchange;
  double total = o->selection + o->reproduction + exchange;
  s->thr_exchange = (uint32_t)floor((exchange / total) * TWO_30);
  s->thr_selection = (uint32_t)floor(((exchange + o->selection) / total) * TWO_30);
  double due = (GRID_SIZE * (o->selection + o->reproduction + exchange)) / TICKS_PER_UNIT + s->owed;
  double whole = fmax(1, floor(due));
  s->owed = fmax(0, due - whole);
  s->left = (long)whole;
  s->cursor = 0;
  s->key_site = mix32(s->seed ^ mix32((uint32_t)s->ticks + 0x9e3779b9u));
  s->key_move = mix32(s->key_site ^ 0x68bc21ebu);
}

static void sheet_react(Sheet *s, long count) {
  uint8_t *cells = s->cells;
  int32_t *counts = s->counts;
  const uint32_t w = GRID_WIDTH, size = GRID_SIZE, last = GRID_WIDTH - 1;
  const uint32_t key_site = s->key_site, key_move = s->key_move;
  const uint32_t thr_x = s->thr_exchange, thr_s = s->thr_selection;
  uint32_t i = (uint32_t)s->cursor;
  uint32_t end = i + (uint32_t)count;
  for (; i < end; i++) {
    uint32_t r = i ^ key_site;
    r = (r ^ (r >> 16)) * 0x85ebca6bu;
    r = (r ^ (r >> 13)) * 0xc2b2ae35u;
    r = r ^ (r >> 16);
    uint32_t sidx = (uint32_t)(((uint64_t)r * size) >> 32);
    uint32_t q = i ^ key_move;
    q = (q ^ (q >> 16)) * 0x85ebca6bu;
    q = (q ^ (q >> 13)) * 0xc2b2ae35u;
    q = q ^ (q >> 16);
    uint32_t dir = q & 3, u = q >> 2;
    uint32_t t;
    if (dir == 0) {
      t = sidx % w == last ? sidx - last : sidx + 1;
    } else if (dir == 1) {
      t = sidx % w == 0 ? sidx + last : sidx - 1;
    } else if (dir == 2) {
      t = sidx + w;
      if (t >= size) t -= size;
    } else {
      t = sidx >= w ? sidx - w : sidx + size - w;
    }
    uint8_t a = cells[sidx], b = cells[t];
    if (u < thr_x) {
      if (a != b) {
        cells[sidx] = b;
        cells[t] = a;
      }
    } else if (a != 0) {
      if (u < thr_s) {
        if (b != 0 && b == (a == 3 ? 1 : a + 1)) {
          cells[t] = 0;
          counts[b]--;
          counts[0]++;
        }
      } else if (b == 0) {
        cells[t] = a;
        counts[a]++;
        counts[0]--;
      }
    }
  }
  s->cursor = i;
  s->events += count;
}

static void sheet_turn(Sheet *s) {
  const RivalOptions *o = &s->o;
  if (s->phase == TANGLE) {
    if (sheet_alive(s) <= 1) {
      const int32_t *c = s->counts;
      s->winner = c[1] > 0 ? 1 : c[2] > 0 ? 2 : c[3] > 0 ? 3 : 0;
      s->phase = REST;
      s->clock = 0;
    }
  } else if (s->phase == REST) {
    if (s->clock >= jround(o->rest * TICKS_PER_UNIT) && o->drops >= 1) {
      s->phase = DROPS;
      s->clock = 0;
      s->dropped = 0;
    }
  } else {
    int count = (int)jround(o->drops);
    long span = DROP_SPAN * TICKS_PER_UNIT;
    while (s->dropped < count && (double)s->dropped * span <= (double)s->clock * count) {
      sheet_place(s, sheet_drop_of(s, s->cycle, s->dropped, count));
      s->dropped++;
    }
    if (s->dropped >= count && s->clock >= span) {
      s->phase = TANGLE;
      s->clock = 0;
      s->cycle++;
    }
  }
}

static void sheet_end_tick(Sheet *s) {
  if (s->tracing) {
    uint16_t *mean = s->mean;
    for (int i = 0, o = 0; i < GRID_SIZE; i++, o += 3) {
      int c = s->cells[i];
      int a = mean[o], b = mean[o + 1], d = mean[o + 2];
      mean[o] = (uint16_t)(a + (((c == 1 ? 65535 : 0) - a) >> MEAN_SHIFT));
      mean[o + 1] = (uint16_t)(b + (((c == 2 ? 65535 : 0) - b) >> MEAN_SHIFT));
      mean[o + 2] = (uint16_t)(d + (((c == 3 ? 65535 : 0) - d) >> MEAN_SHIFT));
    }
  }
  s->ticks++;
  s->clock++;
  sheet_turn(s);
}

static void sheet_advance(Sheet *s, long count) {
  while (count > 0) {
    if (s->left == 0) sheet_begin_tick(s);
    long n = count < s->left ? count : s->left;
    sheet_react(s, n);
    s->left -= n;
    count -= n;
    if (s->left == 0) sheet_end_tick(s);
  }
}

static void sheet_tick(Sheet *s) {
  if (s->left == 0) sheet_begin_tick(s);
  sheet_react(s, s->left);
  s->left = 0;
  sheet_end_tick(s);
}

static void sheet_compose(Sheet *s) {
  int ground = 1 + (int)(mix32(s->seed ^ 0x7f4a7c15u) % 3);
  memset(s->cells, ground, sizeof s->cells);
  int count = (int)fmax(24, jround(s->o.drops));
  for (int k = 0; k < count; k++) sheet_place(s, sheet_drop_of(s, -1, k, count));
  sheet_recount(s);
  RivalOptions saved = s->o;
  s->o.peak = 0;
  s->o.dwell = 1e9;
  s->o.rest = 1e9;
  int ticks = PREROLL * TICKS_PER_UNIT;
  int tail = 6 << MEAN_SHIFT;
  s->tracing = 0;
  for (int i = 0; i < ticks - tail; i++) sheet_tick(s);
  s->tracing = 1;
  sheet_settle_means(s);
  for (int i = 0; i < tail; i++) sheet_tick(s);
  s->o = saved;
  s->ticks = 0;
  s->events = 0;
  s->phase = TANGLE;
  s->clock = ticks;
  s->cycle = 0;
}

static void sheet_init(Sheet *s, uint32_t seed, const RivalOptions *o) {
  memset(s, 0, sizeof *s);
  s->seed = seed;
  s->o = *o;
  s->counts[0] = GRID_SIZE;
  s->phase = TANGLE;
  s->tracing = 1;
  sheet_compose(s);
  sheet_settle_means(s);
  s->exchange = sheet_exchange_now(s);
}

/* ───────────────────────────── the piece (artwork.ts) ──────────────────── */

typedef struct {
  const ArtCtx *ctx;
  Sheet *sheet;
  GLuint prog, field;
  uint8_t field_data[GRID_SIZE * 4];
  double carry, drift_angle;
  int stale;
  GLint u_field, u_grid, u_centre, u_span, u_turn, u_fine, u_paper, u_pigment, u_dark, u_pixel,
      u_level, u_veins, u_comb, u_frame;
} State;

static RivalOptions options_of(const Params *p) {
  double tempo = P_num(p, "tempo");
  RivalOptions o = {
      .selection = P_num(p, "selection"),
      .reproduction = P_num(p, "reproduction"),
      .exchange = P_num(p, "mobility"),
      .peak = P_num(p, "peak"),
      .dwell = P_num(p, "dwell") * tempo,
      .doubling = P_num(p, "swell") * tempo,
      .rest = P_num(p, "rest") * tempo,
      .drops = P_num(p, "drops"),
  };
  return o;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  Rng r;
  rng_init(&r, ctx->seed);
  s->drift_angle = rng_range(&r, 0, M_PI * 2);
  s->sheet = malloc(sizeof(Sheet));
  RivalOptions o = options_of(p);
  sheet_init(s->sheet, ctx->seed, &o);
  s->carry = 0;
  s->stale = 1;

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PRESENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_field, "uField"); U(u_grid, "uGrid"); U(u_centre, "uCentre"); U(u_span, "uSpan");
  U(u_turn, "uTurn"); U(u_fine, "uFine"); U(u_paper, "uPaper"); U(u_pigment, "uPigment[0]");
  U(u_dark, "uDark"); U(u_pixel, "uPixel"); U(u_level, "uLevel"); U(u_veins, "uVeins");
  U(u_comb, "uComb"); U(u_frame, "uFrame");
#undef U

  s->field = ss_texture(GRID_WIDTH, GRID_HEIGHT, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR,
                        GL_REPEAT, NULL);
  glBindTexture(GL_TEXTURE_2D, s->field);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR_MIPMAP_LINEAR);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  Sheet *sheet = s->sheet;
  double want = P_num(&s->ctx->params, "tempo") * f->dt * sheet_events_per_unit(sheet) + s->carry;
  double events = floor(want);
  if (events > EVENT_CAP) {
    events = EVENT_CAP;
    s->carry = 0;
  } else {
    s->carry = want - events;
  }
  if (events > 0) {
    sheet_advance(sheet, (long)events);
    s->stale = 1;
  }
}

static void upload(State *s) {
  const uint16_t *mean = s->sheet->mean;
  uint8_t *field = s->field_data;
  for (int i = 0, o = 0, m = 0; i < GRID_SIZE; i++, o += 4, m += 3) {
    field[o] = (uint8_t)(mean[m] >> 8);
    field[o + 1] = (uint8_t)(mean[m + 1] >> 8);
    field[o + 2] = (uint8_t)(mean[m + 2] >> 8);
    field[o + 3] = 255;
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->field);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, GRID_WIDTH, GRID_HEIGHT, GL_RGBA, GL_UNSIGNED_BYTE, field);
  glGenerateMipmap(GL_TEXTURE_2D);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->stale = 0;
}

static double fmodp(double x, double n) { return fmod(fmod(x, n) + n, n); }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->stale) upload(s);

  double aspect = (double)c->w / c->h;
  int turned = aspect < 1;
  double lng = fmax(aspect, 1 / aspect);
  double rows = fmin(GRID_HEIGHT / P_num(p, "scale"), GRID_WIDTH / lng);
  double span[2] = {rows * lng, rows};
  double seconds = f->time + f->alpha * f->dt;
  double distance = seconds * DRIFT_SPEED * P_num(p, "drift");
  double centre[2] = {fmodp(GRID_WIDTH / 2.0 + distance * cos(s->drift_angle), GRID_WIDTH),
                      fmodp(GRID_HEIGHT / 2.0 + distance * sin(s->drift_angle), GRID_HEIGHT)};
  double e = fmax(0.7, s->sheet->exchange);
  double level = fmin(2.6, 0.8 + 0.37 * log2(e / 0.7));
  const PigmentSet *set = get_pigments(P_str(p, "pigments"));
  float paper[3], pigments[9];
  ss_hex(set->paper, paper);
  for (int k = 0; k < 3; k++) ss_hex(set->pigments[k], pigments + k * 3);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->field);
  glUniform1i(s->u_field, 0);
  glUniform2f(s->u_grid, GRID_WIDTH, GRID_HEIGHT);
  glUniform2f(s->u_centre, (float)centre[0], (float)centre[1]);
  glUniform2f(s->u_span, (float)span[0], (float)span[1]);
  glUniform1i(s->u_turn, turned);
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  glUniform3fv(s->u_paper, 1, paper);
  glUniform3fv(s->u_pigment, 3, pigments);
  glUniform1f(s->u_dark, set->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_pixel, (float)(span[0] / (c->w > c->h ? c->w : c->h)));
  glUniform1f(s->u_level, (float)level);
  glUniform1f(s->u_veins, (float)P_num(p, "veins"));
  glUniform1f(s->u_comb, (float)P_num(p, "comb"));
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->field);
  free(s->sheet);
}

const ArtDesc ART = {
    .id = "045",
    .slug = "three-rivals",
    .title = "Three Rivals",
    .title_ko = "세 맞수",
    .statement =
        "Rock blunts scissors, scissors cut paper, paper wraps rock. Where three kinds hold each "
        "other in check this way — strains of bacteria, the three throat colours of a lizard, "
        "corals on a reef — none of them can win, because whoever gets ahead feeds the one that "
        "removes it. But this only holds if they stay near where they were born. Tobias "
        "Reichenbach, Mauro Mobilia and Erwin Frey showed in 2007 that there is a sharp limit: "
        "below a certain mobility the three coexist in spiral waves that chase one another without "
        "end, and above it the waves outgrow the world they live in and two of the three vanish. "
        "The piece is a sheet of marbled paper that is held below that limit, carried slowly across"
        " it, and mixed again by hand once a single colour is all that is left."
        ,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the shader reads ctx->w/h every frame; the lattice is size-independent */
    .destroy = destroy,
};
