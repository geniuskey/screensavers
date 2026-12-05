/*
 * 052 The Edge of Shadow — port of gallery/src/artworks/052-the-edge-of-shadow (v1.0.0).
 * Band-limited Fresnel propagation by radix-2 FFT on the CPU, one plate every
 * three frames; a single shader develops three plates into a print.
 */
#include "../core/ss.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static const char *DEVELOP =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform sampler2D uPlate0;\n"
    "uniform sampler2D uPlate1;\n"
    "uniform sampler2D uPlate2;\n"
    "uniform vec3 uWeight;\n"
    "uniform vec3 uRatio;      // scale each plate was computed at ÷ scale of the view\n"
    "uniform vec2 uRes;\n"
    "uniform vec2 uGrid;       // cells\n"
    "uniform vec2 uHalf;       // half-extents of the plate in cells (long, short)\n"
    "uniform float uPortrait;\n"
    "uniform vec2 uTurn;       // cos, sin of the turn of the plate on the grid\n"
    "uniform vec2 uOffset;     // cells\n"
    "uniform float uGain;\n"
    "uniform float uEnvelope;\n"
    "uniform float uGamma;\n"
    "uniform float uGrain;\n"
    "uniform float uDpr;\n"
    "uniform vec3 uBlack;\n"
    "uniform vec3 uWhite;\n"
    "uniform vec3 uTint;\n"
    "uniform int uSeed;\n"
    "uniform int uFrame;\n"
    "out vec4 o;\n"
    "\n"
    "const float KAPPA = 1.63158;\n"
    "const float MAX_ASPECT = 2.40;\n"
    "\n"
    "uint pcg(uint v) {\n"
    "  uint s = v * 747796405u + 2891336453u;\n"
    "  uint w = ((s >> ((s >> 28u) + 4u)) ^ s) * 277803737u;\n"
    "  return (w >> 22u) ^ w;\n"
    "}\n"
    "float hash(ivec2 p, int k) {\n"
    "  return float(pcg(uint(p.x) + pcg(uint(p.y) + pcg(uint(k))))) * (1.0 / 4294967295.0);\n"
    "}\n"
    "float vnoise(vec2 p, int k) {\n"
    "  vec2 i = floor(p);\n"
    "  vec2 f = p - i;\n"
    "  f = f * f * (3.0 - 2.0 * f);\n"
    "  ivec2 c = ivec2(i);\n"
    "  return mix(mix(hash(c, k), hash(c + ivec2(1, 0), k), f.x),\n"
    "             mix(hash(c + ivec2(0, 1), k), hash(c + ivec2(1, 1), k), f.x), f.y);\n"
    "}\n"
    "\n"
    "// Catmull–Rom through the cell centres, nine bilinear taps.\n"
    "float cubic(sampler2D tex, vec2 cell) {\n"
    "  vec2 sp = cell + 0.5;\n"
    "  vec2 tc = floor(sp - 0.5) + 0.5;\n"
    "  vec2 f = sp - tc;\n"
    "  vec2 w0 = f * (-0.5 + f * (1.0 - 0.5 * f));\n"
    "  vec2 w1 = 1.0 + f * f * (-2.5 + 1.5 * f);\n"
    "  vec2 w2 = f * (0.5 + f * (2.0 - 1.5 * f));\n"
    "  vec2 w3 = f * f * (-0.5 + 0.5 * f);\n"
    "  vec2 w12 = w1 + w2;\n"
    "  vec2 t0 = (tc - 1.0) / uGrid;\n"
    "  vec2 t3 = (tc + 2.0) / uGrid;\n"
    "  vec2 t12 = (tc + w2 / w12) / uGrid;\n"
    "  float r = 0.0;\n"
    "  r += texture(tex, vec2(t0.x, t0.y)).r * w0.x * w0.y;\n"
    "  r += texture(tex, vec2(t12.x, t0.y)).r * w12.x * w0.y;\n"
    "  r += texture(tex, vec2(t3.x, t0.y)).r * w3.x * w0.y;\n"
    "  r += texture(tex, vec2(t0.x, t12.y)).r * w0.x * w12.y;\n"
    "  r += texture(tex, vec2(t12.x, t12.y)).r * w12.x * w12.y;\n"
    "  r += texture(tex, vec2(t3.x, t12.y)).r * w3.x * w12.y;\n"
    "  r += texture(tex, vec2(t0.x, t3.y)).r * w0.x * w3.y;\n"
    "  r += texture(tex, vec2(t12.x, t3.y)).r * w12.x * w3.y;\n"
    "  r += texture(tex, vec2(t3.x, t3.y)).r * w3.x * w3.y;\n"
    "  return r;\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 c = gl_FragCoord.xy - 0.5 * uRes;\n"
    "  vec2 p = uPortrait > 0.5 ? vec2(c.y, -c.x) : c;       // (along the long side, along the short side)\n"
    "  float shortSide = min(uRes.x, uRes.y);\n"
    "  float longSide = min(max(uRes.x, uRes.y), shortSide * MAX_ASPECT);\n"
    "  float perPixel = uHalf.y / (0.5 * shortSide);          // cells per canvas pixel\n"
    "  vec2 q = p * perPixel;\n"
    "  vec2 g = vec2(uTurn.x * q.x - uTurn.y * q.y, uTurn.y * q.x + uTurn.x * q.y) + uOffset;\n"
    "\n"
    "  float light = 0.0;\n"
    "  if (uWeight.x > 0.0) light += uWeight.x * cubic(uPlate0, g * uRatio.x);\n"
    "  if (uWeight.y > 0.0) light += uWeight.y * cubic(uPlate1, g * uRatio.y);\n"
    "  if (uWeight.z > 0.0) light += uWeight.z * cubic(uPlate2, g * uRatio.z);\n"
    "  light = max(light, 0.0);\n"
    "\n"
    "  // The beam is a little weaker towards the corners, and no plate is coated quite evenly.\n"
    "  vec2 n = p / (0.5 * vec2(longSide, shortSide));\n"
    "  float falloff = exp(-0.22 * dot(n, n));\n"
    "  vec2 cellPx = gl_FragCoord.xy / uDpr;\n"
    "  float mottle = 1.0 + 0.09 * (vnoise(cellPx / 190.0, uSeed) - 0.5) + 0.05 * (vnoise(cellPx / 47.0, uSeed + 7) - 0.5);\n"
    "  float x = light * uGain * falloff * mottle;\n"
    "\n"
    "  // The characteristic curve: a toe, a straight part in log exposure, a shoulder.\n"
    "  float xg = pow(x, uGamma);\n"
    "  float b = xg / (xg + KAPPA);\n"
    "  b *= uEnvelope;\n"
    "\n"
    "  // Silver grain belongs to the plate: it changes with the plate, not with the frame.\n"
    "  ivec2 fine = ivec2(floor(cellPx / 1.15));\n"
    "  ivec2 clump = ivec2(floor(cellPx / 2.9));\n"
    "  float gr = hash(fine, uSeed) + hash(fine, uSeed + 3) - 1.0;\n"
    "  float gc = hash(clump, uSeed + 11) + hash(clump, uSeed + 13) - 1.0;\n"
    "  float body = 0.22 + 1.5 * sqrt(max(b * (1.0 - b), 0.0));\n"
    "  b += uGrain * body * (0.085 * gr + 0.05 * gc);\n"
    "  b = clamp(b, 0.0, 1.0);\n"
    "\n"
    "  vec3 col = mix(uBlack, uWhite, b) + uTint * 4.0 * b * (1.0 - b);\n"
    "\n"
    "  // Edge of the plate: only seen when the canvas is longer than a plate can be.\n"
    "  if (longSide < max(uRes.x, uRes.y) - 0.5) {\n"
    "    float inside = 0.5 * longSide - abs(p.x);\n"
    "    float rough = 2.0 * uDpr * (vnoise(cellPx / 9.0, uSeed + 21) - 0.5);\n"
    "    float edge = smoothstep(-1.0, 1.5 * uDpr, inside + rough);\n"
    "    col *= 0.8 + 0.2 * smoothstep(0.0, 0.02 * shortSide, inside);\n"
    "    col = mix(uBlack * 0.42, col, edge);\n"
    "  }\n"
    "\n"
    "  col += (hash(ivec2(gl_FragCoord.xy), uFrame) - 0.5) / 255.0;\n"
    "  o = vec4(col, 1.0);\n"
    "}\n";

#define STATEMENT \
    "In 1818 Poisson, to ridicule Fresnel’s wave theory, showed that it predicted a bright " \
    "point in the very middle of the shadow of a disc. Arago looked, and the point was there. " \
    "This piece keeps looking. An object is put in a beam and the plate is carried away from " \
    "it, and what the light leaves on the plate is never the clean outline that rays would " \
    "draw. The edge is a quarter as bright as the open light, the first line beside it is " \
    "brighter than no object at all, and with distance the lines take the shadow apart. Nothing " \
    "is on the plate but what went round an edge."

/* ────────────────────────────────── fft.ts ──────────────────────────────── */

typedef struct {
  int n;
  uint32_t *rev;
  double *cs, *sn;
} FFT;

static void fft_init(FFT *f, int n) {
  f->n = n;
  int bits = 0;
  while ((1 << bits) < n) bits++;
  f->rev = malloc(sizeof(uint32_t) * n);
  for (int i = 0; i < n; i++) {
    uint32_t r = 0;
    for (int b = 0; b < bits; b++)
      if (i & (1 << b)) r |= 1u << (bits - 1 - b);
    f->rev[i] = r;
  }
  int half = n >> 1 > 1 ? n >> 1 : 1;
  f->cs = malloc(sizeof(double) * half);
  f->sn = malloc(sizeof(double) * half);
  for (int k = 0; k < half; k++) {
    double a = (2 * M_PI * k) / n;
    f->cs[k] = cos(a);
    f->sn[k] = sin(a);
  }
}

static void fft_free(FFT *f) {
  free(f->rev);
  free(f->cs);
  free(f->sn);
}

static void fft_transform(const FFT *f, double *re, double *im, double sign) {
  int n = f->n;
  for (int i = 0; i < n; i++) {
    int j = (int)f->rev[i];
    if (j > i) {
      double tr = re[i];
      re[i] = re[j];
      re[j] = tr;
      double ti = im[i];
      im[i] = im[j];
      im[j] = ti;
    }
  }
  for (int i = 0; i + 1 < n; i += 2) {
    double ar = re[i], ai = im[i], br = re[i + 1], bi = im[i + 1];
    re[i] = ar + br;
    im[i] = ai + bi;
    re[i + 1] = ar - br;
    im[i + 1] = ai - bi;
  }
  for (int size = 4; size <= n; size <<= 1) {
    int half = size >> 1;
    int step = n / size;
    for (int start = 0; start < n; start += size) {
      for (int j = 0, k = 0; j < half; j++, k += step) {
        double wr = f->cs[k];
        double wi = sign * f->sn[k];
        int a = start + j, b = a + half;
        double xr = re[b] * wr - im[b] * wi;
        double xi = re[b] * wi + im[b] * wr;
        re[b] = re[a] - xr;
        im[b] = im[a] - xi;
        re[a] += xr;
        im[a] += xi;
      }
    }
  }
}

/* ──────────────────────────────── fresnel.ts ────────────────────────────── */

#define TAPER_START 0.8

static int transfer_axis(int n, double lambdaZ, double reach, double coherence, double scale, double *outRe,
                         double *outIm) {
  int kmax = 0;
  int half = n >> 1;
  for (int i = 0; i < n; i++) {
    int k = i <= half ? i : i - n;
    double f = (double)k / n;
    double d = lambdaZ * fabs(f);
    double w = scale;
    if (d >= reach) w = 0;
    else if (d > TAPER_START * reach) {
      double t = (d - TAPER_START * reach) / ((1 - TAPER_START) * reach);
      double c = cos(0.5 * M_PI * t);
      w *= c * c;
    }
    if (w != 0 && isfinite(coherence)) {
      double q = d / coherence;
      w = q > 6 ? 0 : w * exp(-0.5 * q * q);
    }
    if (w == 0) {
      outRe[i] = 0;
      outIm[i] = 0;
      continue;
    }
    double turns = 0.5 * lambdaZ * f * f;
    double phase = -2 * M_PI * (turns - floor(turns));
    outRe[i] = w * cos(phase);
    outIm[i] = w * sin(phase);
    if (abs(k) > kmax) kmax = abs(k);
  }
  return kmax;
}

typedef struct {
  double lambdaZ, reachX, reachY, coherence, background;
  const int *rows; /* NULL: all */
  int nrows;
} PlateSpec;

enum { PH_MASK_ROWS, PH_MASK_COLS, PH_PRODUCT, PH_COLS, PH_ROWS, PH_DONE };

typedef struct {
  int nx, ny;
  FFT fx, fy;
  double *mre, *mim, *wre, *wim, *tre, *tim, *hxr, *hxi, *hyr, *hyi;
  int phase, cursor;
  double done, total;
  const int *maskRows;
  int nMaskRows;
  int maskPending;
  PlateSpec spec;
  float *out;
  int kx;
} Propagator;

static void prop_init(Propagator *p, int nx, int ny) {
  memset(p, 0, sizeof *p);
  p->nx = nx;
  p->ny = ny;
  fft_init(&p->fx, nx);
  fft_init(&p->fy, ny);
  size_t a = (size_t)nx * ny;
  p->mre = calloc(a, sizeof(double));
  p->mim = calloc(a, sizeof(double));
  p->wre = calloc(a, sizeof(double));
  p->wim = calloc(a, sizeof(double));
  int m = nx > ny ? nx : ny;
  p->tre = calloc(m, sizeof(double));
  p->tim = calloc(m, sizeof(double));
  p->hxr = calloc(nx, sizeof(double));
  p->hxi = calloc(nx, sizeof(double));
  p->hyr = calloc(ny, sizeof(double));
  p->hyi = calloc(ny, sizeof(double));
  p->phase = PH_DONE;
}

static void prop_free(Propagator *p) {
  fft_free(&p->fx);
  fft_free(&p->fy);
  free(p->mre); free(p->mim); free(p->wre); free(p->wim); free(p->tre); free(p->tim);
  free(p->hxr); free(p->hxi); free(p->hyr); free(p->hyi);
}

static double *prop_mask_buffer(Propagator *p) {
  size_t a = (size_t)p->nx * p->ny;
  memset(p->mre, 0, a * sizeof(double));
  memset(p->mim, 0, a * sizeof(double));
  return p->mre;
}

static void prop_begin_mask(Propagator *p, const int *rows, int nrows) {
  p->maskRows = rows;
  p->nMaskRows = nrows;
  p->maskPending = 1;
}

static void prop_begin_plate(Propagator *p, const PlateSpec *spec, float *out) {
  int nx = p->nx, ny = p->ny;
  p->spec = *spec;
  p->out = out;
  p->kx = transfer_axis(nx, spec->lambdaZ, spec->reachX, spec->coherence, 1.0 / nx, p->hxr, p->hxi);
  transfer_axis(ny, spec->lambdaZ, spec->reachY, spec->coherence, 1.0 / ny, p->hyr, p->hyi);
  int columns = nx < 2 * p->kx + 1 ? nx : 2 * p->kx + 1;
  int rows = spec->rows ? spec->nrows : ny;
  p->total = 0.5 * ny * nx + (double)columns * ny + (double)rows * nx;
  if (p->maskPending) {
    int maskRows = p->maskRows ? p->nMaskRows : ny;
    p->total += (double)maskRows * nx + (double)nx * ny;
    p->phase = PH_MASK_ROWS;
  } else {
    p->phase = PH_PRODUCT;
  }
  p->cursor = 0;
  p->done = 0;
}

static void prop_next(Propagator *p, int phase) {
  p->phase = phase;
  p->cursor = 0;
  if (phase == PH_DONE) p->done = p->total;
}

static void prop_unit(Propagator *p) {
  int nx = p->nx, ny = p->ny;
  double *tre = p->tre, *tim = p->tim;
  switch (p->phase) {
    case PH_MASK_ROWS: {
      int count = p->maskRows ? p->nMaskRows : ny;
      if (p->cursor < count) {
        int at = (p->maskRows ? p->maskRows[p->cursor] : p->cursor) * nx;
        for (int i = 0; i < nx; i++) {
          tre[i] = p->mre[at + i];
          tim[i] = 0;
        }
        fft_transform(&p->fx, tre, tim, -1);
        for (int i = 0; i < nx; i++) {
          p->mre[at + i] = tre[i];
          p->mim[at + i] = tim[i];
        }
        p->done += nx;
      }
      if (++p->cursor >= count) prop_next(p, PH_MASK_COLS);
      break;
    }
    case PH_MASK_COLS: {
      int i = p->cursor;
      for (int j = 0, at = i; j < ny; j++, at += nx) {
        tre[j] = p->mre[at];
        tim[j] = p->mim[at];
      }
      fft_transform(&p->fy, tre, tim, -1);
      for (int j = 0, at = i; j < ny; j++, at += nx) {
        p->mre[at] = tre[j];
        p->mim[at] = tim[j];
      }
      p->done += ny;
      if (++p->cursor >= nx) {
        p->maskPending = 0;
        prop_next(p, PH_PRODUCT);
      }
      break;
    }
    case PH_PRODUCT: {
      double *mre = p->mre, *mim = p->mim, *wre = p->wre, *wim = p->wim, *hxr = p->hxr, *hxi = p->hxi;
      int kx = p->kx;
      int j = p->cursor;
      int at = j * nx;
      double yr = p->hyr[j], yi = p->hyi[j];
      if (yr == 0 && yi == 0) {
        for (int i = 0; i < nx; i++) wre[at + i] = wim[at + i] = 0;
      } else {
        int dense = 2 * kx + 1 >= nx;
        int hi = dense ? nx : kx + 1;
        for (int i = 0; i < hi; i++) {
          double kr = hxr[i] * yr - hxi[i] * yi;
          double ki = hxr[i] * yi + hxi[i] * yr;
          int a = at + i;
          wre[a] = mre[a] * kr - mim[a] * ki;
          wim[a] = mre[a] * ki + mim[a] * kr;
        }
        if (!dense) {
          int lo = nx - kx;
          for (int i = hi; i < lo; i++) wre[at + i] = wim[at + i] = 0;
          for (int i = lo; i < nx; i++) {
            double kr = hxr[i] * yr - hxi[i] * yi;
            double ki = hxr[i] * yi + hxi[i] * yr;
            int a = at + i;
            wre[a] = mre[a] * kr - mim[a] * ki;
            wim[a] = mre[a] * ki + mim[a] * kr;
          }
        }
      }
      p->done += 0.5 * nx;
      if (++p->cursor >= ny) prop_next(p, PH_COLS);
      break;
    }
    case PH_COLS: {
      int kx = p->kx;
      int columns = nx < 2 * kx + 1 ? nx : 2 * kx + 1;
      int c = p->cursor;
      int i = c <= kx ? c : nx - (columns - c);
      for (int j = 0, at = i; j < ny; j++, at += nx) {
        tre[j] = p->wre[at];
        tim[j] = p->wim[at];
      }
      fft_transform(&p->fy, tre, tim, 1);
      for (int j = 0, at = i; j < ny; j++, at += nx) {
        p->wre[at] = tre[j];
        p->wim[at] = tim[j];
      }
      p->done += ny;
      if (++p->cursor >= columns) prop_next(p, PH_ROWS);
      break;
    }
    case PH_ROWS: {
      const PlateSpec *spec = &p->spec;
      int count = spec->rows ? spec->nrows : ny;
      int at = (spec->rows ? spec->rows[p->cursor] : p->cursor) * nx;
      for (int i = 0; i < nx; i++) {
        tre[i] = p->wre[at + i];
        tim[i] = p->wim[at + i];
      }
      fft_transform(&p->fx, tre, tim, 1);
      double bg = spec->background;
      for (int i = 0; i < nx; i++) {
        double ur = tre[i], ui = tim[i];
        p->wre[at + i] = ur;
        p->wim[at + i] = ui;
        double dr = bg - ur;
        p->out[at + i] = (float)(dr * dr + ui * ui);
      }
      p->done += nx;
      if (++p->cursor >= count) prop_next(p, PH_DONE);
      break;
    }
    default:
      break;
  }
}

static int prop_advance(Propagator *p, double fraction) {
  double target = fraction >= 1 ? INFINITY : fraction * p->total;
  while (p->phase != PH_DONE && p->done < target) prop_unit(p);
  return p->phase == PH_DONE;
}

/* ───────────────────────────────── bench.ts ─────────────────────────────── */

enum { S_DISC, S_BLADE, S_NEEDLE, S_HAIR, S_KEY, S_FEATHER, S_PINHOLE, S_IRIS, S_SLIT, S_SLITS };

typedef struct {
  int id;
  const char *name;
  int opening, invariant;
  double nearF, farF, zoom, stops, farStops, extent, stretch, width;
} Subject;

#define NSUBJECTS 10
static const Subject SUBJECTS[NSUBJECTS] = {
    {S_DISC, "disc", 0, 0, 1, 1.3, 0, 0, 0, 0.85, 1, 0.85},
    {S_BLADE, "blade", 0, 0, 1, 4, 0, 0, 0, 1, 1.45, 0.46},
    {S_NEEDLE, "needle", 0, 0, 2, 8, 0, 0, 0, 1, 1.75, 0.05},
    {S_HAIR, "hair", 0, 1, 3, 4, 0, 0, 0, 0.04, 1, 1},
    {S_KEY, "key", 0, 0, 1.5, 5, 0, 0, 0, 1, 1.6, 0.37},
    {S_FEATHER, "feather", 0, 0, 2, 10, 0, 0, 0, 1, 1.6, 0.36},
    {S_PINHOLE, "pinhole", 1, 0, 0.5, 0.13, 0.85, 1.2, 5.0, 0.8, 1, 0.8},
    {S_IRIS, "iris", 1, 0, 0.5, 0.13, 0.85, 1.2, 5.4, 0.85, 1, 0.85},
    {S_SLIT, "slit", 1, 1, 5, 9, 0, 1.2, 3.4, 0.09, 1, 1},
    {S_SLITS, "slits", 1, 1, 5, 4, 0, 1.2, 1.3, 0.34, 1, 1},
};

static const Subject *subject_of(const char *id) {
  for (int i = 0; i < NSUBJECTS; i++)
    if (strcmp(SUBJECTS[i].name, id) == 0) return &SUBJECTS[i];
  return &SUBJECTS[0];
}

static double sd_box(double x, double y, double hx, double hy) {
  double dx = fabs(x) - hx, dy = fabs(y) - hy;
  return hypot(fmax(dx, 0), fmax(dy, 0)) + fmin(fmax(dx, dy), 0);
}

static double sd_segment(double x, double y, double ax, double ay, double bx, double by) {
  double px = x - ax, py = y - ay, ex = bx - ax, ey = by - ay;
  double t = fmax(0, fmin(1, (px * ex + py * ey) / (ex * ex + ey * ey)));
  return hypot(px - ex * t, py - ey * t);
}

#define PER_SIDE 34
#define NBARBS (2 * PER_SIDE + 1)

typedef struct {
  const Subject *subject;
  int sides;
  int variant;
  double barbs[NBARBS * 5];
  double teeth[3];
} Shape;

static void feather_barbs(int variant, double *out) {
  Rng base;
  rng_init(&base, (uint32_t)variant);
  Rng rng = rng_fork_str(&base, "feather");
  int n = 0;
  double bend = rng_range(&rng, -0.1, 0.1);
#define SPINE(X) (bend * (1 - (X) * (X)))
  out[n++] = -0.97; out[n++] = SPINE(-0.97); out[n++] = 0.95; out[n++] = SPINE(0.95); out[n++] = 0.02;
  for (int side = -1; side <= 1; side += 2) {
    double reach = side < 0 ? 0.3 : 0.4;
    for (int k = 0; k < PER_SIDE; k++) {
      double u = (k + 0.5) / PER_SIDE;
      double x = -0.62 + 1.54 * u;
      double y = SPINE(x);
      double length = reach * pow(sin(M_PI * fmin(1, 0.06 + 0.94 * u)), 0.55) * rng_range(&rng, 0.9, 1.05);
      double lean = (48 - 22 * u + rng_range(&rng, -3, 3)) * (M_PI / 180);
      out[n++] = x;
      out[n++] = y;
      out[n++] = x + length * cos(lean);
      out[n++] = y + side * length * sin(lean);
      out[n++] = 0.0125;
    }
  }
#undef SPINE
}

static void key_teeth(int variant, double *out) {
  Rng base;
  rng_init(&base, (uint32_t)variant);
  Rng rng = rng_fork_str(&base, "key");
  out[0] = rng_range(&rng, 0.1, 0.24);
  out[1] = rng_range(&rng, 0.06, 0.2);
  out[2] = rng_range(&rng, 0.12, 0.26);
}

static void shape_of(Shape *sh, const Subject *subject, int sides, int variant) {
  sh->subject = subject;
  sh->sides = sides;
  sh->variant = variant;
  if (subject->id == S_FEATHER) feather_barbs(variant, sh->barbs);
  if (subject->id == S_KEY) key_teeth(variant, sh->teeth);
}

static double js_round(double x) { return floor(x + 0.5); }

static double shape_distance(const Shape *shape, double x, double y) {
  switch (shape->subject->id) {
    case S_DISC: return hypot(x, y) - 0.85;
    case S_PINHOLE: return hypot(x, y) - 0.8;
    case S_HAIR: return fabs(x) - 0.035;
    case S_SLIT: return fabs(x) - 0.09;
    case S_SLITS: return fabs(fabs(x) - 0.28) - 0.055;
    case S_IRIS: {
      int n = shape->sides;
      double sector = (2 * M_PI) / n;
      double a = atan2(y, x);
      a -= sector * js_round(a / sector);
      return hypot(x, y) * cos(a) - 0.85 * cos(sector / 2);
    }
    case S_BLADE: {
      double body = sd_box(x, y, 0.84, 0.43) - 0.03;
      double holes = sd_segment(x, y, -0.5, 0, 0.5, 0) - 0.055;
      holes = fmin(holes, hypot(x, y) - 0.15);
      holes = fmin(holes, hypot(fabs(x) - 0.5, y) - 0.12);
      holes = fmin(holes, sd_box(fabs(x) - 0.87, y, 0.1, 0.15));
      return fmax(body, -holes);
    }
    case S_NEEDLE: {
      double t = fmax(0, fmin(1, (x + 0.95) / 1.9));
      double radius = 0.042 * fmin(1, (1 - t) * 3.2);
      double body = sd_segment(x, y, -0.95, 0, 0.95, 0) - radius;
      double eye = sd_segment(x, y, -0.86, 0, -0.74, 0) - 0.018;
      return fmax(body, -eye);
    }
    case S_KEY: {
      const double *teeth = shape->teeth;
      double bow = fabs(hypot(x + 0.62, y) - 0.27) - 0.1;
      double d = fmin(bow, sd_box(x - 0.28, y, 0.66, 0.055));
      for (int k = 0; k < 3; k++) {
        double h = teeth[k];
        d = fmin(d, sd_box(x - (0.52 + 0.15 * k), y + 0.055 + h / 2, 0.05, h / 2));
      }
      return d;
    }
    case S_FEATHER: {
      const double *b = shape->barbs;
      double d = INFINITY;
      for (int k = 0; k < NBARBS * 5; k += 5) {
        double s = sd_segment(x, y, b[k], b[k + 1], b[k + 2], b[k + 3]) - b[k + 4];
        if (s < d) d = s;
      }
      return d;
    }
    default:
      return 1;
  }
}

/* Returns the number of rows written into `rows`, or −1 for all of them. */
static int rasterize(const Shape *shape, double *buffer, int nx, int ny, double radius, double angle, int *rows) {
  if (shape->subject->invariant) {
    int reach = (int)fmin(nx / 2 - 1, ceil(radius * shape->subject->extent) + 2);
    for (int ix = -reach; ix <= reach; ix++) {
      double cover = fmax(0, fmin(1, 0.5 - shape_distance(shape, ix / radius, 0) * radius));
      if (cover == 0) continue;
      int i = (ix + nx) % nx;
      for (int j = 0; j < ny; j++) buffer[j * nx + i] = cover;
    }
    return -1;
  }
  double c = cos(angle), s = sin(angle);
  int reach = (int)fmin(fmin(nx, ny) / 2 - 1, ceil(radius) + 2);
  for (int iy = -reach; iy <= reach; iy++) {
    int j = (iy + ny) % ny;
    rows[iy + reach] = j;
    for (int ix = -reach; ix <= reach; ix++) {
      double u = (c * ix + s * iy) / radius;
      double v = (-s * ix + c * iy) / radius;
      double cover = 0.5 - shape_distance(shape, u, v) * radius;
      if (cover <= 0) continue;
      buffer[j * nx + ((ix + nx) % nx)] = cover >= 1 ? 1 : cover;
    }
  }
  return 2 * reach + 1;
}

#define MAX_PLATE_ASPECT 2.4
#define MAX_OFFSET 0.045
#define SLACK 0.03

typedef struct {
  int nx, ny;
  double hx, hy, radius, aspect;
} Layout;

static Layout layout_of(double canvasAspect, int shortSide, double size) {
  double a = canvasAspect >= 1 ? canvasAspect : 1 / canvasAspect;
  double aspect = fmin(MAX_PLATE_ASPECT, fmax(1, a));
  Layout L;
  L.ny = shortSide;
  L.nx = aspect > 1.3 ? 2 * shortSide : shortSide;
  double wander = MAX_OFFSET * L.ny, slack = SLACK * L.ny;
  L.hy = fmin((0.5 * L.ny - wander - slack) / (1 + size), (0.5 * L.nx - wander - slack) / (aspect + size));
  L.hx = L.hy * aspect;
  L.radius = size * L.hy;
  L.aspect = aspect;
  return L;
}

#define PLATE_INTERVAL 3
#define FADE 150.0
#define GAP 18.0
#define OPENING 0.24
#define TRAVEL 0.86
#define TILT 0.15
#define MIN_FRESNEL_LENGTH 3.5

enum { TR_AWAY, TR_TOWARD, TR_ALTERNATE };

typedef struct {
  long cycle;
  const Subject *subject;
  double angle, offsetX, offsetY;
  int variant;
  int reverse;
} Shot;

static long lmod(long a, long n) { return ((a % n) + n) % n; }

static void subject_order(uint32_t seed, long r, int *list) {
  Rng base;
  rng_init(&base, seed);
  char label[40];
  snprintf(label, sizeof label, "round:%ld", r);
  Rng rng = rng_fork_str(&base, label);
  for (int i = 0; i < NSUBJECTS; i++) list[i] = i;
  for (int i = NSUBJECTS - 1; i > 0; i--) {
    int k = rng_int(&rng, 0, i);
    int t = list[i];
    list[i] = list[k];
    list[k] = t;
  }
}

static const Subject *subject_at(uint32_t seed, long cycle) {
  int n = NSUBJECTS;
  long round_ = (long)floor((double)cycle / n);
  int now[NSUBJECTS], before[NSUBJECTS];
  subject_order(seed, round_, now);
  subject_order(seed, round_ - 1, before);
  if (now[0] == before[n - 1]) {
    int t = now[0];
    now[0] = now[1];
    now[1] = t;
  }
  return &SUBJECTS[now[lmod(cycle, n)]];
}

static double across_of(const Subject *subject) { return subject->stretch > 1 ? sin(TILT) + subject->width : 1; }

static double drawn_radius(const Subject *subject, const Layout *lay) {
  if (subject->stretch <= 1) return lay->radius;
  double wander = MAX_OFFSET * lay->ny;
  double along = (0.5 * lay->nx - wander - SLACK * lay->ny - lay->hx) / lay->radius;
  double across = (0.5 * lay->ny - wander - SLACK * lay->ny - lay->hy) / (lay->radius * across_of(subject));
  return lay->radius * fmax(1, fmin(subject->stretch, fmin(along, across)));
}

static Shot shot_at(uint32_t seed, long cycle, const char *fixed, int travel) {
  Shot sh;
  sh.subject = strcmp(fixed, "all") == 0 ? subject_at(seed, cycle) : subject_of(fixed);
  Rng base;
  rng_init(&base, seed);
  char label[40];
  snprintf(label, sizeof label, "shot:%ld", cycle);
  Rng rng = rng_fork_str(&base, label);
  double turn = rng_range(&rng, -1, 1);
  int id = sh.subject->id;
  int elongated = id == S_NEEDLE || id == S_KEY || id == S_FEATHER || id == S_BLADE;
  if (sh.subject->invariant) sh.angle = turn * 0.55;
  else if (elongated) sh.angle = turn * TILT + (rng_next(&rng) < 0.5 ? 0 : M_PI);
  else sh.angle = turn * M_PI;
  sh.offsetX = rng_range(&rng, -0.03, 0.03);
  sh.offsetY = rng_range(&rng, -0.03, 0.03);
  sh.variant = rng_int(&rng, 1, 0x7fffffff);
  sh.reverse = travel == TR_TOWARD || (travel == TR_ALTERNATE && lmod(cycle, 2) == 1);
  sh.cycle = cycle;
  return sh;
}

static double smooth5(double t) {
  double x = fmax(0, fmin(1, t));
  return x * x * x * (x * (x * 6 - 15) + 10);
}

typedef struct {
  long cycle;
  double progress, envelope;
} Moment;

static Moment moment_at(double frame, double cycleFrames, int travel) {
  Moment m;
  double t = frame + OPENING * cycleFrames;
  m.cycle = (long)floor(t / cycleFrames);
  double local = t - m.cycle * cycleFrames;
  double p = fmax(0, fmin(1, (local - GAP) / (cycleFrames - 2 * GAP)));
  m.progress = 0.97 * smooth5(p / TRAVEL) + 0.03 * fmax(0, (p - TRAVEL) / (1 - TRAVEL));
  int reverse = travel == TR_TOWARD || (travel == TR_ALTERNATE && lmod(m.cycle, 2) == 1);
  if (reverse) m.progress = 1 - m.progress;
  m.envelope = smooth5((local - GAP) / FADE) * smooth5((cycleFrames - GAP - local) / FADE);
  return m;
}

static double fresnel_at(const Subject *subject, double progress, double nearP, double depth, double radius) {
  double cap = pow(radius / MIN_FRESNEL_LENGTH, 2);
  double farF = subject->farF / depth;
  double start = fmax(farF * 1.5, fmin(cap, nearP * subject->nearF));
  return exp((1 - progress) * log(start) + progress * log(farF));
}

static double view_scale(const Subject *subject, double nf) {
  if (subject->zoom <= 0) return 1;
  return 1 / sqrt(1 + pow(subject->zoom / nf, 2));
}

static double plate_scale(double view) {
  if (view >= 1) return 1;
  return pow(2, floor(8 * log2(0.95 * view)) / 8);
}

#define MAX_ROWS 1024

typedef struct {
  Shot shot;
  double nf, scale, radius, lambdaZ, reachX, reachY, coherence;
  int rows[MAX_ROWS];
  int nrows; /* −1: all */
  double boxX, boxY;
} PlatePlan;

typedef struct {
  uint32_t seed;
  char subject[16];
  int travel;
  double nearP, depth, coherence, cycleFrames;
} BenchSettings;

static void plan_plate(PlatePlan *plan, const BenchSettings *st, const Layout *lay, double frame) {
  Moment moment = moment_at(frame, st->cycleFrames, st->travel);
  Shot shot = shot_at(st->seed, moment.cycle, st->subject, st->travel);
  const Subject *subject = shot.subject;
  double drawn = drawn_radius(subject, lay);
  double nf = fresnel_at(subject, moment.progress, st->nearP, st->depth, drawn);
  double scale = plate_scale(view_scale(subject, nf));
  double r = drawn * scale;
  double lambdaZ = (r * r) / nf;
  double psi = subject->invariant ? shot.angle : 0;
  double c = fabs(cos(psi)), s = fabs(sin(psi));
  double wander = MAX_OFFSET * lay->ny;
  double boxX = 1.06 * (c * lay->hx + s * lay->hy + wander) + 3;
  double boxY = 1.06 * (s * lay->hx + c * lay->hy + wander) + 3;
  double reachX = fmax(8, lay->nx - r * subject->extent - boxX);
  double tall = across_of(subject);
  double reachY = subject->invariant ? INFINITY : fmax(8, lay->ny - r * tall - boxY);
  int half = (int)ceil(boxY);
  plan->nrows = -1;
  if (2 * half + 1 < lay->ny) {
    plan->nrows = 2 * half + 1;
    for (int k = -half; k <= half; k++) plan->rows[k + half] = (int)lmod(k, lay->ny);
  }
  plan->shot = shot;
  plan->nf = nf;
  plan->scale = scale;
  plan->radius = r;
  plan->lambdaZ = lambdaZ;
  plan->reachX = reachX;
  plan->reachY = reachY;
  plan->coherence = st->coherence * sqrt(lambdaZ);
  plan->boxX = boxX;
  plan->boxY = boxY;
}

static double meter(const float *data, int nx, int ny, double boxX, double boxY) {
  int hx = (int)fmin(nx >> 1, ceil(boxX));
  int hy = (int)fmin((ny >> 1) - 1, ceil(boxY));
  double sum = 0, squares = 0;
  for (int k = -hy; k <= hy; k += 2) {
    long at = lmod(k, ny) * nx;
    for (int i = -hx; i < hx; i += 2) {
      double v = data[at + lmod(i, nx)];
      sum += v;
      squares += v * v;
    }
  }
  return sum > 0 ? squares / sum : 1;
}

/* ──────────────────────────────── artwork.ts ────────────────────────────── */

static const float TONES[3][3][3] = {
    {{0.03f, 0.027f, 0.025f}, {0.925f, 0.92f, 0.9f}, {0.012f, 0.004f, -0.008f}},
    {{0.042f, 0.031f, 0.023f}, {0.95f, 0.905f, 0.83f}, {0.03f, 0.006f, -0.02f}},
    {{0.02f, 0.025f, 0.033f}, {0.87f, 0.915f, 0.95f}, {-0.012f, 0.0f, 0.016f}},
};

static const ParamDef PARAMS[] = {
    {"subject", P_STR, 0, "all"}, {"blades", P_NUM, 6},     {"size", P_NUM, 0.6},
    {"travel", P_STR, 0, "away"}, {"near", P_NUM, 120},     {"depth", P_NUM, 1},
    {"duration", P_NUM, 80},      {"coherence", P_NUM, 12}, {"exposure", P_NUM, 0},
    {"contrast", P_NUM, 2},       {"grain", P_NUM, 0.6},    {"tone", P_STR, 0, "silver"},
};

static const RefDef REFS[] = {
    {181813, ""},
    {181813, "subject=disc"},
    {181806, "subject=key"},
    {181822, "subject=feather tone=warm"},
    {181813, "subject=iris"},
    {181809, "subject=slits tone=cold travel=toward"},
};

typedef struct {
  GLuint texture;
  float *data;
  int valid;
  long index;
  double scale;
  long cycle;
  double nf;
} Slot;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog;
  int haveLay;
  Layout lay;
  int haveEngine;
  Propagator engine;
  Slot slots[4];
  int nslots;
  BenchSettings settings;
  char maskKey[96];
  int haveJob;
  long jobIndex;
  char jobKey[96];
  PlatePlan jobPlan;
  int maskRows[MAX_ROWS];
  Shape shape;
  Quality quality;
  GLint u_plate[3], u_weight, u_ratio, u_res, u_grid, u_half, u_portrait, u_turn, u_offset, u_gain, u_envelope,
      u_gamma, u_grain, u_dpr, u_black, u_white, u_tint, u_seed, u_frame;
} State;

static void release(State *s) {
  for (int k = 0; k < s->nslots; k++) {
    glDeleteTextures(1, &s->slots[k].texture);
    free(s->slots[k].data);
  }
  s->nslots = 0;
}

static int short_side(const State *s) { return s->ctx->quality == Q_LOW ? 256 : 512; }

static void arrange(State *s) {
  const ArtCtx *c = s->ctx;
  Layout lay = layout_of((double)c->w / c->h, short_side(s), P_num(&c->params, "size"));
  if (!s->haveLay || s->lay.nx != lay.nx || s->lay.ny != lay.ny) {
    release(s);
    if (s->haveEngine) prop_free(&s->engine);
    prop_init(&s->engine, lay.nx, lay.ny);
    s->haveEngine = 1;
    for (int k = 0; k < 4; k++) {
      s->slots[k].texture =
          ss_texture(lay.nx, lay.ny, GL_R16F, GL_RED, GL_FLOAT, GL_LINEAR, GL_REPEAT, NULL);
      s->slots[k].data = calloc((size_t)lay.nx * lay.ny, sizeof(float));
      s->slots[k].scale = 1;
      s->slots[k].cycle = 0;
      s->slots[k].nf = 1;
    }
    s->nslots = 4;
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  s->lay = lay;
  s->haveLay = 1;
  for (int k = 0; k < s->nslots; k++) s->slots[k].valid = 0;
  s->maskKey[0] = 0;
  s->haveJob = 0;
}

static Slot *slot_of(State *s, long index) { return &s->slots[lmod(index, 4)]; }

static void start(State *s, long index) {
  const Layout *lay = &s->lay;
  Propagator *engine = &s->engine;
  PlatePlan *plan = &s->jobPlan;
  plan_plate(plan, &s->settings, lay, (double)(index * PLATE_INTERVAL));
  const Shot *shot = &plan->shot;
  char key[96];
  snprintf(key, sizeof key, "%ld:%s:%.17g", shot->cycle, shot->subject->name, plan->scale);
  if (strcmp(key, s->maskKey) != 0) {
    s->maskKey[0] = 0;
    shape_of(&s->shape, shot->subject, (int)P_num(&s->ctx->params, "blades"), shot->variant);
    int n = rasterize(&s->shape, prop_mask_buffer(engine), lay->nx, lay->ny, plan->radius, shot->angle,
                      s->maskRows);
    prop_begin_mask(engine, n < 0 ? NULL : s->maskRows, n);
  }
  Slot *slot = slot_of(s, index);
  slot->valid = 0;
  PlateSpec spec = {plan->lambdaZ, plan->reachX, plan->reachY, plan->coherence,
                    shot->subject->opening ? 0.0 : 1.0, plan->nrows < 0 ? NULL : plan->rows, plan->nrows};
  prop_begin_plate(engine, &spec, slot->data);
  s->haveJob = 1;
  s->jobIndex = index;
  snprintf(s->jobKey, sizeof s->jobKey, "%s", key);
}

static void finish(State *s) {
  const Layout *lay = &s->lay;
  Slot *slot = slot_of(s, s->jobIndex);
  const PlatePlan *plan = &s->jobPlan;
  double gain = 1 / fmax(1e-12, meter(slot->data, lay->nx, lay->ny, plan->boxX, plan->boxY));
  float *data = slot->data;
  if (plan->nrows >= 0) {
    for (int r = 0; r < plan->nrows; r++) {
      long at = (long)plan->rows[r] * lay->nx;
      for (int i = 0; i < lay->nx; i++) data[at + i] = (float)(data[at + i] * gain);
    }
  } else {
    long n = (long)lay->nx * lay->ny;
    for (long i = 0; i < n; i++) data[i] = (float)(data[i] * gain);
  }
  glBindTexture(GL_TEXTURE_2D, slot->texture);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, lay->nx, lay->ny, GL_RED, GL_FLOAT, data);
  glBindTexture(GL_TEXTURE_2D, 0);
  slot->valid = 1;
  slot->index = s->jobIndex;
  slot->scale = plan->scale;
  slot->cycle = plan->shot.cycle;
  slot->nf = plan->nf;
  snprintf(s->maskKey, sizeof s->maskKey, "%s", s->jobKey);
  s->haveJob = 0;
}

static int slot_holds(State *s, long index) {
  Slot *sl = slot_of(s, index);
  return sl->valid && sl->index == index;
}

static void ensure(State *s, long index) {
  if (slot_holds(s, index)) return;
  if (!s->haveJob || s->jobIndex != index) start(s, index);
  prop_advance(&s->engine, 1);
  finish(s);
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  s->quality = ctx->quality;
  s->prog = ss_program(SS_FULLSCREEN_VERTEX, DEVELOP);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_plate[0], "uPlate0"); U(u_plate[1], "uPlate1"); U(u_plate[2], "uPlate2"); U(u_weight, "uWeight");
  U(u_ratio, "uRatio"); U(u_res, "uRes"); U(u_grid, "uGrid"); U(u_half, "uHalf"); U(u_portrait, "uPortrait");
  U(u_turn, "uTurn"); U(u_offset, "uOffset"); U(u_gain, "uGain"); U(u_envelope, "uEnvelope");
  U(u_gamma, "uGamma"); U(u_grain, "uGrain"); U(u_dpr, "uDpr"); U(u_black, "uBlack"); U(u_white, "uWhite");
  U(u_tint, "uTint"); U(u_seed, "uSeed"); U(u_frame, "uFrame");
#undef U
  const Params *p = &ctx->params;
  BenchSettings *st = &s->settings;
  st->seed = ctx->seed;
  snprintf(st->subject, sizeof st->subject, "%s", P_str(p, "subject"));
  st->travel = P_is(p, "travel", "toward") ? TR_TOWARD : P_is(p, "travel", "alternate") ? TR_ALTERNATE : TR_AWAY;
  st->nearP = P_num(p, "near");
  st->depth = P_num(p, "depth");
  st->coherence = P_num(p, "coherence");
  st->cycleFrames = js_round(P_num(p, "duration") / ctx->timestep);
  arrange(s);
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  if (!s->haveLay || !s->haveEngine || s->nslots < 4) return;
  const Layout *lay = &s->lay;
  const long K = PLATE_INTERVAL;
  long P = (long)floor((double)f->frame / K);
  long within = f->frame - P * K;
  ensure(s, P - 2);
  ensure(s, P - 1);
  ensure(s, P);
  if (!slot_holds(s, P + 1)) {
    if (!s->haveJob || s->jobIndex != P + 1) start(s, P + 1);
    if (prop_advance(&s->engine, (double)(within + 1) / K)) finish(s);
  }

  double u = fmin(1, (within + f->alpha) / K);
  double weights[3] = {0.5 * (1 - u) * (1 - u), 0.5 + u * (1 - u), 0.5 * u * u};
  double shown = (P - 1.5 + u) * K;
  const BenchSettings *st = &s->settings;
  Moment moment = moment_at(shown, st->cycleFrames, st->travel);
  Shot shot = shot_at(st->seed, moment.cycle, st->subject, st->travel);
  const Subject *subject = shot.subject;
  double nf = fresnel_at(subject, moment.progress, st->nearP, st->depth, drawn_radius(subject, lay));
  double view = view_scale(subject, nf);

  Slot *plates[3] = {slot_of(s, P - 2), slot_of(s, P - 1), slot_of(s, P)};
  double total = 0;
  for (int k = 0; k < 3; k++) {
    if (plates[k]->cycle != moment.cycle) weights[k] = 0;
    total += weights[k];
  }
  if (total > 0)
    for (int k = 0; k < 3; k++) weights[k] /= total;

  double stops = subject->stops + subject->farStops * pow(moment.progress, 1.5) + P_num(p, "exposure");
  double envelope = moment.envelope;
  int tone = P_is(p, "tone", "warm") ? 1 : P_is(p, "tone", "cold") ? 2 : 0;
  double psi = subject->invariant ? shot.angle : 0;
  double driftX = 0.012 * sin((SS_TAU * fmod(shown, 5400)) / 5400);
  double driftY = 0.012 * cos((SS_TAU * fmod(shown, 7300)) / 7300);
  int W = c->w, H = c->h;

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, W, H);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  for (int k = 0; k < 3; k++) {
    glActiveTexture(GL_TEXTURE0 + k);
    glBindTexture(GL_TEXTURE_2D, plates[k]->texture);
    glUniform1i(s->u_plate[k], k);
  }
  glUniform3f(s->u_weight, (float)weights[0], (float)weights[1], (float)weights[2]);
  glUniform3f(s->u_ratio, (float)(plates[0]->scale / view), (float)(plates[1]->scale / view),
              (float)(plates[2]->scale / view));
  glUniform2f(s->u_res, (float)W, (float)H);
  glUniform2f(s->u_grid, (float)lay->nx, (float)lay->ny);
  glUniform2f(s->u_half, (float)lay->hx, (float)lay->hy);
  glUniform1f(s->u_portrait, H > W ? 1.0f : 0.0f);
  glUniform2f(s->u_turn, (float)cos(psi), (float)sin(psi));
  glUniform2f(s->u_offset, (float)((shot.offsetX + driftX) * lay->ny), (float)((shot.offsetY + driftY) * lay->ny));
  glUniform1f(s->u_gain, (float)(pow(2, stops) * envelope * envelope));
  glUniform1f(s->u_envelope, (float)fmin(1, envelope * 4));
  glUniform1f(s->u_gamma, (float)P_num(p, "contrast"));
  glUniform1f(s->u_grain, (float)P_num(p, "grain"));
  glUniform1f(s->u_dpr, (float)c->dpr);
  glUniform3fv(s->u_black, 1, TONES[tone][0]);
  glUniform3fv(s->u_white, 1, TONES[tone][1]);
  glUniform3fv(s->u_tint, 1, TONES[tone][2]);
  glUniform1i(s->u_seed, (shot.variant % 100000) + 1);
  glUniform1i(s->u_frame, (int)(f->frame % 251));
  ss_fullscreen();
  for (int k = 2; k >= 0; k--) {
    glActiveTexture(GL_TEXTURE0 + k);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
}

static void resize(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  if (!s->haveLay) return;
  if (ctx->quality != s->quality) {
    s->quality = ctx->quality;
    arrange(s);
    return;
  }
  Layout lay = layout_of((double)ctx->w / ctx->h, short_side(s), P_num(&ctx->params, "size"));
  const Layout *old = &s->lay;
  if (lay.nx != old->nx || lay.ny != old->ny || fabs(lay.hx - old->hx) > 1e-9 || fabs(lay.hy - old->hy) > 1e-9)
    arrange(s);
}

static void destroy(void *vs) {
  State *s = vs;
  release(s);
  if (s->haveEngine) prop_free(&s->engine);
  glDeleteProgram(s->prog);
}

const ArtDesc ART = {
    .id = "052",
    .slug = "the-edge-of-shadow",
    .title = "The Edge of Shadow",
    .title_ko = "그림자의 가장자리",
    .statement = STATEMENT,
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize,
    .destroy = destroy,
};
