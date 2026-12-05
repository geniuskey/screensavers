/*
 * 047 Common Descent — port of gallery/src/artworks/047-common-descent (v1.0.0).
 * Model: birth–death process with crowding on a circle of trait (phylogeny.ts), on the CPU in
 * doubles driven by mulberry32. Drawing: branches as instanced capsules blended by MAX into a
 * density target, then composed through a palette LUT with the paper treatment.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── the model's clock ──────────────────────────── */
#define TICK 0.25
#define MEMORY 24.0
#define MAX_LINEAGES 1500
#define BURN_MIN 150.0
#define BURN_MAX 400.0
#define FOLLOW 0.28

/* ──────────────────────────────── the drawing ─────────────────────────────── */
#define R_INNER 0.14
#define R_POWER 1.45
#define RIM 0.445
#define STRETCH 2.3
#define LOBE_3 0.03
#define LOBE_5 0.016
#define TURN 0.004
#define TAPER 0.4
#define EASE 0.7
#define TWIG 2.3
#define DEAD_DENSITY 0.5
#define GROUND 0.4

#define FLOATS 7
#define MAX_SEGMENTS 160000

#define FOLLOW_STEP 0.125
#define TAU_D 6.283185307179586

enum { ALIVE = 0, SPLIT = 1, ENDED = 2, CULLED = 3 };

static const char *CAPSULE_VERTEX =
    "#version 300 es\n"
    "layout(location = 0) in vec4 aEnds;      // a.xy, b.xy in pixels from the top left\n"
    "layout(location = 1) in vec3 aLook;      // radius (px), density at a, density at b\n"
    "uniform vec2 uSize;                       // drawing buffer, pixels\n"
    "out vec2 vP;\n"
    "out vec4 vEnds;\n"
    "out vec3 vLook;\n"
    "void main() {\n"
    "  vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1)) * 2.0 - 1.0;\n"
    "  vec2 a = aEnds.xy, b = aEnds.zw;\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 t = len > 1e-6 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 n = vec2(-t.y, t.x);\n"
    "  float pad = aLook.x + 1.5;\n"
    "  vec2 p = mix(a, b, corner.x * 0.5 + 0.5) + t * corner.x * pad + n * corner.y * pad;\n"
    "  vP = p;\n"
    "  vEnds = aEnds;\n"
    "  vLook = aLook;\n"
    "  vec2 c = p / uSize * 2.0 - 1.0;\n"
    "  gl_Position = vec4(c.x, -c.y, 0.0, 1.0);\n"
    "}";

static const char *CAPSULE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vP;\n"
    "in vec4 vEnds;\n"
    "in vec3 vLook;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 a = vEnds.xy, b = vEnds.zw;\n"
    "  vec2 ab = b - a;\n"
    "  float h = clamp(dot(vP - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);\n"
    "  float d = length(vP - a - ab * h);\n"
    "  float cov = clamp(vLook.x + 0.5 - d, 0.0, 1.0);\n"
    "  o = vec4(cov * mix(vLook.y, vLook.z, h), 0.0, 0.0, 0.0);\n"
    "}";

static const char *COMPOSE =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uInk;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uResolution;\n"
    "uniform float uDark;\n"
    "uniform float uScale;      // device pixels per CSS pixel\n"
    "uniform float uSeed;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float cell(ivec2 c) {\n"
    "  return float(pcg(uint(c.x + 4096) + pcg(uint(c.y + 4096) + pcg(uint(uSeed))))) / 4294967295.0;\n"
    "}\n"
    "// Value noise on a coarse grid, smoothly joined.\n"
    "float wash(vec2 p) {\n"
    "  vec2 i = floor(p), f = fract(p);\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  ivec2 c = ivec2(i);\n"
    "  return mix(mix(cell(c), cell(c + ivec2(1, 0)), f.x), mix(cell(c + ivec2(0, 1)), cell(c + ivec2(1, 1)), f.x), f.y);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  float d = texture(uInk, vUv).r;\n"
    "  vec3 col = texture(uLut, vec2(clamp(d, 0.0, 1.0) * (255.0 / 256.0) + 0.5 / 256.0, 0.5)).rgb;\n"
    "\n"
    "  vec2 p = (gl_FragCoord.xy - 0.5 * uResolution) / length(uResolution);   // 0 at the centre, 0.5 at a corner\n"
    "  vec2 u = gl_FragCoord.xy / max(uResolution.x, uResolution.y);\n"
    "  float w = wash(u * 9.0) * 0.65 + wash(u * 23.0 + 7.3) * 0.35;\n"
    "  float r = length(p) * 2.0;\n"
    "  // Tooth of the paper: one hash per CSS pixel, so that it does not vanish on dense screens.\n"
    "  uvec2 q = uvec2(gl_FragCoord.xy / max(uScale, 1.0));\n"
    "  float g = float(pcg(q.x + pcg(q.y + 77u))) / 4294967295.0 - 0.5;\n"
    "  if (uDark > 0.5) {\n"
    "    col += (w - 0.4) * 0.07;                                      // where the coating pooled\n"
    "    col = mix(col, vec3(0.008, 0.03, 0.094), 0.42 * smoothstep(0.55, 1.0, r));\n"
    "    col += 0.025 * (1.0 - smoothstep(0.0, 0.8, r));\n"
    "    col += g * 0.03;\n"
    "  } else {\n"
    "    col *= 1.0 - (w - 0.4) * 0.07;\n"
    "    col = mix(col, vec3(0.27, 0.2, 0.08), 0.16 * smoothstep(0.55, 1.0, r));\n"
    "    col += g * 0.03;\n"
    "  }\n"
    "  uvec2 e = uvec2(gl_FragCoord.xy);\n"
    "  float n = float(pcg(e.x + pcg(e.y + 1013u))) / 4294967295.0;\n"
    "  o = vec4(col + (n - 0.5) / 255.0, 1.0);\n"
    "}";

static const ParamDef PARAMS[] = {
    {"lambda", P_NUM, 1},       {"turnover", P_NUM, 0.6},   {"lineages", P_NUM, 170},
    {"reach", P_NUM, 30},       {"sigma", P_NUM, 0.1},      {"interval", P_NUM, 40},
    {"severity", P_NUM, 0.5},   {"selectivity", P_NUM, 0.7}, {"speed", P_NUM, 0.2},
    {"depth", P_NUM, 14},       {"weight", P_NUM, 1},       {"dead", P_NUM, 0.7},
    {"palette", P_STR, 0, "cyanotype"},
};

/* The gallery's references also carry a frame (1500, 3300, 3900, 1500, 1500, 3200). */
static const RefDef REFS[] = {
    {185918, ""},
    {185918, ""},
    {185918, "turnover=0 selectivity=1"},
    {185918, "reach=180 sigma=0.14"},
    {185918, "palette=ink lineages=120 severity=0 weight=1.3"},
    {185918, "selectivity=0 severity=0.85 palette=rose"},
};

/* ─────────────────────────────── the model ─────────────────────────────── */

typedef struct Branch {
  struct Branch *parent, *kidA, *kidB;
  double t0, t1;
  int end;
  double *ts, *ys; /* sample times and smoothed trait */
  int n, cap;
  double x;        /* latest sampled trait (unwrapped) */
  double vy;
  int live;
  double deadAt;
  double xc;
  int crowd;
  int tree;
  int slot;
  double shownWidth, shownLife;
} Branch;

typedef struct { double a; Branch *b; } Angle;

typedef struct {
  double lambda, mu, capacity, reach, sigma, tick, massMean, massSeverity, massSelectivity;
  double memory, follow, kappa;
  int reseed, maxLineages;

  Branch **branches; int nb, capb;
  Branch **living; int nl, capl;
  double time;
  int trees;

  uint32_t rs;
  double spare; int hasSpare;
  double tickIndex;
  double nextEvent, nextMass, totalRate;
  Angle *order; int capo;
} Tree;

static double arc_distance(double a, double b) {
  double d = fmod(a - b, TAU_D);
  if (d < 0) d += TAU_D;
  return d > M_PI ? TAU_D - d : d;
}

static double rnd(Tree *t) {
  t->rs += 0x6d2b79f5u;
  uint32_t x = t->rs;
  x = (x ^ (x >> 15)) * (x | 1u);
  x ^= x + (x ^ (x >> 7)) * (x | 61u);
  return (double)(x ^ (x >> 14)) / 4294967296.0;
}

static double exponential(Tree *t, double rate) {
  return rate > 0 ? -log(1 - rnd(t)) / rate : INFINITY;
}

static double gaussian(Tree *t) {
  if (t->hasSpare) {
    t->hasSpare = 0;
    return t->spare;
  }
  double r = sqrt(-2 * log(1 - rnd(t)));
  double a = TAU_D * rnd(t);
  t->spare = r * sin(a);
  t->hasSpare = 1;
  return r * cos(a);
}

static void push_sample(Branch *b, double t, double y) {
  if (b->n == b->cap) {
    b->cap = b->cap ? b->cap * 2 : 8;
    b->ts = realloc(b->ts, sizeof(double) * b->cap);
    b->ys = realloc(b->ys, sizeof(double) * b->cap);
  }
  b->ts[b->n] = t;
  b->ys[b->n] = y;
  b->n++;
}

static Branch *branch_new(Branch *parent, double t0, double x0, int tree, double y0, double vy) {
  Branch *b = calloc(1, sizeof *b);
  b->parent = parent;
  b->t0 = t0;
  b->t1 = INFINITY;
  b->end = ALIVE;
  push_sample(b, t0, y0);
  b->x = x0;
  b->vy = vy;
  b->live = 1;
  b->deadAt = INFINITY;
  b->xc = x0;
  b->crowd = 1;
  b->tree = tree;
  b->slot = -1;
  b->shownWidth = 1;
  b->shownLife = 1;
  return b;
}

static void branch_free(Branch *b) {
  free(b->ts);
  free(b->ys);
  free(b);
}

static void list_push(Branch ***list, int *n, int *cap, Branch *b) {
  if (*n == *cap) {
    *cap = *cap ? *cap * 2 : 256;
    *list = realloc(*list, sizeof(Branch *) * *cap);
  }
  (*list)[(*n)++] = b;
}

static double rate_of(const Tree *t, const Branch *b) {
  if (t->nl >= t->maxLineages) return 0;
  if (isinf(t->capacity)) return t->lambda;
  double f = 1 - b->crowd / t->kappa;
  return f > 0 ? t->lambda * f : 0;
}

static void enter(Tree *t, Branch *b) {
  int n = 1;
  if (t->reach >= M_PI) {
    n += t->nl;
    for (int i = 0; i < t->nl; i++) t->living[i]->crowd++;
  } else {
    for (int i = 0; i < t->nl; i++) {
      Branch *o = t->living[i];
      if (arc_distance(o->xc, b->xc) <= t->reach) {
        o->crowd++;
        n++;
      }
    }
  }
  b->crowd = n;
  b->slot = t->nl;
  list_push(&t->living, &t->nl, &t->capl, b);
}

static void leave(Tree *t, Branch *b) {
  Branch *last = t->living[--t->nl];
  if (last != b) {
    t->living[b->slot] = last;
    last->slot = b->slot;
  }
  b->slot = -1;
  if (t->reach >= M_PI) {
    for (int i = 0; i < t->nl; i++) t->living[i]->crowd--;
  } else {
    for (int i = 0; i < t->nl; i++) {
      Branch *o = t->living[i];
      if (arc_distance(o->xc, b->xc) <= t->reach) o->crowd--;
    }
  }
}

static void plant(Tree *t, double time, double x) {
  Branch *root = branch_new(NULL, time, x, t->trees++, x, 0);
  list_push(&t->branches, &t->nb, &t->capb, root);
  enter(t, root);
}

static void sample(Tree *t, Branch *b, double time) {
  double dt = time - b->ts[b->n - 1];
  if (dt <= 0) return;
  double x0 = b->x;
  double x1 = x0 + (t->sigma > 0 ? t->sigma * sqrt(dt) * gaussian(t) : 0);
  if (t->follow > 0) {
    double y = b->ys[b->n - 1], v = b->vy, omega = t->follow;
    int n = (int)ceil((dt * omega) / FOLLOW_STEP);
    if (n < 1) n = 1;
    double d = dt / n;
    for (int i = 1; i <= n; i++) {
      double x = x0 + ((x1 - x0) * i) / n;
      v += (omega * omega * (x - y) - 2 * omega * v) * d;
      y += v * d;
    }
    push_sample(b, time, y);
    b->vy = v;
  } else {
    push_sample(b, time, x1);
  }
  b->x = x1;
}

static void schedule(Tree *t, double time) {
  double total = 0;
  for (int i = 0; i < t->nl; i++) total += rate_of(t, t->living[i]) + t->mu;
  t->totalRate = total;
  t->nextEvent = time + exponential(t, total);
}

static double wrap_angle(double x) {
  double a = fmod(x, TAU_D);
  return a < 0 ? a + TAU_D : a;
}

static int cmp_angle(const void *pa, const void *pb) {
  double a = ((const Angle *)pa)->a, b = ((const Angle *)pb)->a;
  return a < b ? -1 : a > b ? 1 : 0;
}

static void recount(Tree *t) {
  int n = t->nl;
  if (t->reach >= M_PI) {
    for (int i = 0; i < n; i++) t->living[i]->crowd = n;
    return;
  }
  if (n > t->capo) {
    t->capo = n * 2;
    t->order = realloc(t->order, sizeof(Angle) * t->capo);
  }
  Angle *o = t->order;
  for (int i = 0; i < n; i++) {
    o[i].b = t->living[i];
    o[i].a = wrap_angle(t->living[i]->xc);
  }
  qsort(o, n, sizeof(Angle), cmp_angle);
  for (int i = 0; i < n; i++) {
    int c = 1;
    for (int k = 1; k < n; k++) {
      if (arc_distance(o[i].a, o[(i + k) % n].a) > t->reach) break;
      c++;
    }
    if (c < n) {
      for (int k = 1; k < n; k++) {
        if (arc_distance(o[i].a, o[(i - k + n) % n].a) > t->reach) break;
        c++;
      }
    }
    o[i].b->crowd = c < n ? c : n;
  }
}

static void forget(Tree *t, double before) {
  int w = 0;
  for (int i = 0; i < t->nb; i++) {
    Branch *b = t->branches[i];
    if (b->t1 < before) {
      if (b->kidA) b->kidA->parent = NULL;
      if (b->kidB) b->kidB->parent = NULL;
      branch_free(b);
    } else {
      t->branches[w++] = b;
    }
  }
  t->nb = w;
}

static void do_tick(Tree *t, double time) {
  t->tickIndex++;
  for (int i = 0; i < t->nl; i++) {
    Branch *b = t->living[i];
    sample(t, b, time);
    b->xc = b->x;
  }
  recount(t);
  if (!isinf(t->memory)) forget(t, time - t->memory);
  t->time = time;
  schedule(t, time);
}

static void finish(Tree *t, Branch *b, double time, int how) {
  b->t1 = time;
  b->end = how;
  leave(t, b);
}

static void bury(Branch *b, double time) {
  for (Branch *p = b; p; p = p->parent) {
    p->live--;
    if (p->live == 0) p->deadAt = time;
  }
}

static void event(Tree *t, double time) {
  double u = rnd(t) * t->totalRate;
  Branch *chosen = t->living[t->nl - 1];
  int split = 0;
  for (int i = 0; i < t->nl; i++) {
    Branch *b = t->living[i];
    double l = rate_of(t, b);
    if (u < l) {
      chosen = b;
      split = 1;
      break;
    }
    u -= l;
    if (u < t->mu) {
      chosen = b;
      break;
    }
    u -= t->mu;
  }
  sample(t, chosen, time);
  if (split) {
    finish(t, chosen, time, SPLIT);
    double y = chosen->ys[chosen->n - 1];
    Branch *a = branch_new(chosen, time, chosen->x, chosen->tree, y, chosen->vy);
    Branch *b = branch_new(chosen, time, chosen->x, chosen->tree, y, chosen->vy);
    chosen->kidA = a;
    chosen->kidB = b;
    list_push(&t->branches, &t->nb, &t->capb, a);
    list_push(&t->branches, &t->nb, &t->capb, b);
    enter(t, a);
    enter(t, b);
    for (Branch *p = chosen; p; p = p->parent) p->live++;
  } else {
    finish(t, chosen, time, ENDED);
    bury(chosen, time);
    if (t->nl == 0 && t->reseed) plant(t, time, rnd(t) * TAU_D);
  }
  t->time = time;
  schedule(t, time);
}

static void mass(Tree *t, double time) {
  double s = t->massSeverity, c = t->massSelectivity;
  double centre = rnd(t) * TAU_D;
  double half = M_PI * s;
  int nv = 0;
  Branch **victims = malloc(sizeof(Branch *) * (t->nl + 1));
  for (int i = 0; i < t->nl; i++) sample(t, t->living[i], time);
  for (int i = 0; i < t->nl; i++) {
    Branch *b = t->living[i];
    double inArc = arc_distance(b->x, centre) <= half ? 1 : 0;
    if (rnd(t) < (1 - c) * s + c * inArc) victims[nv++] = b;
  }
  if (nv == t->nl && nv > 0) {
    int k = (int)floor(rnd(t) * nv);
    memmove(victims + k, victims + k + 1, sizeof(Branch *) * (nv - k - 1));
    nv--;
  }
  for (int i = 0; i < nv; i++) {
    finish(t, victims[i], time, CULLED);
    bury(victims[i], time);
  }
  free(victims);
  t->nextMass = time + exponential(t, 1 / t->massMean);
  t->time = time;
  schedule(t, time);
}

static void advance_to(Tree *t, double target) {
  for (;;) {
    double tTick = t->tickIndex * t->tick;
    double next = fmin(tTick, fmin(t->nextEvent, t->nextMass));
    if (next > target) break;
    if (next == t->nextMass) mass(t, next);
    else if (next == t->nextEvent) event(t, next);
    else do_tick(t, tTick);
  }
  if (target > t->time) t->time = target;
}

static void tree_free(Tree *t) {
  for (int i = 0; i < t->nb; i++) branch_free(t->branches[i]);
  free(t->branches);
  free(t->living);
  free(t->order);
  memset(t, 0, sizeof *t);
}

/* ─────────────────────────────── the artwork ───────────────────────────── */

typedef struct {
  const ArtCtx *ctx;
  Tree tree;
  double now, phase3, phase5;
  int dark;

  GLuint capProg, comProg, capVao, capBuf, lut, ink, inkFbo;
  int inkW, inkH;
  GLint uSize, uInk, uLut, uRes, uDark, uScale, uSeed;

  float *out;
  int count;
  float *sx, *sy, *sr, *sd;
  int scap;
} State;

static double smooth(double x) { return x <= 0 ? 0 : x >= 1 ? 1 : x * x * (3 - 2 * x); }

static double life_of(const State *s, const Branch *b) {
  return b->live > 0 || b->deadAt > s->now ? 1 : 0;
}
static double width_of(const Branch *b) { return b->live > 1 ? pow(b->live, TAPER) : 1; }

static void make_ink(State *s) {
  int w = s->ctx->w, h = s->ctx->h;
  if (s->ink && w == s->inkW && h == s->inkH) return;
  if (s->inkFbo) glDeleteFramebuffers(1, &s->inkFbo);
  if (s->ink) glDeleteTextures(1, &s->ink);
  s->inkW = w;
  s->inkH = h;
  s->ink = ss_texture(w > 1 ? w : 1, h > 1 ? h : 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST,
                      GL_CLAMP_TO_EDGE, NULL);
  s->inkFbo = ss_fbo(s->ink);
}

static void make_colours(State *s) {
  const Palette *p = ss_palette(P_str(&s->ctx->params, "palette"));
  float bg[3], s0[3], ground[3], tone[3];
  ss_hex(p->background, bg);
  ss_hex(p->stops[0], s0);
  for (int c = 0; c < 3; c++) ground[c] = p->dark ? bg[c] + (s0[c] - bg[c]) * (float)GROUND : bg[c];
  uint8_t data[256 * 4];
  for (int i = 0; i < 256; i++) {
    double t = i / 255.0;
    ss_sample_ramp(p->stops, p->nstops, p->dark ? 0.5 + 0.5 * t : 0.25 + 0.75 * t, tone);
    double a = pow(t, 0.85);
    for (int c = 0; c < 3; c++) {
      double v = floor((ground[c] + (tone[c] - ground[c]) * a) * 255 + 0.5);
      data[i * 4 + c] = (uint8_t)(v < 0 ? 0 : v > 255 ? 255 : v);
    }
    data[i * 4 + 3] = 255;
  }
  s->dark = p->dark;
  if (!s->lut)
    s->lut = ss_texture(256, 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, data);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  /* reset() */
  double lambda = P_num(p, "lambda"), turnover = P_num(p, "turnover"), sigma = P_num(p, "sigma");
  double burn = fmin(BURN_MAX, fmax(BURN_MIN, 24 / sigma + 60)) / lambda;
  Tree *t = &s->tree;
  t->lambda = lambda;
  t->mu = lambda * turnover;
  t->capacity = P_num(p, "lineages") / (1 - turnover);
  t->reach = (P_num(p, "reach") * M_PI) / 180;
  t->sigma = sigma;
  t->tick = TICK;
  t->massMean = P_num(p, "interval");
  t->massSeverity = P_num(p, "severity");
  t->massSelectivity = P_num(p, "selectivity");
  t->memory = MEMORY;
  t->reseed = 1;
  t->maxLineages = MAX_LINEAGES;
  t->follow = 1 / FOLLOW;
  t->kappa = (t->capacity * fmin(t->reach, M_PI)) / M_PI;
  t->rs = ctx->seed;
  t->nextEvent = INFINITY;
  t->nextMass = INFINITY;
  double start = -burn;
  t->time = start;
  t->tickIndex = floor(start / t->tick) + 1;
  double x0 = rnd(t) * TAU_D;
  plant(t, start, x0);
  if (t->massMean > 0 && !isinf(t->massMean) && t->massSeverity > 0)
    t->nextMass = fmax(start, 0) + exponential(t, 1 / t->massMean);
  schedule(t, start);

  s->now = 0;
  advance_to(t, TICK);
  for (int i = 0; i < t->nb; i++) {
    t->branches[i]->shownLife = life_of(s, t->branches[i]);
    t->branches[i]->shownWidth = width_of(t->branches[i]);
  }
  s->phase3 = (ss_hash32(ctx->seed ^ 0x51edu) / 4294967296.0) * TAU_D;
  s->phase5 = (ss_hash32(ctx->seed ^ 0x9b17u) / 4294967296.0) * TAU_D;

  /* setup() */
  s->capProg = ss_program(CAPSULE_VERTEX, CAPSULE_FRAGMENT);
  s->comProg = ss_program(SS_FULLSCREEN_VERTEX, COMPOSE);
  s->uSize = glGetUniformLocation(s->capProg, "uSize");
  s->uInk = glGetUniformLocation(s->comProg, "uInk");
  s->uLut = glGetUniformLocation(s->comProg, "uLut");
  s->uRes = glGetUniformLocation(s->comProg, "uResolution");
  s->uDark = glGetUniformLocation(s->comProg, "uDark");
  s->uScale = glGetUniformLocation(s->comProg, "uScale");
  s->uSeed = glGetUniformLocation(s->comProg, "uSeed");

  glGenVertexArrays(1, &s->capVao);
  glGenBuffers(1, &s->capBuf);
  glBindVertexArray(s->capVao);
  glBindBuffer(GL_ARRAY_BUFFER, s->capBuf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, FLOATS * 4, (const void *)0);
  glVertexAttribDivisor(0, 1);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, FLOATS * 4, (const void *)16);
  glVertexAttribDivisor(1, 1);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  s->out = malloc(sizeof(float) * MAX_SEGMENTS * FLOATS);
  s->scap = 256;
  s->sx = malloc(sizeof(float) * s->scap);
  s->sy = malloc(sizeof(float) * s->scap);
  s->sr = malloc(sizeof(float) * s->scap);
  s->sd = malloc(sizeof(float) * s->scap);

  make_colours(s);
  make_ink(s);
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  double step = f->dt * P_num(&s->ctx->params, "speed");
  s->now += step;
  advance_to(&s->tree, s->now + TICK);
  double k = 1 - exp(-step / EASE);
  for (int i = 0; i < s->tree.nb; i++) {
    Branch *b = s->tree.branches[i];
    b->shownLife += (life_of(s, b) - b->shownLife) * k;
    b->shownWidth += (width_of(b) - b->shownWidth) * k;
  }
}

static void grow(State *s, int n) {
  if (n <= s->scap) return;
  int size = n > s->scap * 2 ? n : s->scap * 2;
  s->scap = size;
  s->sx = realloc(s->sx, sizeof(float) * size);
  s->sy = realloc(s->sy, sizeof(float) * size);
  s->sr = realloc(s->sr, sizeof(float) * size);
  s->sd = realloc(s->sd, sizeof(float) * size);
}

static void segment(State *s, double x0, double y0, double x1, double y1, double r, double d0, double d1) {
  if (s->count >= MAX_SEGMENTS) return;
  float *o = s->out + (size_t)s->count++ * FLOATS;
  const double fl = 0.55;
  double k = r < fl ? sqrt(r / fl) : 1;
  o[0] = (float)x0;
  o[1] = (float)y0;
  o[2] = (float)x1;
  o[3] = (float)y1;
  o[4] = (float)(r < fl ? fl : r);
  o[5] = (float)(d0 * k);
  o[6] = (float)(d1 * k);
}

static void gather(State *s, double now) {
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  double width = c->w, height = c->h;
  double depth = P_num(p, "depth");
  double dead = P_num(p, "dead") * DEAD_DENSITY;
  double ax = fmin(RIM * width, RIM * height * STRETCH);
  double ay = fmin(RIM * height, RIM * width * STRETCH);
  double cx = width / 2, cy = height / 2;
  double scale = sqrt(ax * ay) / 430;
  double weight = (P_num(p, "weight") * TWIG * scale) / 2;
  double turn = fmod(TURN * now, TAU_D);
  double oldest = now - depth;
  int fine = c->quality != Q_LOW;
  s->count = 0;

  for (int bi = 0; bi < s->tree.nb; bi++) {
    const Branch *b = s->tree.branches[bi];
    if (b->t0 >= now || b->t1 <= oldest) continue;
    const double *ts = b->ts, *ys = b->ys;
    int n = b->n;
    int i0 = 0;
    while (i0 + 1 < n && ts[i0 + 1] <= oldest) i0++;
    grow(s, n - i0 + 2);
    float *sx = s->sx, *sy = s->sy, *sr = s->sr, *sd = s->sd;
    double life = b->shownLife;
    double thick = weight * (0.8 + (b->shownWidth - 0.8) * (0.25 + 0.75 * life));

    int m = 0, growing = 0;
    for (int i = i0; i < n; i++) {
      double t = ts[i], y = ys[i];
      if (t > now) {
        double f = (now - ts[i - 1]) / (t - ts[i - 1]);
        y = ys[i - 1] + (y - ys[i - 1]) * f;
        t = now;
        growing = 1;
      }
      double a = 1 - fmin(1, fmax(0, (now - t) / depth));
      double rho = R_INNER + (1 - R_INNER) * pow(a, R_POWER);
      double th = y + turn;
      double lobe = 1 + LOBE_3 * sin(3 * th + s->phase3) + LOBE_5 * sin(5 * th + s->phase5);
      sx[m] = (float)(cx + ax * rho * lobe * cos(th));
      sy[m] = (float)(cy + ay * rho * lobe * sin(th));
      sr[m] = (float)(thick * (0.3 + 0.7 * rho));
      double fadeLive = smooth(a / 0.55);
      double fadeDead = dead * pow(a, 0.7) * smooth(a / 0.3);
      sd[m] = (float)(fadeDead + (fadeLive - fadeDead) * life);
      m++;
      if (growing) break;
    }
    if (m < 2) continue;
    if (b->t1 > now) growing = 1;

    double px = sx[0], py = sy[0], pr = sr[0], pd = sd[0];
    for (int k = 1; k < m; k++) {
      int last = k == m - 1;
      double ex = last ? sx[k] : ((double)sx[k] + sx[k + 1]) / 2;
      double ey = last ? sy[k] : ((double)sy[k] + sy[k + 1]) / 2;
      double er = last ? sr[k] : ((double)sr[k] + sr[k + 1]) / 2;
      double ed = last ? sd[k] : ((double)sd[k] + sd[k + 1]) / 2;
      if (fine && !last) {
        double qx = 0.25 * px + 0.5 * sx[k] + 0.25 * ex;
        double qy = 0.25 * py + 0.5 * sy[k] + 0.25 * ey;
        double qr = 0.25 * pr + 0.5 * sr[k] + 0.25 * er;
        double qd = 0.25 * pd + 0.5 * sd[k] + 0.25 * ed;
        segment(s, px, py, qx, qy, (pr + qr) / 2, pd, qd);
        segment(s, qx, qy, ex, ey, (qr + er) / 2, qd, ed);
      } else {
        segment(s, px, py, ex, ey, (pr + er) / 2, pd, ed);
      }
      px = ex;
      py = ey;
      pr = er;
      pd = ed;
    }
    if (growing) segment(s, px, py, px, py, fmax(weight * 2.3, pr * 1.5), 1, 1);
  }
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  int w = c->w, h = c->h;
  make_ink(s);
  gather(s, s->now + f->alpha * f->dt * P_num(&c->params, "speed"));

  glBindFramebuffer(GL_FRAMEBUFFER, s->inkFbo);
  glViewport(0, 0, w, h);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendEquation(GL_MAX);
  glBlendFunc(GL_ONE, GL_ONE);
  glUseProgram(s->capProg);
  glUniform2f(s->uSize, (float)w, (float)h);
  glBindVertexArray(s->capVao);
  glBindBuffer(GL_ARRAY_BUFFER, s->capBuf);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)sizeof(float) * s->count * FLOATS, s->out, GL_DYNAMIC_DRAW);
  if (s->count > 0) glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, s->count);
  glBlendEquation(GL_FUNC_ADD);
  glDisable(GL_BLEND);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, w, h);
  glUseProgram(s->comProg);
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->ink);
  glUniform1i(s->uInk, 0);
  glUniform1i(s->uLut, 1);
  glUniform2f(s->uRes, (float)w, (float)h);
  glUniform1f(s->uDark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->uScale, (float)c->dpr);
  glUniform1f(s->uSeed, (float)(c->seed % 65536));
  ss_fullscreen();
  glBindVertexArray(0);
}

static void resize(void *vs, const ArtCtx *ctx) { make_ink(vs); }

static void destroy(void *vs) {
  State *s = vs;
  tree_free(&s->tree);
  free(s->out);
  free(s->sx);
  free(s->sy);
  free(s->sr);
  free(s->sd);
  glDeleteProgram(s->capProg);
  glDeleteProgram(s->comProg);
  glDeleteVertexArrays(1, &s->capVao);
  glDeleteBuffers(1, &s->capBuf);
  glDeleteTextures(1, &s->lut);
  glDeleteFramebuffers(1, &s->inkFbo);
  glDeleteTextures(1, &s->ink);
}

const ArtDesc ART = {
    .id = "047",
    .slug = "common-descent",
    .title = "Common Descent",
    .title_ko = "공통 조상",
    .statement =
        "In 1837, on a page of his Notebook B, Darwin wrote that the tree of life should perhaps be "
        "called the coral of life, the base of its branches dead, so that the passages cannot be seen. "
        "Only the tips of a coral are alive; the rest is what the living left behind. The simplest "
        "mathematical picture of descent says the same thing in two numbers. Every lineage splits at "
        "one constant rate and ends at another, and that is all: no lineage is better than its "
        "neighbour, nothing is aimed at. From this alone come trees with the look of real ones, with a "
        "few large clades and many small, with long bare stems and sudden bushes, and with far more "
        "dead wood than living. This work runs that process and keeps everything. The living are drawn "
        "white at the rim of the colony; a lineage that ends stays where it ended and goes pale, and its "
        "ancestors go pale with it once nothing alive descends from them. As the tips grow outward the "
        "whole tree is carried inward and fades, so the sheet always holds the last few generations of "
        "a history much longer than itself. All the white branches, followed inward, meet. What cannot "
        "be seen from the picture is where: the common ancestor of everything alive is nearly always "
        "older than the sheet is deep.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the model does not depend on resolution; only the ink target is rebuilt */
    .destroy = destroy,
};
