/*
 * 044 Without a Mind — port of gallery/src/artworks/044-without-a-mind (v1.0.0).
 * Jones (2010) Physarum agent model on a 768 x 384 torus, run on the CPU with the
 * same integer hashes and float32 trail as the original; one fragment shader
 * lights the uploaded fields (body, trace, trail, food).
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#define WIDTH 768
#define HEIGHT 384
#define CELLS (WIDTH * HEIGHT)
#define VIEW_AREA (640.0 * 360.0)
#define WARM_STEPS 450
#define PAN_SPEED 1.4
#define LN2 0.6931471805599453

#define HEADINGS 720
#define FOOD_RADIUS 4
#define MAX_SITES 16
#define SCATTER_STEPS 150
#define SCATTER_WANDER 0.01
#define SITE_CANDIDATES 24
#define BODY_KEEP 0.6

static const char *PLATE =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform sampler2D uField;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uWorld;\n"
    "uniform vec2 uCentre;\n"
    "uniform vec2 uSpan;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uTrace;\n"
    "uniform float uFrame;\n"
    "uniform int uView;\n"
    "uniform int uFine;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "\n"
    "vec4 cell(ivec2 t) {\n"
    "  ivec2 n = ivec2(uWorld);\n"
    "  return texelFetch(uField, ((t % n) + n) % n, 0);\n"
    "}\n"
    "\n"
    "// All four fields through a cubic B-spline, and the gradient of the first: sixteen exact reads.\n"
    "vec4 cubic(vec2 p, out vec2 grad) {\n"
    "  vec2 q = p - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 f = q - i;\n"
    "  vec2 f2 = f * f;\n"
    "  vec2 f3 = f2 * f;\n"
    "  vec2 w[4];\n"
    "  vec2 d[4];\n"
    "  w[0] = (1.0 - 3.0 * f + 3.0 * f2 - f3) / 6.0;\n"
    "  w[1] = (4.0 - 6.0 * f2 + 3.0 * f3) / 6.0;\n"
    "  w[2] = (1.0 + 3.0 * f + 3.0 * f2 - 3.0 * f3) / 6.0;\n"
    "  w[3] = f3 / 6.0;\n"
    "  d[0] = -0.5 * (1.0 - f) * (1.0 - f);\n"
    "  d[1] = -2.0 * f + 1.5 * f2;\n"
    "  d[2] = 0.5 + f - 1.5 * f2;\n"
    "  d[3] = 0.5 * f2;\n"
    "  ivec2 base = ivec2(i) - 1;\n"
    "  vec4 sum = vec4(0.0);\n"
    "  grad = vec2(0.0);\n"
    "  for (int b = 0; b < 4; b++) {\n"
    "    for (int a = 0; a < 4; a++) {\n"
    "      vec4 v = cell(base + ivec2(a, b));\n"
    "      sum += w[a].x * w[b].y * v;\n"
    "      grad += vec2(d[a].x * w[b].y, w[a].x * d[b].y) * v.r;\n"
    "    }\n"
    "  }\n"
    "  return sum;\n"
    "}\n"
    "\n"
    "vec4 bilinear(vec2 p, out vec2 grad) {\n"
    "  vec2 q = p - 0.5;\n"
    "  vec2 i = floor(q);\n"
    "  vec2 f = q - i;\n"
    "  ivec2 t = ivec2(i);\n"
    "  vec4 a = cell(t);\n"
    "  vec4 b = cell(t + ivec2(1, 0));\n"
    "  vec4 c = cell(t + ivec2(0, 1));\n"
    "  vec4 d = cell(t + ivec2(1, 1));\n"
    "  grad = vec2(mix(b.r - a.r, d.r - c.r, f.y), mix(c.r - a.r, d.r - b.r, f.x));\n"
    "  return mix(mix(a, b, f.x), mix(c, d, f.x), f.y);\n"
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
    "void main() {\n"
    "  vec2 p = uCentre + (vUv - 0.5) * uSpan;\n"
    "  vec2 grad;\n"
    "  vec4 v = uFine > 0 ? cubic(p, grad) : bilinear(p, grad);\n"
    "  float body = max(v.r, 0.0);\n"
    "  float trace = max(v.g, 0.0);\n"
    "  float trail = max(v.b, 0.0);\n"
    "  float food = clamp(v.a, 0.0, 1.0);\n"
    "\n"
    "  vec3 c = uBackground;\n"
    "  if (uView == 1) {\n"
    "    // What the agents sense, and nothing else.\n"
    "    float t = 1.0 - exp(-trail * 0.09);\n"
    "    if (uDark > 0.5) c += ramp(0.1 + 0.9 * t) * t * 1.15;\n"
    "    else c = mix(c, ramp(0.2 + 0.8 * t), t);\n"
    "  } else {\n"
    "    // The body as a low relief under a raking light.\n"
    "    float k = 5.0;\n"
    "    float height = 1.0 - exp(-k * body);\n"
    "    vec2 slope = k * exp(-k * body) * grad;\n"
    "    vec3 n = normalize(vec3(-slope * 5.5, 1.0));\n"
    "    vec3 light = normalize(vec3(-0.55, 0.62, 0.56));\n"
    "    float lit = max(dot(n, light), 0.0);\n"
    "    float gloss = pow(max(dot(n, normalize(light + vec3(0.0, 0.0, 1.0))), 0.0), 36.0);\n"
    "    float cover = smoothstep(0.015, 0.11, body);\n"
    "    float film = min(1.0, trace * 2.2);\n"
    "    film = film * film * uTrace;\n"
    "    if (uDark > 0.5) {\n"
    "      // Where it has been: a dull film. Where the food is: a pale flake.\n"
    "      c += ramp(0.0) * film * 0.18;\n"
    "      c = mix(c, ramp(0.93) * 0.62, food * 0.9);\n"
    "      vec3 flesh = ramp(0.16 + 0.5 * height + 0.38 * food) * (0.3 + 0.95 * lit) * (1.0 + 0.12 * food) + ramp(1.0) * gloss * 0.5 * height;\n"
    "      c = mix(c, flesh, cover);\n"
    "      float peak = max(max(c.r, c.g), c.b);\n"
    "      c *= (1.0 - exp(-1.5 * peak)) / max(peak, 1e-4) * 1.18;\n"
    "    } else {\n"
    "      c = mix(c, ramp(0.0), film * 0.3);\n"
    "      c = mix(c, ramp(0.55), food * 0.55);\n"
    "      vec3 flesh = ramp(0.3 + 0.7 * height) * (0.82 + 0.36 * lit) + vec3(1.0) * gloss * 0.12 * height;\n"
    "      c = mix(c, flesh, cover);\n"
    "    }\n"
    "  }\n"
    "\n"
    "  vec2 q = vUv - 0.5;\n"
    "  float vignette = smoothstep(0.25, 1.0, dot(q, q) * 2.0);\n"
    "  c *= 1.0 - mix(0.07, 0.3, uDark) * vignette;\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"population", P_NUM, 5},  {"sa", P_NUM, 22.5},      {"ra", P_NUM, 45},
    {"so", P_NUM, 11},         {"pcd", P_NUM, 0},        {"decay", P_NUM, 0.1},
    {"sites", P_NUM, 9},       {"nutrient", P_NUM, 4},   {"cycle", P_NUM, 110},
    {"tempo", P_NUM, 3},       {"reading", P_STR, 0, "mould"},
    {"palette", P_STR, 0, "gilt"}, {"trace", P_NUM, 1},  {"memory", P_NUM, 20},
};

static const RefDef REFS[] = {
    {201044, ""},
    {201044, "population=3 so=18"},
    {201044, "cycle=30"},
    {314159, "so=5 population=7 palette=rose"},
    {201044, "sa=45 palette=ink"},
    {201044, "reading=trail palette=glacier"},
};

/* ───────────────────────────── exact helpers ────────────────────────────── */

static uint32_t mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static uint32_t hash3(uint32_t a, uint32_t b, uint32_t c) {
  return mix32(mix32(mix32(a ^ 0x9e3779b9u) ^ (b * 0x27d4eb2fu)) ^ (c * 0x165667b1u));
}

/* Math.round */
static double jround(double x) { return floor(x + 0.5); }

static double DIR_X[HEADINGS], DIR_Y[HEADINGS];
static int dirs_ready = 0;

static void dir_set(int k, double x, double y) {
  int j = ((k % HEADINGS) + HEADINGS) % HEADINGS;
  DIR_X[j] = x + 0.0;
  DIR_Y[j] = y + 0.0;
}

static void build_dirs(void) {
  if (dirs_ready) return;
  const int octant = HEADINGS / 8;
  for (int i = 0; i <= octant; i++) {
    double s, c;
    if (i == octant) {
      s = c = 0.7071067811865476;
    } else {
      double x = (6.283185307179586 * i) / HEADINGS;
      double x2 = x * x, ts = x, tc = 1;
      s = x;
      c = 1;
      for (int n = 1; n <= 9; n++) {
        tc = (-tc * x2) / ((2 * n - 1) * (2 * n));
        ts = (-ts * x2) / ((2 * n) * (2 * n + 1));
        c += tc;
        s += ts;
      }
    }
    dir_set(i, c, s);
    dir_set(2 * octant - i, s, c);
    dir_set(2 * octant + i, -s, c);
    dir_set(4 * octant - i, -c, s);
    dir_set(4 * octant + i, -c, -s);
    dir_set(6 * octant - i, -s, -c);
    dir_set(6 * octant + i, s, -c);
    dir_set(8 * octant - i, c, -s);
  }
  dirs_ready = 1;
}

static uint32_t gcd_u(uint32_t a, uint32_t b) {
  while (b) {
    uint32_t t = a % b;
    a = b;
    b = t;
  }
  return a;
}

static double torus_d2(double ax, double ay, double bx, double by) {
  double dx = fabs(ax - bx), dy = fabs(ay - by);
  if (dx > WIDTH / 2.0) dx = WIDTH - dx;
  if (dy > HEIGHT / 2.0) dy = HEIGHT - dy;
  return dx * dx + dy * dy;
}

/* ──────────────────────────────── the model ─────────────────────────────── */

typedef struct {
  double sensor_angle, rotation_angle, sensor_offset, deposit, decay, wander, food, sites;
} Opts;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, field_tex, lut;
  GLint u_field, u_lut, u_world, u_centre, u_span, u_bg, u_dark, u_trace, u_frame, u_view, u_fine;
  float background[3];
  int dark;

  /* Physarum */
  uint32_t seed;
  int count;
  double *x, *y;
  int16_t *heading;
  uint8_t *occupied;
  float *trail, *scratch;
  int32_t *food_cells;
  int nfood;
  uint32_t step;
  Opts cur; /* the model's options */
  int sa, ra;

  /* Culture */
  Opts opts; /* the culture's options */
  double sites[MAX_SITES][2], former[MAX_SITES][2];
  int nsites, nformer;
  int cycle, phase;
  float *body, *trace, *cscratch;

  /* Artwork */
  float *field_data, *food_field;
  long cycle_frame;
  int owed;
  int stale;
  double food_fade;
  double pan_start[2], pan_vel[2];
} State;

static void model_configure(State *s, const Opts *o) {
  s->cur = *o;
  s->sa = (int)jround(o->sensor_angle * 2);
  s->ra = (int)jround(o->rotation_angle * 2);
}

static void set_foods(State *s, double (*sites)[2], int n) {
  uint8_t *seen = (uint8_t *)s->cscratch; /* borrowed scratch, CELLS bytes fit easily */
  memset(seen, 0, CELLS);
  const int radius = FOOD_RADIUS, reach = FOOD_RADIUS;
  for (int k = 0; k < n; k++) {
    int cx = (int)floor(sites[k][0]), cy = (int)floor(sites[k][1]);
    for (int dy = -reach; dy <= reach; dy++)
      for (int dx = -reach; dx <= reach; dx++) {
        if (dx * dx + dy * dy > radius * radius) continue;
        int px = (((cx + dx) % WIDTH) + WIDTH) % WIDTH;
        int py = (((cy + dy) % HEIGHT) + HEIGHT) % HEIGHT;
        seen[py * WIDTH + px] = 1;
      }
  }
  s->nfood = 0;
  for (int i = 0; i < CELLS; i++)
    if (seen[i]) s->food_cells[s->nfood++] = i;
}

static void motor(State *s) {
  const int W = WIDTH, H = HEIGHT;
  uint32_t N = (uint32_t)s->count;
  if (N == 0) return;
  double deposit = s->cur.deposit;
  uint32_t wander = (uint32_t)floor(s->cur.wander * 16777216);
  uint32_t key = hash3(s->seed, s->step, 0x6d6f74);
  uint32_t stride = 1 + (mix32(key ^ 0x1b873593u) % (N - 1 > 1 ? N - 1 : 1));
  while (gcd_u(stride, N) != 1) stride = stride + 1 >= N ? 1 : stride + 1;
  uint32_t i = key % N;
  for (uint32_t k = 0; k < N; k++) {
    uint32_t r = mix32(key + i * 0x9e3779b1u);
    int h = s->heading[i];
    if (wander > 0 && (mix32(r ^ 0x2545f491u) >> 8) < wander) {
      h = (int)(r % HEADINGS);
      s->heading[i] = (int16_t)h;
    }
    double ox = s->x[i], oy = s->y[i];
    double nx = ox + DIR_X[h], ny = oy + DIR_Y[h];
    if (nx < 0) nx += W;
    else if (nx >= W) nx -= W;
    if (ny < 0) ny += H;
    else if (ny >= H) ny -= H;
    int cx = (int)floor(nx), cy = (int)floor(ny);
    if (cx >= W) cx = W - 1;
    if (cy >= H) cy = H - 1;
    int from = (int)floor(oy) * W + (int)floor(ox);
    int to = cy * W + cx;
    if (to != from && s->occupied[to]) {
      s->heading[i] = (int16_t)(r % HEADINGS);
    } else {
      s->occupied[from] = 0;
      s->occupied[to] = 1;
      s->x[i] = nx < W ? nx : W - 1e-9;
      s->y[i] = ny < H ? ny : H - 1e-9;
      s->trail[to] = (float)((double)s->trail[to] + deposit);
    }
    i += stride;
    if (i >= N) i -= N;
  }
}

#define WRAPX(v) do { if ((v) < 0) (v) += W; else if ((v) >= W) (v) -= W; } while (0)
#define WRAPY(v) do { if ((v) < 0) (v) += H; else if ((v) >= H) (v) -= H; } while (0)

static void sensory(State *s) {
  const int W = WIDTH, H = HEIGHT, N = s->count, sa = s->sa, ra = s->ra;
  const double so = s->cur.sensor_offset;
  const float *trail = s->trail;
  uint32_t key = hash3(s->seed, s->step, 0x73656e);
  for (int i = 0; i < N; i++) {
    int h = s->heading[i];
    double px = s->x[i], py = s->y[i];
    int hl = h + sa;
    if (hl >= HEADINGS) hl -= HEADINGS;
    int hr = h - sa;
    if (hr < 0) hr += HEADINGS;
    int ax = (int)floor(px + DIR_X[h] * so), ay = (int)floor(py + DIR_Y[h] * so);
    int bx = (int)floor(px + DIR_X[hl] * so), by = (int)floor(py + DIR_Y[hl] * so);
    int cx = (int)floor(px + DIR_X[hr] * so), cy = (int)floor(py + DIR_Y[hr] * so);
    WRAPX(ax); WRAPY(ay); WRAPX(bx); WRAPY(by); WRAPX(cx); WRAPY(cy);
    float f = trail[ay * W + ax], fl = trail[by * W + bx], fr = trail[cy * W + cx];
    int turn = 0;
    if (f > fl && f > fr) turn = 0;
    else if (f < fl && f < fr) turn = (mix32(key + (uint32_t)i * 0x9e3779b1u) & 1) ? ra : -ra;
    else if (fl < fr) turn = -ra;
    else if (fr < fl) turn = ra;
    if (turn != 0) {
      int n = h + turn;
      if (n < 0) n += HEADINGS;
      else if (n >= HEADINGS) n -= HEADINGS;
      s->heading[i] = (int16_t)n;
    }
  }
}

static void feed(State *s) {
  double amount = s->cur.food;
  if (amount <= 0) return;
  for (int k = 0; k < s->nfood; k++) {
    int c = s->food_cells[k];
    s->trail[c] = (float)((double)s->trail[c] + amount);
  }
}

/* 3 x 3 mean on the torus (sums rounded to float32 as a Float32Array would), then x keep. */
static void box_rows(const float *src, float *dst) {
  const int W = WIDTH, H = HEIGHT;
  for (int row = 0; row < H; row++) {
    int o = row * W;
    dst[o] = (float)((double)src[o + W - 1] + src[o] + src[o + 1]);
    for (int c = 1; c < W - 1; c++) dst[o + c] = (float)((double)src[o + c - 1] + src[o + c] + src[o + c + 1]);
    dst[o + W - 1] = (float)((double)src[o + W - 2] + src[o + W - 1] + src[o]);
  }
}

static void diffuse(State *s) {
  const int W = WIDTH, H = HEIGHT;
  box_rows(s->trail, s->scratch);
  double keep = (1 - s->cur.decay) / 9;
  for (int row = 0; row < H; row++) {
    int o = row * W;
    int up = (row == 0 ? H - 1 : row - 1) * W;
    int down = (row == H - 1 ? 0 : row + 1) * W;
    for (int c = 0; c < W; c++)
      s->trail[o + c] = (float)(((double)s->scratch[up + c] + s->scratch[o + c] + s->scratch[down + c]) * keep);
  }
}

static void advance(State *s) {
  motor(s);
  sensory(s);
  feed(s);
  diffuse(s);
  s->step++;
}

/* ─────────────────────────────── the culture ────────────────────────────── */

static int scattering(const State *s) { return s->phase < SCATTER_STEPS; }

static void apply_options(State *s) {
  if (scattering(s)) {
    Opts o = s->opts;
    o.deposit = 0;
    o.food = 0;
    o.wander = SCATTER_WANDER;
    model_configure(s, &o);
  } else {
    model_configure(s, &s->opts);
  }
}

static void place_sites(State *s, int all) {
  const int W = WIDTH, H = HEIGHT;
  int n = (int)jround(s->opts.sites);
  if (n > MAX_SITES) n = MAX_SITES;
  if (n < 1) n = 1;
  double next[MAX_SITES][2];
  int have[MAX_SITES];
  int any_null = 0;
  for (int j = 0; j < n; j++) {
    int stays = !all && j < s->nsites && (hash3(s->seed ^ 0x51ed, (uint32_t)s->cycle, (uint32_t)j) & 1) == 0;
    have[j] = stays;
    if (stays) {
      next[j][0] = s->sites[j][0];
      next[j][1] = s->sites[j][1];
    } else {
      any_null = 1;
    }
  }
  if (!all && !any_null) have[hash3(s->seed ^ 0x51ed, (uint32_t)s->cycle, 99) % (uint32_t)n] = 0;
  for (int j = 0; j < n; j++) {
    if (have[j]) continue;
    double bx = 0, by = 0, best_score = -1;
    for (int k = 0; k < SITE_CANDIDATES; k++) {
      uint32_t r = hash3(s->seed ^ 0xf00d, (uint32_t)(s->cycle * 64 + j), (uint32_t)k);
      double cx = (r % W) + 0.5;
      double cy = (mix32(r ^ 0x68bc21ebu) % H) + 0.5;
      double near = INFINITY;
      for (int m = 0; m < n; m++)
        if (have[m]) {
          double d = torus_d2(cx, cy, next[m][0], next[m][1]);
          if (d < near) near = d;
        }
      for (int m = 0; m < s->nsites; m++) {
        double d = 4 * torus_d2(cx, cy, s->sites[m][0], s->sites[m][1]);
        if (d < near) near = d;
      }
      if (near > best_score) {
        best_score = near;
        bx = cx;
        by = cy;
      }
    }
    next[j][0] = bx;
    next[j][1] = by;
    have[j] = 1;
  }
  memcpy(s->former, s->sites, sizeof s->sites);
  s->nformer = s->nsites;
  memcpy(s->sites, next, sizeof(double) * 2 * n);
  s->nsites = n;
}

static void begin_cycle(State *s) {
  s->cycle++;
  s->phase = 0;
  place_sites(s, 0);
  memset(s->trail, 0, sizeof(float) * CELLS);
  s->nfood = 0;
  apply_options(s);
}

static void culture_step(State *s, double weight) {
  if (s->phase == SCATTER_STEPS) {
    set_foods(s, s->sites, s->nsites);
    model_configure(s, &s->opts);
  }
  advance(s);
  s->phase++;
  double gain = (weight * (1 - BODY_KEEP)) / BODY_KEEP;
  for (int i = 0; i < s->count; i++) {
    int k = (int)floor(s->y[i]) * WIDTH + (int)floor(s->x[i]);
    s->body[k] = (float)((double)s->body[k] + gain);
  }
}

static void develop(State *s, double hold) {
  const int W = WIDTH, H = HEIGHT;
  box_rows(s->body, s->cscratch);
  const float *sc = s->cscratch;
  double keep = BODY_KEEP / 9;
  for (int row = 0; row < H; row++) {
    int o = row * W;
    int up = (row == 0 ? H - 1 : row - 1) * W;
    int down = (row == H - 1 ? 0 : row + 1) * W;
    for (int c = 0; c < W; c++) {
      double b = ((double)sc[up + c] + sc[o + c] + sc[down + c]) * keep;
      s->body[o + c] = (float)b;
      double t = (double)s->trace[o + c] * hold;
      s->trace[o + c] = (float)(b > t ? b : t);
    }
  }
}

/* ─────────────────────────────── the artwork ────────────────────────────── */

static void read_options(State *s) {
  const Params *p = &s->ctx->params;
  s->opts.sensor_angle = P_num(p, "sa");
  s->opts.rotation_angle = P_num(p, "ra");
  s->opts.sensor_offset = P_num(p, "so");
  s->opts.deposit = 5;
  s->opts.decay = P_num(p, "decay");
  s->opts.wander = P_num(p, "pcd");
  s->opts.food = 5 * P_num(p, "nutrient");
  s->opts.sites = P_num(p, "sites");
}

static double hold_of(const State *s) { return 1 - LN2 / (P_num(&s->ctx->params, "memory") * 60); }

static int paceAt(long frame, double tempo) {
  const long slow = 600, full = 2400;
  if (frame <= slow) return 1024;
  int top = (int)jround(tempo * 1024);
  if (frame >= full) return top;
  double t = (double)(frame - slow) / (full - slow);
  return 1024 + (int)jround((top - 1024) * t * t * (3 - 2 * t));
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  build_dirs();

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, PLATE);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_field, "uField"); U(u_lut, "uLut"); U(u_world, "uWorld"); U(u_centre, "uCentre");
  U(u_span, "uSpan"); U(u_bg, "uBackground"); U(u_dark, "uDark"); U(u_trace, "uTrace");
  U(u_frame, "uFrame"); U(u_view, "uView"); U(u_fine, "uFine");
#undef U
  s->field_tex = ss_texture(WIDTH, HEIGHT, GL_RGBA32F, GL_RGBA, GL_FLOAT, GL_NEAREST, GL_REPEAT, NULL);
  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  /* Culture / Physarum construction */
  s->seed = ctx->seed;
  read_options(s);
  int agents = (int)jround((WIDTH * HEIGHT * P_num(p, "population")) / 100);
  if (agents > CELLS) agents = CELLS;
  if (agents < 0) agents = 0;
  s->count = agents;
  s->x = calloc(agents ? agents : 1, sizeof(double));
  s->y = calloc(agents ? agents : 1, sizeof(double));
  s->heading = calloc(agents ? agents : 1, sizeof(int16_t));
  s->occupied = calloc(CELLS, 1);
  s->trail = calloc(CELLS, sizeof(float));
  s->scratch = calloc(CELLS, sizeof(float));
  s->food_cells = calloc(CELLS, sizeof(int32_t));
  s->body = calloc(CELLS, sizeof(float));
  s->trace = calloc(CELLS, sizeof(float));
  s->cscratch = calloc(CELLS, sizeof(float));
  s->field_data = calloc((size_t)CELLS * 4, sizeof(float));
  s->food_field = calloc(CELLS, sizeof(float));
  model_configure(s, &s->opts);
  s->nfood = 0;
  s->step = 0;

  uint32_t draw = 0;
  for (int placed = 0; placed < s->count;) {
    uint32_t r = hash3(s->seed, 0x51a9e, draw++);
    uint32_t cell = r % CELLS;
    if (s->occupied[cell]) continue;
    uint32_t q = mix32(r ^ 0x7f4a7c15u);
    s->occupied[cell] = 1;
    s->x[placed] = (cell % WIDTH) + ((q & 1023) + 0.5) / 1024;
    s->y[placed] = floor((double)cell / WIDTH) + (((q >> 10) & 1023) + 0.5) / 1024;
    s->heading[placed] = (int16_t)((q >> 20) % HEADINGS);
    placed++;
  }

  s->cycle = 0;
  s->phase = SCATTER_STEPS;
  s->nsites = s->nformer = 0;
  place_sites(s, 1);
  set_foods(s, s->sites, s->nsites);

  /* reset(): warm up */
  double hold = hold_of(s);
  for (int i = 0; i < WARM_STEPS; i++) {
    culture_step(s, 0.25);
    if ((i & 3) == 3) develop(s, hold);
  }
  s->cycle_frame = SCATTER_STEPS + WARM_STEPS;
  s->owed = 0;
  s->food_fade = -1;
  s->stale = 1;
  uint32_t h = (s->seed ^ 0x9e3779b9u) * 0x85ebca6bu;
  s->pan_start[0] = (h % WIDTH) + 0.5;
  s->pan_start[1] = ((h >> 12) % HEIGHT) + 0.5;
  double angle = ((18 + ((h >> 22) % 25)) * M_PI) / 180;
  s->pan_vel[0] = PAN_SPEED * cos(angle) * ((h & 1) ? 1 : -1);
  s->pan_vel[1] = PAN_SPEED * sin(angle) * ((h & 2) ? 1 : -1);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  const Params *p = &s->ctx->params;
  (void)f;
  if (s->cycle_frame >= (long)jround(P_num(p, "cycle") * 60)) {
    begin_cycle(s);
    s->cycle_frame = 0;
    s->owed = 0;
  }
  s->owed += paceAt(s->cycle_frame, P_num(p, "tempo"));
  int steps = s->owed >> 10;
  s->owed -= steps << 10;
  for (int i = 0; i < steps; i++) culture_step(s, 1.0 / steps);
  develop(s, hold_of(s));
  s->cycle_frame++;
  s->stale = 1;
}

static void stamp(float *field, double (*sites)[2], int n, double amount) {
  if (amount <= 0) return;
  const int reach = FOOD_RADIUS + 2;
  for (int k = 0; k < n; k++) {
    double fx = sites[k][0], fy = sites[k][1];
    int cx = (int)floor(fx), cy = (int)floor(fy);
    for (int dy = -reach; dy <= reach; dy++)
      for (int dx = -reach; dx <= reach; dx++) {
        double ddx = cx + dx + 0.5 - fx, ddy = cy + dy + 0.5 - fy;
        double d = sqrt(ddx * ddx + ddy * ddy);
        double a = fmin(1, fmax(0, (FOOD_RADIUS + 0.8 - d) / 1.6)) * amount;
        if (a <= 0) continue;
        int px = (((cx + dx) % WIDTH) + WIDTH) % WIDTH;
        int py = (((cy + dy) % HEIGHT) + HEIGHT) % HEIGHT;
        int i = py * WIDTH + px;
        if (a > field[i]) field[i] = (float)a;
      }
  }
}

static void stamp_food(State *s) {
  double fade = s->cycle == 0 ? 1 : fmin(1, (double)s->phase / SCATTER_STEPS);
  if (fade == s->food_fade) return;
  s->food_fade = fade;
  memset(s->food_field, 0, sizeof(float) * CELLS);
  stamp(s->food_field, s->former, s->nformer, 1 - fade);
  stamp(s->food_field, s->sites, s->nsites, fade);
}

static void upload(State *s) {
  stamp_food(s);
  float *d = s->field_data;
  for (int i = 0, o = 0; i < CELLS; i++, o += 4) {
    d[o] = s->body[i];
    d[o + 1] = s->trace[i];
    d[o + 2] = s->trail[i];
    d[o + 3] = s->food_field[i];
  }
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glBindTexture(GL_TEXTURE_2D, s->field_tex);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, WIDTH, HEIGHT, GL_RGBA, GL_FLOAT, d);
  glBindTexture(GL_TEXTURE_2D, 0);
  s->stale = 0;
}

static double wrapp(double v, double period) { return v - floor(v / period) * period; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (s->stale) upload(s);
  double secs = f->time + f->alpha * f->dt;
  double cx = wrapp(s->pan_start[0] + s->pan_vel[0] * secs, WIDTH);
  double cy = wrapp(s->pan_start[1] + s->pan_vel[1] * secs, HEIGHT);
  double aspect = (double)c->w / c->h;
  double rows = sqrt(VIEW_AREA / aspect);
  rows = fmin(rows, fmin(HEIGHT, WIDTH / aspect));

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
  glUniform2f(s->u_world, WIDTH, HEIGHT);
  glUniform2f(s->u_centre, (float)cx, (float)cy);
  glUniform2f(s->u_span, (float)(rows * aspect), (float)rows);
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_trace, (float)P_num(p, "trace"));
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform1i(s->u_view, P_is(p, "reading", "trail") ? 1 : 0);
  glUniform1i(s->u_fine, c->quality == Q_LOW ? 0 : 1);
  ss_fullscreen();
  glBindTexture(GL_TEXTURE_2D, 0);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

/* The plate is fixed in cells; span and quality are read every frame. */
static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->field_tex);
  glDeleteTextures(1, &s->lut);
  free(s->x); free(s->y); free(s->heading); free(s->occupied);
  free(s->trail); free(s->scratch); free(s->food_cells);
  free(s->body); free(s->trace); free(s->cscratch);
  free(s->field_data); free(s->food_field);
}

const ArtDesc ART = {
    .id = "044",
    .slug = "without-a-mind",
    .title = "Without a Mind",
    .title_ko = "마음 없이",
    .statement =
        "Physarum polycephalum is a single cell, sometimes the size of a hand, with no nerve in it. Put "
        "on a plate with oat flakes it spreads over everything, and then withdraws from almost "
        "everything, until what remains is a set of tubes joining the flakes. Toshiyuki Nakagaki showed "
        "in 2000 that the tubes find the short way through a maze; in 2010 Atsushi Tero and colleagues "
        "laid the flakes out as the cities around Tokyo and got a network close to the railways in cost,"
        " efficiency and tolerance of faults. In the same year Jeff Jones showed how little is needed "
        "for this: points that sense at three places ahead, turn, and mark where they step. This piece "
        "runs his model and adds nothing to the rule. What it adds is a body. The points are lit as one "
        "wet, yellow thing lying on a dark plate, and the plate keeps a film where the thing has been, "
        "so the mesh it gave up is still faintly there under the strands it kept. Nothing in the picture"
        " has decided anything.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
