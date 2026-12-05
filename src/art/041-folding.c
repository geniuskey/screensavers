/*
 * 041 Folding — port of gallery/src/artworks/041-folding (v1.0.0).
 * Model: closed chain under an overdamped gradient flow with growth and a
 * guaranteed non-crossing step cap (folding.ts), 64-bit on the CPU.
 * Drawing: Catmull–Rom pieces as instanced capsules blended with MAX into an
 * RGBA8 target, three reduce+blur glow levels, one compose pass.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

/* ───────────────────────────── model constants ─────────────────────────── */
#define SPLIT 0.5
#define K_STRETCH 0.25
#define MAX_STEP 0.08
#define CAP 0.25
#define WALL_RANGE 0.5
#define LONGEST_EDGE 0.7
#define FORCED_SPLIT (LONGEST_EDGE - 2 * MAX_STEP)
#define CELL (1 + LONGEST_EDGE / 2)
#define QUIET 1e-4
#define WAKE 40
#define FIELD 0.25
#define FIELD_CEILING 8.0
#define SEED_RADIUS 2.2
#define ORIGIN_SPREAD 0.2
#define SEED_NODES 32
#define GROWING 0
#define RESTING 1
static const double LOBE_WEIGHTS[4] = {0.4, 0.3, 0.2, 0.1};

/* ──────────────────────────── artwork constants ────────────────────────── */
#define WARM_NODES 800
#define GHOST_FRAMES 540
#define SINK_FRAMES 150
#define RISE_FRAMES 90
#define FIT 0.93
#define ASPECT_MIN 0.5
#define ASPECT_MAX 2.6
#define HALF_WIDTH 0.14
#define FLOATS 6
#define SMOOTH 3
static const double AREA_BY_QUALITY[3] = {0.6, 0.8, 1.0};
static const int SUBDIVISIONS[3] = {2, 3, 4};

static const char *LINE_VERTEX =
    "#version 300 es\n"
    "layout(location = 0) in vec4 aEnds;      // a.xy, b.xy in room units\n"
    "layout(location = 1) in vec2 aTone;      // tone at a, tone at b\n"
    "uniform vec2 uHalf;                       // half the drawing buffer, pixels\n"
    "uniform vec2 uCentre;                     // room point at the centre of the canvas\n"
    "uniform float uScale;                     // pixels per room unit\n"
    "uniform float uRadius;                    // pixels\n"
    "out vec2 vP;\n"
    "out vec4 vEnds;\n"
    "out vec2 vTone;\n"
    "void main() {\n"
    "  vec2 corner = vec2(float(gl_VertexID & 1), float((gl_VertexID >> 1) & 1)) * 2.0 - 1.0;\n"
    "  vec2 a = (aEnds.xy - uCentre) * uScale, b = (aEnds.zw - uCentre) * uScale;\n"
    "  vec2 d = b - a;\n"
    "  float len = length(d);\n"
    "  vec2 t = len > 1e-6 ? d / len : vec2(1.0, 0.0);\n"
    "  vec2 n = vec2(-t.y, t.x);\n"
    "  float pad = uRadius + 1.5;\n"
    "  vec2 p = mix(a, b, corner.x * 0.5 + 0.5) + t * corner.x * pad + n * corner.y * pad;\n"
    "  vP = p;\n"
    "  vEnds = vec4(a, b);\n"
    "  vTone = aTone;\n"
    "  gl_Position = vec4(p / uHalf, 0.0, 1.0);\n"
    "}\n";

static const char *LINE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vP;\n"
    "in vec4 vEnds;\n"
    "in vec2 vTone;\n"
    "uniform float uRadius;\n"
    "uniform float uGain;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 a = vEnds.xy, b = vEnds.zw;\n"
    "  vec2 ab = b - a;\n"
    "  float h = clamp(dot(vP - a, ab) / max(dot(ab, ab), 1e-6), 0.0, 1.0);\n"
    "  float d = length(vP - a - ab * h);\n"
    "  float tone = mix(vTone.x, vTone.y, h);\n"
    "  // The line swells a little where it is young.\n"
    "  float r = uRadius * (0.78 + 0.22 * tone);\n"
    "  float cov = clamp(r + 0.5 - d, 0.0, 1.0) * uGain;\n"
    "  // Lit along its middle once it is wide enough to have one.\n"
    "  float q = d / max(r, 0.75);\n"
    "  cov *= mix(1.0, 1.0 - 0.45 * q * q, smoothstep(1.2, 3.5, r));\n"
    "  o = vec4(cov, cov * tone, cov, 0.0);\n"
    "}\n";

static const char *REDUCE =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uSrc;\n"
    "uniform vec2 uTexel;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  o = 0.25 * (texture(uSrc, vUv + uTexel * vec2(-1.0, -1.0)) + texture(uSrc, vUv + uTexel * vec2(1.0, -1.0))\n"
    "            + texture(uSrc, vUv + uTexel * vec2(-1.0, 1.0)) + texture(uSrc, vUv + uTexel * vec2(1.0, 1.0)));\n"
    "}\n";

static const char *BLUR =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uSrc;\n"
    "uniform vec2 uStep;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec4 sum = texture(uSrc, vUv) * 0.2270;\n"
    "  sum += (texture(uSrc, vUv + uStep) + texture(uSrc, vUv - uStep)) * 0.1945;\n"
    "  sum += (texture(uSrc, vUv + 2.0 * uStep) + texture(uSrc, vUv - 2.0 * uStep)) * 0.1216;\n"
    "  sum += (texture(uSrc, vUv + 3.0 * uStep) + texture(uSrc, vUv - 3.0 * uStep)) * 0.0540;\n"
    "  sum += (texture(uSrc, vUv + 4.0 * uStep) + texture(uSrc, vUv - 4.0 * uStep)) * 0.0162;\n"
    "  o = sum;\n"
    "}\n";

static const char *COMPOSE =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uInk;\n"
    "uniform sampler2D uNear;\n"
    "uniform sampler2D uMid;\n"
    "uniform sampler2D uFar;\n"
    "uniform sampler2D uLut;\n"
    "uniform vec2 uResolution;\n"
    "uniform vec3 uBackground;\n"
    "uniform float uDark;\n"
    "uniform float uGlow;\n"
    "uniform float uGhost;\n"
    "uniform float uFrame;\n"
    "uniform float uReach;\n"
    "out vec4 o;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "vec3 ramp(float t) { return texture(uLut, vec2(clamp(t, 0.0, 1.0) * (255.0 / 256.0) + 0.5 / 256.0, 0.5)).rgb; }\n"
    "\n"
    "void main() {\n"
    "  vec3 ink = texture(uInk, vUv).rgb;\n"
    "  float cov = ink.r;\n"
    "  float tone = ink.g / max(ink.r, 1e-3);\n"
    "  vec3 near = texture(uNear, vUv).rgb;\n"
    "  vec3 mid = texture(uMid, vUv).rgb;\n"
    "  vec3 far = texture(uFar, vUv).rgb;\n"
    "  // The young line glows; the whole body leaves a faint bloom on the ground.\n"
    "  float halo = uGlow * (0.55 * near.g * near.g / max(near.r, 0.04) + 0.5 * uReach * mid.g * mid.g / max(mid.r, 0.04));\n"
    "  float body = uGlow * uReach * (0.5 * mid.r + 0.8 * uReach * far.r);\n"
    "  float ghost = uGhost * (ink.b + 0.5 * near.b);\n"
    "\n"
    "  vec2 p = (gl_FragCoord.xy - 0.5 * uResolution) / max(uResolution.x, uResolution.y);\n"
    "  float vignette = 1.0 - 0.5 * smoothstep(0.2, 0.8, length(p));\n"
    "  vec3 col;\n"
    "  if (uDark > 0.5) {\n"
    "    col = uBackground * (0.8 + 0.45 * vignette);\n"
    "    col += ramp(0.1) * body * 0.55;\n"
    "    col += ramp(0.22) * ghost * 0.5;\n"
    "    col += ramp(0.62) * halo * 0.9;\n"
    "    vec3 line = ramp(0.2 + 0.7 * tone) * (0.56 + 0.56 * tone);\n"
    "    col = mix(col, line + col * 0.25, cov);\n"
    "    float m = max(col.r, max(col.g, col.b));\n"
    "    col *= (1.0 - exp(-1.5 * m)) / max(m, 1e-4) * 1.12;\n"
    "  } else {\n"
    "    col = uBackground * (0.95 + 0.05 * vignette);\n"
    "    col = mix(col, ramp(0.2), clamp(body * 0.035 + halo * 0.03, 0.0, 0.2));\n"
    "    col = mix(col, ramp(0.2), clamp(ghost * 0.45, 0.0, 0.6));\n"
    "    col = mix(col, ramp(0.42 + 0.58 * tone), cov * (0.82 + 0.18 * tone));\n"
    "  }\n"
    "  uvec2 q = uvec2(gl_FragCoord.xy);\n"
    "  float n = float(pcg(q.x + pcg(q.y + pcg(uint(uFrame))))) / 4294967295.0;\n"
    "  o = vec4(col + (n - 0.5) / 255.0, 1.0);\n"
    "}\n";

static const ParamDef PARAMS[] = {
    {"growth", P_NUM, 0.0025},   {"yield", P_NUM, 0.85},     {"variation", P_NUM, 0.5},
    {"bending", P_NUM, 0.04},    {"repulsion", P_NUM, 0.02}, {"room", P_NUM, 3800},
    {"square", P_NUM, 2.6},      {"lobes", P_NUM, 0.14},     {"rest", P_NUM, 20},
    {"history", P_NUM, 0.9},     {"thickness", P_NUM, 1},    {"glow", P_NUM, 1},
    {"palette", P_STR, 0, "rose"},
};

static const RefDef REFS[] = {
    {410041, ""},
    {7, ""},
    {3, "growth=0.02 palette=ember"},
    {11, "yield=0.95 growth=0.0015 room=1600 palette=silver"},
    {21, "square=8 lobes=0 thickness=1.3 palette=ink"},
    {5, "room=1000 thickness=1.5 palette=gilt"},
};

/* ─────────────────────────────── the model ─────────────────────────────── */

typedef struct {
  uint32_t seed;
  double halfW, halfH, power, lobes;
  double growth, bending, repulsion, variation, yieldStrain;
  double rest;
} Config;

typedef struct {
  Config c;
  int capacity;
  double *x, *y, *restLength, *fx, *fy, *bx, *by, *cap;
  float *vigour, *born, *moved, *strain;
  int *next, *prev;
  uint8_t *wake, *free_;
  int count, cycle, age, phase, rested, grownAt, cuts, quiet;
  double rate;
  int cols, rows;
  int *cellStart, *cellCursor;
  uint8_t *cellAwake, *cellNear, *cellFar, *cellTmp;
  int *cellItems, *cellOf;
  int hasNextRoom;
  double nextRoom[4];
  float *field;
  int fieldCols, fieldRows, fieldCap;
  int *sa, *sb;
  double *sx, *sy, *su, *sv, *sw;
} Model;

static uint32_t mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x7feb352du;
  x = (x ^ (x >> 15)) * 0x846ca68bu;
  return x ^ (x >> 16);
}

static double unit_(uint32_t a, uint32_t b) {
  return mix32(mix32(a ^ 0x9e3779b9u) ^ ((b + 1u) * 0x85ebca6bu)) / 4294967296.0;
}

static double room_function(double x, double y, const Config *c, const double *phases) {
  double u = x / c->halfW, v = y / c->halfH;
  double rho = pow(pow(fabs(u), c->power) + pow(fabs(v), c->power), 1 / c->power);
  if (c->lobes == 0) return rho - 1;
  double theta = atan2(v, u);
  double wave = 0;
  for (int i = 0; i < 4; i++) wave += LOBE_WEIGHTS[i] * cos((i + 2) * theta + phases[i]);
  return rho - (1 - c->lobes * (0.5 + 0.5 * wave));
}

static double model_wall(const Model *m, double x, double y) {
  double gu = (x + m->c.halfW) / FIELD + 2, gv = (y + m->c.halfH) / FIELD + 2;
  int iu = (int)fmin(m->fieldCols - 2, fmax(0, floor(gu)));
  int iv = (int)fmin(m->fieldRows - 2, fmax(0, floor(gv)));
  double fu = gu - iu, fv = gv - iv;
  int o = iv * m->fieldCols + iu, fc = m->fieldCols;
  const float *f = m->field;
  return (f[o] * (1 - fu) + f[o + 1] * fu) * (1 - fv) + (f[o + fc] * (1 - fu) + f[o + fc + 1] * fu) * fv;
}

static void model_survey(Model *m, int k) {
  const Config *c = &m->c;
  double phases[4];
  for (int i = 0; i < 4; i++)
    phases[i] = unit_(c->seed ^ 0x2545f491u, (uint32_t)(k * 8 + i)) * M_PI * 2;
  int cols = m->fieldCols = (int)ceil((2 * c->halfW) / FIELD) + 5;
  int rows = m->fieldRows = (int)ceil((2 * c->halfH) / FIELD) + 5;
  if (m->fieldCap < cols * rows) {
    free(m->field);
    m->field = malloc(sizeof(float) * (size_t)cols * rows);
    m->fieldCap = cols * rows;
  }
  const double h = 1e-3;
  for (int r = 0; r < rows; r++) {
    double y = (r - 2) * FIELD - c->halfH;
    for (int cc = 0; cc < cols; cc++) {
      double x = (cc - 2) * FIELD - c->halfW;
      double rho = pow(pow(fabs(x / c->halfW), c->power) + pow(fabs(y / c->halfH), c->power), 1 / c->power);
      double d;
      if (rho < 0.25) d = (1 - c->lobes - rho) * fmin(c->halfW, c->halfH);
      else {
        double gx = (room_function(x + h, y, c, phases) - room_function(x - h, y, c, phases)) / (2 * h);
        double gy = (room_function(x, y + h, c, phases) - room_function(x, y - h, c, phases)) / (2 * h);
        double g = sqrt(gx * gx + gy * gy);
        d = g > 1e-9 ? -room_function(x, y, c, phases) / g : FIELD_CEILING;
      }
      m->field[r * cols + cc] = (float)(d > FIELD_CEILING ? FIELD_CEILING : d < -2 ? -2 : d);
    }
  }
}

static void model_origin(const Model *m, int k, double *ox, double *oy) {
  const Config *c = &m->c;
  double x = (unit_(c->seed, (uint32_t)(3 * k)) * 2 - 1) * c->halfW * ORIGIN_SPREAD;
  double y = (unit_(c->seed, (uint32_t)(3 * k + 1)) * 2 - 1) * c->halfH * ORIGIN_SPREAD;
  for (int i = 0; i < 40 && model_wall(m, x, y) < SEED_RADIUS + 1.5; i++) {
    x *= 0.8;
    y *= 0.8;
  }
  *ox = x;
  *oy = y;
}

static void free_cells(Model *m) {
  free(m->cellStart); free(m->cellCursor); free(m->cellAwake);
  free(m->cellNear); free(m->cellFar); free(m->cellTmp);
  m->cellStart = m->cellCursor = NULL;
  m->cellAwake = m->cellNear = m->cellFar = m->cellTmp = NULL;
}

static void model_measure(Model *m) { (void)m; /* restTotal / length only feed getStatus */ }

static void model_plant(Model *m) {
  if (m->hasNextRoom) {
    m->c.halfW = m->nextRoom[0];
    m->c.halfH = m->nextRoom[1];
    m->c.power = m->nextRoom[2];
    m->c.lobes = m->nextRoom[3];
    m->hasNextRoom = 0;
    m->cols = 0;
  }
  model_survey(m, m->cycle);
  if (m->cols == 0) {
    m->cols = (int)ceil((2 * m->c.halfW) / CELL) + 2;
    m->rows = (int)ceil((2 * m->c.halfH) / CELL) + 2;
    size_t cells = (size_t)m->cols * m->rows;
    free_cells(m);
    m->cellStart = calloc(cells + 1, sizeof(int));
    m->cellCursor = calloc(cells, sizeof(int));
    m->cellAwake = calloc(cells, 1);
    m->cellNear = calloc(cells, 1);
    m->cellFar = calloc(cells, 1);
    m->cellTmp = calloc(cells, 1);
  }
  uint32_t seed = m->c.seed;
  double variation = m->c.variation;
  int k = m->cycle;
  double ox, oy;
  model_origin(m, k, &ox, &oy);
  double turn = unit_(seed, (uint32_t)(3 * k + 2)) * M_PI * 2;
  int n = SEED_NODES;
  for (int i = 0; i < n; i++) {
    double a = turn + ((double)i / n) * M_PI * 2;
    m->x[i] = ox + SEED_RADIUS * cos(a);
    m->y[i] = oy + SEED_RADIUS * sin(a);
    m->next[i] = (i + 1) % n;
    m->prev[i] = (i + n - 1) % n;
    m->vigour[i] = (float)exp(variation * (unit_(seed ^ 0x51ed270bu, (uint32_t)(k * 4096 + i)) * 2 - 1));
    m->born[i] = 0;
    m->moved[i] = 0;
    m->wake[i] = WAKE;
  }
  for (int i = 0; i < n; i++) {
    int j = m->next[i];
    m->restLength[i] = hypot(m->x[j] - m->x[i], m->y[j] - m->y[i]);
  }
  m->count = n;
  m->age = 0;
  m->cuts = 0;
  m->phase = GROWING;
  m->rested = 0;
  m->grownAt = 0;
  m->quiet = 0;
  m->rate = m->c.growth;
  model_measure(m);
}

static void model_init(Model *m, const Config *c, int capacity) {
  memset(m, 0, sizeof *m);
  m->c = *c;
  int n = m->capacity = capacity > SEED_NODES * 2 ? capacity : SEED_NODES * 2;
#define AD(f) m->f = calloc((size_t)n, sizeof(double))
#define AF(f) m->f = calloc((size_t)n, sizeof(float))
#define AI(f) m->f = calloc((size_t)n, sizeof(int))
#define AB(f) m->f = calloc((size_t)n, 1)
  AD(x); AD(y); AD(restLength); AD(fx); AD(fy); AD(bx); AD(by); AD(cap);
  AD(sx); AD(sy); AD(su); AD(sv); AD(sw);
  AF(vigour); AF(born); AF(moved); AF(strain);
  AI(next); AI(prev); AI(cellItems); AI(cellOf); AI(sa); AI(sb);
  AB(wake); AB(free_);
#undef AD
#undef AF
#undef AI
#undef AB
  model_plant(m);
}

static void model_free(Model *m) {
  void *p[] = {m->x, m->y, m->restLength, m->fx, m->fy, m->bx, m->by, m->cap, m->sx, m->sy, m->su,
               m->sv, m->sw, m->vigour, m->born, m->moved, m->strain, m->next, m->prev,
               m->cellItems, m->cellOf, m->sa, m->sb, m->wake, m->free_, m->field};
  for (size_t i = 0; i < sizeof p / sizeof p[0]; i++) free(p[i]);
  free_cells(m);
  memset(m, 0, sizeof *m);
}

static void model_dilate(Model *m, const uint8_t *src, uint8_t *out, int reach) {
  int cols = m->cols, rows = m->rows;
  uint8_t *tmp = m->cellTmp;
  for (int r = 0; r < rows; r++) {
    int o = r * cols;
    int last = -1 - reach;
    for (int c = 0; c < cols; c++) {
      if (src[o + c]) last = c;
      tmp[o + c] = c - last <= reach ? 1 : 0;
    }
    last = cols + reach;
    for (int c = cols - 1; c >= 0; c--) {
      if (src[o + c]) last = c;
      if (last - c <= reach) tmp[o + c] = 1;
    }
  }
  for (int c = 0; c < cols; c++) {
    int last = -1 - reach;
    for (int r = 0; r < rows; r++) {
      if (tmp[r * cols + c]) last = r;
      out[r * cols + c] = r - last <= reach ? 1 : 0;
    }
    last = rows + reach;
    for (int r = rows - 1; r >= 0; r--) {
      if (tmp[r * cols + c]) last = r;
      if (last - r <= reach) out[r * cols + c] = 1;
    }
  }
}

static void model_forces(Model *m) {
  const double bending = m->c.bending, repulsion = m->c.repulsion;
  const double halfW = m->c.halfW, halfH = m->c.halfH;
  double *x = m->x, *y = m->y, *restLength = m->restLength, *fx = m->fx, *fy = m->fy;
  double *bx = m->bx, *by = m->by, *cap = m->cap;
  float *strain = m->strain;
  int *next = m->next, *prev = m->prev;
  uint8_t *wake = m->wake, *free_ = m->free_;
  const int count = m->count;
  const float *field = m->field;
  const int fieldCols = m->fieldCols, fieldRows = m->fieldRows;
  const double invField = 1 / FIELD;
  const int cols = m->cols, rows = m->rows;
  int *cellStart = m->cellStart, *cellCursor = m->cellCursor, *cellItems = m->cellItems, *cellOf = m->cellOf;
  uint8_t *cellAwake = m->cellAwake, *cellNear = m->cellNear, *cellFar = m->cellFar;
  const double gx0 = -halfW - CELL, gy0 = -halfH - CELL, inv = 1 / CELL;

  for (int i = 0; i < count; i++) {
    fx[i] = 0;
    fy[i] = 0;
    cap[i] = MAX_STEP;
  }
  const int cells = cols * rows;
  memset(cellStart, 0, sizeof(int) * (size_t)(cells + 1));
  memset(cellAwake, 0, (size_t)cells);
  for (int i = 0; i < count; i++) {
    int j = next[i], p = prev[i];
    double ex = x[j] - x[i], ey = y[j] - y[i];
    double len = sqrt(ex * ex + ey * ey);
    strain[i] = (float)(len / restLength[i]);
    if (len > 1e-12) {
      double f = (K_STRETCH * (len - restLength[i])) / len;
      fx[i] += f * ex;
      fy[i] += f * ey;
      fx[j] -= f * ex;
      fy[j] -= f * ey;
    }
    bx[i] = x[p] - 2 * x[i] + x[j];
    by[i] = y[p] - 2 * y[i] + y[j];
    double fcx = floor((x[i] + 0.5 * ex - gx0) * inv);
    double fcy = floor((y[i] + 0.5 * ey - gy0) * inv);
    int cx = fcx < 0 ? 0 : fcx >= cols ? cols - 1 : (int)fcx;
    int cy = fcy < 0 ? 0 : fcy >= rows ? rows - 1 : (int)fcy;
    int c = cy * cols + cx;
    cellOf[i] = c;
    cellStart[c + 1]++;
    if (wake[i] > 0 || wake[j] > 0) cellAwake[c] = 1;
  }
  for (int c = 0; c < cells; c++) {
    cellStart[c + 1] += cellStart[c];
    cellCursor[c] = cellStart[c];
  }
  int *sa = m->sa, *sb = m->sb;
  double *sx = m->sx, *sy = m->sy, *su = m->su, *sv = m->sv, *sw = m->sw;
  for (int i = 0; i < count; i++) {
    int s = cellCursor[cellOf[i]]++;
    int j = next[i];
    double ex = x[j] - x[i], ey = y[j] - y[i];
    double l2 = ex * ex + ey * ey;
    cellItems[s] = i;
    sa[s] = i;
    sb[s] = j;
    sx[s] = x[i];
    sy[s] = y[i];
    su[s] = ex;
    sv[s] = ey;
    sw[s] = l2 > 0 ? 1 / l2 : 0;
  }
  model_dilate(m, cellAwake, cellNear, 1);
  model_dilate(m, cellAwake, cellFar, 3);

  for (int i = 0; i < count; i++) {
    int j = next[i], p = prev[i];
    fx[i] -= bending * (bx[p] - 2 * bx[i] + bx[j]);
    fy[i] -= bending * (by[p] - 2 * by[i] + by[j]);
  }

  for (int i = 0; i < count; i++) {
    double px = x[i], py = y[i];
    double fcx = floor((px - gx0) * inv), fcy = floor((py - gy0) * inv);
    int ccx = fcx < 0 ? 0 : fcx >= cols ? cols - 1 : (int)fcx;
    int ccy = fcy < 0 ? 0 : fcy >= rows ? rows - 1 : (int)fcy;
    int own = ccy * cols + ccx;
    free_[i] = cellNear[own];
    if (!cellFar[own]) continue;
    int ni = next[i], pi = prev[i];
    int y0 = ccy > 0 ? ccy - 1 : 0;
    int y1 = ccy < rows - 1 ? ccy + 1 : rows - 1;
    int x0 = ccx > 0 ? ccx - 1 : 0;
    int x1 = ccx < cols - 1 ? ccx + 1 : cols - 1;
    double capI = cap[i], fxi = 0, fyi = 0;
    for (int gy = y0; gy <= y1; gy++) {
      int from = cellStart[gy * cols + x0];
      int to = cellStart[gy * cols + x1 + 1];
      for (int s = from; s < to; s++) {
        double ex = su[s], ey = sv[s];
        double wx = px - sx[s], wy = py - sy[s];
        double t = fmin(1, fmax(0, (wx * ex + wy * ey) * sw[s]));
        double dx = wx - t * ex, dy = wy - t * ey;
        double d2 = dx * dx + dy * dy;
        if (d2 >= 1) continue;
        int a = sa[s], b = sb[s];
        if (a == i || b == i) continue;
        double d = sqrt(d2);
        double q = d * CAP;
        if (q < capI) capI = q;
        if (q < cap[a]) cap[a] = q;
        if (q < cap[b]) cap[b] = q;
        if (a == ni || b == pi) continue;
        if (d < 1e-9) continue;
        double f = (repulsion * (1 / d - 1)) / d;
        double rx = f * dx, ry = f * dy;
        fxi += rx;
        fyi += ry;
        fx[a] -= (1 - t) * rx;
        fy[a] -= (1 - t) * ry;
        fx[b] -= t * rx;
        fy[b] -= t * ry;
      }
    }
    fx[i] += fxi;
    fy[i] += fyi;
    if (capI < cap[i]) cap[i] = capI;

    double gu = (px + halfW) * invField + 2, gv = (py + halfH) * invField + 2;
    double fiu = floor(gu), fiv = floor(gv);
    int iu = fiu < 0 ? 0 : fiu > fieldCols - 2 ? fieldCols - 2 : (int)fiu;
    int iv = fiv < 0 ? 0 : fiv > fieldRows - 2 ? fieldRows - 2 : (int)fiv;
    double fu = gu - iu, fv = gv - iv;
    int o = iv * fieldCols + iu;
    double v00 = field[o], v10 = field[o + 1], v01 = field[o + fieldCols], v11 = field[o + fieldCols + 1];
    double dw = (v00 * (1 - fu) + v10 * fu) * (1 - fv) + (v01 * (1 - fu) + v11 * fu) * fv;
    if (dw < WALL_RANGE) {
      double gx = ((v10 - v00) * (1 - fv) + (v11 - v01) * fv) * invField;
      double gy = ((v01 - v00) * (1 - fu) + (v11 - v10) * fu) * invField;
      if (dw > 1e-6) {
        double f = (repulsion * (WALL_RANGE / dw - 1)) / WALL_RANGE;
        fx[i] += f * gx;
        fy[i] += f * gy;
        double q = dw * 0.5;
        if (q < cap[i]) cap[i] = q;
      } else {
        double g = sqrt(gx * gx + gy * gy);
        if (g == 0) g = 1;
        fx[i] = (MAX_STEP * gx) / g;
        fy[i] = (MAX_STEP * gy) / g;
      }
    }
  }
}

static void model_grow(Model *m) {
  const double growth = m->c.growth, yieldStrain = m->c.yieldStrain, variation = m->c.variation;
  const uint32_t seed = m->c.seed;
  double *x = m->x, *y = m->y, *restLength = m->restLength;
  int *next = m->next, *prev = m->prev;
  float *vigour = m->vigour, *born = m->born, *strain = m->strain;
  uint8_t *wake = m->wake;
  const int n = m->count;
  double rest = 0, gained = 0;
  const double slope = 1 / (1 - yieldStrain);
  for (int i = 0; i < n; i++) {
    double gate = (strain[i] - yieldStrain) * slope;
    gate = gate < 0 ? 0 : gate > 1 ? 1 : gate;
    double add = growth * vigour[i] * gate * restLength[i];
    restLength[i] += add;
    gained += add;
    if (add > 0) wake[i] = WAKE;
    rest += restLength[i];
    if ((restLength[i] > SPLIT || strain[i] * (restLength[i] - add) > FORCED_SPLIT) &&
        m->count < m->capacity) {
      int j = next[i];
      int mm = m->count++;
      x[mm] = 0.5 * (x[i] + x[j]);
      y[mm] = 0.5 * (y[i] + y[j]);
      next[mm] = j;
      prev[mm] = i;
      next[i] = mm;
      prev[j] = mm;
      double half = restLength[i] / 2;
      restLength[i] = half;
      restLength[mm] = half;
      uint32_t k = (uint32_t)m->cuts++;
      uint32_t c = (uint32_t)m->cycle * 0x632be5abu;
      double v = log(vigour[i]);
      double s = variation * 0.35;
      double u0 = v + s * (unit_(seed ^ c, 2 * k) * 2 - 1);
      double u1 = v + s * (unit_(seed ^ c, 2 * k + 1) * 2 - 1);
      vigour[i] = (float)exp(u0 > variation ? variation : u0 < -variation ? -variation : u0);
      vigour[mm] = (float)exp(u1 > variation ? variation : u1 < -variation ? -variation : u1);
      born[i] = (float)m->age;
      born[mm] = (float)m->age;
      m->moved[mm] = 0;
      wake[mm] = WAKE;
      strain[mm] = strain[i];
    }
  }
  double r = gained / rest;
  m->rate += (r - m->rate) * 0.02;
  m->grownAt = m->age;
  if (m->rate < growth * 0.01 || m->count >= m->capacity) m->quiet++;
  else m->quiet = 0;
  if (m->quiet >= 120) {
    m->phase = RESTING;
    m->rested = 0;
  }
}

static void model_step(Model *m) {
  if (m->phase == RESTING && m->rested >= m->c.rest) {
    m->cycle++;
    model_plant(m);
  }
  model_forces(m);
  const int n = m->count;
  for (int i = 0; i < n; i++) {
    if (!m->free_[i]) {
      m->moved[i] = 0;
      continue;
    }
    double dx = m->fx[i], dy = m->fy[i];
    double d = sqrt(dx * dx + dy * dy);
    double c = m->cap[i];
    if (d > c) {
      double s = c / d;
      dx *= s;
      dy *= s;
      m->moved[i] = (float)c;
    } else m->moved[i] = (float)d;
    m->x[i] += dx;
    m->y[i] += dy;
    if (m->moved[i] > QUIET) m->wake[i] = WAKE;
    else if (m->wake[i] > 0) m->wake[i]--;
  }
  m->age++;
  if (m->phase == GROWING) model_grow(m);
  else m->rested++;
}

/* ─────────────────────────────── the artwork ───────────────────────────── */

typedef struct { double halfW, halfH; } Room;

typedef struct {
  const ArtCtx *ctx;
  GLuint lineProg, composeProg, reduceProg, blurProg;
  GLuint lineVao, lineBuf, ghostVao, ghostBuf, lut;
  GLuint inkTex, inkFbo;
  int inkW, inkH;
  struct { int w, h; GLuint tex[2], fbo[2]; } levels[3];
  GLint ul_half, ul_centre, ul_scale, ul_radius, ul_gain;
  GLint ur_src, ur_texel, ub_src, ub_step;
  GLint uc_ink, uc_near, uc_mid, uc_far, uc_lut, uc_res, uc_bg, uc_dark, uc_glow, uc_ghost, uc_frame,
      uc_reach;

  Model model;
  float *pieces, *ghostPieces;
  int pieceCount, ghostCount, ghostAge;
  Room ghostRoom;
  int dirty, uploaded, ghostDirty;
  double *px, *py;
  float *pt, *pu;
  float background[3];
  int dark;
} State;

static void room_for(const ArtCtx *ctx, double out[4]) {
  const Params *p = &ctx->params;
  double area = P_num(p, "room") * AREA_BY_QUALITY[ctx->quality];
  double aspect = fmin(ASPECT_MAX, fmax(ASPECT_MIN, (double)ctx->w / fmax(1, ctx->h)));
  out[0] = sqrt(area * aspect) / 2;
  out[1] = sqrt(area / aspect) / 2;
  out[2] = P_num(p, "square");
  out[3] = P_num(p, "lobes");
}

static void release_target(State *s) {
  if (s->inkFbo) glDeleteFramebuffers(1, &s->inkFbo);
  if (s->inkTex) glDeleteTextures(1, &s->inkTex);
  for (int i = 0; i < 3; i++) {
    if (s->levels[i].fbo[0]) glDeleteFramebuffers(2, s->levels[i].fbo);
    if (s->levels[i].tex[0]) glDeleteTextures(2, s->levels[i].tex);
  }
  memset(s->levels, 0, sizeof s->levels);
  s->inkFbo = s->inkTex = 0;
  s->inkW = s->inkH = 0;
}

static void ensure_target(State *s) {
  int W = s->ctx->w, H = s->ctx->h;
  if (s->inkTex && s->inkW == W && s->inkH == H) return;
  release_target(s);
  s->inkTex = ss_texture(W, H, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  s->inkFbo = ss_fbo(s->inkTex);
  s->inkW = W;
  s->inkH = H;
  int w = W, h = H;
  for (int i = 0; i < 3; i++) {
    w = (w + 3) / 4;
    h = (h + 3) / 4;
    if (w < 1) w = 1;
    if (h < 1) h = 1;
    s->levels[i].w = w;
    s->levels[i].h = h;
    for (int k = 0; k < 2; k++) {
      s->levels[i].tex[k] = ss_texture(w, h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
      s->levels[i].fbo[k] = ss_fbo(s->levels[i].tex[k]);
    }
  }
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void make_lines(GLuint *vao, GLuint *buf) {
  glGenVertexArrays(1, vao);
  glGenBuffers(1, buf);
  glBindVertexArray(*vao);
  glBindBuffer(GL_ARRAY_BUFFER, *buf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, FLOATS * 4, (void *)0);
  glVertexAttribDivisor(0, 1);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, FLOATS * 4, (void *)16);
  glVertexAttribDivisor(1, 1);
}

static void apply_model_parameters(State *s) {
  const Params *p = &s->ctx->params;
  Config *c = &s->model.c;
  c->growth = P_num(p, "growth");
  c->bending = P_num(p, "bending");
  c->repulsion = P_num(p, "repulsion");
  c->variation = P_num(p, "variation");
  c->yieldStrain = P_num(p, "yield");
  c->rest = floor(P_num(p, "rest") / s->ctx->timestep + 0.5);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->lineProg = ss_program(LINE_VERTEX, LINE_FRAGMENT);
  s->composeProg = ss_program(SS_FULLSCREEN_VERTEX, COMPOSE);
  s->reduceProg = ss_program(SS_FULLSCREEN_VERTEX, REDUCE);
  s->blurProg = ss_program(SS_FULLSCREEN_VERTEX, BLUR);
#define U(prog, name, str) s->name = glGetUniformLocation(s->prog, str)
  U(lineProg, ul_half, "uHalf"); U(lineProg, ul_centre, "uCentre"); U(lineProg, ul_scale, "uScale");
  U(lineProg, ul_radius, "uRadius"); U(lineProg, ul_gain, "uGain");
  U(reduceProg, ur_src, "uSrc"); U(reduceProg, ur_texel, "uTexel");
  U(blurProg, ub_src, "uSrc"); U(blurProg, ub_step, "uStep");
  U(composeProg, uc_ink, "uInk"); U(composeProg, uc_near, "uNear"); U(composeProg, uc_mid, "uMid");
  U(composeProg, uc_far, "uFar"); U(composeProg, uc_lut, "uLut"); U(composeProg, uc_res, "uResolution");
  U(composeProg, uc_bg, "uBackground"); U(composeProg, uc_dark, "uDark"); U(composeProg, uc_glow, "uGlow");
  U(composeProg, uc_ghost, "uGhost"); U(composeProg, uc_frame, "uFrame"); U(composeProg, uc_reach, "uReach");
#undef U
  make_lines(&s->lineVao, &s->lineBuf);
  make_lines(&s->ghostVao, &s->ghostBuf);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  const Palette *pal = ss_palette(P_str(&ctx->params, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  /* reset() */
  double room[4];
  room_for(ctx, room);
  double area = 4 * room[0] * room[1];
  Config c = {0};
  c.seed = ctx->seed;
  c.halfW = room[0];
  c.halfH = room[1];
  c.power = room[2];
  c.lobes = room[3];
  int capacity = (int)fmin(22000, ceil(area * 5));
  /* The constructor plants the first loop with the model's DEFAULTS (as the original
     does); the parameters are applied right after. */
  c.growth = 0.004; c.bending = 0.04; c.repulsion = 0.02; c.variation = 0.5;
  c.yieldStrain = 0.85; c.rest = 900;
  model_init(&s->model, &c, capacity);
  apply_model_parameters(s);
  while (s->model.count < WARM_NODES && s->model.phase == GROWING && s->model.cycle == 0)
    model_step(&s->model);

  int cap = s->model.capacity;
  s->pieces = malloc(sizeof(float) * FLOATS * 4 * (size_t)cap);
  s->ghostPieces = malloc(sizeof(float) * FLOATS * 4 * (size_t)cap);
  s->px = malloc(sizeof(double) * (size_t)(cap + 3));
  s->py = malloc(sizeof(double) * (size_t)(cap + 3));
  s->pt = malloc(sizeof(float) * (size_t)(cap + 3));
  s->pu = malloc(sizeof(float) * (size_t)(cap + 3));
  s->ghostCount = 0;
  s->ghostAge = GHOST_FRAMES;
  s->dirty = 1;
}

/* Lay the chain out as spline pieces: x0 y0 x1 y1 tone0 tone1. */
static void build(State *s) {
  if (!s->dirty) return;
  s->dirty = 0;
  s->uploaded = 0;
  const Model *m = &s->model;
  int n = m->count;
  int sub = SUBDIVISIONS[s->ctx->quality];
  double *px = s->px, *py = s->py;
  float *pt = s->pt, *pu = s->pu, *pieces = s->pieces;
  double span = m->grownAt > 1 ? m->grownAt : 1;
  double depth = P_num(&s->ctx->params, "history");
  int i = m->prev[0];
  for (int k = 0; k < n + 3; k++) {
    px[k] = m->x[i];
    py[k] = m->y[i];
    pu[k] = m->born[i] + m->born[m->prev[i]];
    i = m->next[i];
  }
  for (int pass = 0; pass < 2; pass++) {
    float *src = pass == 0 ? pu : pt;
    float *dst = pass == 0 ? pt : pu;
    double sum = 0;
    for (int k = -SMOOTH; k <= SMOOTH; k++) sum += src[((k % n) + n) % n];
    for (int k = 0; k < n; k++) {
      dst[k] = (float)(sum / (2 * SMOOTH + 1));
      sum += src[(k + SMOOTH + 1) % n] - src[(k - SMOOTH + n * 8) % n];
    }
  }
  for (int k = 0; k < n + 3; k++) {
    double u = fmin(1, fmax(0, pu[k % n] / (2 * span)));
    pt[k] = (float)(1 - depth * (1 - u * u * u));
  }
  int o = 0;
  for (int k = 1; k <= n; k++) {
    double x0 = px[k - 1], y0 = py[k - 1], x1 = px[k], y1 = py[k];
    double x2 = px[k + 1], y2 = py[k + 1], x3 = px[k + 2], y3 = py[k + 2];
    double t1 = pt[k], t2 = pt[k + 1];
    double ax = x1, ay = y1, at = t1;
    for (int si = 1; si <= sub; si++) {
      double t = (double)si / sub, tt = t * t, ttt = tt * t;
      double bx = si == sub ? x2
                            : 0.5 * (2 * x1 + (x2 - x0) * t + (2 * x0 - 5 * x1 + 4 * x2 - x3) * tt +
                                     (3 * x1 - x0 - 3 * x2 + x3) * ttt);
      double by = si == sub ? y2
                            : 0.5 * (2 * y1 + (y2 - y0) * t + (2 * y0 - 5 * y1 + 4 * y2 - y3) * tt +
                                     (3 * y1 - y0 - 3 * y2 + y3) * ttt);
      double bt = t1 + (t2 - t1) * t;
      pieces[o] = (float)ax;
      pieces[o + 1] = (float)ay;
      pieces[o + 2] = (float)bx;
      pieces[o + 3] = (float)by;
      pieces[o + 4] = (float)at;
      pieces[o + 5] = (float)bt;
      o += FLOATS;
      ax = bx;
      ay = by;
      at = bt;
    }
  }
  s->pieceCount = n * sub;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  Model *m = &s->model;
  (void)f;
  if (m->phase == RESTING && m->rested >= m->c.rest) {
    build(s);
    memcpy(s->ghostPieces, s->pieces, sizeof(float) * FLOATS * (size_t)s->pieceCount);
    s->ghostCount = s->pieceCount;
    s->ghostRoom.halfW = m->c.halfW;
    s->ghostRoom.halfH = m->c.halfH;
    s->ghostAge = 0;
    s->ghostDirty = 1;
  }
  model_step(m);
  if (s->ghostAge < GHOST_FRAMES) s->ghostAge++;
  s->dirty = 1;
}

static double fit_scale(const State *s, double halfW, double halfH) {
  return fmin((s->ctx->w * FIT) / (2 * halfW), (s->ctx->h * FIT) / (2 * halfH));
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  Model *m = &s->model;
  int W = c->w, H = c->h;
  double dpr = c->dpr, thickness = P_num(p, "thickness");
  ensure_target(s);
  build(s);

  double scale = fit_scale(s, m->c.halfW, m->c.halfH);
  double radius = fmax(0.6 * dpr, HALF_WIDTH * thickness * scale);

  glBindFramebuffer(GL_FRAMEBUFFER, s->inkFbo);
  glViewport(0, 0, W, H);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);
  glEnable(GL_BLEND);
  glBlendEquation(GL_MAX);
  glBlendFunc(GL_ONE, GL_ONE);
  glUseProgram(s->lineProg);
  glUniform2f(s->ul_half, W / 2.0f, H / 2.0f);
  glUniform2f(s->ul_centre, 0, 0);

  double ghost = s->ghostCount > 0 && s->ghostAge < GHOST_FRAMES
                     ? 1 - (s->ghostAge + f->alpha) / GHOST_FRAMES : 0;
  if (ghost > 0) {
    double gs = fit_scale(s, s->ghostRoom.halfW, s->ghostRoom.halfH);
    glColorMask(GL_FALSE, GL_FALSE, GL_TRUE, GL_FALSE);
    glUniform1f(s->ul_scale, (float)gs);
    glUniform1f(s->ul_radius, (float)fmax(0.6 * dpr, HALF_WIDTH * thickness * gs));
    glUniform1f(s->ul_gain, 1);
    glBindVertexArray(s->ghostVao);
    glBindBuffer(GL_ARRAY_BUFFER, s->ghostBuf);
    if (s->ghostDirty) {
      glBufferData(GL_ARRAY_BUFFER, sizeof(float) * FLOATS * (GLsizeiptr)s->ghostCount, s->ghostPieces,
                   GL_STATIC_DRAW);
      s->ghostDirty = 0;
    }
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, s->ghostCount);
  }

  double sink = 0;
  if (m->phase == RESTING) {
    double span = fmin(SINK_FRAMES, m->c.rest / 2);
    double left = m->c.rest - m->rested - f->alpha;
    if (left < span) {
      double k = fmin(1, fmax(0, 1 - left / span));
      sink = k * k * (3 - 2 * k);
    }
  }
  glUniform1f(s->ul_scale, (float)scale);
  glUniform1f(s->ul_radius, (float)radius);
  glBindVertexArray(s->lineVao);
  glBindBuffer(GL_ARRAY_BUFFER, s->lineBuf);
  if (!s->uploaded) {
    glBufferData(GL_ARRAY_BUFFER, sizeof(float) * FLOATS * (GLsizeiptr)s->pieceCount, s->pieces,
                 GL_DYNAMIC_DRAW);
    s->uploaded = 1;
  }
  if (sink > 0 && s->pieceCount > 0) {
    glColorMask(GL_FALSE, GL_FALSE, GL_TRUE, GL_FALSE);
    glUniform1f(s->ul_gain, (float)sink);
    glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, s->pieceCount);
  }
  glColorMask(GL_TRUE, GL_TRUE, GL_FALSE, GL_FALSE);
  double rise = m->cycle > 0 ? fmin(1, (m->age + f->alpha) / RISE_FRAMES) : 1;
  glUniform1f(s->ul_gain, (float)(rise * (1 - sink)));
  if (s->pieceCount > 0) glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, s->pieceCount);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glBlendEquation(GL_FUNC_ADD);
  glDisable(GL_BLEND);
  glBindBuffer(GL_ARRAY_BUFFER, 0);

  /* Glow: reduce by four, blur, three times over. */
  glBindVertexArray(ss_empty_vao);
  glActiveTexture(GL_TEXTURE0);
  GLuint source = s->inkTex;
  int sw = W, sh = H;
  for (int i = 0; i < 3; i++) {
    int lw = s->levels[i].w, lh = s->levels[i].h;
    glViewport(0, 0, lw, lh);
    glUseProgram(s->reduceProg);
    glUniform1i(s->ur_src, 0);
    glUniform2f(s->ur_texel, 1.0f / sw, 1.0f / sh);
    glBindFramebuffer(GL_FRAMEBUFFER, s->levels[i].fbo[0]);
    glBindTexture(GL_TEXTURE_2D, source);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUseProgram(s->blurProg);
    glUniform1i(s->ub_src, 0);
    glUniform2f(s->ub_step, 1.5f / lw, 0);
    glBindFramebuffer(GL_FRAMEBUFFER, s->levels[i].fbo[1]);
    glBindTexture(GL_TEXTURE_2D, s->levels[i].tex[0]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    glUniform2f(s->ub_step, 0, 1.5f / lh);
    glBindFramebuffer(GL_FRAMEBUFFER, s->levels[i].fbo[0]);
    glBindTexture(GL_TEXTURE_2D, s->levels[i].tex[1]);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    source = s->levels[i].tex[0];
    sw = lw;
    sh = lh;
  }

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glUseProgram(s->composeProg);
  GLuint texs[5] = {s->inkTex, s->lut, s->levels[0].tex[0], s->levels[1].tex[0], s->levels[2].tex[0]};
  GLint locs[5] = {s->uc_ink, s->uc_lut, s->uc_near, s->uc_mid, s->uc_far};
  for (int u = 0; u < 5; u++) {
    glActiveTexture(GL_TEXTURE0 + u);
    glBindTexture(GL_TEXTURE_2D, texs[u]);
    glUniform1i(locs[u], u);
  }
  glUniform2f(s->uc_res, (float)W, (float)H);
  glUniform3fv(s->uc_bg, 1, s->background);
  glUniform1f(s->uc_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->uc_glow, (float)P_num(p, "glow"));
  glUniform1f(s->uc_ghost, (float)(sink > 0 ? 1 : ghost * ghost));
  glUniform1f(s->uc_frame, (float)(f->frame % 251));
  glUniform1f(s->uc_reach, (float)fmin(1, fmax(0.3, fmin(W, H) / 1000.0)));
  glDrawArrays(GL_TRIANGLES, 0, 3);
  for (int u = 4; u >= 0; u--) {
    glActiveTexture(GL_TEXTURE0 + u);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  /* The loop on the wall keeps its room; the next one gets the new proportions. */
  room_for(ctx, s->model.nextRoom);
  s->model.hasNextRoom = 1;
  s->dirty = 1;
}

static void destroy(void *vs) {
  State *s = vs;
  release_target(s);
  glDeleteProgram(s->lineProg);
  glDeleteProgram(s->composeProg);
  glDeleteProgram(s->reduceProg);
  glDeleteProgram(s->blurProg);
  glDeleteVertexArrays(1, &s->lineVao);
  glDeleteVertexArrays(1, &s->ghostVao);
  glDeleteBuffers(1, &s->lineBuf);
  glDeleteBuffers(1, &s->ghostBuf);
  glDeleteTextures(1, &s->lut);
  model_free(&s->model);
  free(s->pieces);
  free(s->ghostPieces);
  free(s->px);
  free(s->py);
  free(s->pt);
  free(s->pu);
}

const ArtDesc ART = {
    .id = "041",
    .slug = "folding",
    .title = "Folding",
    .title_ko = "주름",
    .statement =
        "Nothing here is told to fold. The line is given one want, to be longer, and one "
        "prohibition, never to touch itself, and a room. A circle that lengthens in the open stays "
        "a circle. But the line lengthens everywhere at once and the far side of it is in the way: "
        "it presses on itself, gives sideways, and the first bends appear, and each bend is again a"
        " stretch of line that wants to be longer. So the folds are not a pattern laid on the line."
        " They are what the surplus looks like. The edge of a lettuce leaf, the ridges of a brain "
        "coral and the cortex of a brain have this in common: something grew faster than the place "
        "that held it. The piece keeps the order in which that happened. Where the line was shut in"
        " early it stopped early and is drawn dark; where it was last free it is pale.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
