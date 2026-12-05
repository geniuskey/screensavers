/*
 * 013 Lines of Force — port of gallery/src/artworks/013-lines-of-force (v1.0.0).
 * Renderer: single fragment shader (ShaderArtwork); charge positions and
 * values computed on the CPU from field.ts.
 */
#include "../core/ss.h"

#include <stdlib.h>
#include <string.h>

#define MAX_CHARGES 9

static const char *FRAGMENT =
    "#version 300 es\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "\n"
    "uniform vec2 uResolution;\n"
    "uniform int uCount;\n"
    "uniform vec2 uPos[9];\n"
    "uniform float uQ[9];\n"
    "uniform float uUnit;      // world units (half canvas heights) per pixel\n"
    "uniform float uPx;        // one design pixel, in device pixels\n"
    "uniform float uSpacing;   // target distance between lines, device pixels\n"
    "uniform float uWeight;\n"
    "uniform float uE0;\n"
    "uniform float uHatch;\n"
    "uniform float uPerUnit;\n"
    "uniform float uCores;\n"
    "uniform int uMode;\n"
    "uniform int uSamples;\n"
    "uniform float uDark;\n"
    "uniform float uFrame;\n"
    "uniform vec3 uBackground;\n"
    "uniform sampler2D uLut;\n"
    "out vec4 o;\n"
    "\n"
    "const float TAU = 6.283185307179586;\n"
    "const float KMAX = 18.0;\n"
    "\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "\n"
    "float hash1(float n) {\n"
    "  return hash(vec2(n + 0.5, 7.5 - 0.37 * n));\n"
    "}\n"
    "\n"
    "// Fraction of a pixel covered by a strip of width w whose centre is d away.\n"
    "float strip(float d, float w) {\n"
    "  return clamp(0.5 + 0.5 * w - d, 0.0, 1.0) - clamp(0.5 - 0.5 * w - d, 0.0, 1.0);\n"
    "}\n"
    "\n"
    "// A filing: a needle occupying the first part of its cell along the line.\n"
    "float needle(float u) {\n"
    "  return smoothstep(0.0, 0.16, u) * (1.0 - smoothstep(0.56, 0.78, u));\n"
    "}\n"
    "\n"
    "// One sample of the plate at p. Returns (ink, ink x tone).\n"
    "vec2 samplePlate(vec2 p) {\n"
    "  // -- The field: E = sum q (r - ri) / |r - ri|^2 ------------------------------\n"
    "  vec2 E = vec2(0.0);\n"
    "  float solid = 0.0;   // ink of the charges themselves\n"
    "  float open = 0.0;    // paper showing through a negative charge\n"
    "  for (int i = 0; i < 9; i++) {\n"
    "    if (i >= uCount) break;\n"
    "    vec2 d = p - uPos[i];\n"
    "    float r2 = max(dot(d, d), 1e-10);\n"
    "    E += uQ[i] * d / r2;\n"
    "    float rpx = sqrt(r2) / uUnit;\n"
    "    float radius = uPx * (2.2 + 2.0 * sqrt(abs(uQ[i])));\n"
    "    if (uQ[i] > 0.0) {\n"
    "      solid = max(solid, clamp(radius - rpx + 0.5, 0.0, 1.0));\n"
    "    } else {\n"
    "      open = max(open, clamp(radius - rpx + 0.5, 0.0, 1.0));\n"
    "      solid = max(solid, strip(abs(rpx - radius), 1.25 * uPx));\n"
    "    }\n"
    "  }\n"
    "  solid *= uCores;\n"
    "  open *= uCores;\n"
    "\n"
    "  float e = length(E);\n"
    "  float tone = e / (e + uE0);\n"
    "  // Gradient of h = psi / 2pi (lines per unit charge), per pixel. By the\n"
    "  // Cauchy-Riemann equations it is the same for the potential.\n"
    "  float g = e / TAU * uUnit;\n"
    "\n"
    "  float ink = 0.0;\n"
    "  if (uMode == 4) {\n"
    "    // Faraday's count: a fixed number of lines per unit of charge, so their\n"
    "    // density on the plate is the strength of the field.\n"
    "    float a = 0.0;\n"
    "    for (int i = 0; i < 9; i++) {\n"
    "      if (i >= uCount) break;\n"
    "      vec2 d = p - uPos[i];\n"
    "      a += fract(uPerUnit * uQ[i] * atan(d.y, d.x) / TAU);\n"
    "    }\n"
    "    a = fract(a);\n"
    "    float pitch = 1.0 / max(g * uPerUnit, 1e-30);\n"
    "    float w = 1.15 * uPx * uWeight;\n"
    "    float line = strip(abs(fract(a + 0.5) - 0.5) * pitch, w);\n"
    "    // Where the lines stand closer than they can be drawn, lay their tone.\n"
    "    float wash = min(1.0, w / pitch);\n"
    "    ink = mix(wash, line, smoothstep(1.6 * uPx, 3.2 * uPx, pitch));\n"
    "  } else {\n"
    "    // -- The ruling: the octave whose lines stand uSpacing..2*uSpacing apart --\n"
    "    float level = clamp(-log2(max(g * uSpacing, 1e-30)), 0.0, KMAX);\n"
    "    float k = min(floor(level), KMAX - 1.0);\n"
    "    float f = level - k;\n"
    "    float m = exp2(k);\n"
    "    float pitch = 1.0 / max(g * m, 1e-30);\n"
    "    float between = f * f * (3.0 - 2.0 * f);\n"
    "    // Too weak a field to rule: the plate is left bare at neutral points.\n"
    "    float present = 1.0 - smoothstep(KMAX - 4.0, KMAX - 1.5, level);\n"
    "\n"
    "    // Level functions at this octave, each term wrapped before it is summed\n"
    "    // so that no precision is spent on whole turns.\n"
    "    float j = min(k, 5.0);         // line identities repeat every 2^j lines\n"
    "    float period = exp2(j);\n"
    "    float a = 0.0;   // stream function: lines of force at whole numbers\n"
    "    float b = 0.0;   // potential: equipotentials at whole numbers\n"
    "    float A = 0.0;   // stream function, in units of 2^j lines\n"
    "    float B = 0.0;   // potential, in units of four lines\n"
    "    for (int i = 0; i < 9; i++) {\n"
    "      if (i >= uCount) break;\n"
    "      vec2 d = p - uPos[i];\n"
    "      float r2 = max(dot(d, d), 1e-10);\n"
    "      float turn = uQ[i] * atan(d.y, d.x) / TAU;\n"
    "      float depth = -uQ[i] * 0.5 * log(r2) / TAU;\n"
    "      a += fract(m * turn);\n"
    "      b += fract(m * depth);\n"
    "      A += fract(m / period * turn);\n"
    "      B += fract(0.25 * m * depth);\n"
    "    }\n"
    "    a = fract(a);\n"
    "    b = fract(b);\n"
    "    A = fract(A);\n"
    "    B = fract(B);\n"
    "\n"
    "    float body = pow(tone, 1.15);\n"
    "    float w = uSpacing * uWeight * mix(0.075, 0.6, body);\n"
    "    float wholeA = abs(fract(a + 0.5) - 0.5) * pitch;\n"
    "    float halfA = abs(a - 0.5) * pitch;\n"
    "    float wholeB = abs(fract(b + 0.5) - 0.5) * pitch;\n"
    "    float halfB = abs(b - 0.5) * pitch;\n"
    "\n"
    "    float force = max(strip(wholeA, w), strip(halfA, w * between));\n"
    "    float level2 = 0.0;\n"
    "    if (uMode == 0) {\n"
    "      // Engraver's tones: the line swells with the field, and in the darks a\n"
    "      // second ruling - the equipotentials - is laid across it.\n"
    "      float wc = w * 0.72 * uHatch * smoothstep(0.5, 0.86, tone);\n"
    "      level2 = max(strip(wholeB, wc), strip(halfB, wc * between));\n"
    "    } else if (uMode == 1) {\n"
    "      float wn = uSpacing * uWeight * mix(0.085, 0.34, body);\n"
    "      force = max(strip(wholeA, wn), strip(halfA, wn * between));\n"
    "      level2 = max(strip(wholeB, wn), strip(halfB, wn * between));\n"
    "    } else if (uMode == 2) {\n"
    "      force = 0.0;\n"
    "      level2 = max(strip(wholeB, w), strip(halfB, w * between));\n"
    "    } else {\n"
    "      // Filings: each line is broken into needles four pitches long, and\n"
    "      // every line starts its needles somewhere else.\n"
    "      float idW = mod(floor(A * period + 0.5), period);\n"
    "      float idH = floor(A * period) + 0.5;\n"
    "      float wf = uSpacing * uWeight * mix(0.2, 0.62, body);\n"
    "      float cutW = needle(fract(B + hash1(idW + 3.0 * k)));\n"
    "      float cutH = needle(fract(B + hash1(idH + 3.0 * k)));\n"
    "      // The same lines as the next octave will cut them (cells half as long).\n"
    "      float A2 = fract(2.0 * A);\n"
    "      float B2 = fract(2.0 * B);\n"
    "      float idN = mod(floor(A2 * period + 0.5), period);\n"
    "      float cutN = needle(fract(B2 + hash1(idN + 3.0 * (k + 1.0))));\n"
    "      float toNext = smoothstep(0.55, 1.0, f);\n"
    "      cutW = mix(cutW, cutN, toNext);\n"
    "      cutH = mix(cutH, cutN, toNext);\n"
    "      force = max(strip(wholeA, wf * cutW), strip(halfA, wf * between * cutH));\n"
    "    }\n"
    "    ink = (1.0 - (1.0 - force) * (1.0 - level2)) * present;\n"
    "  }\n"
    "\n"
    "  ink = max(ink * (1.0 - open), solid);\n"
    "  float t = mix(tone, 1.0, solid);\n"
    "  return vec2(ink, ink * t);\n"
    "}\n"
    "\n"
    "void main() {\n"
    "  vec2 sum = vec2(0.0);\n"
    "  int n = uSamples;\n"
    "  float inv = 1.0 / float(n);\n"
    "  for (int j = 0; j < 2; j++) {\n"
    "    if (j >= n) break;\n"
    "    for (int i = 0; i < 2; i++) {\n"
    "      if (i >= n) break;\n"
    "      vec2 offset = (vec2(float(i), float(j)) + 0.5) * inv - 0.5;\n"
    "      offset = vec2(offset.x + 0.25 * offset.y, offset.y - 0.25 * offset.x);\n"
    "      vec2 p = (gl_FragCoord.xy + offset - 0.5 * uResolution) * uUnit;\n"
    "      sum += samplePlate(p);\n"
    "    }\n"
    "  }\n"
    "  sum *= inv * inv;\n"
    "  float ink = sum.x;\n"
    "  float tone = sum.y / max(ink, 1e-4);\n"
    "\n"
    "  // Faint strokes take the quiet end of the ramp, heavy ones the intense end.\n"
    "  vec3 pigment = texture(uLut, vec2(mix(0.02, 0.98, mix(0.4, 1.0, tone)), 0.5)).rgb;\n"
    "  // The ground: a sheet with a little tooth, darker towards its edges.\n"
    "  vec2 d = gl_FragCoord.xy / uResolution - 0.5;\n"
    "  float tooth = hash(floor(gl_FragCoord.xy / max(1.0, floor(uPx + 0.5)))) - 0.5;\n"
    "  vec3 ground = uBackground * (1.0 + mix(0.012, 0.04, uDark) * tooth);\n"
    "  ground *= 1.0 - mix(0.1, 0.3, uDark) * smoothstep(0.2, 0.95, dot(d, d) * 2.0);\n"
    "  vec3 c = mix(ground, pigment, ink * mix(0.94, 1.0, uDark));\n"
    "  c += (hash(gl_FragCoord.xy + uFrame * 17.0) - 0.5) / 255.0;\n"
    "  o = vec4(c, 1.0);\n"
    "}\n"
    ;

static const ParamDef PARAMS[] = {
    {"charges", P_NUM, 6},       {"polarity", P_STR, 0, "neutral"},
    {"magnitude", P_NUM, 3},     {"spread", P_NUM, 0.9},
    {"reading", P_STR, 0, "engraving"}, {"spacing", P_NUM, 7},
    {"weight", P_NUM, 1},        {"exposure", P_NUM, 5},
    {"hatch", P_NUM, 0.6},       {"perUnit", P_NUM, 24},
    {"cores", P_BOOL, 1},        {"palette", P_STR, 0, "ink"},
    {"drift", P_NUM, 0.6},       {"speed", P_NUM, 1},
};

static const RefDef REFS[] = {
    {183109, ""},
    {179103, "reading=faraday charges=5 perUnit=32"},
    {182001, "reading=filings charges=2 magnitude=1 spread=0.55 spacing=9"},
    {314159, "reading=net palette=cyanotype charges=4 spacing=9"},
    {271828, "polarity=like exposure=14 palette=vermilion charges=7 hatch=0.3"},
    {602214, "reading=potential palette=gilt charges=5 spacing=6"},
};

typedef struct {
  double x, y;
  double radius[2], omegaX[2], omegaY[2], phaseX[2], phaseY[2];
  double weight, coin;
} ChargeSeed;

typedef struct {
  const ArtCtx *ctx;
  GLuint prog, lut;
  ChargeSeed seeds[MAX_CHARGES];
  int count;
  float pos[MAX_CHARGES * 2], q[MAX_CHARGES];
  float background[3];
  int dark, mode;
  GLint u_res, u_count, u_pos, u_q, u_unit, u_px, u_spacing, u_weight, u_e0, u_hatch, u_perunit,
      u_cores, u_mode, u_samples, u_dark, u_frame, u_bg, u_lut;
} State;

static int js_round(double x) { return (int)floor(x + 0.5); }
static int sgn(int v) { return (v > 0) - (v < 0); }

static void seed_charges(State *s, uint32_t seed) {
  Rng r0, r1, r2;
  rng_init(&r0, seed);
  Rng place = rng_fork_str(&r0, "place");
  rng_init(&r1, seed);
  Rng motion = rng_fork_str(&r1, "motion");
  rng_init(&r2, seed);
  Rng value = rng_fork_str(&r2, "value");
  for (int i = 0; i < MAX_CHARGES; i++) {
    double bx = 0, by = 0, best = -1;
    int candidates = i == 0 ? 1 : 24;
    for (int c = 0; c < candidates; c++) {
      double x = rng_range(&place, -1, 1);
      double y = rng_range(&place, -1, 1);
      double nearest = INFINITY;
      for (int j = 0; j < i; j++) {
        double d = hypot(x - s->seeds[j].x, y - s->seeds[j].y);
        if (d < nearest) nearest = d;
      }
      double edge = 2.2 * (1 - fmax(fabs(x), fabs(y))) + 0.35;
      if (edge < nearest) nearest = edge;
      if (nearest > best) {
        best = nearest;
        bx = x;
        by = y;
      }
    }
    ChargeSeed *cs = &s->seeds[i];
    cs->x = bx;
    cs->y = by;
    /* Evaluation order matches the object literal in seedCharges. */
    cs->radius[0] = rng_range(&motion, 0.6, 1);
    cs->radius[1] = rng_range(&motion, 0.25, 0.45);
    cs->omegaX[0] = SS_TAU / rng_range(&motion, 110, 260);
    cs->omegaX[1] = SS_TAU / rng_range(&motion, 70, 150);
    cs->omegaY[0] = SS_TAU / rng_range(&motion, 110, 260);
    cs->omegaY[1] = SS_TAU / rng_range(&motion, 70, 150);
    cs->phaseX[0] = rng_range(&motion, 0, SS_TAU);
    cs->phaseX[1] = rng_range(&motion, 0, SS_TAU);
    cs->phaseY[0] = rng_range(&motion, 0, SS_TAU);
    cs->phaseY[1] = rng_range(&motion, 0, SS_TAU);
    cs->weight = rng_next(&value);
    cs->coin = rng_next(&value);
  }
}

static int clamp_count(double count) {
  int n = js_round(count);
  if (n < 1) n = 1;
  if (n > MAX_CHARGES) n = MAX_CHARGES;
  return n;
}

static void assign_charges(const State *s, int n, double magnitude, const char *polarity, int *q) {
  int top = js_round(magnitude);
  if (top < 1) top = 1;
#define SIZE(i) (1 + (top - 1 < (int)floor(s->seeds[i].weight * top) ? top - 1 : (int)floor(s->seeds[i].weight * top)))
  if (!strcmp(polarity, "like")) {
    for (int i = 0; i < n; i++) q[i] = SIZE(i);
    return;
  }
  if (!strcmp(polarity, "mixed")) {
    int allpos = 1, allneg = 1;
    for (int i = 0; i < n; i++) q[i] = s->seeds[i].coin < 0.5 ? SIZE(i) : -SIZE(i);
    for (int i = 0; i < n; i++) allpos &= q[i] > 0;
    if (n > 1 && allpos) q[n - 1] = -q[n - 1];
    for (int i = 0; i < n; i++) allneg &= q[i] < 0;
    if (n > 1 && allneg) q[0] = -q[0];
    return;
  }
  for (int i = 0; i < n; i++) q[i] = i % 2 == 0 ? SIZE(i) : -SIZE(i);
#undef SIZE
  if (n < 2) return;
  int sum = 0;
  for (int i = 0; i < n; i++) sum += q[i];
  for (int pass = 0; sum != 0 && pass < 64; pass++) {
    int want = sum > 0 ? -1 : 1;
    int moved = 0;
    for (int j = 0; j < n && !moved; j++) {
      int i = (pass + j) % n;
      if (sgn(q[i]) == -want && abs(q[i]) > 1) { q[i] += want; moved = 1; }
    }
    for (int j = 0; j < n && !moved; j++) {
      int i = (pass + j) % n;
      if (sgn(q[i]) == want && abs(q[i]) < top) { q[i] += want; moved = 1; }
    }
    for (int j = 0; j < n && !moved; j++) {
      int i = (pass + j) % n;
      if (sgn(q[i]) == want) { q[i] += want; moved = 1; }
    }
    if (!moved) break;
    sum += want;
  }
}

static double typical_gap(const Params *p, double aspect) {
  int n = clamp_count(P_num(p, "charges"));
  double half = 0.86 * P_num(p, "spread");
  return sqrt((4 * half * half * aspect) / n);
}

static double wrap(double a) { return a - SS_TAU * floor(a / SS_TAU); }

static void charges_at(State *s, double t, double aspect) {
  const Params *p = &s->ctx->params;
  int n = clamp_count(P_num(p, "charges"));
  int q[MAX_CHARGES];
  assign_charges(s, n, P_num(p, "magnitude"), P_str(p, "polarity"), q);
  double spread = P_num(p, "spread");
  double halfW = 0.86 * spread * aspect, halfH = 0.86 * spread;
  double reach = 0.42 * P_num(p, "drift") * typical_gap(p, aspect);
  double time = t * P_num(p, "speed");
  for (int i = 0; i < n; i++) {
    const ChargeSeed *cs = &s->seeds[i];
    double x = cs->x * halfW, y = cs->y * halfH;
    for (int h = 0; h < 2; h++) {
      x += reach * cs->radius[h] * cos(wrap(cs->omegaX[h] * time + cs->phaseX[h]));
      y += reach * cs->radius[h] * sin(wrap(cs->omegaY[h] * time + cs->phaseY[h]));
    }
    s->pos[i * 2] = (float)x;
    s->pos[i * 2 + 1] = (float)y;
    s->q[i] = (float)q[i];
  }
  for (int i = n; i < MAX_CHARGES; i++) {
    s->pos[i * 2] = s->pos[i * 2 + 1] = 0;
    s->q[i] = 0;
  }
  s->count = n;
}

static void init(void *vs, const ArtCtx *ctx) {
  State *s = vs;
  s->ctx = ctx;
  const Params *p = &ctx->params;
  seed_charges(s, ctx->seed);

  s->prog = ss_program(SS_FULLSCREEN_VERTEX, FRAGMENT);
#define U(name, str) s->name = glGetUniformLocation(s->prog, str)
  U(u_res, "uResolution"); U(u_count, "uCount"); U(u_pos, "uPos[0]"); U(u_q, "uQ[0]");
  U(u_unit, "uUnit"); U(u_px, "uPx"); U(u_spacing, "uSpacing"); U(u_weight, "uWeight");
  U(u_e0, "uE0"); U(u_hatch, "uHatch"); U(u_perunit, "uPerUnit"); U(u_cores, "uCores");
  U(u_mode, "uMode"); U(u_samples, "uSamples"); U(u_dark, "uDark"); U(u_frame, "uFrame");
  U(u_bg, "uBackground"); U(u_lut, "uLut");
#undef U

  const Palette *pal = ss_palette(P_str(p, "palette"));
  s->lut = ss_ramp_lut(pal->stops, pal->nstops);
  ss_hex(pal->background, s->background);
  s->dark = pal->dark;

  static const char *READINGS[] = {"engraving", "net", "potential", "filings", "faraday"};
  s->mode = 0;
  for (int i = 0; i < 5; i++)
    if (P_is(p, "reading", READINGS[i])) s->mode = i;
}

static void update(void *vs, const Frame *f) { (void)vs; (void)f; }

static void render(void *vs, const Frame *f) {
  State *s = vs;
  const ArtCtx *c = s->ctx;
  const Params *p = &c->params;
  static const int SAMPLES[3] = {1, 2, 2}; /* low, medium, high */
  double aspect = (double)c->w / c->h;
  charges_at(s, f->time + f->alpha * f->dt, aspect);
  /* One design pixel in device pixels: the plate is ruled for a 1000-pixel sheet. */
  double px = fmin(4, fmax(0.5, sqrt((double)c->w * c->h) / 1000));

  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_BLEND);
  glUseProgram(s->prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, s->lut);
  glUniform2f(s->u_res, (float)c->w, (float)c->h);
  glUniform1i(s->u_count, s->count);
  glUniform2fv(s->u_pos, MAX_CHARGES, s->pos);
  glUniform1fv(s->u_q, MAX_CHARGES, s->q);
  glUniform1f(s->u_unit, (float)(2.0 / c->h));
  glUniform1f(s->u_px, (float)px);
  glUniform1f(s->u_spacing, (float)(P_num(p, "spacing") * px));
  glUniform1f(s->u_weight, (float)P_num(p, "weight"));
  glUniform1f(s->u_e0, (float)(P_num(p, "exposure") / typical_gap(p, aspect)));
  glUniform1f(s->u_hatch, (float)P_num(p, "hatch"));
  glUniform1f(s->u_perunit, (float)js_round(P_num(p, "perUnit")));
  glUniform1f(s->u_cores, P_bool(p, "cores") ? 1.0f : 0.0f);
  glUniform1i(s->u_mode, s->mode);
  glUniform1i(s->u_samples, SAMPLES[c->quality]);
  glUniform1f(s->u_dark, s->dark ? 1.0f : 0.0f);
  glUniform1f(s->u_frame, (float)(f->frame % 61));
  glUniform3fv(s->u_bg, 1, s->background);
  glUniform1i(s->u_lut, 0);
  ss_fullscreen();
}

static void resize(void *vs, const ArtCtx *ctx) { (void)vs; (void)ctx; }

static void destroy(void *vs) {
  State *s = vs;
  glDeleteProgram(s->prog);
  glDeleteTextures(1, &s->lut);
}

const ArtDesc ART = {
    .id = "013",
    .slug = "lines-of-force",
    .title = "Lines of Force",
    .title_ko = "역선",
    .statement =
        "Michael Faraday could not follow the mathematics of his day, so he drew. Around "
        "magnets and charged bodies he saw lines \xe2\x80\x94 curves that a small test charge would "
        "be pushed along \xe2\x80\x94 and he came to believe that the lines, not the bodies, were "
        "the real thing: that empty space near a charge is not empty but strained, and "
        "has a grain like wood. Maxwell later turned the drawings into equations and "
        "found that Faraday had lost nothing by drawing. This plate is ruled the way an "
        "engraver rules a banknote, with one difference: no hand decides where a line "
        "goes. Each one is a place where a single function of position takes a "
        "whole-number value.",
    .params = PARAMS, .nparams = SS_COUNT(PARAMS),
    .refs = REFS, .nrefs = SS_COUNT(REFS),
    .state_size = sizeof(State),
    .init = init,
    .update = update,
    .render = render,
    .resize = resize, /* shader reads ctx->w/h every frame; nothing to rebuild */
    .destroy = destroy,
};
