/*
 * 029 Left or Right — port of gallery/src/artworks/029-left-or-right (v1.0.0).
 * Renderer: WebGL2 points and instanced line quads; the Galton board
 * (galton.ts) runs on the CPU with the same integer hashes and fixed order.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

static const char *BACKGROUND =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform vec3 uBackground;\n"
    "uniform vec3 uHaze;\n"
    "uniform float uDark;\n"
    "uniform float uFrame;\n"
    "uniform vec2 uResolution;\n"
    "in vec2 vUv;\n"
    "out vec4 o;\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "void main() {\n"
    "  vec2 v = vUv - 0.5;\n"
    "  vec3 c = uBackground;\n"
    "  if (uDark > 0.5) {\n"
    "    // The faintest lift where the rain is, and a darker rim.\n"
    "    float lift = exp(-dot(v * vec2(1.0, 1.5), v * vec2(1.0, 1.5)) * 3.0);\n"
    "    c += uHaze * 0.035 * lift;\n"
    "    c *= 1.0 - 0.45 * smoothstep(0.2, 1.0, dot(v, v) * 2.0);\n"
    "  } else {\n"
    "    float tooth = hash(floor(gl_FragCoord.xy * 0.5)) - 0.5;\n"
    "    c *= 1.0 + 0.018 * tooth;\n"
    "    c *= 1.0 - 0.1 * smoothstep(0.25, 1.0, dot(v, v) * 2.0);\n"
    "  }\n"
    "  c += (hash(gl_FragCoord.xy + mod(uFrame, 61.0) * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n";

static const char *POINT_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aPoint;   // x, y (columns), diameter (columns), tone\n"
    "layout(location = 1) in float aAlpha;\n"
    "uniform vec2 uK;        // columns -> clip\n"
    "uniform vec2 uOrigin;   // x at the centre of the window, y at its bottom\n"
    "uniform float uPixels;  // device pixels per column\n"
    "uniform float uGrow;\n"
    "uniform float uMinimum;\n"
    "uniform float uCompensate;\n"
    "out float vTone;\n"
    "out float vAlpha;\n"
    "out float vSize;\n"
    "void main() {\n"
    "  gl_Position = vec4((aPoint.x - uOrigin.x) * uK.x, (uOrigin.y - aPoint.y) * uK.y - 1.0, 0.0, 1.0);\n"
    "  float d = aPoint.z * uPixels * uGrow;\n"
    "  float size = max(d, uMinimum);\n"
    "  gl_PointSize = size;\n"
    "  vSize = size;\n"
    "  vTone = aPoint.w;\n"
    "  // A point clamped to the smallest size keeps its light, not its area.\n"
    "  vAlpha = aAlpha * mix(1.0, min(1.0, (d * d) / (size * size) + 0.35), uCompensate);\n"
    "}\n";

static const char *POINT_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uDark;\n"
    "uniform int uMode;      // 0 = light, 1 = bead, 2 = the body the beads lie in\n"
    "uniform float uGain;\n"
    "in float vTone;\n"
    "in float vAlpha;\n"
    "in float vSize;\n"
    "out vec4 o;\n"
    "vec3 ramp(float t) {\n"
    "  return texture(uLut, vec2(mix(0.02, 0.98, clamp(t, 0.0, 1.0)), 0.5)).rgb;\n"
    "}\n"
    "void main() {\n"
    "  vec2 q = gl_PointCoord * 2.0 - 1.0;\n"
    "  float r2 = dot(q, q);\n"
    "  if (uMode == 0) {\n"
    "    float f = max(0.0, 1.0 - r2);\n"
    "    float a = min(1.0, vAlpha * uGain) * f * f;\n"
    "    vec3 c = ramp(vTone);\n"
    "    o = uDark > 0.5 ? vec4(c * a, 1.0) : vec4(mix(vec3(1.0), c, a), 1.0);\n"
    "  } else {\n"
    "    // A bead at rest: a disc lit from the upper left.\n"
    "    // Too small to be told apart, the beads run together into one body.\n"
    "    float resolved = uMode == 2 ? 0.0 : clamp((vSize - 4.0) / 3.0, 0.0, 1.0);\n"
    "    float blob = max(0.0, 1.0 - r2);\n"
    "    float edge = mix(min(1.0, 1.6 * blob * blob), 1.0 - smoothstep(1.0 - 2.4 / vSize, 1.0, sqrt(r2)), resolved);\n"
    "    float light = 0.5 * (-q.x - q.y) / 1.414;\n"
    "    float lit = 1.0 + resolved * (uDark > 0.5 ? 0.3 * light + 0.35 * pow(max(0.0, 1.0 - length(q + vec2(0.34))), 3.0) : -0.25 * light);\n"
    "    vec3 c = ramp(uDark > 0.5 ? vTone * lit : vTone / lit);\n"
    "    if (uDark > 0.5) c *= 0.8 + 0.2 * lit;\n"
    "    float a = edge * vAlpha * (uMode == 2 ? 0.7 : 1.0);\n"
    "    o = vec4(c * a, a);\n"
    "  }\n"
    "}\n";

static const char *LINE_VERTEX =
    "#version 300 es\n"
    "precision highp float;\n"
    "layout(location = 0) in vec4 aSegment;  // ax, ay, bx, by (columns)\n"
    "layout(location = 1) in vec2 aLook;     // tone, alpha\n"
    "uniform vec2 uK;\n"
    "uniform vec2 uOrigin;\n"
    "uniform vec2 uResolution;\n"
    "uniform float uWidth;   // device pixels\n"
    "out float vAcross;\n"
    "out float vTone;\n"
    "out float vAlpha;\n"
    "void main() {\n"
    "  int id = gl_VertexID;\n"
    "  float end = (id == 1 || id == 2 || id == 4) ? 1.0 : 0.0;\n"
    "  float side = (id == 2 || id == 4 || id == 5) ? 1.0 : -1.0;\n"
    "  vec2 a = vec2((aSegment.x - uOrigin.x) * uK.x, (uOrigin.y - aSegment.y) * uK.y - 1.0);\n"
    "  vec2 b = vec2((aSegment.z - uOrigin.x) * uK.x, (uOrigin.y - aSegment.w) * uK.y - 1.0);\n"
    "  vec2 pa = a * 0.5 * uResolution;\n"
    "  vec2 pb = b * 0.5 * uResolution;\n"
    "  vec2 d = pb - pa;\n"
    "  float len = max(length(d), 1e-4);\n"
    "  d /= len;\n"
    "  vec2 n = vec2(-d.y, d.x);\n"
    "  float half_ = 0.5 * uWidth + 1.0;\n"
    "  vec2 p = mix(pa, pb, end) + n * side * half_ + d * (end * 2.0 - 1.0) * 0.2 * uWidth;\n"
    "  gl_Position = vec4(p / (0.5 * uResolution), 0.0, 1.0);\n"
    "  vAcross = side * half_ / (0.5 * uWidth);\n"
    "  vTone = aLook.x;\n"
    "  vAlpha = aLook.y;\n"
    "}\n";

static const char *LINE_FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uDark;\n"
    "uniform float uGain;\n"
    "uniform float uSoft;\n"
    "in float vAcross;\n"
    "in float vTone;\n"
    "in float vAlpha;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  float x = abs(vAcross);\n"
    "  // A hard thread, or (uSoft) its glow.\n"
    "  float f = mix(1.0 - smoothstep(0.55, 1.25, x), max(0.0, 1.0 - x * x) * max(0.0, 1.0 - x * x), uSoft);\n"
    "  float a = min(1.0, vAlpha * uGain) * f;\n"
    "  vec3 c = texture(uLut, vec2(mix(0.02, 0.98, clamp(vTone, 0.0, 1.0)), 0.5)).rgb;\n"
    "  o = uDark > 0.5 ? vec4(c * a, 1.0) : vec4(mix(vec3(1.0), c, a), 1.0);\n"
    "}\n";

#define STATEMENT \
    "Francis Galton built his board in the 1870s to show an audience something he found hard to " \
    "believe himself: that disorder, piled high enough, has a shape. Shot dropped through rows " \
    "of pins is knocked left or right at each one, for no reason anyone could give, and the " \
    "heap at the bottom is the same curve every time. “It reigns with serenity and in complete " \
    "self-effacement amidst the wildest confusion,” he wrote of it. This piece is about the " \
    "distance between the two halves of that sentence. Above, each bead makes its decisions " \
    "alone, and no bead’s path tells you anything; the fans worn into the board are simply " \
    "every way that was taken lately, and at each pin the way that was not. Below, the same " \
    "beads lie still in a curve that de Moivre had already computed in 1733, for gamblers, a " \
    "century and a half before anyone poured shot to see it. A choice between two things, made " \
    "without knowledge and often enough, stops looking like choice at all."

/* ───────────────────────────── galton.ts ───────────────────────────── */

#define ROW_PITCH 0.55
#define MIN_ROWS 8
#define MAX_ROWS 64
#define MAX_SRC 13
#define POOL 16384
#define ENTRY_ROWS 1.6
#define ENTRY_HOPS 1.4
#define HOP_ARC 0.42
#define DROP_SPEED 1.2
#define DROP_PULL 0.012
#define DROP_DRIFT 26
#define FRESH_HALF_LIFE 55
#define GHOST_HALF_LIFE 150
#define PIN_HALF_LIFE 14
#define SLOW_EVERY 16
#define LN2 0.6931471805599453
#define ACTIVE 0.62
#define RAMP 0.14
#define TRICKLE 0.03
#define CENTRE_FLOOR 0.45
#define HEAP_FRACTION 0.62
#define HEAP_ROOM 1.08
#define TWO32 4294967296.0

static uint32_t g_mix32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

static uint32_t g_coin(uint32_t seed, uint64_t bead, uint32_t row) {
  uint32_t lo = (uint32_t)bead;
  uint32_t hi = (uint32_t)(bead >> 32);
  uint32_t h = g_mix32(seed ^ ((lo + 1u) * 0x9e3779b1u));
  h = g_mix32(h + (row + 1u) * 0x85ebca77u + hi * 0xc2b2ae3du);
  return h;
}

static double g_threshold(double p) {
  double t = floor(p * TWO32 + 0.5);
  return fmin(TWO32, fmax(0, t));
}

static double g_unit(uint32_t seed, uint64_t a, uint32_t b) {
  return ((double)g_coin(seed ^ 0x51ed270bu, a, b + 0x400u) + 0.5) / TWO32;
}

static double g_fair_peak(int n) {
  double out[MAX_ROWS + 1];
  memset(out, 0, sizeof out);
  out[0] = 1;
  for (int r = 0; r < n; r++) {
    for (int k = r + 1; k >= 1; k--) out[k] = 0.5 * out[k] + 0.5 * out[k - 1];
    out[0] *= 0.5;
  }
  double best = 0;
  for (int k = 0; k <= n; k++)
    if (out[k] > best) best = out[k];
  return best;
}

static double g_scatter(uint32_t j, double spread) {
  double u = ((double)(j * 2654435769u) + 0.5) / TWO32;
  double tent = u < 0.5 ? sqrt(2 * u) - 1 : 1 - sqrt(2 * (1 - u));
  return (1 - spread) * (u - 0.5) + spread * tent;
}

static double g_activity(double phase) {
  double u;
  if (phase < RAMP) u = phase / RAMP;
  else if (phase < ACTIVE - RAMP) return 1;
  else if (phase < ACTIVE) u = (ACTIVE - phase) / RAMP;
  else return 0;
  return u * u * (3 - 2 * u);
}

static double g_decay(double half_life, int doublings) {
  double f = fmax(0, 1 - LN2 / half_life);
  for (int i = 0; i < doublings; i++) f *= f;
  return f;
}

typedef struct { double p, spread, rain, hop, memory; } BoardOptions;

typedef struct {
  uint32_t seed;
  int rows, sources, beads, capacity;
  double sub, grain;
  int half, width;
  double left;
  int columns;
  double exitY, floorY, fullHeight;
  int ceiling;
  int sourceX2[MAX_SRC], sourceRow[MAX_SRC], sourceDepth[MAX_SRC];
  double sourcePeriod[MAX_SRC], sourceOffset[MAX_SRC], sourceFloor[MAX_SRC], sourceShare[MAX_SRC];
  double owed[MAX_SRC];

  double step;
  uint64_t released;
  double landed;
  int recording;

  float *fresh, *worn, *ghost, *pins, *falls;
  int nedges, npins, nfalls;

  int count;
  uint64_t *beadId;
  uint8_t *beadSource;
  uint32_t *beadLo, *beadHi;
  int16_t *beadHop, *beadK;
  double *beadNext, *beadDur;
  int32_t *beadColumn;
  double *beadShift;

  int32_t *ringColumn;
  double *ringStep;
  int head, size, kept;
  int32_t *heights;
  float *sink;
  uint32_t *arrivals;

  BoardOptions options;
  double thr;
  double freshDecay, ghostDecay, pinDecay, sinkDecay, wornDecay;
  double window;
} Board;

static void board_configure(Board *b, const BoardOptions *o) {
  b->options = *o;
  b->thr = g_threshold(o->p);
  b->freshDecay = g_decay(FRESH_HALF_LIFE, 1);
  b->ghostDecay = g_decay(GHOST_HALF_LIFE, 1);
  b->pinDecay = g_decay(PIN_HALF_LIFE, 1);
  b->sinkDecay = g_decay(5, 1);
  b->wornDecay = g_decay(fmax(60, o->memory), 4);
  b->window = b->beads / fmax(1e-6, o->rain);
}

static int js_round(double x) { return (int)floor(x + 0.5); }

static void board_init(Board *b, uint32_t seed, const BoardOptions *o, double lrows, double lsources,
                       double lbeads) {
  memset(b, 0, sizeof *b);
  b->seed = seed;
  int rows = js_round(lrows);
  if (rows < MIN_ROWS) rows = MIN_ROWS;
  if (rows > MAX_ROWS) rows = MAX_ROWS;
  int sources = js_round(lsources);
  if (sources < 1) sources = 1;
  if (sources > MAX_SRC) sources = MAX_SRC;
  int beads = js_round(lbeads);
  if (beads < 16) beads = 16;
  b->rows = rows;
  b->sources = sources;
  b->beads = beads;
  b->capacity = (int)ceil(sources * beads * 1.02) + 64;

  double target = HEAP_FRACTION * rows * ROW_PITCH;
  double hexagonal = 2 / sqrt(3);
  double peak = g_fair_peak(rows);
  b->sub = fmax(1.5, sqrt((hexagonal * beads * peak) / target));
  b->grain = hexagonal / b->sub;
  b->fullHeight = (beads * peak * b->grain) / b->sub;
  double p = fmin(0.9, fmax(0.1, o->p));
  double rough = 3 / sqrt(beads * peak);
  double room = ((HEAP_ROOM + rough) * b->fullHeight) / sqrt(4 * p * (1 - p)) + 1.5;
  b->exitY = rows * ROW_PITCH;
  b->floorY = b->exitY + room;
  b->ceiling = (int)fmax(1, floor((room - 1) / b->grain));

  double sigma = sqrt(rows) / 2;
  int right = 0, leftward = 0;
  double reach = rows / 2.0;
  for (int s = 0; s < sources; s++) {
    int x = 0, row = 0;
    if (s > 0) {
      int gap = js_round((3.4 + 3.0 * g_unit(b->seed, (uint64_t)s, 1)) * sigma);
      if (gap < 3) gap = 3;
      if (s & 1) x = right += gap;
      else x = -(leftward += gap);
      double u = g_unit(b->seed, (uint64_t)s, 2);
      row = (int)floor(u * u * 0.62 * rows);
    }
    int depth = rows - row;
    b->sourceX2[s] = 2 * x + (row & 1);
    b->sourceRow[s] = row;
    b->sourceDepth[s] = depth;
    double period = 18000 + floor(g_unit(b->seed, (uint64_t)s, 3) * 28800);
    b->sourcePeriod[s] = period;
    b->sourceOffset[s] = floor(g_unit(b->seed, (uint64_t)s, 4) * period);
    b->sourceFloor[s] = s == 0 ? CENTRE_FLOOR : TRICKLE;
    b->sourceShare[s] = sqrt((double)depth / rows);
    reach = fmax(reach, abs(x) + 0.5 + depth / 2.0);
  }
  b->half = (int)ceil(reach) + 2;
  b->width = 2 * b->half + 1;
  b->left = -b->half - 1.5;
  b->columns = (int)ceil((2 * b->half + 4) * b->sub) + 2;

  b->nedges = rows * b->width * 2;
  b->npins = rows * b->width;
  b->nfalls = b->width + 2;
  b->fresh = calloc(b->nedges, sizeof(float));
  b->worn = calloc(b->nedges, sizeof(float));
  b->ghost = calloc(b->nedges, sizeof(float));
  b->pins = calloc(b->npins, sizeof(float));
  b->falls = calloc(b->nfalls, sizeof(float));

  b->beadId = calloc(POOL, sizeof(uint64_t));
  b->beadSource = calloc(POOL, 1);
  b->beadLo = calloc(POOL, sizeof(uint32_t));
  b->beadHi = calloc(POOL, sizeof(uint32_t));
  b->beadHop = calloc(POOL, sizeof(int16_t));
  b->beadK = calloc(POOL, sizeof(int16_t));
  b->beadNext = calloc(POOL, sizeof(double));
  b->beadDur = calloc(POOL, sizeof(double));
  b->beadColumn = calloc(POOL, sizeof(int32_t));
  b->beadShift = calloc(POOL, sizeof(double));

  b->ringColumn = calloc(b->capacity, sizeof(int32_t));
  b->ringStep = calloc(b->capacity, sizeof(double));
  b->heights = calloc(b->columns, sizeof(int32_t));
  b->sink = calloc(b->columns, sizeof(float));
  b->arrivals = calloc(b->width + 2, sizeof(uint32_t));

  b->recording = 1;
  board_configure(b, o);
}

static void board_free(Board *b) {
  free(b->fresh); free(b->worn); free(b->ghost); free(b->pins); free(b->falls);
  free(b->beadId); free(b->beadSource); free(b->beadLo); free(b->beadHi); free(b->beadHop);
  free(b->beadK); free(b->beadNext); free(b->beadDur); free(b->beadColumn); free(b->beadShift);
  free(b->ringColumn); free(b->ringStep); free(b->heights); free(b->sink); free(b->arrivals);
  memset(b, 0, sizeof *b);
}

static void board_expire(Board *b) {
  int old = b->ringColumn[b->head];
  if (old >= 0) {
    b->heights[old]--;
    b->sink[old] += 1;
    b->kept--;
  }
  b->head = (b->head + 1) % b->capacity;
  b->size--;
}

static double board_activity_of(const Board *b, int s, double t) {
  double period = b->sourcePeriod[s];
  double phase = fmod(t + b->sourceOffset[s], period) / period;
  double fl = b->sourceFloor[s];
  return fl + (1 - fl) * g_activity(phase);
}

static int board_pin_index(const Board *b, int row, int x2) {
  return row * b->width + ((x2 - (row & 1)) >> 1) + b->half;
}
static int board_bin_index(const Board *b, int x2) {
  return ((x2 - (b->rows & 1)) >> 1) + b->half + 1;
}
static double board_bin_x(const Board *b, int bin) {
  return bin - 1 - b->half + (b->rows & 1) / 2.0;
}
static int board_column_at(const Board *b, double x) {
  double c = floor((x - b->left) * b->sub);
  if (c > b->columns - 1) c = b->columns - 1;
  if (c < 0) c = 0;
  return (int)c;
}
static double board_grain_y(const Board *b, int column, int index) {
  return b->floorY - (index + 0.5 + 0.5 * (column & 1)) * b->grain;
}

static void board_release(Board *b, int s) {
  if (b->count >= POOL) return;
  int i = b->count++;
  uint64_t id = b->released++;
  int depth = b->sourceDepth[s];
  uint32_t lo = 0, hi = 0;
  for (int d = 0; d < depth; d++) {
    if ((double)g_coin(b->seed, id, (uint32_t)d) < b->thr) {
      if (d < 32) lo |= 1u << d;
      else hi |= 1u << (d - 32);
    }
  }
  double dur = b->options.hop * (0.86 + 0.28 * g_unit(b->seed, id, 1));
  b->beadId[i] = id;
  b->beadSource[i] = (uint8_t)s;
  b->beadLo[i] = lo;
  b->beadHi[i] = hi;
  b->beadHop[i] = -1;
  b->beadK[i] = 0;
  b->beadDur[i] = dur;
  b->beadNext[i] = b->step + g_unit(b->seed, id, 2) + ENTRY_HOPS * dur;
}

static int board_bit(const Board *b, int i, int d) {
  return d < 32 ? (b->beadLo[i] >> d) & 1 : (b->beadHi[i] >> (d - 32)) & 1;
}

static void board_aim(Board *b, int i) {
  int s = b->beadSource[i];
  int depth = b->sourceDepth[s];
  int x2 = b->sourceX2[s] + 2 * b->beadK[i] - depth;
  int bin = board_bin_index(b, x2);
  if (b->recording) b->falls[bin] += 1;
  double shift = g_scatter(b->arrivals[bin]++, b->options.spread);
  double column = floor((x2 / 2.0 + shift - b->left) * b->sub);
  b->beadShift[i] = shift;
  if (column > b->columns - 1) column = b->columns - 1;
  if (column < 0) column = 0;
  b->beadColumn[i] = (int32_t)column;
}

static void board_land(Board *b, int i) {
  int column = b->beadColumn[i];
  int capacity = b->capacity;
  if (b->heights[column] >= b->ceiling) {
    for (int q = 0; q < b->size; q++) {
      int at = (b->head + q) % capacity;
      if (b->ringColumn[at] == column) {
        b->ringColumn[at] = -1;
        b->heights[column]--;
        b->sink[column] += 1;
        b->kept--;
        break;
      }
    }
  }
  if (b->size == capacity) board_expire(b);
  int at = (b->head + b->size) % capacity;
  b->ringColumn[at] = column;
  b->ringStep[at] = b->step;
  b->size++;
  b->kept++;
  b->heights[column]++;
  b->landed++;
  int last = --b->count;
  if (i != last) {
    b->beadId[i] = b->beadId[last];
    b->beadSource[i] = b->beadSource[last];
    b->beadLo[i] = b->beadLo[last];
    b->beadHi[i] = b->beadHi[last];
    b->beadHop[i] = b->beadHop[last];
    b->beadK[i] = b->beadK[last];
    b->beadNext[i] = b->beadNext[last];
    b->beadDur[i] = b->beadDur[last];
    b->beadColumn[i] = b->beadColumn[last];
    b->beadShift[i] = b->beadShift[last];
  }
}

static double board_drop_y(const Board *b, int i, double tau) {
  double speed = (DROP_SPEED * ROW_PITCH) / b->beadDur[i];
  return b->exitY + speed * tau + 0.5 * DROP_PULL * tau * tau;
}

static void board_advance(Board *b) {
  double t = b->step;
  double rain = b->options.rain;
  for (int s = 0; s < b->sources; s++) {
    b->owed[s] += rain * b->sourceShare[s] * board_activity_of(b, s, t);
    while (b->owed[s] >= 1) {
      b->owed[s] -= 1;
      board_release(b, s);
    }
  }

  int recording = b->recording;
  double landed_before = b->landed;
  for (int i = 0; i < b->count; i++) {
    int s = b->beadSource[i];
    int depth = b->sourceDepth[s];
    int hop = b->beadHop[i];
    while (hop < depth && t >= b->beadNext[i]) {
      int row = b->sourceRow[s] + hop;
      if (hop >= 0) {
        int right = board_bit(b, i, hop);
        if (recording) {
          int x2 = b->sourceX2[s] + 2 * b->beadK[i] - hop;
          int e = board_pin_index(b, row, x2) * 2;
          b->fresh[e + right] += 1;
          b->worn[e + right] += 1;
          b->ghost[e + 1 - right] += 1;
        }
        b->beadK[i] += (int16_t)right;
      }
      hop++;
      b->beadHop[i] = (int16_t)hop;
      if (hop < depth) {
        if (recording) {
          int x2 = b->sourceX2[s] + 2 * b->beadK[i] - hop;
          b->pins[board_pin_index(b, row + 1, x2)] += 1;
        }
        b->beadNext[i] += b->beadDur[i];
      } else {
        board_aim(b, i);
      }
    }
    if (hop >= depth) {
      int column = b->beadColumn[i];
      if (board_drop_y(b, i, t - b->beadNext[i]) >= board_grain_y(b, column, b->heights[column])) {
        board_land(b, i);
        i--;
      }
    }
  }

  double leaving = 4 + 2 * (b->landed - landed_before);
  while (b->size > 0 && leaving-- > 0 && t - b->ringStep[b->head] > b->window) board_expire(b);

  b->step = t + 1;
  long st = (long)b->step;
  if ((st & 1) == 0) {
    double k = b->sinkDecay;
    for (int c = 0; c < b->columns; c++) b->sink[c] = (float)(b->sink[c] * k);
    if (recording) {
      double f = b->freshDecay, g = b->ghostDecay, q = b->pinDecay;
      for (int e = 0; e < b->nedges; e++) {
        b->fresh[e] = (float)(b->fresh[e] * f);
        b->ghost[e] = (float)(b->ghost[e] * g);
      }
      for (int e = 0; e < b->npins; e++) b->pins[e] = (float)(b->pins[e] * q);
    }
  }
  if (recording && st % SLOW_EVERY == 0) {
    double w = b->wornDecay;
    for (int e = 0; e < b->nedges; e++) b->worn[e] = (float)(b->worn[e] * w);
    for (int e = 0; e < b->nfalls; e++) b->falls[e] = (float)(b->falls[e] * w);
  }
}

static void board_prelude(Board *b, long steps, long trails) {
  b->recording = 0;
  for (long i = 0; i < steps; i++) {
    if (steps - i <= trails) b->recording = 1;
    board_advance(b);
  }
  b->recording = 1;
}

static void board_position(const Board *b, int i, double time, double *ox, double *oy, double *presence) {
  int s = b->beadSource[i];
  int depth = b->sourceDepth[s];
  int hop = b->beadHop[i];
  double dur = b->beadDur[i];
  double x0 = (b->sourceX2[s] + 2 * b->beadK[i] - (hop > 0 ? hop : 0)) / 2.0;
  *presence = 1;
  if (hop < 0) {
    double span = ENTRY_HOPS * dur;
    double u = fmin(1, fmax(0, (time - (b->beadNext[i] - span)) / span));
    *ox = x0;
    *oy = (b->sourceRow[s] - ENTRY_ROWS * (1 - u * u)) * ROW_PITCH;
    *presence = u * u;
  } else if (hop < depth) {
    double u = fmin(1, fmax(0, (time - (b->beadNext[i] - dur)) / dur));
    *ox = x0 + (board_bit(b, i, hop) ? 0.5 : -0.5) * u;
    *oy = (b->sourceRow[s] + hop + u - HOP_ARC * 4 * u * (1 - u)) * ROW_PITCH;
  } else {
    double tau = fmax(0, time - b->beadNext[i]);
    double u = fmin(1, tau / DROP_DRIFT);
    int column = b->beadColumn[i];
    *ox = x0 + b->beadShift[i] * u * (2 - u);
    *oy = fmin(board_drop_y(b, i, tau), board_grain_y(b, column, b->heights[column]));
  }
}

/* ───────────────────────────── artwork.ts ──────────────────────────── */

#define HOP_STEPS 8
#define SKY 2.4
#define LIFT 0.13
#define SWAY_PERIOD 409
#define STRATA 9
#define ARC 5
#define SPUR 2
#define FLOATS_PER_POINT 5
#define FLOATS_PER_LINE 6

typedef struct {
  float *data;
  int length, cap, stride;
} Instances;

static void inst_init(Instances *in, int stride, int capacity) {
  in->stride = stride;
  in->cap = stride * capacity;
  in->data = malloc(sizeof(float) * in->cap);
  in->length = 0;
}
static void inst_reserve(Instances *in, int count) {
  int need = in->length + count * in->stride;
  if (need <= in->cap) return;
  int grown = need > in->cap * 2 ? need : in->cap * 2;
  in->data = realloc(in->data, sizeof(float) * grown);
  in->cap = grown;
}
static int inst_count(const Instances *in) { return in->length / in->stride; }

static const ParamDef PARAMS[] = {
    {"rows", P_NUM, 40},      {"bias", P_NUM, 0.5},     {"sources", P_NUM, 13},
    {"beads", P_NUM, 2500},   {"rain", P_NUM, 14},      {"tempo", P_NUM, 1},
    {"scatter", P_NUM, 1},    {"memory", P_NUM, 30},    {"ghosts", P_NUM, 1},
    {"pins", P_NUM, 1},       {"strata", P_NUM, 1},     {"palette", P_STR, 0, "glacier"},
    {"glow", P_NUM, 1},
};

static const RefDef REFS[] = {
    {290000, ""},
    {290000, "sources=1 rows=64 beads=12000 rain=60 palette=silver"},
    {290000, "bias=0.32 palette=rose"},
    {290000, "rows=12 beads=500 rain=4 sources=7"},
    {290000, "palette=ink"},
    {290000, "rows=56 sources=5 beads=8000 rain=40 palette=aurora pins=0"},
};

typedef struct {
  const ArtCtx *ctx;
  GLuint bgProg, pointProg, lineProg, lut;
  GLuint pointVao, lineVao, pointBuf, lineBuf;
  GLsizeiptr pointBytes, lineBytes;
  Board board;
  long owed;
  double swayPhase;
  float background[3], haze[3];
  int dark;
  Instances worn, threads, veil, pinPoints, grains, beads;
  int32_t *ranks;
  float hopU[ARC + 1], hopV[ARC + 1];
  /* uniforms */
  GLint b_bg, b_haze, b_dark, b_frame, b_res;
  GLint p_lut, p_dark, p_k, p_origin, p_pixels, p_mode, p_comp, p_grow, p_min, p_gain;
  GLint l_lut, l_dark, l_k, l_origin, l_res, l_width, l_gain, l_soft;
} State;

static BoardOptions options_of(const Params *p) {
  BoardOptions o;
  o.p = P_num(p, "bias");
  o.spread = P_num(p, "scatter");
  o.rain = P_num(p, "rain") / 60;
  o.hop = HOP_STEPS;
  o.memory = P_num(p, "memory") * 60;
  return o;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;

  for (int k = 0; k <= ARC; k++) {
    float u = (float)k / ARC;
    s->hopU[k] = u;
    s->hopV[k] = (float)(u - HOP_ARC * 4 * u * (1 - u));
  }

  s->bgProg = ss_program(SS_FULLSCREEN_VERTEX, BACKGROUND);
  s->pointProg = ss_program(POINT_VERTEX, POINT_FRAGMENT);
  s->lineProg = ss_program(LINE_VERTEX, LINE_FRAGMENT);
#define U(field, prog, name) s->field = glGetUniformLocation(s->prog, name)
  U(b_bg, bgProg, "uBackground"); U(b_haze, bgProg, "uHaze"); U(b_dark, bgProg, "uDark");
  U(b_frame, bgProg, "uFrame"); U(b_res, bgProg, "uResolution");
  U(p_lut, pointProg, "uLut"); U(p_dark, pointProg, "uDark"); U(p_k, pointProg, "uK");
  U(p_origin, pointProg, "uOrigin"); U(p_pixels, pointProg, "uPixels"); U(p_mode, pointProg, "uMode");
  U(p_comp, pointProg, "uCompensate"); U(p_grow, pointProg, "uGrow"); U(p_min, pointProg, "uMinimum");
  U(p_gain, pointProg, "uGain");
  U(l_lut, lineProg, "uLut"); U(l_dark, lineProg, "uDark"); U(l_k, lineProg, "uK");
  U(l_origin, lineProg, "uOrigin"); U(l_res, lineProg, "uResolution"); U(l_width, lineProg, "uWidth");
  U(l_gain, lineProg, "uGain"); U(l_soft, lineProg, "uSoft");
#undef U

  glGenVertexArrays(1, &s->pointVao);
  glGenBuffers(1, &s->pointBuf);
  glBindVertexArray(s->pointVao);
  glBindBuffer(GL_ARRAY_BUFFER, s->pointBuf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 20, (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, 20, (void *)16);

  glGenVertexArrays(1, &s->lineVao);
  glGenBuffers(1, &s->lineBuf);
  glBindVertexArray(s->lineVao);
  glBindBuffer(GL_ARRAY_BUFFER, s->lineBuf);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, 24, (void *)0);
  glVertexAttribDivisor(0, 1);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, 24, (void *)16);
  glVertexAttribDivisor(1, 1);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  s->pointBytes = s->lineBytes = 0;

  /* applyPalette */
  const Palette *pal = ss_palette(P_str(p, "palette"));
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;
  uint8_t lut[256 * 4];
  ss_ramp_texture(pal->stops, pal->nstops, 256, lut);
  int hi = (int)floor(0.3 * 255 + 0.5) * 4;
  for (int k = 0; k < 3; k++) s->haze[k] = lut[hi + k] / 255.0f;
  s->lut = ss_texture(256, 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, lut);

  inst_init(&s->worn, FLOATS_PER_LINE, 4096);
  inst_init(&s->threads, FLOATS_PER_LINE, 4096);
  inst_init(&s->veil, FLOATS_PER_LINE, 512);
  inst_init(&s->pinPoints, FLOATS_PER_POINT, 4096);
  inst_init(&s->grains, FLOATS_PER_POINT, 16384);
  inst_init(&s->beads, FLOATS_PER_POINT, 2048);

  /* reset */
  BoardOptions o = options_of(p);
  Board *b = &s->board;
  board_init(b, ctx->seed, &o, P_num(p, "rows"), P_num(p, "sources"), P_num(p, "beads"));
  double fall = (b->rows + 4) * HOP_STEPS * 1.2 + 240;
  board_prelude(b, (long)ceil(b->window + fall), (long)ceil(3 * o.memory + 900));
  s->ranks = calloc(b->columns, sizeof(int32_t));
  s->swayPhase = (ctx->seed % 4096) / 4096.0;
  s->owed = 0;
}

static void update(void *vs, const Frame *f) {
  State *s = vs;
  (void)f;
  s->owed += js_round(P_num(&s->ctx->params, "tempo") * 1024);
  long steps = s->owed >> 10;
  s->owed -= steps << 10;
  for (long i = 0; i < steps; i++) board_advance(&s->board);
}

static void build(State *s, double time, double centre, double span) {
  const Params *p = &s->ctx->params;
  Board *board = &s->board;
  int rows = board->rows, width = board->width, half = board->half;
  const float *wornHeat = board->worn, *fresh = board->fresh, *ghost = board->ghost, *pinHeat = board->pins;
  int low = s->ctx->quality == Q_LOW;
  double ghosts = low ? 0 : P_num(p, "ghosts");
  double pinLight = P_num(p, "pins");
  double xMin = centre - span / 2 - 1;
  double xMax = centre + span / 2 + 1;

  BoardOptions options = options_of(p);
  double busiest = fmax(4, (options.rain * options.memory) / (2 * LN2));
  double scale = 1 / busiest;

  Instances *worn = &s->worn, *threads = &s->threads, *pins = &s->pinPoints;
  worn->length = 0;
  threads->length = 0;
  pins->length = 0;
  const float *HU = s->hopU, *HV = s->hopV;

  for (int r = 0; r < rows; r++) {
    double odd = (r & 1) / 2.0;
    int jMin = (int)fmax(0, floor(xMin + half - odd));
    int jMax = (int)fmin(width - 1, ceil(xMax + half - odd));
    if (jMax < jMin) continue;
    int n = jMax - jMin + 1;
    inst_reserve(worn, 2 * ARC * n);
    inst_reserve(threads, 2 * SPUR * n);
    for (int j = jMin; j <= jMax; j++) {
      int e = (r * width + j) * 2;
      double x = j - half + odd;
      for (int side = 0; side < 2; side++) {
        double w = wornHeat[e + side];
        double fr = fresh[e + side];
        double dx = side ? 0.5 : -0.5;
        if (w > 0.02 || fr > 0.02) {
          double v = fmin(1, w * scale);
          double lasting = fmin(1, w) * (0.03 + 1.25 * v * (1 - 0.5 * v));
          double recent = fmin(1, fr) * 0.16;
          double alpha = lasting + recent;
          double tone = ((0.14 + 0.62 * sqrt(v)) * lasting + 0.62 * recent) / alpha;
          float *d = worn->data;
          int o = worn->length;
          for (int k = 0; k < ARC; k++) {
            d[o++] = (float)(x + dx * HU[k]);
            d[o++] = (float)((r + HV[k]) * ROW_PITCH - LIFT);
            d[o++] = (float)(x + dx * HU[k + 1]);
            d[o++] = (float)((r + HV[k + 1]) * ROW_PITCH - LIFT);
            d[o++] = (float)tone;
            d[o++] = (float)alpha;
          }
          worn->length = o;
        }
        double g = ghost[e + side];
        if (ghosts > 0 && g > 0.03) {
          float *d = threads->data;
          int o = threads->length;
          for (int k = 0; k < SPUR; k++) {
            d[o++] = (float)(x + dx * HU[k]);
            d[o++] = (float)((r + HV[k]) * ROW_PITCH - LIFT);
            d[o++] = (float)(x + dx * HU[k + 1]);
            d[o++] = (float)((r + HV[k + 1]) * ROW_PITCH - LIFT);
            d[o++] = 0.4f;
            d[o++] = (float)(fmin(1, g) * 0.3 * ghosts * (1 - (double)k / SPUR));
          }
          threads->length = o;
        }
      }
    }
  }

  /* The veil under the last row. */
  Instances *veil = &s->veil;
  veil->length = 0;
  {
    inst_reserve(veil, board->nfalls);
    float *d = veil->data;
    int o = 0;
    double full = 1 / (2 * busiest * g_fair_peak(rows));
    for (int bn = 0; bn < board->nfalls; bn++) {
      double f = board->falls[bn];
      if (f < 0.05) continue;
      double x = board_bin_x(board, bn);
      if (x < xMin || x > xMax) continue;
      int column = board_column_at(board, x);
      double v = fmin(1.5, f * full);
      d[o++] = (float)x;
      d[o++] = (float)(board->exitY - LIFT);
      d[o++] = (float)x;
      d[o++] = (float)board_grain_y(board, column, board->heights[column]);
      d[o++] = (float)(0.3 + 0.2 * v);
      d[o++] = (float)(0.2 * v);
    }
    veil->length = o;
  }

  /* Pins. */
  {
    int jLo = (int)floor(xMin) - 1;
    int jHi = (int)ceil(xMax) + 1;
    inst_reserve(pins, rows * (jHi - jLo + 1));
    float *d = pins->data;
    int o = 0;
    for (int r = 0; r < rows; r++) {
      double odd = (r & 1) / 2.0;
      double y = r * ROW_PITCH;
      for (int jx = jLo; jx <= jHi; jx++) {
        int j = jx + half;
        double traffic = 0, hit = 0;
        if (j >= 0 && j < width) {
          int pi = r * width + j;
          traffic = fmin(1, sqrt(((double)wornHeat[pi * 2] + wornHeat[pi * 2 + 1]) * scale));
          hit = fmin(1, pinHeat[pi]);
        }
        double alpha = pinLight * (0.3 + 0.5 * traffic) + 0.6 * hit;
        if (alpha < 0.004) continue;
        d[o++] = (float)(jx + odd);
        d[o++] = (float)y;
        d[o++] = (float)(0.15 + 0.08 * hit);
        d[o++] = (float)(0.3 + 0.3 * traffic + 0.4 * hit);
        d[o++] = (float)alpha;
      }
    }
    pins->length = o;
  }

  /* The heap, oldest bead first. */
  int32_t *ranks = s->ranks;
  memset(ranks, 0, sizeof(int32_t) * board->columns);
  Instances *grains = &s->grains;
  grains->length = 0;
  inst_reserve(grains, board->size);
  {
    float *d = grains->data;
    int o = 0;
    int capacity = board->capacity, head = board->head, size = board->size;
    double now = board->step;
    double window = board->window;
    double strata = P_num(p, "strata");
    double stratum = window / STRATA;
    double cMin = floor((xMin - board->left) * board->sub) - 1;
    double cMax = ceil((xMax - board->left) * board->sub) + 1;
    for (int q = 0; q < size; q++) {
      int at = (head + q) % capacity;
      int c = board->ringColumn[at];
      if (c < 0) continue;
      int rank = ranks[c]++;
      if (c < cMin || c > cMax) continue;
      double landed = board->ringStep[at];
      double age = fmin(1, (now - landed) / window);
      int band = (int)((long long)floor(landed / stratum) & 1);
      double speck = ((double)(((uint32_t)((uint64_t)at * 2654435761ull)) >> 24) / 255 - 0.5) * 0.05;
      double young = fmax(0, 1 - (now - landed) / 50);
      double tone = 0.84 - 0.6 * age * (2 - age) + (band ? 0.1 : -0.1) * strata + speck;
      tone = fmax(0.04, tone) + (1 - tone) * young * 0.9;
      d[o++] = (float)(board->left + (c + 0.5) / board->sub);
      d[o++] = (float)(board->floorY - (rank + 0.5 + 0.5 * (c & 1) + board->sink[c]) * board->grain);
      d[o++] = (float)board->grain;
      d[o++] = (float)tone;
      d[o++] = 1;
    }
    grains->length = o;
  }

  /* Beads in flight. */
  Instances *beads = &s->beads;
  beads->length = 0;
  inst_reserve(beads, board->count);
  {
    float *d = beads->data;
    int o = 0;
    for (int i = 0; i < board->count; i++) {
      double x, y, presence;
      board_position(board, i, time, &x, &y, &presence);
      if (x < xMin || x > xMax) continue;
      d[o++] = (float)x;
      d[o++] = (float)(y - LIFT);
      d[o++] = (float)board->grain;
      d[o++] = 0.97f;
      d[o++] = (float)presence;
    }
    beads->length = o;
  }
}

static void upload(GLuint buf, GLsizeiptr *bytes, const Instances *src) {
  glBindBuffer(GL_ARRAY_BUFFER, buf);
  GLsizeiptr need = (GLsizeiptr)src->length * 4;
  if (need > *bytes) {
    *bytes = (GLsizeiptr)src->cap * 4;
    glBufferData(GL_ARRAY_BUFFER, *bytes, NULL, GL_DYNAMIC_DRAW);
  }
  if (need > 0) glBufferSubData(GL_ARRAY_BUFFER, 0, need, src->data);
}

static void light(const State *s) {
  if (s->dark) glBlendFunc(GL_ONE, GL_ONE);
  else glBlendFunc(GL_ZERO, GL_SRC_COLOR);
}

static void strokes(const State *s, const Instances *src, double width, double gain, double soft) {
  if (inst_count(src) == 0) return;
  glUniform1f(s->l_width, (float)width);
  glUniform1f(s->l_gain, (float)gain);
  glUniform1f(s->l_soft, (float)soft);
  glDrawArraysInstanced(GL_TRIANGLES, 0, 6, inst_count(src));
}

static void dots(const State *s, const Instances *src, int mode, double grow, double minimum, double gain) {
  if (inst_count(src) == 0) return;
  glUniform1i(s->p_mode, mode);
  glUniform1f(s->p_comp, mode == 0 ? 1.0f : 0.0f);
  glUniform1f(s->p_grow, (float)grow);
  glUniform1f(s->p_min, (float)minimum);
  glUniform1f(s->p_gain, (float)gain);
  glDrawArrays(GL_POINTS, 0, inst_count(src));
}

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  Board *board = &s->board;
  int pw = c->w, ph = c->h;
  double dpr = c->dpr;
  double seconds = f->time + f->alpha * f->dt;

  /* frame() */
  double tall = board->floorY + SKY;
  double across = 3.4 * sqrt(board->rows) + 5;
  double pixels = fmin(ph / tall, pw / across);
  double span = pw / pixels;
  double centre = fmin(2.2, 0.03 * span) * sin((s->swayPhase + seconds / SWAY_PERIOD) * M_PI * 2);

  double time = board->step + f->alpha * P_num(p, "tempo");
  build(s, time, centre, span);

  float dark = s->dark ? 1.0f : 0.0f;
  double glow = P_num(p, "glow");
  int low = c->quality == Q_LOW;
  float kx = (float)((2 * pixels) / pw);
  float ky = (float)((2 * pixels) / ph);

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, pw, ph);
  glDisable(GL_BLEND);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);

  glUseProgram(s->bgProg);
  glUniform3fv(s->b_bg, 1, s->background);
  glUniform3fv(s->b_haze, 1, s->haze);
  glUniform1f(s->b_dark, dark);
  glUniform1f(s->b_frame, (float)(f->frame % 61));
  glUniform2f(s->b_res, (float)pw, (float)ph);
  ss_fullscreen();

  glEnable(GL_BLEND);

  glUseProgram(s->lineProg);
  glUniform1i(s->l_lut, 0);
  glUniform1f(s->l_dark, dark);
  glUniform2f(s->l_k, kx, ky);
  glUniform2f(s->l_origin, (float)centre, (float)board->floorY);
  glUniform2f(s->l_res, (float)pw, (float)ph);
  glBindVertexArray(s->lineVao);
  light(s);
  double thread = fmax(1.1 * dpr, fmin(0.05 * pixels, 2.4 * dpr));
  upload(s->lineBuf, &s->lineBytes, &s->worn);
  if (!low && s->dark) strokes(s, &s->worn, thread * 8, 0.22 * glow, 1);
  strokes(s, &s->worn, thread, s->dark ? glow : 0.8, 0);
  upload(s->lineBuf, &s->lineBytes, &s->threads);
  strokes(s, &s->threads, thread * 0.9, s->dark ? glow : 0.9, 0);
  upload(s->lineBuf, &s->lineBytes, &s->veil);
  strokes(s, &s->veil, 2.1 * pixels, s->dark ? 0.8 * glow : 0.5, 1);

  glEnable(GL_PROGRAM_POINT_SIZE);
  glUseProgram(s->pointProg);
  glUniform1i(s->p_lut, 0);
  glUniform1f(s->p_dark, dark);
  glUniform2f(s->p_k, kx, ky);
  glUniform2f(s->p_origin, (float)centre, (float)board->floorY);
  glUniform1f(s->p_pixels, (float)pixels);
  glBindVertexArray(s->pointVao);
  upload(s->pointBuf, &s->pointBytes, &s->pinPoints);
  light(s);
  dots(s, &s->pinPoints, 0, 1, 1.6 * dpr, s->dark ? 1 : 0.9);
  upload(s->pointBuf, &s->pointBytes, &s->grains);
  glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
  if (!low) dots(s, &s->grains, 2, 1.7, 4.2 * dpr, 1);
  dots(s, &s->grains, 1, 1.04, 4.2 * dpr, 1);
  upload(s->pointBuf, &s->pointBytes, &s->beads);
  light(s);
  if (!low && s->dark) dots(s, &s->beads, 0, 4, 6 * dpr, 0.12 * glow);
  if (s->dark) dots(s, &s->beads, 0, 1.1, 2.2 * dpr, 1.15);
  else {
    glBlendFunc(GL_ONE, GL_ONE_MINUS_SRC_ALPHA);
    dots(s, &s->beads, 1, 1.02, 2.2 * dpr, 1);
  }

  glDisable(GL_PROGRAM_POINT_SIZE);
  glDisable(GL_BLEND);
  glBindVertexArray(0);
  glBindBuffer(GL_ARRAY_BUFFER, 0);
  glBindTexture(GL_TEXTURE_2D, 0);
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->bgProg);
  glDeleteProgram(s->pointProg);
  glDeleteProgram(s->lineProg);
  glDeleteTextures(1, &s->lut);
  glDeleteVertexArrays(1, &s->pointVao);
  glDeleteVertexArrays(1, &s->lineVao);
  glDeleteBuffers(1, &s->pointBuf);
  glDeleteBuffers(1, &s->lineBuf);
  free(s->worn.data); free(s->threads.data); free(s->veil.data);
  free(s->pinPoints.data); free(s->grains.data); free(s->beads.data);
  free(s->ranks);
  board_free(&s->board);
}

const ArtDesc ART = {
    .id = "029",
    .slug = "left-or-right",
    .title = "Left or Right",
    .title_ko = "왼쪽 아니면 오른쪽",
    .statement = STATEMENT,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* the board is independent of the window; render reads ctx->w/h */
    .destroy = destroy,
};
