/*
 * 039 The Grammar of Plants — port of gallery/src/artworks/039-the-grammar-of-plants (v1.0.0).
 * Renderer: Canvas 2D (core/c2d). lsystem.ts (parametric stochastic 0L-systems
 * with exact parallel rewriting, the turtle, the six grammars and the
 * programme of a sheet) is ported line for line; its chance is a function of
 * (seed, step, position) only, so every sheet grows the same plants as the
 * gallery. The productions are closures in the original: here each is a case
 * of prod_*(), and every random draw is its own statement so that the draws
 * happen in the order JavaScript evaluates them.
 */
#include "../core/ss.h"
#include "../core/c2d.h"

#include <stdlib.h>
#include <string.h>

#ifdef __clang__
#pragma STDC FP_CONTRACT OFF
#endif

#define TAU_ 6.283185307179586
#define RAD (M_PI / 180)
#define DOWN (-M_PI / 2)
#define BIG_CLOCK 1e30 /* Infinity */

static const ParamDef PARAMS[] = {
    {"flora", P_STR, 0, "turn"}, {"age", P_NUM, 1},     {"variation", P_NUM, 0.6}, {"angle", P_NUM, 1},
    {"tropism", P_NUM, 1},       {"roots", P_BOOL, 1},  {"speed", P_NUM, 0.6},     {"rest", P_NUM, 12},
    {"press", P_NUM, 0.78},      {"weight", P_NUM, 1},  {"straps", P_BOOL, 1},     {"grain", P_NUM, 0.6},
    {"sheet", P_STR, 0, "pressed"},
};

static const RefDef REFS[] = {
    {196868, ""},
    {196868, "flora=fern sheet=cyanotype"},
    {196839, "flora=mixed"},
    {196868, "flora=shrub sheet=autumn"},
    {196868, "flora=grass sheet=ink tropism=1.5"},
    {196868, "flora=umbel variation=0"},
};

static double jround(double x) { return floor(x + 0.5); } /* Math.round */

/* ─────────────────────────── integers and chance ─────────────────────────── */
static uint32_t mix_(uint32_t a, uint32_t b) {
  return ss_hash32((a ^ ((b + 0x9e3779b9u) * 0x85ebca6bu)) + 0x632be5abu);
}
static double uniform_(uint32_t seed, uint32_t a, uint32_t b, uint32_t c) {
  return mix_(mix_(mix_(seed, a), b), c) / 4294967296.0;
}
typedef struct { uint32_t seed, a, b, n; } TDraw;
static TDraw stream_(uint32_t seed, uint32_t a, uint32_t b) { TDraw d = {seed, a, b, 0}; return d; }
static double draw_(TDraw *d) { return uniform_(d->seed, d->a, d->b, d->n++); }

/* ───────────────────────────────── L-system ──────────────────────────────── */
typedef struct {
  char s;
  unsigned char np;
  short born;
  double p[4];
} TMod;

typedef struct {
  char s;
  unsigned char np;
  double p[4];
} TProto;

typedef struct {
  TProto *v;
  int n, cap;
} TProtos;

static void emit(TProtos *o, char s, int np, double a, double b, double c, double d) {
  if (o->n == o->cap) {
    o->cap = o->cap ? o->cap * 2 : 64;
    o->v = realloc(o->v, sizeof(TProto) * (size_t)o->cap);
  }
  TProto *q = &o->v[o->n++];
  q->s = s;
  q->np = (unsigned char)np;
  q->p[0] = a; q->p[1] = b; q->p[2] = c; q->p[3] = d;
}
#define OPEN_(o) emit(o, '[', 0, 0, 0, 0, 0)
#define CLOSE_(o) emit(o, ']', 0, 0, 0, 0, 0)
#define TURN_(o, a) emit(o, '+', 1, (a), 0, 0, 0)
#define F_(o, l, b, c) emit(o, 'F', 3, (l), (b), (c), 0)

enum { LEAF_BLADE = 0, LEAF_OVATE, LEAF_LANCE, LEAF_PINNULE, LEAF_LEAFLET, LEAF_LOBED };
enum { HEAD_SPIKELET = 0, HEAD_BERRY, HEAD_FLORET, HEAD_CAPSELLA, HEAD_BUDS, HEAD_FLOWER };
enum { FAM_GRASS = 0, FAM_FERN, FAM_SHRUB, FAM_UMBEL, FAM_RACEME, FAM_CYME, NFAM };

#define T_STEM 4
#define T_LEAF 5
#define T_HEAD 4
#define T_OPEN 5
#define T_CURL 9
#define SETTLE 8
#define OPEN0 0.35
#define MAX_MODULES 24000

static double grow(double age, double T) {
  if (age <= 0) return 0;
  if (age >= T) return 1;
  double x = age / T;
  return x * x * (3 - 2 * x);
}

typedef struct {
  double heading, droopMain, droop, rootPull, w0, kw;
} TTurtle;

/* A species: the constants of its grammar (drawn from the gene stream) and its axiom. */
typedef struct {
  int family;
  double v, A;
  /* grass */
  double culms, nodes, pan, aLeaf, aPan, kmax, blade, awn;
  /* fern */
  double fronds, N, phi, M, psi, lean;
  /* shrub */
  double n0, ratio, aL, aB, pBranch, pBerry, leaf;
  /* umbel */
  double rays, rays2, spread, cut;
  /* raceme */
  double nc, Nf, beta;
  /* cyme */
  double nv, k, pBoth;
  double steps;
  TTurtle turtle;
  TProtos axiom;
} TSpecies;

/* Production ids, in the order compile() lists them per letter. */
enum {
  PR_R0, PR_R1, PR_R2,
  PR_C0, PR_C1, PR_P0, PR_P1, PR_P2, PR_S0, PR_S1, PR_S2,
  PR_A0, PR_A1, PR_B0, PR_B1,
  PR_T0, PR_T1, PR_X0, PR_X1, PR_X2,
  PR_Z0, PR_Z1, PR_UY0, PR_UY1, PR_U0, PR_u0, PR_D0, PR_D1, PR_E0, PR_E1,
  PR_I0, PR_I1, PR_RY0, PR_RY1, PR_Q0, PR_Q1,
  PR_V0, PR_V1, PR_W0, PR_W1, PR_W2,
};

/* The productions for letter s in a species (rootRules come first in every family). */
static int productions_for(int family, char s, int *out) {
  int n = 0;
  if (s == 'R') { out[n++] = PR_R0; out[n++] = PR_R1; out[n++] = PR_R2; return n; }
  switch (family) {
  case FAM_GRASS:
    if (s == 'C') { out[n++] = PR_C0; out[n++] = PR_C1; }
    else if (s == 'P') { out[n++] = PR_P0; out[n++] = PR_P1; out[n++] = PR_P2; }
    else if (s == 'S') { out[n++] = PR_S0; out[n++] = PR_S1; out[n++] = PR_S2; }
    break;
  case FAM_FERN:
    if (s == 'A') { out[n++] = PR_A0; out[n++] = PR_A1; }
    else if (s == 'B') { out[n++] = PR_B0; out[n++] = PR_B1; }
    break;
  case FAM_SHRUB:
    if (s == 'T') { out[n++] = PR_T0; out[n++] = PR_T1; }
    else if (s == 'X') { out[n++] = PR_X0; out[n++] = PR_X1; out[n++] = PR_X2; }
    break;
  case FAM_UMBEL:
    if (s == 'Z') { out[n++] = PR_Z0; out[n++] = PR_Z1; }
    else if (s == 'Y') { out[n++] = PR_UY0; out[n++] = PR_UY1; }
    else if (s == 'U') out[n++] = PR_U0;
    else if (s == 'u') out[n++] = PR_u0;
    else if (s == 'D') { out[n++] = PR_D0; out[n++] = PR_D1; }
    else if (s == 'E') { out[n++] = PR_E0; out[n++] = PR_E1; }
    break;
  case FAM_RACEME:
    if (s == 'I') { out[n++] = PR_I0; out[n++] = PR_I1; }
    else if (s == 'Y') { out[n++] = PR_RY0; out[n++] = PR_RY1; }
    else if (s == 'Q') { out[n++] = PR_Q0; out[n++] = PR_Q1; }
    break;
  default:
    if (s == 'V') { out[n++] = PR_V0; out[n++] = PR_V1; }
    else if (s == 'W') { out[n++] = PR_W0; out[n++] = PR_W1; out[n++] = PR_W2; }
    break;
  }
  return n;
}

/* An absent parameter reads as undefined in the original: every comparison with it is false. */
#define PV(i) (i < np ? p[i] : NAN)

static int prod_cond(int id, const double *p, int np) {
  double p0 = PV(0), p1 = PV(1);
  switch (id) {
  case PR_R0: case PR_C1: case PR_P2: case PR_S2: case PR_T1: case PR_Z1: case PR_D1: case PR_E1:
  case PR_I1: case PR_V1: case PR_W2:
    return p0 <= 0;
  case PR_R1: case PR_R2: case PR_C0: case PR_P0: case PR_P1: case PR_S0: case PR_S1: case PR_T0: case PR_Z0:
  case PR_D0: case PR_E0: case PR_I0: case PR_V0: case PR_W0: case PR_W1:
    return p0 > 0;
  case PR_A0: case PR_B0: case PR_Q0:
    return p0 < p1;
  case PR_A1: case PR_B1: case PR_Q1:
    return p0 >= p1;
  default:
    return 1;
  }
}

static double branch_weight(const TSpecies *S, const double *p, int np) {
  double p0 = PV(0), p3 = PV(3);
  return p3 < 2 && p0 >= 3 ? S->pBranch * (p3 == 0 ? 1 : 0.45) : 0;
}

static double prod_weight(const TSpecies *S, int id, const double *p, int np) {
  switch (id) {
  case PR_R1: return 0.6;
  case PR_R2: return 0.4;
  case PR_P0: return 0.6;
  case PR_P1: return 0.4;
  case PR_S0: return 0.72;
  case PR_S1: return 0.28;
  case PR_X0: return branch_weight(S, p, np);
  case PR_X1: return S->pBerry;
  case PR_X2: return 1 - S->pBerry - branch_weight(S, p, np);
  case PR_UY0: case PR_UY1: return 0.5;
  case PR_RY0: return 0.45;
  case PR_RY1: return 0.55;
  case PR_W0: return S->pBoth;
  case PR_W1: return 1 - S->pBoth;
  default: return 1;
  }
}

/* rnd for one module: uniform(seed, step, i, n++) from n = 1 */
typedef struct { uint32_t seed, step, i, n; } TRnd;
static double rnd_(TRnd *r) { return uniform_(r->seed, r->step, r->i, r->n++); }

static double jv(const TSpecies *S, TRnd *r, double amp) { double u = rnd_(r); return (u * 2 - 1) * amp * S->v; }
static double jroot(const TSpecies *S, TRnd *r, double amp) {
  double u = rnd_(r);
  return (u * 2 - 1) * amp * (0.4 + 0.6 * S->v);
}

static void cyme_fork(const TSpecies *S, const double *p, TRnd *r, double which, TProtos *o) {
  double l = p[1];
  double b1 = jv(S, r, 4);
  F_(o, l, b1, 0);
  double b2 = jv(S, r, 4);
  F_(o, l, b2, 0);
  double t = rnd_(r);
  for (int k = 0; k < 2; k++) {
    double s = k == 0 ? 1 : -1;
    double jj = jv(S, r, 8);
    OPEN_(o);
    TURN_(o, s * (56 + jj));
    emit(o, 'L', 4, LEAF_LANCE, 0.75 * l, s * 6, t);
    CLOSE_(o);
  }
  OPEN_(o);
  double c1 = jv(S, r, 8);
  F_(o, l * 0.8, c1, 0);
  double c2 = jv(S, r, 8);
  F_(o, l * 0.7, c2, 0);
  double tn = rnd_(r);
  emit(o, 'K', 3, HEAD_FLOWER, 0.46, tn, 0);
  CLOSE_(o);
  for (int k = 0; k < 2; k++) {
    double s = k == 0 ? 1 : -1;
    if (which != 0 && which != s) continue;
    double jj = jv(S, r, 6);
    OPEN_(o);
    TURN_(o, s * (S->beta + jj));
    emit(o, 'W', 2, p[0] - 1, l * S->ratio, 0, 0);
    CLOSE_(o);
  }
}

static double fern_profile(double x) { return pow(1 - x, 0.85) * (0.4 + 0.6 * fmin(1, x / 0.22)); }

static void prod_succ(const TSpecies *S, int id, const double *p, TRnd *r, TProtos *o) {
  double v = S->v;
  (void)v;
  switch (id) {
  case PR_R0:
    break;
  case PR_R1: {
    double g = rnd_(r);
    double b = jroot(S, r, 16);
    emit(o, 'G', 2, 0.55 + 0.3 * g, b, 0, 0);
    emit(o, 'R', 1, p[0] - 1, 0, 0, 0);
    break;
  }
  case PR_R2: {
    double g = rnd_(r);
    double b = jroot(S, r, 16);
    emit(o, 'G', 2, 0.55 + 0.3 * g, b, 0, 0);
    OPEN_(o);
    double sd = rnd_(r) < 0.5 ? -1 : 1;
    double a = rnd_(r);
    TURN_(o, sd * (28 + 20 * a));
    emit(o, 'R', 1, p[0] - 2, 0, 0, 0);
    CLOSE_(o);
    emit(o, 'R', 1, p[0] - 1, 0, 0, 0);
    break;
  }
  /* grass */
  case PR_C0: {
    double l = 0.9 + 0.38 * p[2];
    double b = p[3] * v + jv(S, r, 2.5);
    F_(o, l, b, 0);
    F_(o, l, b, 0);
    OPEN_(o);
    TURN_(o, p[1] * S->aLeaf);
    double u1 = rnd_(r);
    double u2 = rnd_(r);
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_BLADE, S->blade * (1 - 0.1 * p[2]) * (0.8 + 0.2 * u1), p[1] * (25 + 55 * u2), t);
    CLOSE_(o);
    emit(o, 'C', 4, p[0] - 1, -p[1], p[2] + 1, p[3]);
    break;
  }
  case PR_C1: {
    double l = 1.3 + 0.38 * p[2];
    F_(o, l, p[3] * v, 0);
    double b = p[3] * v + jv(S, r, 2);
    F_(o, l, b, 0);
    emit(o, 'P', 3, S->pan, p[1], 0, 0);
    break;
  }
  case PR_P0:
  case PR_P1: {
    double k = fmax(1, jround(S->kmax * (1 - p[2] / S->pan)));
    double b = jv(S, r, 5);
    F_(o, 0.95, b, 0);
    OPEN_(o);
    double a = jv(S, r, 8);
    TURN_(o, p[1] * (S->aPan + a));
    emit(o, 'S', 2, k, p[1], 0, 0);
    CLOSE_(o);
    if (id == PR_P1) {
      OPEN_(o);
      double a2 = jv(S, r, 8);
      TURN_(o, -p[1] * (S->aPan * 0.8 + a2));
      emit(o, 'S', 2, fmax(1, k - 1), -p[1], 0, 0);
      CLOSE_(o);
    }
    emit(o, 'P', 3, p[0] - 1, -p[1], p[2] + 1, 0);
    break;
  }
  case PR_P2: {
    F_(o, 0.7, 0, 0);
    double t = rnd_(r);
    emit(o, 'K', 4, HEAD_SPIKELET, 0.62, t, S->awn);
    break;
  }
  case PR_S0: {
    double b = p[1] * 3 + jv(S, r, 6);
    F_(o, 0.72, b, 0);
    OPEN_(o);
    double a = jv(S, r, 10);
    TURN_(o, -p[1] * (30 + a));
    F_(o, 0.42, 0, 0);
    double t = rnd_(r);
    emit(o, 'K', 4, HEAD_SPIKELET, 0.55, t, S->awn);
    CLOSE_(o);
    emit(o, 'S', 2, p[0] - 1, -p[1], 0, 0);
    break;
  }
  case PR_S1: {
    double b = p[1] * 3 + jv(S, r, 6);
    F_(o, 0.72, b, 0);
    emit(o, 'S', 2, p[0] - 1, -p[1], 0, 0);
    break;
  }
  case PR_S2: {
    F_(o, 0.5, 0, 0);
    double t = rnd_(r);
    emit(o, 'K', 4, HEAD_SPIKELET, 0.6, t, S->awn);
    break;
  }
  /* fern */
  case PR_A0: {
    double x = p[0] / p[1];
    double pr = fern_profile(x);
    double m = fmax(1, jround(S->M * pr * (p[1] / S->N)));
    double sc = 0.5 + 0.5 * pr;
    double b = p[3] + jv(S, r, 2.5);
    F_(o, 0.98 * (1 - 0.55 * x), b, p[2] * 32);
    for (int k = 0; k < 2; k++) {
      double s = k == 0 ? 1 : -1;
      double a = jv(S, r, 5);
      OPEN_(o);
      TURN_(o, s * (S->phi * (1 - 0.25 * x) + a));
      emit(o, 'B', 4, 0, m, sc, -s * S->lean);
      CLOSE_(o);
    }
    emit(o, 'A', 4, p[0] + 1, p[1], p[2], p[3]);
    break;
  }
  case PR_A1: {
    F_(o, 0.25, 0, 0);
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_PINNULE, 0.5, 0, t);
    break;
  }
  case PR_B0: {
    double x = p[0] / p[1];
    double size = 0.66 * p[2] * (1 - 0.72 * x);
    double t = rnd_(r);
    double b = p[3] * 2.2 + jv(S, r, 2);
    F_(o, 0.43 * p[2], b, p[3] * 13);
    OPEN_(o);
    double a1 = jv(S, r, 6);
    TURN_(o, S->psi + a1);
    emit(o, 'L', 4, LEAF_PINNULE, size, -10, t);
    CLOSE_(o);
    OPEN_(o);
    double a2 = jv(S, r, 6);
    TURN_(o, -S->psi + a2);
    emit(o, 'L', 4, LEAF_PINNULE, size, 10, t + 0.07);
    CLOSE_(o);
    emit(o, 'B', 4, p[0] + 1, p[1], p[2], p[3]);
    break;
  }
  case PR_B1: {
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_PINNULE, 0.34 * p[2], 0, t);
    break;
  }
  /* shrub */
  case PR_T0: {
    double b = -p[2] * (2 + 2 * p[3]) * v + jv(S, r, 5);
    F_(o, p[1], b, 0);
    OPEN_(o);
    double a = jv(S, r, 10);
    TURN_(o, p[2] * (S->aL + a));
    F_(o, 0.22, 0, 0);
    double u = rnd_(r);
    double jb = jv(S, r, 22);
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_OVATE, S->leaf * (1 - 0.16 * p[3]) * (0.72 + 0.28 * u), p[2] * (-10 + jb), t);
    CLOSE_(o);
    OPEN_(o);
    double a2 = jv(S, r, 8);
    TURN_(o, p[2] * (S->aB + a2));
    emit(o, 'X', 4, p[0], p[1], p[2], p[3]);
    CLOSE_(o);
    emit(o, 'T', 4, p[0] - 1, p[1] * S->ratio, -p[2], p[3]);
    break;
  }
  case PR_T1: {
    F_(o, p[1] * 0.4, 0, 0);
    double jb = jv(S, r, 16);
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_OVATE, S->leaf * 0.62 * (1 - 0.16 * p[3]), jb, t);
    break;
  }
  case PR_X0: {
    double u = rnd_(r);
    emit(o, 'T', 4, fmax(2, jround((p[0] - 1) * (0.45 + 0.4 * u))), p[1] * 0.8, p[2], p[3] + 1);
    break;
  }
  case PR_X1: {
    double b = jv(S, r, 10);
    F_(o, 0.45, b, 0);
    OPEN_(o);
    TURN_(o, 34);
    F_(o, 0.32, 0, 0);
    double t1 = rnd_(r);
    emit(o, 'K', 3, HEAD_BERRY, 0.2, t1, 0);
    CLOSE_(o);
    OPEN_(o);
    TURN_(o, -34);
    F_(o, 0.32, 0, 0);
    double t2 = rnd_(r);
    emit(o, 'K', 3, HEAD_BERRY, 0.2, t2, 0);
    CLOSE_(o);
    F_(o, 0.3, 0, 0);
    double t3 = rnd_(r);
    emit(o, 'K', 3, HEAD_BERRY, 0.22, t3, 0);
    break;
  }
  case PR_X2:
    break;
  /* umbel */
  case PR_Z0: {
    double b1 = p[2] + jv(S, r, 3);
    F_(o, 1.45, b1, 0);
    double b2 = p[2] + jv(S, r, 3);
    F_(o, 1.45, b2, 0);
    OPEN_(o);
    double a = jv(S, r, 8);
    TURN_(o, p[1] * (44 + a));
    F_(o, 0.9, p[1] * 5, 0);
    emit(o, 'D', 3, S->cut, 0.78, p[1], 0);
    CLOSE_(o);
    OPEN_(o);
    double a2 = jv(S, r, 6);
    TURN_(o, p[1] * (30 + a2));
    emit(o, 'Y', 2, p[0], p[1], 0, 0);
    CLOSE_(o);
    emit(o, 'Z', 3, p[0] - 1, -p[1], p[2], 0);
    break;
  }
  case PR_Z1: {
    F_(o, 1.7, p[2], 0);
    double b = p[2] + jv(S, r, 3);
    F_(o, 1.7, b, 0);
    double b2 = jv(S, r, 3);
    F_(o, 1.5, b2, 0);
    emit(o, 'U', 2, S->rays, 1, 0, 0);
    break;
  }
  case PR_UY0: {
    F_(o, 1.4, -p[1] * 5, 0);
    double b = -p[1] * 5 + jv(S, r, 4);
    F_(o, 1.4, b, 0);
    F_(o, 1.3, -p[1] * 4, 0);
    emit(o, 'U', 2, jround(S->rays * 0.65), 0.68, 0, 0);
    break;
  }
  case PR_UY1:
    break;
  case PR_U0:
  case PR_u0: {
    int count = (int)p[0];
    double half = id == PR_U0 ? S->spread : 70 * S->A;
    for (int i = 0; i < count; i++) {
      double x = count > 1 ? ((double)i / (count - 1)) * 2 - 1 : 0;
      double jj = jv(S, r, half / count);
      OPEN_(o);
      TURN_(o, half * x + jj);
      if (id == PR_U0) {
        double l = 1.55 * p[1] * (1 + 0.32 * x * x);
        F_(o, l, x * 4, 0);
        double b = x * 4 + jv(S, r, 4);
        F_(o, l, b, 0);
        emit(o, 'u', 2, S->rays2, p[1], 0, 0);
      } else {
        double u = rnd_(r);
        F_(o, 0.62 * p[1] * (0.85 + 0.3 * u), 0, 0);
        double t = rnd_(r);
        emit(o, 'K', 3, HEAD_FLORET, 0.12 * (0.5 + 0.5 * p[1]), t, 0);
      }
      CLOSE_(o);
    }
    break;
  }
  case PR_D0: {
    double b = p[2] * 3 + jv(S, r, 4);
    F_(o, 0.85 * p[1], b, 0);
    for (int k = 0; k < 2; k++) {
      double s = k == 0 ? 1 : -1;
      double a = jv(S, r, 8);
      OPEN_(o);
      TURN_(o, s * (52 + a));
      emit(o, 'E', 3, fmax(1, p[0] - 1), p[1] * 0.6, s, 0);
      CLOSE_(o);
    }
    emit(o, 'D', 3, p[0] - 1, p[1] * 0.86, p[2], 0);
    break;
  }
  case PR_D1: {
    F_(o, 0.3 * p[1], 0, 0);
    double jb = jv(S, r, 14);
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_LEAFLET, 0.8 * p[1], jb, t);
    break;
  }
  case PR_E0: {
    double t = rnd_(r);
    double b = p[2] * 4 + jv(S, r, 5);
    F_(o, 0.5 * p[1], b, 0);
    OPEN_(o);
    double a1 = jv(S, r, 10);
    TURN_(o, 48 + a1);
    emit(o, 'L', 4, LEAF_LEAFLET, 0.72 * p[1], -8, t);
    CLOSE_(o);
    OPEN_(o);
    double a2 = jv(S, r, 10);
    TURN_(o, -48 + a2);
    emit(o, 'L', 4, LEAF_LEAFLET, 0.72 * p[1], 8, t + 0.05);
    CLOSE_(o);
    emit(o, 'E', 3, p[0] - 1, p[1] * 0.84, p[2], 0);
    break;
  }
  case PR_E1: {
    double jb = jv(S, r, 10);
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_LEAFLET, 0.78 * p[1], jb, t);
    break;
  }
  /* raceme */
  case PR_I0: {
    double b1 = p[2] + jv(S, r, 3);
    F_(o, 1.3, b1, 0);
    double b2 = p[2] + jv(S, r, 3);
    F_(o, 1.3, b2, 0);
    OPEN_(o);
    double a = jv(S, r, 8);
    TURN_(o, p[1] * (38 + a));
    double jb = jv(S, r, 12);
    double t = rnd_(r);
    emit(o, 'L', 4, LEAF_LANCE, 1.1 + 0.28 * p[0], p[1] * (4 + jb), t);
    CLOSE_(o);
    OPEN_(o);
    double a2 = jv(S, r, 6);
    TURN_(o, p[1] * (32 + a2));
    emit(o, 'Y', 2, p[0], p[1], 0, 0);
    CLOSE_(o);
    emit(o, 'I', 3, p[0] - 1, -p[1], p[2], 0);
    break;
  }
  case PR_I1:
    emit(o, 'Q', 4, 0, S->Nf, p[1], p[2]);
    break;
  case PR_RY0: {
    F_(o, 1.1, -p[1] * 6, 0);
    double b = -p[1] * 6 + jv(S, r, 4);
    F_(o, 1.1, b, 0);
    double u = rnd_(r);
    emit(o, 'Q', 4, 0, jround(S->Nf * (0.35 + 0.25 * u)), p[1], 0);
    break;
  }
  case PR_RY1:
    break;
  case PR_Q0: {
    double b = p[3] * 0.5 + jv(S, r, 3);
    F_(o, 0.78 * (1 - 0.55 * (p[0] / p[1])), b, 0);
    OPEN_(o);
    double a = jv(S, r, 9);
    TURN_(o, p[2] * (S->beta + a));
    F_(o, 0.5, -p[2] * 4, 0);
    F_(o, 0.5, -p[2] * 4, 0);
    double t = rnd_(r);
    emit(o, 'K', 3, HEAD_CAPSELLA, 0.5, t, 0);
    CLOSE_(o);
    emit(o, 'Q', 4, p[0] + 1, p[1], -p[2], p[3]);
    break;
  }
  case PR_Q1: {
    double t = rnd_(r);
    emit(o, 'K', 3, HEAD_BUDS, 0.32, t, 0);
    break;
  }
  /* cyme */
  case PR_V0: {
    double b1 = p[2] + jv(S, r, 3);
    F_(o, p[1], b1, 0);
    double b2 = p[2] + jv(S, r, 3);
    F_(o, p[1], b2, 0);
    double t = rnd_(r);
    for (int k = 0; k < 2; k++) {
      double s = k == 0 ? 1 : -1;
      double a = jv(S, r, 8);
      double u = rnd_(r);
      OPEN_(o);
      TURN_(o, s * (50 + a));
      emit(o, 'L', 4, LEAF_LANCE, 1.5 * (0.8 + 0.2 * u), s * 8, t);
      CLOSE_(o);
    }
    emit(o, 'V', 3, p[0] - 1, p[1], p[2], 0);
    break;
  }
  case PR_V1:
    emit(o, 'W', 2, S->k, p[1] * 0.95, 0, 0);
    break;
  case PR_W0:
    cyme_fork(S, p, r, 0, o);
    break;
  case PR_W1: {
    double sd = rnd_(r) < 0.5 ? -1 : 1;
    cyme_fork(S, p, r, sd, o);
    break;
  }
  case PR_W2: {
    double b1 = jv(S, r, 8);
    F_(o, p[1] * 0.9, b1, 0);
    double b2 = jv(S, r, 8);
    F_(o, p[1] * 0.7, b2, 0);
    double t = rnd_(r);
    emit(o, 'K', 3, HEAD_FLOWER, 0.46, t, 0);
    break;
  }
  }
}

static void root_axiom(TProtos *o, int count, double depth, TDraw *ind, int on) {
  if (!on) return;
  for (int i = 0; i < count; i++) {
    double x = count > 1 ? (double)i / (count - 1) - 0.5 : 0;
    double u = draw_(ind);
    OPEN_(o);
    TURN_(o, 180 + x * 110 + (u - 0.5) * 20);
    emit(o, 'R', 1, depth + (i % 2), 0, 0, 0);
    CLOSE_(o);
  }
}

typedef struct {
  double variation, angle, tropism;
  int roots;
  int flora; /* family, or -1 'turn', -2 'mixed' */
  double age;
} TOptions;

static void make_species(TSpecies *S, int family, TDraw *gene, TDraw *ind, const TOptions *op) {
  memset(S, 0, sizeof *S);
  S->family = family;
  double v = op->variation, A = op->angle;
  S->v = v;
  S->A = A;
  TProtos *ax = &S->axiom;
  double tr = op->tropism;
  switch (family) {
  case FAM_GRASS: {
    S->culms = 2 + floor(draw_(gene) * 3);
    S->nodes = 4 + floor(draw_(gene) * 2);
    S->pan = 7 + floor(draw_(gene) * 4);
    S->aLeaf = (20 + 10 * draw_(gene)) * A;
    S->aPan = (30 + 26 * draw_(gene)) * A;
    S->kmax = 3 + floor(draw_(gene) * 3);
    S->blade = 5 + 3 * draw_(gene);
    S->awn = draw_(gene);
    root_axiom(ax, 6, 4, ind, op->roots);
    int basal = 3 + (int)floor(draw_(ind) * 3);
    for (int i = 0; i < basal; i++) {
      double s = i % 2 ? -1 : 1;
      double th = s * (10 + 34 * draw_(ind));
      double u1 = draw_(ind);
      double u2 = draw_(ind);
      double u3 = draw_(ind);
      OPEN_(ax);
      TURN_(ax, th);
      emit(ax, 'L', 4, LEAF_BLADE, S->blade * (0.55 + 0.45 * u1), s * (30 + 60 * u2), u3);
      CLOSE_(ax);
    }
    int culms = (int)S->culms;
    for (int i = 0; i < culms; i++) {
      double x = culms > 1 ? (double)i / (culms - 1) - 0.5 : 0;
      double u1 = draw_(ind);
      double u2 = draw_(ind);
      OPEN_(ax);
      TURN_(ax, x * 22 + (u1 - 0.5) * 8 * v);
      emit(ax, 'C', 4, S->nodes - (i % 2), i % 2 ? -1 : 1, 0, (u2 - 0.5) * 5);
      CLOSE_(ax);
    }
    S->steps = S->nodes + 1 + S->pan + S->kmax + 1;
    S->turtle = (TTurtle){0, 0.004 * tr, 0.05 * tr, 0.18, 0.035, 0.011};
    break;
  }
  case FAM_FERN: {
    S->fronds = 1 + floor(draw_(gene) * 2.5);
    S->N = 18 + floor(draw_(gene) * 6);
    S->phi = (56 + 16 * draw_(gene)) * A;
    S->M = 10 + floor(draw_(gene) * 5);
    S->psi = (58 + 12 * draw_(gene)) * A;
    S->lean = 0.6 + 0.8 * draw_(gene);
    root_axiom(ax, 5, 2, ind, op->roots);
    int fronds = (int)S->fronds;
    for (int f = 0; f < fronds; f++) {
      double x = fronds > 1 ? (double)f / (fronds - 1) - 0.5 : 0;
      double b = (x * 5 + (draw_(ind) - 0.5) * 4) * v;
      double n = jround(S->N * (f == 0 ? 1 : 0.62 + 0.3 * draw_(ind)));
      double stipe = 1 + 0.5 * draw_(ind);
      double u = draw_(ind);
      OPEN_(ax);
      TURN_(ax, x * 44 + (u - 0.5) * 10);
      F_(ax, stipe, b, 0);
      F_(ax, stipe, b, 0);
      F_(ax, stipe, b, 0);
      emit(ax, 'A', 4, 0, n, f % 2 ? -1 : 1, b * 0.5);
      CLOSE_(ax);
    }
    S->steps = S->N + 4;
    S->turtle = (TTurtle){0, 0.004 * tr, 0.012 * tr, 0.18, 0.028, 0.008};
    break;
  }
  case FAM_SHRUB: {
    S->n0 = 9 + floor(draw_(gene) * 4);
    S->ratio = 0.93 + 0.04 * draw_(gene);
    S->aL = (46 + 16 * draw_(gene)) * A;
    S->aB = (34 + 16 * draw_(gene)) * A;
    S->pBranch = 0.42 + 0.22 * draw_(gene);
    S->pBerry = 0.03 + 0.15 * draw_(gene);
    S->leaf = 1.5 + 0.6 * draw_(gene);
    double lean = (draw_(ind) - 0.5) * 6 * v;
    F_(ax, 1.1, lean, 0);
    F_(ax, 1.1, lean, 0);
    double sd = draw_(ind) < 0.5 ? -1 : 1;
    emit(ax, 'T', 4, S->n0, 1.25, sd, 0);
    S->steps = S->n0 + 5;
    S->turtle = (TTurtle){0, 0, 0.006 * tr, 0.18, 0.04, 0.0125};
    break;
  }
  case FAM_UMBEL: {
    S->nodes = 3 + floor(draw_(gene) * 3);
    S->rays = 9 + floor(draw_(gene) * 7);
    S->rays2 = 8 + floor(draw_(gene) * 5);
    S->spread = (50 + 22 * draw_(gene)) * A;
    S->cut = 4 + floor(draw_(gene) * 2);
    double lean = (draw_(ind) - 0.5) * 5 * v;
    root_axiom(ax, 3, 3, ind, op->roots);
    int basal = 1 + (int)floor(draw_(ind) * 2);
    for (int i = 0; i < basal; i++) {
      double s = i % 2 ? -1 : 1;
      double u = draw_(ind);
      OPEN_(ax);
      TURN_(ax, s * (38 + 30 * u));
      F_(ax, 1.3, s * 4, 0);
      F_(ax, 1.3, s * 4, 0);
      emit(ax, 'D', 3, S->cut + 1, 1, s, 0);
      CLOSE_(ax);
    }
    double sd = draw_(ind) < 0.5 ? -1 : 1;
    emit(ax, 'Z', 3, S->nodes, sd, lean, 0);
    S->steps = S->nodes + S->cut + 6;
    S->turtle = (TTurtle){0, 0, 0.006 * tr, 0.2, 0.035, 0.012};
    break;
  }
  case FAM_RACEME: {
    S->nc = 2 + floor(draw_(gene) * 3);
    S->Nf = 14 + floor(draw_(gene) * 8);
    S->beta = (58 + 18 * draw_(gene)) * A;
    double lean = (draw_(ind) - 0.5) * 5 * v;
    root_axiom(ax, 3, 3, ind, op->roots);
    int rosette = 5 + (int)floor(draw_(ind) * 3);
    for (int i = 0; i < rosette; i++) {
      double s = i % 2 ? -1 : 1;
      int den = (rosette - 1) >> 1;
      double th = s * (38 + 62 * ((double)(i >> 1) / (den > 1 ? den : 1)) + (draw_(ind) - 0.5) * 14);
      double u1 = draw_(ind);
      double u2 = draw_(ind);
      double u3 = draw_(ind);
      OPEN_(ax);
      TURN_(ax, th);
      emit(ax, 'L', 4, LEAF_LOBED, 2.3 + 1.5 * u1, s * (8 + 22 * u2), u3);
      CLOSE_(ax);
    }
    double sd = draw_(ind) < 0.5 ? -1 : 1;
    emit(ax, 'I', 3, S->nc, sd, lean, 0);
    S->steps = S->nc + S->Nf + 3;
    S->turtle = (TTurtle){0, 0, 0.004 * tr, 0.2, 0.035, 0.012};
    break;
  }
  default: {
    S->family = FAM_CYME;
    S->nv = 2 + floor(draw_(gene) * 2);
    S->k = 4 + floor(draw_(gene) * 1.6);
    S->beta = (24 + 14 * draw_(gene)) * A;
    S->ratio = 0.76 + 0.08 * draw_(gene);
    S->pBoth = 0.5 + 0.3 * draw_(gene);
    root_axiom(ax, 4, 2, ind, op->roots);
    int stems = 1 + (int)floor(draw_(ind) * 2);
    for (int i = 0; i < stems; i++) {
      double x = stems > 1 ? i - 0.5 : 0;
      double u1 = draw_(ind);
      double u2 = draw_(ind);
      OPEN_(ax);
      TURN_(ax, x * 30 + (u1 - 0.5) * 8);
      emit(ax, 'V', 3, S->nv - (i ? 1 : 0), 1.5, (x * 6 + (u2 - 0.5) * 5) * v, 0);
      CLOSE_(ax);
    }
    S->steps = S->nv + S->k + 3;
    S->turtle = (TTurtle){0, 0, 0.002 * tr, 0.2, 0.03, 0.01};
    break;
  }
  }
}

/* The words of derivation steps 0‥steps, as indices into a pool of modules
 * (a module copied by the identity production is shared, as in the original). */
typedef struct {
  TMod *pool;
  int npool, cappool;
  int **words;
  int *lens;
  int nwords;
} THistory;

static int pool_add(THistory *h, char s, int np, const double *p, int born) {
  if (h->npool == h->cappool) {
    h->cappool = h->cappool ? h->cappool * 2 : 1024;
    h->pool = realloc(h->pool, sizeof(TMod) * (size_t)h->cappool);
  }
  TMod *m = &h->pool[h->npool];
  m->s = s;
  m->np = (unsigned char)np;
  m->born = (short)born;
  for (int k = 0; k < 4; k++) m->p[k] = k < np ? p[k] : 0;
  return h->npool++;
}

static void develop(THistory *h, const TSpecies *S, int steps, uint32_t seed) {
  memset(h, 0, sizeof *h);
  h->nwords = steps + 1;
  h->words = calloc((size_t)h->nwords, sizeof(int *));
  h->lens = calloc((size_t)h->nwords, sizeof(int));
  int n0 = S->axiom.n;
  h->words[0] = malloc(sizeof(int) * (size_t)(n0 > 0 ? n0 : 1));
  for (int i = 0; i < n0; i++) h->words[0][i] = pool_add(h, S->axiom.v[i].s, S->axiom.v[i].np, S->axiom.v[i].p, 0);
  h->lens[0] = n0;
  TProtos succ = {0};
  int *out = NULL, cap = 0;
  for (int step = 1; step <= steps; step++) {
    const int *prev = h->words[step - 1];
    int plen = h->lens[step - 1];
    int n = 0;
    for (int i = 0; i < plen; i++) {
      const TMod *m = &h->pool[prev[i]];
      int list[4];
      int nl = productions_for(S->family, m->s, list);
      int chosen = -1, count = 0;
      double total = 0;
      for (int k = 0; k < nl; k++) {
        if (!prod_cond(list[k], m->p, m->np)) continue;
        double w = prod_weight(S, list[k], m->p, m->np);
        if (w <= 0) continue;
        total += w;
        count++;
        chosen = list[k];
      }
      if (chosen < 0) {
        if (n + 1 > cap) { cap = cap ? cap * 2 : 1024; out = realloc(out, sizeof(int) * (size_t)cap); }
        out[n++] = prev[i];
        continue;
      }
      if (count > 1) {
        double u = uniform_(seed, (uint32_t)step, (uint32_t)i, 0) * total;
        for (int k = 0; k < nl; k++) {
          if (!prod_cond(list[k], m->p, m->np)) continue;
          double w = prod_weight(S, list[k], m->p, m->np);
          if (w <= 0) continue;
          chosen = list[k];
          u -= w;
          if (u < 0) break;
        }
      }
      TRnd r = {seed, (uint32_t)step, (uint32_t)i, 1};
      double p[4];
      memcpy(p, m->p, sizeof p);
      succ.n = 0;
      prod_succ(S, chosen, p, &r, &succ);
      if (n + succ.n > cap) {
        while (n + succ.n > cap) cap = cap ? cap * 2 : 1024;
        out = realloc(out, sizeof(int) * (size_t)cap);
      }
      for (int k = 0; k < succ.n; k++) out[n++] = pool_add(h, succ.v[k].s, succ.v[k].np, succ.v[k].p, step);
    }
    if (n > MAX_MODULES) {
      h->lens[step] = plen;
      h->words[step] = malloc(sizeof(int) * (size_t)(plen > 0 ? plen : 1));
      memcpy(h->words[step], prev, sizeof(int) * (size_t)plen);
    } else {
      h->lens[step] = n;
      h->words[step] = malloc(sizeof(int) * (size_t)(n > 0 ? n : 1));
      memcpy(h->words[step], out, sizeof(int) * (size_t)n);
    }
  }
  free(out);
  free(succ.v);
}

static void history_free(THistory *h) {
  for (int i = 0; i < h->nwords; i++) free(h->words[i]);
  free(h->words);
  free(h->lens);
  free(h->pool);
  memset(h, 0, sizeof *h);
}

/* ─────────────────────────────────── turtle ──────────────────────────────── */
typedef struct {
  int n, cap;
  float *x, *y, *len, *load, *hw;
  int32_t *prev, *parent;
  unsigned char *kind, *depth, *tip;
  int m, capo;
  float *ox, *oy, *oa, *os, *oage, *obend, *otone, *oaux;
  unsigned char *okind;
  double minX, maxX, minY, maxY, length;
} TSkeleton;

static void sk_reserve(TSkeleton *k, int points, int organs) {
  if (k->cap < points) {
    int c = (int)ceil(points * 1.25) + 16;
    k->cap = c;
    k->x = realloc(k->x, sizeof(float) * c);
    k->y = realloc(k->y, sizeof(float) * c);
    k->len = realloc(k->len, sizeof(float) * c);
    k->load = realloc(k->load, sizeof(float) * c);
    k->hw = realloc(k->hw, sizeof(float) * c);
    k->prev = realloc(k->prev, sizeof(int32_t) * c);
    k->parent = realloc(k->parent, sizeof(int32_t) * c);
    k->kind = realloc(k->kind, (size_t)c);
    k->depth = realloc(k->depth, (size_t)c);
    k->tip = realloc(k->tip, (size_t)c);
  }
  if (k->capo < organs) {
    int c = (int)ceil(organs * 1.25) + 16;
    k->capo = c;
    k->ox = realloc(k->ox, sizeof(float) * c);
    k->oy = realloc(k->oy, sizeof(float) * c);
    k->oa = realloc(k->oa, sizeof(float) * c);
    k->os = realloc(k->os, sizeof(float) * c);
    k->oage = realloc(k->oage, sizeof(float) * c);
    k->obend = realloc(k->obend, sizeof(float) * c);
    k->otone = realloc(k->otone, sizeof(float) * c);
    k->oaux = realloc(k->oaux, sizeof(float) * c);
    k->okind = realloc(k->okind, (size_t)c);
  }
}

static void sk_free(TSkeleton *k) {
  free(k->x); free(k->y); free(k->len); free(k->load); free(k->hw); free(k->prev); free(k->parent);
  free(k->kind); free(k->depth); free(k->tip);
  free(k->ox); free(k->oy); free(k->oa); free(k->os); free(k->oage); free(k->obend); free(k->otone);
  free(k->oaux); free(k->okind);
  memset(k, 0, sizeof *k);
}

#define STACK 7
static double *g_stack;
static int g_stack_cap;

static void interpret(const THistory *h, int wi, double t, const TTurtle *spec, TSkeleton *out) {
  const int *word = h->words[wi];
  int wn = h->lens[wi];
  sk_reserve(out, 2 * wn + 2, wn + 1);
  int n = 0, m = 0;
  double x = 0, y = 0, a = spec->heading * RAD;
  int pt = -1, started = 0, depth = 0, sp = 0;
  double minX = 0, maxX = 0, minY = 0, maxY = 0, total = 0;
  for (int i = 0; i < wn; i++) {
    const TMod *mod = &h->pool[word[i]];
    const double *p = mod->p;
    switch (mod->s) {
    case 'F':
    case 'G': {
      double age = t - mod->born;
      int root = mod->s == 'G';
      double L = p[0] * grow(age, T_STEM);
      if (p[1] != 0) a += p[1] * RAD;
      if (p[2] != 0) a += p[2] * RAD * (1 - grow(age, T_CURL));
      double pull = root ? spec->rootPull : depth > 0 ? spec->droop : spec->droopMain;
      if (pull != 0) a += pull * L * sin(DOWN - a);
      if (!started) {
        out->x[n] = (float)x;
        out->y[n] = (float)y;
        out->prev[n] = -1;
        out->parent[n] = pt;
        out->len[n] = 0;
        out->load[n] = 0;
        out->kind[n] = root ? 1 : 0;
        out->depth[n] = (unsigned char)depth;
        out->tip[n] = 0;
        pt = n++;
        started = 1;
      }
      x += L * cos(a);
      y += L * sin(a);
      out->x[n] = (float)x;
      out->y[n] = (float)y;
      out->prev[n] = pt;
      out->parent[n] = -1;
      out->len[n] = (float)L;
      out->load[n] = 0;
      out->kind[n] = root ? 1 : 0;
      out->depth[n] = (unsigned char)depth;
      out->tip[n] = 1;
      out->tip[pt] = 0;
      pt = n++;
      total += L;
      if (x < minX) minX = x;
      else if (x > maxX) maxX = x;
      if (y < minY) minY = y;
      else if (y > maxY) maxY = y;
      break;
    }
    case '+':
      a += p[0] * RAD * (OPEN0 + (1 - OPEN0) * grow(t - mod->born, T_OPEN));
      break;
    case '[':
      if (sp + STACK > g_stack_cap) {
        g_stack_cap = g_stack_cap ? g_stack_cap * 2 : STACK * 64;
        g_stack = realloc(g_stack, sizeof(double) * (size_t)g_stack_cap);
      }
      g_stack[sp++] = x;
      g_stack[sp++] = y;
      g_stack[sp++] = a;
      g_stack[sp++] = pt;
      g_stack[sp++] = started;
      g_stack[sp++] = depth;
      sp++;
      started = 0;
      depth++;
      break;
    case ']':
      if (sp >= STACK) {
        sp -= STACK;
        x = g_stack[sp];
        y = g_stack[sp + 1];
        a = g_stack[sp + 2];
        pt = (int)g_stack[sp + 3];
        started = (int)g_stack[sp + 4];
        depth = (int)g_stack[sp + 5];
      }
      break;
    case 'L':
    case 'K': {
      double age = t - mod->born;
      int leaf = mod->s == 'L';
      double size = p[1] * grow(age, leaf ? T_LEAF : T_HEAD);
      out->ox[m] = (float)x;
      out->oy[m] = (float)y;
      out->oa[m] = (float)a;
      out->os[m] = (float)size;
      out->oage[m] = (float)age;
      out->okind[m] = (unsigned char)(leaf ? p[0] : p[0] + 16);
      out->obend[m] = (float)(leaf ? p[2] * RAD : 0);
      out->otone[m] = (float)(leaf ? p[3] : p[2]);
      out->oaux[m] = (float)(leaf ? 0 : p[3]);
      m++;
      if (pt >= 0) out->load[pt] = (float)(out->load[pt] + size * (leaf ? 0.6 : 0.4));
      double tx = x + size * cos(a), ty = y + size * sin(a);
      if (tx < minX) minX = tx;
      else if (tx > maxX) maxX = tx;
      if (ty < minY) minY = ty;
      else if (ty > maxY) maxY = ty;
      break;
    }
    default:
      break;
    }
  }
  for (int i = n - 1; i >= 0; i--) {
    double carried = out->load[i];
    out->hw[i] = (float)(0.5 * (spec->w0 * fmin(1, carried * 2) + spec->kw * sqrt(carried)) * (out->kind[i] ? 0.6 : 1));
    int to = out->prev[i] >= 0 ? out->prev[i] : out->parent[i];
    if (to >= 0) out->load[to] = (float)(out->load[to] + (carried + out->len[i]));
  }
  out->n = n;
  out->m = m;
  out->minX = minX;
  out->maxX = maxX;
  out->minY = minY;
  out->maxY = maxY;
  out->length = total;
}

/* ─────────────────────────────── the sheet ───────────────────────────────── */
#define MAX_SPECIMENS 8
#define GROW_STEPS 30
#define SPREAD_STEPS 12
#define FIRST_STEP 5
static const double ORDER[8] = {0, 0.5, 0.25, 0.75, 0.125, 0.625, 0.375, 0.875};
#define SHEET_STEPS (SPREAD_STEPS * 0.875 + GROW_STEPS)

static void family_order(uint32_t seed, int *order) {
  for (int i = 0; i < NFAM; i++) order[i] = i;
  for (int i = NFAM - 1; i > 0; i--) {
    int k = (int)floor(uniform_(seed, 0x0f10, (uint32_t)i, 0) * (i + 1));
    int t = order[i];
    order[i] = order[k];
    order[k] = t;
  }
}

static int family_of(uint32_t seed, int sheet, int k, int flora) {
  if (flora >= 0) return flora;
  int order[NFAM];
  family_order(seed, order);
  if (flora == -1) return order[sheet % NFAM];
  return order[(k + sheet * 5 + sheet / NFAM) % NFAM];
}

typedef struct {
  int family;
  TSpecies species;
  int steps;
  THistory history;
  TTurtle turtle;
  double start, rate, end;
  double minX, maxX, minY, maxY;
} TSpecimen;

static void specimen_of(TSpecimen *out, uint32_t seed, int sheet, int k, const TOptions *o, TSkeleton *sk) {
  int family = family_of(seed, sheet, k, o->flora);
  uint32_t geneSeed = o->flora == -2 ? mix_(mix_(seed, (uint32_t)sheet), 0x51ed + (uint32_t)k) : mix_(seed, (uint32_t)sheet);
  uint32_t indSeed = mix_(mix_(seed, (uint32_t)sheet), 0xa11ce + (uint32_t)k);
  TDraw gene = stream_(geneSeed, 1, 0), ind0 = stream_(indSeed, 2, 0);
  memset(out, 0, sizeof *out);
  make_species(&out->species, family, &gene, &ind0, o);
  out->family = out->species.family;
  TDraw ind = stream_(indSeed, 3, 0);
  double stage = k == 0 ? 1 : 0.7 + 0.3 * draw_(&ind);
  int steps = (int)fmax(3, jround(out->species.steps * o->age * stage));
  double tilt = (draw_(&ind) - 0.5) * 16 * (0.3 + 0.7 * o->variation);
  out->turtle = out->species.turtle;
  out->turtle.heading = 90 + tilt;
  out->steps = steps;
  develop(&out->history, &out->species, steps, indSeed);
  interpret(&out->history, steps, steps + SETTLE, &out->turtle, sk);
  out->rate = (out->species.steps + SETTLE) / GROW_STEPS;
  out->start = SPREAD_STEPS * ORDER[k % 8];
  out->end = out->start + (steps + SETTLE) / out->rate;
  out->minX = sk->minX;
  out->maxX = sk->maxX;
  out->minY = sk->minY;
  out->maxY = sk->maxY;
}

static void specimen_free(TSpecimen *sp) {
  history_free(&sp->history);
  free(sp->species.axiom.v);
}

static double local_time(const TSpecimen *sp, double c) {
  return fmin(sp->steps + SETTLE, fmax(0, (c - sp->start) * sp->rate));
}
static int word_at(const TSpecimen *sp, double t) { return (int)fmin(sp->steps, fmax(0, floor(t))); }
static double rest_time(const TSpecimen *sp) { return sp->steps + SETTLE; }

/* ──────────────────────────────── tones.ts ───────────────────────────────── */
typedef struct {
  const char *id;
  uint32_t paper;
  int dark;
  uint32_t stem, root, leaves[4], rib, petals[4];
  int npetals;
  uint32_t straw, fruit, strap;
  int hasStrap;
} TTone;

static const TTone TONES[] = {
    {"pressed", 0xe9e2cf, 0, 0x5e5434, 0x8b7b5c, {0x77804c, 0x868a55, 0x928852, 0x6c7747}, 0x494427,
     {0xc59a34, 0x9682a6, 0xbd857c, 0xb3a57a}, 4, 0xa48c52, 0x5b2e2a, 0xf5f0e3, 1},
    {"ink", 0xebe6da, 0, 0x2b2723, 0x6a655c, {0x4b4740, 0x57524b, 0x403c37, 0x625d54}, 0x191715,
     {0x77716a, 0x8a857c}, 2, 0x6a655c, 0x24211e, 0xf6f2e8, 1},
    {"cyanotype", 0x0d2c52, 1, 0xcfe0f0, 0x8fb2d4, {0x9fc0e0, 0xb2cfe9, 0x8fb4d8, 0xc0d9ee}, 0xf4faff,
     {0xe6f1fa}, 1, 0xc9dcee, 0xeef6fc, 0, 0},
    {"autumn", 0xece6d8, 0, 0x5b3423, 0x8f7460, {0xb4532d, 0xc26d36, 0xa5432b, 0xc88d47}, 0x4a2317,
     {0xcf9f55, 0xc98a78}, 2, 0xb08a4e, 0x3b130d, 0xf6f1e6, 1},
};

static const TTone *get_tone(const char *id) {
  for (int i = 0; i < SS_COUNT(TONES); i++)
    if (strcmp(TONES[i].id, id) == 0) return &TONES[i];
  return &TONES[0];
}

static C2DColor rgba_(uint32_t hex, double alpha) {
  return c2d_rgba8((hex >> 16) & 255, (hex >> 8) & 255, hex & 255, alpha);
}

/* ─────────────────────────────── artwork.ts ──────────────────────────────── */
#define OPENING 0.55
#define TURN_SECONDS 2.8
#define MARGIN 0.045
#define STRAP_STEPS 1.2
#define GRAIN_SIZE 256

typedef struct { double s, ox, oy; } TPlace;
typedef struct { double x, y, a, w; } TStrap;

typedef struct {
  int no;
  TSpecimen specimens[MAX_SPECIMENS];
  uint32_t accent;
  double keyW, keyH;
  int count;
  TPlace places[MAX_SPECIMENS];
  TStrap straps[MAX_SPECIMENS][2];
  int nstraps[MAX_SPECIMENS];
} TSheet;

typedef struct {
  C2D *canvas;
  int sheet; /* sheet number held, −1 none */
  unsigned baked;
} TLayer;

/* Leaf outlines: half width (as a share of the length) along the midrib, u in 0‥1. */
enum { SH_BLADE, SH_OVATE, SH_LANCE, SH_PINNULE, SH_LEAFLET, SH_LOBED, SH_PETAL, SH_GRAIN };
typedef struct { double a, b, peak; } TBeta;
static TBeta beta_(double a, double b) {
  TBeta t = {a, b, pow(a / (a + b), a) * pow(b / (a + b), b)};
  return t;
}
static double beta_at(const TBeta *t, double u) { return (pow(u, t->a) * pow(1 - u, t->b)) / t->peak; }

typedef struct {
  const ArtCtx *ctx;
  TOptions opts;
  int sheetNo;
  TSheet *cur, *prev;
  double clock, rested, turning;

  const TTone *tone;
  C2D *g, *paper;
  int paperValid;
  TLayer layers[2];
  TSkeleton skeleton;

  float *bx, *by, *bh;
  int cb;
  float lx[64], ly[64], rx[64], ry[64];
  TBeta OVATE, LANCE, LEAFLET, PETAL, GRAIN;

  C2DPath *stems, *hair, *roots, *leaves[4], *ribs, *veins, *petals, *straw, *fruit;
} State;

static double smooth_(double x) {
  double t = fmin(1, fmax(0, x));
  return t * t * (3 - 2 * t);
}

static double shape_at(const State *s, int shape, double u) {
  switch (shape) {
  case SH_BLADE: return fmin(1, u / 0.06) * pow(1 - u, 0.5);
  case SH_OVATE: return beta_at(&s->OVATE, u);
  case SH_LANCE: return beta_at(&s->LANCE, u);
  case SH_PINNULE: return sqrt(fmax(0, 1 - pow(u, 2.6))) * fmin(1, 0.55 + u * 3);
  case SH_LEAFLET: return beta_at(&s->LEAFLET, u);
  case SH_LOBED: return beta_at(&s->LANCE, u) * (0.45 + 0.55 * pow(fabs(cos(u * M_PI * 4.5)), 0.6));
  case SH_PETAL: return beta_at(&s->PETAL, u);
  default: return beta_at(&s->GRAIN, u);
  }
}

/* ─────────────────────────────── state ───────────────────────────────────── */
static void read_options(State *s) {
  const Params *p = &s->ctx->params;
  const char *flora = P_str(p, "flora");
  static const char *const FAMS[NFAM] = {"grass", "fern", "shrub", "umbel", "raceme", "cyme"};
  s->opts.flora = -1;
  if (strcmp(flora, "mixed") == 0) s->opts.flora = -2;
  for (int i = 0; i < NFAM; i++)
    if (strcmp(flora, FAMS[i]) == 0) s->opts.flora = i;
  s->opts.age = P_num(p, "age");
  s->opts.variation = P_num(p, "variation");
  s->opts.angle = P_num(p, "angle");
  s->opts.tropism = P_num(p, "tropism");
  s->opts.roots = P_bool(p, "roots");
}

static TSheet *make_sheet(State *s, int no) {
  TSheet *sh = calloc(1, sizeof *sh);
  sh->no = no;
  for (int k = 0; k < MAX_SPECIMENS; k++) specimen_of(&sh->specimens[k], s->ctx->seed, no, k, &s->opts, &s->skeleton);
  sh->accent = ss_hash32(mix_(s->ctx->seed, (uint32_t)no) ^ 0x5eed);
  sh->keyW = -1;
  return sh;
}

static void free_sheet(TSheet *sh) {
  if (!sh) return;
  for (int k = 0; k < MAX_SPECIMENS; k++) specimen_free(&sh->specimens[k]);
  free(sh);
}

static void drop_layers(State *s) {
  for (int i = 0; i < 2; i++) {
    s->layers[i].sheet = -1;
    s->layers[i].baked = 0;
  }
  if (s->cur) s->cur->keyW = -1;
  if (s->prev) s->prev->keyW = -1;
}

/* ─────────────────────────────── layout ──────────────────────────────────── */
static void straps_of(State *s, const TSpecimen *sp, const TPlace *place, TStrap *out, int *nout) {
  TSkeleton *sk = &s->skeleton;
  interpret(&sp->history, sp->steps, rest_time(sp), &sp->turtle, sk);
  double top = sk->maxY;
  double weight = P_num(&s->ctx->params, "weight");
  static const double BANDS[2][2] = {{0.16, 0.3}, {0.5, 0.66}};
  *nout = 0;
  for (int b = 0; b < 2; b++) {
    double lo = BANDS[b][0], hi = BANDS[b][1];
    int pick = -1;
    for (int i = 0; i < sk->n; i++) {
      if (sk->kind[i] || sk->prev[i] < 0) continue;
      double h = sk->y[i] / top;
      if (h < lo || h > hi) continue;
      if (pick < 0 || sk->hw[i] > sk->hw[pick]) pick = i;
    }
    if (pick < 0) continue;
    int q = sk->prev[pick];
    double mx = ((double)sk->x[pick] + sk->x[q]) / 2, my = ((double)sk->y[pick] + sk->y[q]) / 2;
    TStrap *st = &out[(*nout)++];
    st->x = place->ox + mx * place->s;
    st->y = place->oy - my * place->s;
    st->a = atan2(-((double)sk->y[pick] - sk->y[q]), (double)sk->x[pick] - sk->x[q]);
    st->w = sk->hw[pick] * place->s * weight;
  }
}

static void arrange(State *s, TSheet *sheet) {
  const ArtCtx *ctx = s->ctx;
  double W = ctx->w / ctx->dpr, H = ctx->h / ctx->dpr;
  if (sheet->keyW == W && sheet->keyH == H) return;
  sheet->keyW = W;
  sheet->keyH = H;
  double pad = MARGIN * fmin(W, H);
  const TSpecimen *sp = sheet->specimens;
  double bestScore = -1, bestS = 1;
  int bestRows = 1, bestCols = 1;
  for (int rows = 1; rows <= 2; rows++) {
    for (int cols = 1; cols <= MAX_SPECIMENS; cols++) {
      int count = rows * cols;
      if (count > MAX_SPECIMENS || count < 2) continue;
      double sw = (W - 2 * pad) / cols, sh = (H - 2 * pad) / rows;
      double sc = INFINITY;
      for (int k = 0; k < count; k++)
        sc = fmin(sc, fmin((sw * 1.06) / (sp[k].maxX - sp[k].minX), (sh * 0.92) / (sp[k].maxY - sp[k].minY)));
      double score = sc * pow(count, 0.5);
      if (score > bestScore) {
        bestScore = score;
        bestRows = rows;
        bestCols = cols;
        bestS = sc;
      }
    }
  }
  int rows = bestRows, cols = bestCols;
  double sc = bestS;
  int count = rows * cols;
  double sw = (W - 2 * pad) / cols, sh = (H - 2 * pad) / rows;
  int shift = (int)(sheet->accent % (uint32_t)count);
  sheet->count = count;
  for (int k = 0; k < count; k++) {
    int slot = (k + shift) % count;
    double cx = pad + (slot % cols + 0.5) * sw;
    double cy = pad + (slot / cols + 0.5) * sh;
    const TSpecimen *p = &sp[k];
    double bw = (p->maxX - p->minX) * sc, bh = (p->maxY - p->minY) * sc;
    double jx = (uniform_(ctx->seed, (uint32_t)sheet->no, (uint32_t)k, 71) - 0.5) * fmax(0, sw - bw) * 0.4;
    double jy = (uniform_(ctx->seed, (uint32_t)sheet->no, (uint32_t)k, 72) - 0.5) * fmax(0, sh - bh) * 0.6;
    TPlace *pl = &sheet->places[k];
    pl->s = sc;
    pl->ox = cx + jx - ((p->minX + p->maxX) / 2) * sc;
    pl->oy = cy + jy + ((p->minY + p->maxY) / 2) * sc;
    straps_of(s, p, pl, sheet->straps[k], &sheet->nstraps[k]);
  }
}

/* ─────────────────────────────── drawing ─────────────────────────────────── */
static void leaf(State *s, C2DPath *path, C2DPath *rib, double x, double y, double a, double len, double bend,
                 double ratio, int n, int shape, C2DPath *veins) {
  float *lx = s->lx, *ly = s->ly, *rx = s->rx, *ry = s->ry;
  double ds = len / n;
  double cx = x, cy = y;
  if (rib) c2d_path_move_to(rib, x, y);
  for (int i = 1; i < n; i++) {
    double u = (double)i / n;
    double th = a + bend * (u - 0.5 / n);
    double dx = cos(th), dy = -sin(th);
    cx += dx * ds;
    cy += dy * ds;
    double h = ratio * len * shape_at(s, shape, u);
    lx[i] = (float)(cx - dy * h);
    ly[i] = (float)(cy + dx * h);
    rx[i] = (float)(cx + dy * h);
    ry[i] = (float)(cy - dx * h);
    if (rib) {
      c2d_path_line_to(rib, cx, cy);
      if (veins && i < n - 1) {
        for (int k = 0; k < 2; k++) {
          double sgn = k == 0 ? 1 : -1;
          double r = h * 0.98;
          double ax = cos(th + sgn * 0.95), ay = -sin(th + sgn * 0.95);
          double ex = cx + (ax * 0.8 + dx * 0.55) * r, ey = cy + (ay * 0.8 + dy * 0.55) * r;
          c2d_path_move_to(veins, cx, cy);
          c2d_path_quadratic_curve_to(veins, cx + ax * r * 0.55, cy + ay * r * 0.55, ex, ey);
        }
      }
    }
  }
  double th = a + bend;
  double tx = cx + cos(th) * ds, ty = cy - sin(th) * ds;
  if (rib) c2d_path_line_to(rib, tx, ty);
  c2d_path_move_to(path, x, y);
  if (n <= 6) {
    for (int i = 1; i < n; i++) c2d_path_line_to(path, lx[i], ly[i]);
    c2d_path_line_to(path, tx, ty);
    for (int i = n - 1; i >= 1; i--) c2d_path_line_to(path, rx[i], ry[i]);
  } else {
    for (int i = 1; i < n - 1; i++)
      c2d_path_quadratic_curve_to(path, lx[i], ly[i], ((double)lx[i] + lx[i + 1]) / 2, ((double)ly[i] + ly[i + 1]) / 2);
    c2d_path_quadratic_curve_to(path, lx[n - 1], ly[n - 1], tx, ty);
    c2d_path_quadratic_curve_to(path, rx[n - 1], ry[n - 1], ((double)rx[n - 1] + rx[n - 2]) / 2,
                                ((double)ry[n - 1] + ry[n - 2]) / 2);
    for (int i = n - 2; i >= 2; i--)
      c2d_path_quadratic_curve_to(path, rx[i], ry[i], ((double)rx[i] + rx[i - 1]) / 2, ((double)ry[i] + ry[i - 1]) / 2);
    c2d_path_quadratic_curve_to(path, rx[1], ry[1], x, y);
  }
  c2d_path_close(path);
}

/* Draw specimen k of `sheet` at local time t. */
static void paint(State *s, C2D *ctx, const TSheet *sheet, int k, double t) {
  const TSpecimen *sp = &sheet->specimens[k];
  double sc = sheet->places[k].s, ox = sheet->places[k].ox, oy = sheet->places[k].oy;
  TSkeleton *sk = &s->skeleton;
  interpret(&sp->history, word_at(sp, t), t, &sp->turtle, sk);
  const TTone *tone = s->tone;
  int low = s->ctx->quality == Q_LOW;
  double weight = P_num(&s->ctx->params, "weight"), press = P_num(&s->ctx->params, "press");

  C2DPath *stems = s->stems, *hair = s->hair, *roots = s->roots, *ribs = s->ribs, *veins = s->veins;
  C2DPath *petals = s->petals, *straw = s->straw, *fruit = s->fruit;
  c2d_path_reset(stems); c2d_path_reset(hair); c2d_path_reset(roots); c2d_path_reset(ribs);
  c2d_path_reset(veins); c2d_path_reset(petals); c2d_path_reset(straw); c2d_path_reset(fruit);
  for (int q = 0; q < 4; q++) c2d_path_reset(s->leaves[q]);
  double hairWidth = 0;
  int hairCount = 0;

  /* axes */
  if (s->cb < sk->n + 2) {
    s->cb = sk->n + 64;
    s->bx = realloc(s->bx, sizeof(float) * (size_t)s->cb);
    s->by = realloc(s->by, sizeof(float) * (size_t)s->cb);
    s->bh = realloc(s->bh, sizeof(float) * (size_t)s->cb);
  }
  float *bx = s->bx, *by = s->by, *bh = s->bh;
  for (int i = 0; i < sk->n; i++) {
    if (!sk->tip[i]) continue;
    int c = 0;
    for (int q = i; q >= 0; q = sk->prev[q]) {
      bx[c] = (float)(ox + sk->x[q] * sc);
      by[c] = (float)(oy - sk->y[q] * sc);
      bh[c] = (float)(sk->hw[q] * sc * weight);
      c++;
    }
    double foot = bh[c - 1];
    if (sk->kind[i] == 1 || foot < 0.62) {
      C2DPath *path = sk->kind[i] == 1 ? roots : hair;
      c2d_path_move_to(path, bx[c - 1], by[c - 1]);
      for (int q = c - 2; q >= 0; q--) c2d_path_line_to(path, bx[q], by[q]);
      if (sk->kind[i] == 0) {
        hairWidth += foot;
        hairCount++;
      }
      continue;
    }
    for (int pass = 0; pass < 2; pass++) {
      for (int q0 = 0; q0 < c; q0++) {
        int q = pass == 0 ? c - 1 - q0 : q0;
        int a = c - 1 < q + 1 ? c - 1 : q + 1;
        int b = q - 1 > 0 ? q - 1 : 0;
        double dx = (double)bx[b] - bx[a], dy = (double)by[b] - by[a];
        double d = hypot(dx, dy);
        if (d == 0) d = 1;
        dx /= d;
        dy /= d;
        double h = fmax(0.32, bh[q]) * (pass == 0 ? 1 : -1);
        double px = bx[q] - dy * h, py = by[q] + dx * h;
        if (pass == 0 && q0 == 0) c2d_path_move_to(stems, px, py);
        else c2d_path_line_to(stems, px, py);
      }
    }
    c2d_path_close(stems);
  }

  /* organs */
  for (int i = 0; i < sk->m; i++) {
    double size = sk->os[i] * sc;
    if (size < 0.4) continue;
    double x = ox + sk->ox[i] * sc, y = oy - sk->oy[i] * sc;
    double a = sk->oa[i];
    int kind = sk->okind[i];
    double tn = sk->otone[i];
    int li = (int)floor(tn * 4);
    C2DPath *leafPath = s->leaves[li < 3 ? li : 3];
    if (kind < 16) {
      double bend = sk->obend[i];
      switch (kind) {
      case LEAF_BLADE:
        leaf(s, leafPath, low ? NULL : ribs, x, y, a, size, bend, 0.024, low ? 8 : 14, SH_BLADE, NULL);
        break;
      case LEAF_OVATE:
        leaf(s, leafPath, ribs, x, y, a, size, bend, 0.25, low ? 7 : 11, SH_OVATE, !low && size > 26 ? veins : NULL);
        break;
      case LEAF_LANCE:
        leaf(s, leafPath, ribs, x, y, a, size, bend, 0.11, low ? 6 : 9, SH_LANCE, NULL);
        break;
      case LEAF_PINNULE:
        leaf(s, leafPath, NULL, x, y, a, size, bend, 0.21, low ? 4 : 6, SH_PINNULE, NULL);
        break;
      case LEAF_LEAFLET:
        leaf(s, leafPath, NULL, x, y, a, size, bend, 0.15, low ? 4 : 6, SH_LEAFLET, NULL);
        break;
      default:
        leaf(s, leafPath, ribs, x, y, a, size, bend, 0.17, low ? 14 : 26, SH_LOBED, NULL);
        break;
      }
      continue;
    }
    double age = sk->oage[i];
    double cs = cos(a), sn = -sin(a);
    switch (kind - 16) {
    case HEAD_SPIKELET: {
      leaf(s, straw, NULL, x, y, a, size, 0, 0.2, 5, SH_GRAIN, NULL);
      double awn = sk->oaux[i];
      if (!low && awn > 0.35) {
        c2d_path_move_to(hair, x + cs * size * 0.9, y + sn * size * 0.9);
        c2d_path_line_to(hair, x + cs * size * (1.5 + awn), y + sn * size * (1.5 + awn));
      }
      break;
    }
    case HEAD_BERRY: {
      double cx = x + cs * size, cy = y + sn * size;
      c2d_path_move_to(fruit, cx + size, cy);
      c2d_path_arc(fruit, cx, cy, size, 0, TAU_, 0);
      break;
    }
    case HEAD_FLORET: {
      double r = fmax(0.7, size);
      double cx = x + cs * r, cy = y + sn * r;
      c2d_path_move_to(petals, cx + r, cy);
      c2d_path_arc(petals, cx, cy, r, 0, TAU_, 0);
      break;
    }
    case HEAD_CAPSELLA: {
      double bud = 1 - grow(age - 2, 2.5);
      double open = grow(age - 2, 2.5) * (1 - grow(age - 7.5, 3));
      double pod = grow(age - 7, 7);
      if (bud > 0.02) {
        double r = size * 0.22 * bud;
        c2d_path_move_to(leafPath, x + cs * r + r, y + sn * r);
        c2d_path_arc(leafPath, x + cs * r, y + sn * r, r, 0, TAU_, 0);
      }
      if (open > 0.02) {
        for (int q = 0; q < 4; q++)
          leaf(s, petals, NULL, x, y, a + (q - 1.5) * 0.62, size * 0.55 * open, 0, 0.26, 4, SH_PETAL, NULL);
      }
      if (pod > 0.02) {
        double L = size * 1.05 * pod;
#define PX(u, w) (x + cs * L * (u) + sn * L * (w))
#define PY(u, w) (y + sn * L * (u) - cs * L * (w))
        c2d_path_move_to(leafPath, x, y);
        for (int k2 = 0; k2 < 2; k2++) {
          double sgn = k2 == 0 ? 1 : -1;
          double c1x = PX(0.5, 0.42 * sgn), c1y = PY(0.5, 0.42 * sgn);
          double p1x = PX(0.94, 0.4 * sgn), p1y = PY(0.94, 0.4 * sgn);
          double c2x = PX(1.1, 0.22 * sgn), c2y = PY(1.1, 0.22 * sgn);
          double nx = PX(0.86, 0), ny = PY(0.86, 0);
          if (sgn == 1) {
            c2d_path_quadratic_curve_to(leafPath, c1x, c1y, p1x, p1y);
            c2d_path_quadratic_curve_to(leafPath, c2x, c2y, nx, ny);
          } else {
            c2d_path_quadratic_curve_to(leafPath, c2x, c2y, p1x, p1y);
            c2d_path_quadratic_curve_to(leafPath, c1x, c1y, x, y);
          }
        }
#undef PX
#undef PY
        c2d_path_close(leafPath);
        if (!low) {
          c2d_path_move_to(ribs, x, y);
          c2d_path_line_to(ribs, x + cs * L * 0.86, y + sn * L * 0.86);
        }
      }
      break;
    }
    case HEAD_BUDS: {
      for (int q = 0; q < 3; q++) {
        double r = size * (0.34 - 0.05 * q);
        double cx = x + cs * r * (0.9 + q * 0.5) + sn * r * (q - 1) * 0.9;
        double cy = y + sn * r * (0.9 + q * 0.5) - cs * r * (q - 1) * 0.9;
        c2d_path_move_to(leafPath, cx + r, cy);
        c2d_path_arc(leafPath, cx, cy, r, 0, TAU_, 0);
      }
      break;
    }
    default: {
      double turn = tn * 1.3;
      for (int q = 0; q < 5; q++)
        leaf(s, petals, NULL, x, y, a + turn + (q * TAU_) / 5, size, 0, 0.23, low ? 4 : 6, SH_PETAL, NULL);
      double r = size * 0.16;
      c2d_path_move_to(fruit, x + r, y);
      c2d_path_arc(fruit, x, y, r, 0, TAU_, 0);
      break;
    }
    }
  }

  c2d_save(ctx);
  c2d_composite(ctx, tone->dark ? C2D_SCREEN : C2D_MULTIPLY);
  c2d_line_join(ctx, C2D_ROUND_JOIN);
  c2d_line_cap(ctx, C2D_ROUND);

  c2d_stroke_color(ctx, rgba_(tone->root, 0.75));
  c2d_line_width(ctx, fmin(1.2, fmax(0.6, sc * 0.035 * weight)));
  c2d_stroke_path(ctx, roots);

  for (int q = 0; q < 4; q++) {
    c2d_fill_color(ctx, rgba_(tone->leaves[q], press));
    c2d_fill_path(ctx, s->leaves[q], C2D_NONZERO);
  }
  if (!low) {
    c2d_stroke_color(ctx, rgba_(tone->rib, tone->dark ? 0.22 : 0.3));
    c2d_line_width(ctx, 0.6);
    for (int q = 0; q < 4; q++) c2d_stroke_path(ctx, s->leaves[q]);
  }
  c2d_stroke_color(ctx, rgba_(tone->rib, tone->dark ? 0.4 : 0.5));
  c2d_line_width(ctx, fmin(1, fmax(0.5, sc * 0.03)));
  c2d_stroke_path(ctx, ribs);
  c2d_stroke_color(ctx, rgba_(tone->rib, tone->dark ? 0.2 : 0.24));
  c2d_line_width(ctx, 0.5);
  c2d_stroke_path(ctx, veins);

  c2d_fill_color(ctx, rgba_(tone->straw, 0.85));
  c2d_fill_path(ctx, straw, C2D_NONZERO);
  c2d_fill_color(ctx, rgba_(tone->petals[sheet->accent % (uint32_t)tone->npetals], fmin(1, press + 0.08)));
  c2d_fill_path(ctx, petals, C2D_NONZERO);
  if (!low) {
    c2d_stroke_color(ctx, rgba_(tone->rib, 0.22));
    c2d_line_width(ctx, 0.5);
    c2d_stroke_path(ctx, petals);
  }
  c2d_fill_color(ctx, rgba_(tone->fruit, 0.86));
  c2d_fill_path(ctx, fruit, C2D_NONZERO);

  c2d_fill_color(ctx, rgba_(tone->stem, 0.94));
  c2d_fill_path(ctx, stems, C2D_NONZERO);
  c2d_stroke_color(ctx, rgba_(tone->stem, 0.9));
  c2d_line_width(ctx, fmin(1.25, fmax(0.65, hairCount ? (2 * hairWidth) / hairCount : 0.8)));
  c2d_stroke_path(ctx, hair);
  c2d_restore(ctx);
}

static void draw_straps(State *s, C2D *ctx, const TSheet *sheet, double clock) {
  const TTone *tone = s->tone;
  if (!tone->hasStrap || !P_bool(&s->ctx->params, "straps")) return;
  C2DColor colour = rgba_(tone->strap, 1);
  for (int k = 0; k < sheet->count; k++) {
    const TSpecimen *sp = &sheet->specimens[k];
    double on = smooth_((clock - sp->end) / STRAP_STEPS);
    if (on <= 0) continue;
    double unit = fmax(1.8, sheet->places[k].s * 0.13);
    for (int i = 0; i < sheet->nstraps[k]; i++) {
      const TStrap *st = &sheet->straps[k][i];
      double half = st->w + unit * 2.4;
      c2d_save(ctx);
      c2d_translate(ctx, st->x, st->y);
      c2d_rotate(ctx, st->a + M_PI / 2);
      c2d_global_alpha(ctx, on);
      c2d_fill_color(ctx, c2d_rgba8(40, 30, 10, 0.16));
      c2d_fill_rect(ctx, -half + 0.6, -unit / 2 + 0.9, half * 2, unit);
      c2d_fill_color(ctx, colour);
      c2d_fill_rect(ctx, -half, -unit / 2, half * 2, unit);
      c2d_stroke_color(ctx, c2d_rgba8(90, 75, 45, 0.28));
      c2d_line_width(ctx, 0.5);
      c2d_stroke_rect(ctx, -half, -unit / 2, half * 2, unit);
      c2d_restore(ctx);
    }
  }
}

/* The sheet itself: tone, a little unevenness, fibres, grain. Fixed, not the seed's. */
static void ensure_paper(State *s) {
  if (s->paperValid) return;
  const ArtCtx *ctx = s->ctx;
  int w = ctx->w, h = ctx->h;
  double dpr = ctx->dpr;
  const TTone *tone = s->tone;
  double grain = P_num(&ctx->params, "grain");
  s->paperValid = 1;
  drop_layers(s);
  if (!s->paper) {
    s->paper = c2d_new(w, h);
    c2d_set_opaque(s->paper, 1);
  } else {
    c2d_resize(s->paper, w, h);
  }
  C2D *g = s->paper;
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_fill_color(g, rgba_(tone->paper, 1));
  c2d_fill_rect(g, 0, 0, w, h);
  if (grain <= 0) return;
  int inkc[3] = {70, 50, 20}, liftc[3] = {255, 250, 235};
  if (tone->dark) {
    inkc[0] = inkc[1] = inkc[2] = 255;
    liftc[0] = liftc[1] = liftc[2] = 0;
  }
  uint32_t hsh = 0x39a7;
#define RND() ((hsh = ss_hash32(hsh + 0x9e3779b9u)) / 4294967296.0)
  for (int i = 0; i < 14; i++) {
    double cx = RND() * w;
    double cy = RND() * h;
    double r = (0.18 + 0.3 * RND()) * fmax(w, h);
    const int *c = i % 2 ? inkc : liftc;
    C2DPaint cloud = c2d_radial_gradient(cx, cy, 0, cx, cy, r);
    c2d_add_stop(&cloud, 0, c2d_rgba8(c[0], c[1], c[2], 0.035 * grain));
    c2d_add_stop(&cloud, 1, c2d_rgba8(c[0], c[1], c[2], 0));
    c2d_fill_paint(g, &cloud);
    c2d_fill_rect(g, 0, 0, w, h);
  }
  {
    const int *c = tone->dark ? (const int[3]){0, 0, 0} : inkc;
    C2DPaint edge = c2d_radial_gradient(w / 2.0, h / 2.0, fmin(w, h) * 0.35, w / 2.0, h / 2.0, hypot(w, h) * 0.56);
    c2d_add_stop(&edge, 0, c2d_rgba8(c[0], c[1], c[2], 0));
    c2d_add_stop(&edge, 1, c2d_rgba8(c[0], c[1], c[2], (tone->dark ? 0.3 : 0.1) * grain));
    c2d_fill_paint(g, &edge);
    c2d_fill_rect(g, 0, 0, w, h);
  }
  if (ctx->quality != Q_LOW) {
    int count = (int)jround(((double)w * h) / (5200 * dpr * dpr));
    c2d_line_width(g, 0.6 * dpr);
    c2d_line_cap(g, C2D_ROUND);
    for (int i = 0; i < count; i++) {
      double x = RND() * w;
      double y = RND() * h;
      double a = RND() * TAU_;
      double r1 = RND();
      double r2 = RND();
      double len = (3 + 14 * r1 * r2) * dpr;
      double curl = (RND() - 0.5) * 1.6;
      const int *c = RND() < 0.7 ? inkc : liftc;
      double al = (0.05 + 0.1 * RND()) * grain;
      c2d_stroke_color(g, c2d_rgba8(c[0], c[1], c[2], al));
      c2d_begin_path(g);
      c2d_move_to(g, x, y);
      c2d_quadratic_curve_to(g, x + cos(a + curl) * len * 0.5, y + sin(a + curl) * len * 0.5, x + cos(a) * len,
                             y + sin(a) * len);
      c2d_stroke(g);
    }
  }
#undef RND
  {
    static uint8_t data[GRAIN_SIZE * GRAIN_SIZE * 4];
    uint32_t hh = 0x9e3779b9u;
    for (int i = 0; i < GRAIN_SIZE * GRAIN_SIZE; i++) {
      hh = ss_hash32(hh + 0x9e3779b9u);
      uint8_t v = (hh & 1) ? 255 : 0;
      data[i * 4] = data[i * 4 + 1] = data[i * 4 + 2] = v;
      data[i * 4 + 3] = (uint8_t)jround(((hh >> 8) & 15) * 0.9 * grain);
    }
    C2D *noise = c2d_new(GRAIN_SIZE, GRAIN_SIZE);
    c2d_put_image_data(noise, data, GRAIN_SIZE, GRAIN_SIZE, 0, 0);
    C2DPaint pattern = c2d_pattern(noise);
    c2d_fill_paint(g, &pattern);
    c2d_fill_rect(g, 0, 0, w, h);
    c2d_flush();
    c2d_free(noise);
  }
}

/* The layer holding `sheet`: the paper and every specimen that is at rest at `clock`. */
static TLayer *layer_for(State *s, TSheet *sheet, double clock) {
  const ArtCtx *ctx = s->ctx;
  int pw = ctx->w, ph = ctx->h;
  double dpr = ctx->dpr;
  TLayer *layer = NULL;
  for (int i = 0; i < 2; i++)
    if (s->layers[i].sheet == sheet->no) { layer = &s->layers[i]; break; }
  if (!layer) {
    const TSheet *other = sheet == s->cur ? s->prev : s->cur;
    for (int i = 0; i < 2 && !layer; i++)
      if (!other || s->layers[i].sheet != other->no) layer = &s->layers[i];
    if (!layer) layer = &s->layers[0];
    layer->sheet = sheet->no;
    layer->baked = 0;
    if (!layer->canvas) {
      layer->canvas = c2d_new(pw, ph);
      c2d_set_opaque(layer->canvas, 1);
    } else if (c2d_width(layer->canvas) != pw || c2d_height(layer->canvas) != ph) {
      c2d_resize(layer->canvas, pw, ph);
    }
    C2D *g = layer->canvas;
    c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
    c2d_composite(g, C2D_SOURCE_OVER);
    c2d_global_alpha(g, 1);
    if (sheet->no & 1) c2d_set_transform(g, -1, 0, 0, 1, pw, 0);
    c2d_draw_image(g, s->paper, 0, 0);
    c2d_set_transform(g, dpr, 0, 0, dpr, 0, 0);
  }
  for (int k = 0; k < sheet->count; k++) {
    if (layer->baked & (1u << k)) continue;
    const TSpecimen *sp = &sheet->specimens[k];
    if (clock < sp->end) continue;
    paint(s, layer->canvas, sheet, k, rest_time(sp));
    layer->baked |= 1u << k;
  }
  return layer;
}

static void draw_growing(State *s, C2D *ctx, const TSheet *sheet, const TLayer *layer, double clock) {
  for (int k = 0; k < sheet->count; k++) {
    if (layer->baked & (1u << k)) continue;
    const TSpecimen *sp = &sheet->specimens[k];
    if (clock <= sp->start) continue;
    paint(s, ctx, sheet, k, local_time(sp, clock));
  }
}

/* ─────────────────────────────── lifecycle ───────────────────────────────── */
static void init(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  s->OVATE = beta_(0.62, 1.05);
  s->LANCE = beta_(0.7, 1.15);
  s->LEAFLET = beta_(0.8, 1.0);
  s->PETAL = beta_(1.1, 0.5);
  s->GRAIN = beta_(0.8, 0.9);
  s->g = c2d_new_main(ctx);
  s->stems = c2d_path_new(); s->hair = c2d_path_new(); s->roots = c2d_path_new(); s->ribs = c2d_path_new();
  s->veins = c2d_path_new(); s->petals = c2d_path_new(); s->straw = c2d_path_new(); s->fruit = c2d_path_new();
  for (int q = 0; q < 4; q++) s->leaves[q] = c2d_path_new();
  for (int i = 0; i < 2; i++) s->layers[i].sheet = -1;
  s->tone = get_tone(P_str(&ctx->params, "sheet"));
  read_options(s);
  /* reset() */
  s->sheetNo = 0;
  s->cur = make_sheet(s, 0);
  s->prev = NULL;
  s->clock = OPENING * SHEET_STEPS;
  s->rested = 0;
  s->turning = -1;
  drop_layers(s);
}

static void update(void *sp, const Frame *f) {
  State *s = sp;
  const Params *p = &s->ctx->params;
  double dt = f->dt;
  if (s->turning >= 0) {
    s->turning += dt;
    if (s->turning >= TURN_SECONDS) {
      s->turning = -1;
      free_sheet(s->prev);
      s->prev = NULL;
    }
  }
  s->clock += P_num(p, "speed") * dt;
  if (s->clock >= SHEET_STEPS + STRAP_STEPS) {
    s->rested += dt;
    if (s->rested >= P_num(p, "rest")) {
      free_sheet(s->prev);
      s->prev = s->cur;
      s->sheetNo++;
      s->cur = make_sheet(s, s->sheetNo);
      s->clock = FIRST_STEP;
      s->rested = 0;
      s->turning = 0;
    }
  }
}

static void render(void *sp, const Frame *f) {
  State *s = sp;
  const ArtCtx *ctx = s->ctx;
  C2D *g = s->g;
  double dpr = ctx->dpr, W = ctx->w / dpr, H = ctx->h / dpr;
  int pw = ctx->w, ph = ctx->h;
  ensure_paper(s);

  arrange(s, s->cur);
  TLayer *layer = layer_for(s, s->cur, s->clock);
  c2d_save(g);
  c2d_set_transform(g, 1, 0, 0, 1, 0, 0);
  c2d_composite(g, C2D_SOURCE_OVER);
  c2d_global_alpha(g, 1);
  c2d_draw_image(g, layer->canvas, 0, 0);
  c2d_restore(g);
  draw_growing(s, g, s->cur, layer, s->clock);
  draw_straps(s, g, s->cur, s->clock);

  if (s->turning >= 0 && s->prev) {
    arrange(s, s->prev);
    TLayer *old = layer_for(s, s->prev, BIG_CLOCK);
    double e = smooth_(s->turning / TURN_SECONDS);
    double c = cos((e * M_PI) / 2), lift = sin((e * M_PI) / 2);
    double edge = W * c;
    double reach = fmin(W - edge, 0.18 * W * lift + 2);
    if (reach > 1) {
      C2DPaint gr = c2d_linear_gradient(edge, 0, edge + reach, 0);
      c2d_add_stop(&gr, 0, c2d_rgba(0, 0, 0, 0.3 * lift));
      c2d_add_stop(&gr, 1, c2d_rgba(0, 0, 0, 0));
      c2d_fill_paint(g, &gr);
      c2d_fill_rect(g, edge, 0, reach, H);
    }
    if (edge > 0.5) {
      c2d_save(g);
      c2d_set_transform(g, c, 0, 0, 1, 0, 0);
      c2d_draw_image_scaled(g, old->canvas, 0, 0, pw, ph);
      c2d_restore(g);
      c2d_save(g);
      c2d_transform(g, c, 0, 0, 1, 0, 0);
      draw_straps(s, g, s->prev, BIG_CLOCK);
      c2d_restore(g);
      C2DPaint shade = c2d_linear_gradient(0, 0, edge, 0);
      c2d_add_stop(&shade, 0, c2d_rgba(0, 0, 0, 0.1 * lift));
      c2d_add_stop(&shade, 1, c2d_rgba(0, 0, 0, 0.34 * lift));
      c2d_fill_paint(g, &shade);
      c2d_fill_rect(g, 0, 0, edge, H);
      c2d_fill_color(g, c2d_rgba(0, 0, 0, 0.35 * fmin(1, lift * 4)));
      c2d_fill_rect(g, edge - 1, 0, 1, H);
    }
  }
  (void)f;
  c2d_present(g);
}

static void resize(void *sp, const ArtCtx *ctx) {
  State *s = sp;
  s->ctx = ctx;
  c2d_resize_main(s->g, ctx);
  s->paperValid = 0;
  drop_layers(s);
}

static void destroy(void *sp) {
  State *s = sp;
  free_sheet(s->cur);
  free_sheet(s->prev);
  for (int i = 0; i < 2; i++) c2d_free(s->layers[i].canvas);
  c2d_free(s->paper);
  c2d_free(s->g);
  c2d_path_free(s->stems); c2d_path_free(s->hair); c2d_path_free(s->roots); c2d_path_free(s->ribs);
  c2d_path_free(s->veins); c2d_path_free(s->petals); c2d_path_free(s->straw); c2d_path_free(s->fruit);
  for (int q = 0; q < 4; q++) c2d_path_free(s->leaves[q]);
  sk_free(&s->skeleton);
  free(s->bx); free(s->by); free(s->bh);
}

const ArtDesc ART = {
    .id = "039",
    .slug = "the-grammar-of-plants",
    .title = "The Grammar of Plants",
    .title_ko = "풀의 문법",
    .statement =
        "In 1968 the botanist Aristid Lindenmayer proposed that the development of a plant could be written the "
        "way a language is: as a set of rules that replace each letter of a word by other letters. What makes it "
        "biology and not linguistics is one detail. In a grammar of the usual kind the rules are applied one at "
        "a time; in his, every letter is rewritten in the same instant, because every cell of a growing filament "
        "divides on its own clock without waiting for its neighbours. From that single change come branching, "
        "self-similarity, and the look of things that grew. This work keeps the rewriting exact and puts it "
        "where plants are kept as documents: on a herbarium sheet. A sheet holds one species, that is, one "
        "grammar, and several individuals of it. Where the grammar leaves something to chance (whether a bud "
        "wakes, to which side a stem forks, how far an angle strays) the individuals part ways, and seeing them "
        "side by side is seeing what a stochastic rule means. The words are rewritten in steps, but nothing on "
        "the sheet jumps: each letter knows the step in which it was written, and is drawn at the size its age "
        "allows. A plant is taken eight steps after its last rewriting, as it is, with its topmost flowers still "
        "open, and strapped to the paper. Then the sheet is turned.",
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
