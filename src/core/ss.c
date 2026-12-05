#include "ss.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ─────────────────────────────── logging ─────────────────────────────── */
void ss_log(const char *fmt, ...) {
  char buf[4096];
  va_list ap;
  va_start(ap, fmt);
  vsnprintf(buf, sizeof buf, fmt, ap);
  va_end(ap);
#ifdef _WIN32
  OutputDebugStringA(buf);
  OutputDebugStringA("\n");
#endif
  fprintf(stderr, "%s\n", buf);
}

/* ──────────────────────────────── rng ────────────────────────────────── */
uint32_t ss_hash32(uint32_t x) {
  x = (x ^ (x >> 16)) * 0x85ebca6bu;
  x = (x ^ (x >> 13)) * 0xc2b2ae35u;
  return x ^ (x >> 16);
}

uint32_t ss_hash_string(const char *s) {
  uint32_t h = 0x811c9dc5u;
  /* The gallery hashes UTF-16 code units; labels are ASCII in practice. */
  for (; *s; s++) {
    h ^= (uint8_t)*s;
    h *= 0x01000193u;
  }
  return ss_hash32(h);
}

void rng_init(Rng *r, uint32_t seed) {
  r->a = ss_hash32(seed ^ 0x9e3779b9u);
  r->b = ss_hash32(r->a ^ 0x243f6a88u);
  r->c = ss_hash32(r->b ^ 0xb7e15162u);
  r->d = 1;
  for (int i = 0; i < 12; i++) rng_next(r);
}

double rng_next(Rng *r) {
  uint32_t t = r->a + r->b + r->d;
  r->d = r->d + 1;
  r->a = r->b ^ (r->b >> 9);
  r->b = r->c + (r->c << 3);
  r->c = (r->c << 21) | (r->c >> 11);
  r->c = r->c + t;
  return (double)t / 4294967296.0;
}

double rng_range(Rng *r, double lo, double hi) { return lo + (hi - lo) * rng_next(r); }

int rng_int(Rng *r, int lo, int hi) {
  return (int)floor(lo + (double)(hi - lo + 1) * rng_next(r));
}

double rng_gaussian(Rng *r) {
  double u = 1.0 - rng_next(r);
  double v = rng_next(r);
  return sqrt(-2.0 * log(u)) * cos(2.0 * M_PI * v);
}

static Rng fork_salt(Rng *r, uint32_t salt) {
  /* JS: hash32((next() * 2^32) ^ salt) — ToInt32 keeps the low 32 bits. */
  uint32_t v = (uint32_t)(uint64_t)(rng_next(r) * 4294967296.0);
  Rng out;
  rng_init(&out, ss_hash32(v ^ salt));
  return out;
}
Rng rng_fork_str(Rng *r, const char *label) { return fork_salt(r, ss_hash_string(label)); }
Rng rng_fork_num(Rng *r, uint32_t label) { return fork_salt(r, ss_hash32(label)); }

/* ────────────────────────────── palettes ─────────────────────────────── */
static const Palette PALETTES[] = {
  {"ember", "#07060b", {"#3b1466", "#a3246f", "#ee5f3c", "#ffbe6b", "#fff1d0"}, 5, 1},
  {"aurora", "#04090c", {"#0b4660", "#0f9a8d", "#6fe0a0", "#e4ffcf"}, 4, 1},
  {"glacier", "#05070d", {"#15357a", "#2f7fd0", "#8dd2f2", "#f4fcff"}, 4, 1},
  {"silver", "#070708", {"#4a4c50", "#9a9ca1", "#dcdde0", "#ffffff"}, 4, 1},
  {"gilt", "#0a0805", {"#5c3b12", "#b07a2c", "#ecc671", "#fff5d6"}, 4, 1},
  {"rose", "#0b0609", {"#5e1640", "#bd3a6c", "#f392a9", "#ffeae5"}, 4, 1},
  {"prism", "#060608", {"#4338d6", "#1c9fe0", "#27d3a2", "#f2d03b", "#f26a3d", "#e0338a"}, 6, 1},
  {"cyanotype", "#0b2748", {"#2f6aa8", "#7fb2de", "#cfe6f7", "#fbfdff"}, 4, 1},
  {"ink", "#ebe6da", {"#a39c8e", "#5d5850", "#24211e", "#0b0a09"}, 4, 0},
  {"vermilion", "#ece6d8", {"#d6a48a", "#c9502c", "#8c1f13", "#2b0d09"}, 4, 0},
};

const Palette *ss_palette(const char *id) {
  for (int i = 0; i < SS_COUNT(PALETTES); i++)
    if (id && strcmp(PALETTES[i].id, id) == 0) return &PALETTES[i];
  return &PALETTES[0];
}

void ss_hex(const char *hex, float out[3]) {
  if (*hex == '#') hex++;
  unsigned long n = strtoul(hex, NULL, 16);
  out[0] = ((n >> 16) & 255) / 255.0f;
  out[1] = ((n >> 8) & 255) / 255.0f;
  out[2] = (n & 255) / 255.0f;
}

double ss_srgb_to_linear(double c) {
  return c <= 0.04045 ? c / 12.92 : pow((c + 0.055) / 1.055, 2.4);
}
double ss_linear_to_srgb(double c) {
  return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1 / 2.4) - 0.055;
}

static void to_oklab(const float rgb[3], double o[3]) {
  double lr = ss_srgb_to_linear(rgb[0]), lg = ss_srgb_to_linear(rgb[1]), lb = ss_srgb_to_linear(rgb[2]);
  double l = cbrt(0.4122214708 * lr + 0.5363325363 * lg + 0.0514459929 * lb);
  double m = cbrt(0.2119034982 * lr + 0.6806995451 * lg + 0.1073969566 * lb);
  double s = cbrt(0.0883024619 * lr + 0.2817188376 * lg + 0.6299787005 * lb);
  o[0] = 0.2104542553 * l + 0.793617785 * m - 0.0040720468 * s;
  o[1] = 1.9779984951 * l - 2.428592205 * m + 0.4505937099 * s;
  o[2] = 0.0259040371 * l + 0.7827717662 * m - 0.808675766 * s;
}

static double clamp01(double x) { return x < 0 ? 0 : x > 1 ? 1 : x; }

static void from_oklab(const double L[3], float out[3]) {
  double l = L[0] + 0.3963377774 * L[1] + 0.2158037573 * L[2];
  double m = L[0] - 0.1055613458 * L[1] - 0.0638541728 * L[2];
  double s = L[0] - 0.0894841775 * L[1] - 1.291485548 * L[2];
  l = l * l * l; m = m * m * m; s = s * s * s;
  out[0] = (float)clamp01(ss_linear_to_srgb(4.0767416621 * l - 3.3077115913 * m + 0.2309699292 * s));
  out[1] = (float)clamp01(ss_linear_to_srgb(-1.2684380046 * l + 2.6097574011 * m - 0.3413193965 * s));
  out[2] = (float)clamp01(ss_linear_to_srgb(-0.0041960863 * l - 0.7034186147 * m + 1.707614701 * s));
}

void ss_sample_ramp(const char *const *stops, int n, double t, float out[3]) {
  if (n == 1) { ss_hex(stops[0], out); return; }
  double x = clamp01(t) * (n - 1);
  int i = (int)floor(x);
  if (i > n - 2) i = n - 2;
  double f = x - i;
  float ca[3], cb[3];
  double a[3], b[3], m[3];
  ss_hex(stops[i], ca);
  ss_hex(stops[i + 1], cb);
  to_oklab(ca, a);
  to_oklab(cb, b);
  for (int k = 0; k < 3; k++) m[k] = a[k] + (b[k] - a[k]) * f;
  from_oklab(m, out);
}

void ss_ramp_texture(const char *const *stops, int n, int size, uint8_t *rgba) {
  for (int i = 0; i < size; i++) {
    float c[3];
    ss_sample_ramp(stops, n, (double)i / (size - 1), c);
    for (int k = 0; k < 3; k++) rgba[i * 4 + k] = (uint8_t)floor(c[k] * 255.0 + 0.5);
    rgba[i * 4 + 3] = 255;
  }
}

/* ───────────────────────────── parameters ────────────────────────────── */
static int param_index(const Params *p, const char *key) {
  for (int i = 0; i < p->n; i++)
    if (strcmp(p->defs[i].key, key) == 0) return i;
  ss_log("unknown param '%s'", key);
  return -1;
}

void ss_params_load(Params *p, const ParamDef *defs, int n, const char *overrides) {
  memset(p, 0, sizeof *p);
  p->defs = defs;
  p->n = n > SS_MAX_PARAMS ? SS_MAX_PARAMS : n;
  for (int i = 0; i < p->n; i++) {
    p->num[i] = defs[i].num;
    if (defs[i].str) snprintf(p->str[i], sizeof p->str[i], "%s", defs[i].str);
  }
  if (!overrides) return;
  const char *s = overrides;
  while (*s) {
    while (*s == ' ' || *s == ',' || *s == '\n') s++;
    if (!*s) break;
    char key[48] = {0}, val[48] = {0};
    int k = 0, v = 0;
    while (*s && *s != '=' && k < 47) key[k++] = *s++;
    if (*s == '=') s++;
    while (*s && *s != ' ' && *s != ',' && v < 47) val[v++] = *s++;
    int i = param_index(p, key);
    if (i < 0) continue;
    if (defs[i].type == P_STR) snprintf(p->str[i], sizeof p->str[i], "%s", val);
    else if (defs[i].type == P_BOOL) p->num[i] = (strcmp(val, "true") == 0 || strcmp(val, "1") == 0);
    else p->num[i] = atof(val);
  }
}

double P_num(const Params *p, const char *key) {
  int i = param_index(p, key);
  return i < 0 ? 0 : p->num[i];
}
int P_bool(const Params *p, const char *key) {
  int i = param_index(p, key);
  return i < 0 ? 0 : p->num[i] != 0;
}
const char *P_str(const Params *p, const char *key) {
  int i = param_index(p, key);
  return i < 0 ? "" : p->str[i];
}
int P_is(const Params *p, const char *key, const char *value) {
  return strcmp(P_str(p, key), value) == 0;
}

/* ────────────────────────────── GL helpers ───────────────────────────── */
GLuint ss_screen_fbo = 0;
GLuint ss_empty_vao = 0;

const char *SS_FULLSCREEN_VERTEX =
    "#version 300 es\n"
    "out vec2 vUv;\n"
    "void main() {\n"
    "  vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));\n"
    "  vUv = p;\n"
    "  gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

static void log_numbered(const char *src) {
  int line = 1;
  const char *s = src;
  char buf[512];
  while (*s) {
    const char *e = strchr(s, '\n');
    int len = e ? (int)(e - s) : (int)strlen(s);
    if (len > 400) len = 400;
    snprintf(buf, sizeof buf, "%3d: %.*s", line++, len, s);
    ss_log("%s", buf);
    if (!e) break;
    s = e + 1;
  }
}

GLuint ss_shader(GLenum type, const char *src) {
  /* GLSL ES 3.00 → GLSL 3.30 core: only the version line differs in practice. */
  const char *body = src;
  const char *ver = strstr(src, "#version");
  if (ver) {
    const char *nl = strchr(ver, '\n');
    body = nl ? nl + 1 : "";
  }
  /* Some drivers (notably older Intel/AMD) reject any byte >= 0x80, even
   * inside comments. The gallery's GLSL has typographic characters in its
   * comments, so replace every non-ASCII byte with a space. */
  size_t len = strlen(body);
  char *clean = (char *)malloc(len + 1);
  for (size_t i = 0; i < len; i++) clean[i] = (unsigned char)body[i] < 0x80 ? body[i] : ' ';
  clean[len] = 0;
  const char *srcs[2] = {"#version 330 core\n", clean};
  GLuint sh = glCreateShader(type);
  glShaderSource(sh, 2, srcs, NULL);
  glCompileShader(sh);
  free(clean);
  GLint ok = 0;
  glGetShaderiv(sh, GL_COMPILE_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetShaderInfoLog(sh, sizeof log, NULL, log);
    ss_log("shader compile error:\n%s", log);
    log_numbered(body);
  }
  return sh;
}

static GLuint link_program(const char *vs, const char *fs, const char *const *varyings, int n) {
  GLuint p = glCreateProgram();
  GLuint v = ss_shader(GL_VERTEX_SHADER, vs);
  GLuint f = ss_shader(GL_FRAGMENT_SHADER, fs);
  glAttachShader(p, v);
  glAttachShader(p, f);
  if (varyings && n > 0) glTransformFeedbackVaryings(p, n, varyings, GL_SEPARATE_ATTRIBS);
  glLinkProgram(p);
  glDeleteShader(v);
  glDeleteShader(f);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetProgramInfoLog(p, sizeof log, NULL, log);
    ss_log("program link error:\n%s", log);
  }
  return p;
}

GLuint ss_program(const char *vs, const char *fs) { return link_program(vs, fs, NULL, 0); }
GLuint ss_program_tf(const char *vs, const char *fs, const char *const *varyings, int n) {
  return link_program(vs, fs, varyings, n);
}

GLuint ss_texture(int w, int h, GLint ifmt, GLenum fmt, GLenum type, GLint filter, GLint wrap,
                  const void *data) {
  GLuint t;
  glGenTextures(1, &t);
  glBindTexture(GL_TEXTURE_2D, t);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexImage2D(GL_TEXTURE_2D, 0, ifmt, w, h, 0, fmt, type, data);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, filter);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, wrap);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, wrap);
  return t;
}

GLuint ss_fbo(GLuint tex) {
  GLuint f;
  glGenFramebuffers(1, &f);
  glBindFramebuffer(GL_FRAMEBUFFER, f);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, tex, 0);
  GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (st != GL_FRAMEBUFFER_COMPLETE) ss_log("framebuffer incomplete: 0x%x", st);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  return f;
}

GLuint ss_ramp_lut(const char *const *stops, int n) {
  uint8_t data[256 * 4];
  ss_ramp_texture(stops, n, 256, data);
  return ss_texture(256, 1, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, data);
}

void ss_update_ramp_lut(GLuint tex, const char *const *stops, int n) {
  uint8_t data[256 * 4];
  ss_ramp_texture(stops, n, 256, data);
  glBindTexture(GL_TEXTURE_2D, tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, data);
}

void ss_fullscreen(void) {
  glBindVertexArray(ss_empty_vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

/* ─────────────────────────── instance runner ─────────────────────────── */
#define MAX_STEPS_PER_FRAME 4
#define FADE_SECONDS 1.6

void ss_budget(Quality q, double css_w, double css_h, double device_dpr, int *pw, int *ph,
               double *dpr) {
  static const double BUDGET_DPR[3] = {1.0, 1.5, 2.0};
  static const double BUDGET_PIX[3] = {1920.0 * 1080, 2560.0 * 1440, 3840.0 * 2160};
  double w = css_w < 1 ? 1 : css_w, h = css_h < 1 ? 1 : css_h;
  double by_pixels = sqrt(BUDGET_PIX[q] / (w * h));
  double d = device_dpr > 0 ? device_dpr : 1;
  if (BUDGET_DPR[q] < d) d = BUDGET_DPR[q];
  if (by_pixels < d) d = by_pixels;
  if (d < 0.25) d = 0.25;
  *dpr = d;
  *pw = (int)floor(w * d + 0.5); if (*pw < 1) *pw = 1;
  *ph = (int)floor(h * d + 0.5); if (*ph < 1) *ph = 1;
}

static void inst_boot(SSInstance *in) {
  const ArtDesc *a = in->art;
  int nref = a->nrefs > 0 ? a->nrefs : 1;
  in->ctx.ref = ((in->ctx.ref % nref) + nref) % nref;
  const RefDef *r = a->nrefs > 0 ? &a->refs[in->ctx.ref] : NULL;
  if (r) in->ctx.seed = r->seed;
  ss_params_load(&in->ctx.params, a->params, a->nparams, r ? r->params : NULL);
  in->ctx.timestep = a->timestep > 0 ? a->timestep : 1.0 / 60.0;
  in->st = calloc(1, a->state_size ? a->state_size : 1);
  in->f.frame = 0;
  in->f.time = 0;
  in->f.dt = in->ctx.timestep;
  in->f.alpha = 0;
  in->acc = 0;
  in->shown = 0;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  a->init(in->st, &in->ctx);
  in->started = 1;
}

static void inst_teardown(SSInstance *in) {
  if (!in->started) return;
  in->art->destroy(in->st);
  free(in->st);
  in->st = NULL;
  in->started = 0;
}

void ss_inst_start(SSInstance *in, const ArtDesc *art, int w, int h, double dpr, int ref,
                   Quality q, uint32_t seed) {
  memset(in, 0, sizeof *in);
  in->art = art;
  in->ctx.w = w;
  in->ctx.h = h;
  in->ctx.dpr = dpr;
  in->ctx.ref = ref;
  in->ctx.quality = q;
  in->ctx.seed = seed;
  in->phase = 2;
  in->fade = 1;
  inst_boot(in);
}

void ss_inst_advance(SSInstance *in, double real_dt, double cycle) {
  if (!in->started) return;
  if (real_dt > 0.25) real_dt = 0.25;
  if (real_dt < 0) real_dt = 0;

  /* Reference cycling with a fade through black. */
  in->shown += real_dt;
  if (in->phase == 0 && cycle > 0 && in->art->nrefs > 1 && in->shown >= cycle) in->phase = 1;
  if (in->phase == 1) {
    in->fade += real_dt / FADE_SECONDS;
    if (in->fade >= 1) {
      in->fade = 1;
      inst_teardown(in);
      in->ctx.ref++;
      inst_boot(in);
      in->phase = 2;
      return;
    }
  } else if (in->phase == 2) {
    in->fade -= real_dt / FADE_SECONDS;
    if (in->fade <= 0) { in->fade = 0; in->phase = 0; }
  }

  double dt = in->f.dt;
  in->acc += real_dt;
  int steps = 0;
  while (in->acc >= dt && steps < MAX_STEPS_PER_FRAME) {
    in->art->update(in->st, &in->f);
    in->f.frame++;
    in->f.time = in->f.frame * dt;
    in->acc -= dt;
    steps++;
  }
  if (in->acc >= dt) in->acc = fmod(in->acc, dt); /* drop what we could not keep up with */
  in->f.alpha = in->acc / dt;
}

void ss_inst_render(SSInstance *in) {
  if (!in->started) return;
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, in->ctx.w, in->ctx.h);
  in->art->render(in->st, &in->f);
}

void ss_inst_resize(SSInstance *in, int w, int h, double dpr) {
  if (!in->started || (w == in->ctx.w && h == in->ctx.h && dpr == in->ctx.dpr)) return;
  in->ctx.w = w;
  in->ctx.h = h;
  in->ctx.dpr = dpr;
  if (in->art->resize) {
    in->art->resize(in->st, &in->ctx);
  } else {
    /* No resize hook: restart the piece at the new size. */
    long keep_ref = in->ctx.ref;
    inst_teardown(in);
    in->ctx.ref = (int)keep_ref;
    inst_boot(in);
  }
}

void ss_inst_stop(SSInstance *in) { inst_teardown(in); }
