/*
 * GALLERY screensavers — native artwork contract.
 *
 * A C mirror of the web gallery's engine (src/engine in the gallery repo):
 * the same seeded RNG (sfc32), the same palettes and OKLab ramps, the same
 * fixed-step lifecycle. One artwork = one .c file exporting `const ArtDesc ART`.
 *
 * Lifecycle, per instance:  init → (update* → render)* → destroy
 *   update  advances exactly one fixed step (ART.timestep seconds);
 *   render  draws the current state into `ss_screen_fbo` at ctx->w × ctx->h.
 *
 * Rules for artwork code
 *   - Draw the final image into framebuffer `ss_screen_fbo`, never 0.
 *   - Never leave VAO 0 bound for a draw (core profile); bind your own VAO
 *     or `ss_empty_vao` for attribute-less fullscreen triangles.
 *   - GLSL may be pasted verbatim from the gallery: `#version 300 es` is
 *     rewritten to `#version 330 core` by ss_program().
 *   - All randomness from Rng seeded by ctx->seed.
 */
#ifndef SS_H
#define SS_H

#include <stddef.h>
#include <stdint.h>
#include <math.h>
#include "ssgl.h"

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif
#define SS_TAU (2.0 * M_PI)

/* ─────────────────────────────── logging ─────────────────────────────── */
void ss_log(const char *fmt, ...);

/* ──────────────────────────────── rng ────────────────────────────────── */
typedef struct { uint32_t a, b, c, d; } Rng;

uint32_t ss_hash32(uint32_t x);
uint32_t ss_hash_string(const char *s);
void     rng_init(Rng *r, uint32_t seed);          /* createRng(seed) */
double   rng_next(Rng *r);                         /* [0,1) */
double   rng_range(Rng *r, double lo, double hi);
int      rng_int(Rng *r, int lo, int hi);          /* inclusive */
double   rng_gaussian(Rng *r);
Rng      rng_fork_str(Rng *r, const char *label);
Rng      rng_fork_num(Rng *r, uint32_t label);

/* ────────────────────────────── palettes ─────────────────────────────── */
typedef struct {
  const char *id;
  const char *background;
  const char *stops[8];
  int nstops;
  int dark;
} Palette;

const Palette *ss_palette(const char *id);         /* falls back to the first */
void ss_hex(const char *hex, float out[3]);         /* "#rrggbb" → 0..1 */
void ss_sample_ramp(const char *const *stops, int n, double t, float out[3]);
void ss_ramp_texture(const char *const *stops, int n, int size, uint8_t *rgba);
double ss_srgb_to_linear(double c);
double ss_linear_to_srgb(double c);

/* ───────────────────────────── parameters ────────────────────────────── */
typedef enum { P_NUM, P_BOOL, P_STR } ParamType;

typedef struct {
  const char *key;
  ParamType type;
  double num;        /* default for P_NUM / P_BOOL (0/1) */
  const char *str;   /* default for P_STR */
} ParamDef;

/* A curated reference: seed + overrides written like
 *   "sources=7 wavelength=0.1 render=intensity palette=gilt warm=true" */
typedef struct {
  uint32_t seed;
  const char *params;
} RefDef;

#define SS_MAX_PARAMS 64
typedef struct {
  const ParamDef *defs;
  int n;
  double num[SS_MAX_PARAMS];
  char str[SS_MAX_PARAMS][32];
} Params;

void        ss_params_load(Params *p, const ParamDef *defs, int n, const char *overrides);
double      P_num(const Params *p, const char *key);
int         P_bool(const Params *p, const char *key);
const char *P_str(const Params *p, const char *key);
int         P_is(const Params *p, const char *key, const char *value);

/* ─────────────────────────────── runtime ─────────────────────────────── */
typedef enum { Q_LOW = 0, Q_MEDIUM = 1, Q_HIGH = 2 } Quality;

typedef struct {
  int w, h;           /* drawing-buffer pixels (= viewport.pixelWidth/Height) */
  double dpr;         /* CSS px → pixels; cssWidth = w / dpr */
  uint32_t seed;
  int ref;            /* index into ART.refs */
  Quality quality;
  double timestep;
  Params params;
} ArtCtx;

typedef struct {
  long frame;         /* completed simulation steps */
  double time;        /* frame * dt */
  double dt;
  double alpha;       /* 0..1 between steps */
} Frame;

typedef struct ArtDesc {
  const char *id;            /* "005" */
  const char *slug;          /* "interference" */
  const char *title;         /* English title */
  const char *title_ko;      /* UTF-8 */
  const char *statement;     /* UTF-8, English curatorial statement */
  double timestep;           /* 0 → 1/60 */
  const ParamDef *params; int nparams;
  const RefDef *refs; int nrefs;
  size_t state_size;
  void (*init)(void *st, const ArtCtx *ctx);
  void (*update)(void *st, const Frame *f);
  void (*render)(void *st, const Frame *f);
  void (*resize)(void *st, const ArtCtx *ctx);   /* may be NULL */
  void (*destroy)(void *st);
} ArtDesc;

#define SS_COUNT(a) ((int)(sizeof(a) / sizeof((a)[0])))

/* ────────────────────────────── GL helpers ───────────────────────────── */
extern GLuint ss_screen_fbo;   /* where artworks draw their final image */
extern GLuint ss_empty_vao;    /* attribute-less VAO for fullscreen draws */

extern const char *SS_FULLSCREEN_VERTEX;  /* gallery FULLSCREEN_VERTEX (vUv 0..1) */

GLuint ss_shader(GLenum type, const char *src);
GLuint ss_program(const char *vs, const char *fs);
/* Transform feedback, separate attribs. */
GLuint ss_program_tf(const char *vs, const char *fs, const char *const *varyings, int n);
GLuint ss_texture(int w, int h, GLint ifmt, GLenum fmt, GLenum type,
                  GLint filter, GLint wrap, const void *data);
GLuint ss_fbo(GLuint tex);
/* Upload a 256×1 palette LUT texture (RGBA8) for a palette's stops. */
GLuint ss_ramp_lut(const char *const *stops, int n);
void   ss_update_ramp_lut(GLuint tex, const char *const *stops, int n);
/* Draw the fullscreen triangle with the currently bound program. */
void   ss_fullscreen(void);

/* ─────────────────────────── instance runner ─────────────────────────── */
typedef struct {
  const ArtDesc *art;
  void *st;
  ArtCtx ctx;
  Frame f;
  double acc;
  double shown;       /* seconds on the current reference */
  int phase;          /* 0 showing, 1 fading out, 2 fading in */
  double fade;        /* overlay opacity 0..1 */
  int started;
} SSInstance;

void ss_inst_start(SSInstance *in, const ArtDesc *art, int w, int h, double dpr,
                   int ref, Quality q, uint32_t seed);
/* real_dt: wall seconds since last call. cycle: seconds per reference (0 = never). */
void ss_inst_advance(SSInstance *in, double real_dt, double cycle);
void ss_inst_render(SSInstance *in);
void ss_inst_resize(SSInstance *in, int w, int h, double dpr);
void ss_inst_stop(SSInstance *in);

/* Render size for a CSS viewport under the gallery's quality budgets. */
void ss_budget(Quality q, double css_w, double css_h, double device_dpr,
               int *pw, int *ph, double *dpr);

#endif
