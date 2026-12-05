/*
 * c2d — Canvas 2D on OpenGL 3.3. See c2d.h for the model.
 *
 * Pipeline
 *   paths      are flattened to device-space polylines (tolerance TOL px);
 *              Path2D objects keep their verbs and are flattened when drawn.
 *   strokes    are tessellated in user space (so non-uniform transforms
 *              give an elliptical pen) into quads + joins + caps.
 *   fills      convex single contours → triangle fan; anything else →
 *              stencil (winding in the low 7 bits) then cover.
 *   once       every shape gets a fresh depth value and draws with
 *              GL_GREATER + depth write, so overlapping triangles of one
 *              shape touch each sample once while different shapes still
 *              blend over each other — and many shapes share one draw call.
 *   clip       stencil bit 7 (intersection of the clip paths in the state).
 *   targets    the canvas being drawn lives in a shared MSAA scratch FBO
 *              ("owner"); its texture is updated by a resolve blit.
 */
#include "c2d.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TOL 0.2           /* flattening tolerance, device px */
#define LUT_W 256
#define LUT_ROWS 64
#define Z_STEP (1.0f / 1048576.0f)
#define MAX_ID 1048000u
#define CLIP_BIT 0x80

/* ──────────────────────────────── types ──────────────────────────────── */
typedef struct { double a, b, c, d, e, f; } Mat; /* x' = a x + c y + e, y' = b x + d y + f */

typedef struct { int start, n, closed, segs; } Sub;
typedef struct {
  float *p; int np, capp;
  Sub *s; int ns, caps;
} Poly;

typedef struct {
  Mat m;
  float alpha;
  C2DOp op;
  C2DPaint fill, stroke;
  float lw, miter;
  int cap, join;
  float dash[16]; int ndash; float dash_off;
  int smooth, smooth_q;
  C2DColor shadow_c; float shadow_blur, shadow_x, shadow_y;
  int nclip;
} State;

typedef struct { Poly poly; int rule; } Clip;

struct C2D {
  int w, h, opaque, internal;
  GLuint tex, fbo;
  int dirty;             /* scratch newer than tex (owner only) */
  unsigned ver, mip_ver;
  State st;
  State *stack; int nstack, capstack;
  Poly path;
  Clip *clips; int capclips, nclipinit;
};

enum { V_MOVE, V_LINE, V_QUAD, V_CUBIC, V_ARC, V_ARCTO, V_RECT, V_CLOSE };
typedef struct { int op; double a[8]; } Verb;
struct C2DPath { Verb *v; int n, cap; };

typedef struct { float x, y, z, u, v; uint16_t c[4]; } Vtx;

enum { M_COLOR = 0, M_LINEAR, M_RADIAL, M_PATTERN, M_IMAGE, M_BICUBIC, M_PUT };
enum { S_NONE = 0, S_CLIP, S_COVER, S_COVER_CLIP };
enum { OP_CLEAR = 100 };

typedef struct {
  int mode, op, stencil, filter, wrap, blend_read;
  GLuint tex;
  float inv[6], g[6], lutv, tsz[2];
} Key;

static struct {
  int ready, users;
  GLuint prog, copy_prog, blur_prog, vao, vbo, empty_vao;
  GLint u_size, u_mode, u_invx, u_invy, u_g0, u_g1, u_tex, u_tsz, u_lut, u_lutv, u_blend, u_dst;
  GLint c_tex, c_opaque, b_tex, b_dir, b_sigma, b_radius;
  GLuint ms_fbo, ms_color, ms_ds; int ms_w, ms_h, samples, max_samples;
  C2D *owner;
  Vtx *v; int nv, capv;
  Key key;
  unsigned next_id;
  GLuint lut_tex; uint32_t lut_hash[LUT_ROWS]; int lut_used[LUT_ROWS], lut_next;
  GLuint stage_tex; int stage_w, stage_h;
  GLuint btex, bfbo; int bw, bh;
  C2D *shadow;
  Poly tmp, tmp2;        /* scratch polylines */
  float *fu; int capfu;  /* user-space points for the stroker */
  float *dsh; int capdsh;
  Mat M; float z, col[4];  /* emission context */
} D;

/* ─────────────────────────────── shaders ─────────────────────────────── */
static const char *VS =
    "#version 300 es\n"
    "layout(location = 0) in vec3 aPos;\n"
    "layout(location = 1) in vec2 aUV;\n"
    "layout(location = 2) in vec4 aCol;\n"
    "uniform vec2 uSize;\n"
    "out vec2 vPos;\n"
    "out vec2 vUV;\n"
    "out vec4 vCol;\n"
    "void main() {\n"
    "  vPos = aPos.xy; vUV = aUV; vCol = aCol;\n"
    "  gl_Position = vec4(aPos.x * 2.0 / uSize.x - 1.0, 1.0 - aPos.y * 2.0 / uSize.y, aPos.z * 2.0 - 1.0, 1.0);\n"
    "}\n";

static const char *FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vPos;\n"
    "in vec2 vUV;\n"
    "in vec4 vCol;\n"
    "uniform int uMode;\n"
    "uniform vec3 uInvX;\n"
    "uniform vec3 uInvY;\n"
    "uniform vec4 uG0;\n"
    "uniform vec2 uG1;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uTexSize;\n"
    "uniform sampler2D uLut;\n"
    "uniform float uLutV;\n"
    "uniform int uBlend;\n"
    "uniform sampler2D uDst;\n"
    "out vec4 o;\n"
    "float hash(vec2 p) {\n"
    "  vec3 q = fract(vec3(p.xyx) * 0.1031);\n"
    "  q += dot(q, q.yzx + 33.33);\n"
    "  return fract((q.x + q.y) * q.z);\n"
    "}\n"
    "vec4 lut(float t) {\n"
    "  vec4 c = texture(uLut, vec2((clamp(t, 0.0, 1.0) * 255.0 + 0.5) / 256.0, uLutV));\n"
    "  return c + (hash(gl_FragCoord.xy) - 0.5) / 255.0 * c.a;\n"
    "}\n"
    "float mitchell(float x) {\n"
    "  x = abs(x);\n"
    "  if (x < 1.0) return (7.0 * x * x * x - 12.0 * x * x + 16.0 / 3.0) / 6.0;\n"
    "  if (x < 2.0) return (-7.0 / 3.0 * x * x * x + 12.0 * x * x - 20.0 * x + 32.0 / 3.0) / 6.0;\n"
    "  return 0.0;\n"
    "}\n"
    "vec4 bicubic(vec2 uv) {\n"
    "  ivec2 size = textureSize(uTex, 0);\n"
    "  vec2 st = uv * vec2(size) - 0.5;\n"
    "  vec2 i = floor(st);\n"
    "  vec2 f = st - i;\n"
    "  vec4 sum = vec4(0.0);\n"
    "  float wsum = 0.0;\n"
    "  for (int y = -1; y <= 2; y++) {\n"
    "    for (int x = -1; x <= 2; x++) {\n"
    "      float w = mitchell(float(x) - f.x) * mitchell(float(y) - f.y);\n"
    "      ivec2 p = clamp(ivec2(i) + ivec2(x, y), ivec2(0), size - 1);\n"
    "      sum += w * texelFetch(uTex, p, 0);\n"
    "      wsum += w;\n"
    "    }\n"
    "  }\n"
    "  vec4 c = sum / wsum;\n"
    "  c.a = clamp(c.a, 0.0, 1.0);\n"
    "  return vec4(clamp(c.rgb, 0.0, c.a), c.a);\n"
    "}\n"
    "void main() {\n"
    "  vec2 p = vec2(dot(uInvX, vec3(vPos, 1.0)), dot(uInvY, vec3(vPos, 1.0)));\n"
    "  vec4 s;\n"
    "  if (uMode == 0) s = vCol;\n"
    "  else if (uMode == 1) {\n"
    "    vec2 d = uG0.zw - uG0.xy;\n"
    "    s = lut(dot(p - uG0.xy, d) / dot(d, d)) * vCol.a;\n"
    "  } else if (uMode == 2) {\n"
    "    vec2 cd = uG0.zw - uG0.xy;\n"
    "    vec2 pd = p - uG0.xy;\n"
    "    float r0 = uG1.x, dr = uG1.y - uG1.x;\n"
    "    float a = dot(cd, cd) - dr * dr;\n"
    "    float b = dot(pd, cd) + r0 * dr;\n"
    "    float c = dot(pd, pd) - r0 * r0;\n"
    "    float t = 0.0;\n"
    "    bool ok = true;\n"
    "    if (abs(a) < 1e-6 * max(1.0, dot(cd, cd) + dr * dr)) {\n"
    "      if (abs(b) < 1e-12) ok = false; else t = c / (2.0 * b);\n"
    "      if (r0 + t * dr < 0.0) ok = false;\n"
    "    } else {\n"
    "      float disc = b * b - a * c;\n"
    "      if (disc < 0.0) ok = false;\n"
    "      else {\n"
    "        float q = sqrt(disc);\n"
    "        float t1 = (b + q) / a, t2 = (b - q) / a;\n"
    "        float hi = max(t1, t2), lo = min(t1, t2);\n"
    "        if (r0 + hi * dr >= 0.0) t = hi; else if (r0 + lo * dr >= 0.0) t = lo; else ok = false;\n"
    "      }\n"
    "    }\n"
    "    s = ok ? lut(t) * vCol.a : vec4(0.0);\n"
    "  } else if (uMode == 3) {\n"
    "    s = texture(uTex, vec2(p.x / uTexSize.x, 1.0 - p.y / uTexSize.y)) * vCol.a;\n"
    "  } else if (uMode == 4) {\n"
    "    s = texture(uTex, vUV) * vCol.a;\n"
    "  } else if (uMode == 5) {\n"
    "    s = bicubic(vUV) * vCol.a;\n"
    "  } else {\n"
    "    vec4 t = texture(uTex, vUV);\n"
    "    s = vec4(t.rgb * t.a, t.a);\n"
    "  }\n"
    "  if (uBlend != 0) {\n"
    "    vec4 d = texelFetch(uDst, ivec2(gl_FragCoord.xy), 0);\n"
    "    vec3 cs = s.a > 0.0 ? s.rgb / s.a : vec3(0.0);\n"
    "    vec3 cb = d.a > 0.0 ? d.rgb / d.a : vec3(0.0);\n"
    "    vec3 B;\n"
    "    if (uBlend == 1) {\n"
    "      vec3 lo = 2.0 * cs * cb;\n"
    "      vec3 hi = 1.0 - 2.0 * (1.0 - cs) * (1.0 - cb);\n"
    "      B = mix(lo, hi, step(0.5, cb));\n"
    "    } else B = cs * cb;\n"
    "    s = vec4(s.rgb * (1.0 - d.a) + d.rgb * (1.0 - s.a) + s.a * d.a * B, s.a + d.a * (1.0 - s.a));\n"
    "  }\n"
    "  o = s;\n"
    "}\n";

static const char *COPY_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uTex;\n"
    "uniform int uOpaque;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec4 c = texture(uTex, vUv);\n"
    "  o = uOpaque != 0 ? vec4(c.rgb, 1.0) : c;\n"
    "}\n";

static const char *BLUR_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uTex;\n"
    "uniform vec2 uDir;\n"
    "uniform float uSigma;\n"
    "uniform int uRadius;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec2 px = uDir / vec2(textureSize(uTex, 0));\n"
    "  vec4 s = texture(uTex, vUv);\n"
    "  float wsum = 1.0;\n"
    "  for (int i = 1; i <= 256; i++) {\n"
    "    if (i > uRadius) break;\n"
    "    float w = exp(-0.5 * float(i * i) / (uSigma * uSigma));\n"
    "    s += w * (texture(uTex, vUv + px * float(i)) + texture(uTex, vUv - px * float(i)));\n"
    "    wsum += 2.0 * w;\n"
    "  }\n"
    "  o = s / wsum;\n"
    "}\n";

/* ───────────────────────────── small helpers ─────────────────────────── */
static void *grow(void *p, int *cap, int need, size_t elem) {
  if (need <= *cap) return p;
  int n = *cap ? *cap : 64;
  while (n < need) n *= 2;
  void *q = realloc(p, (size_t)n * elem);
  if (!q) { ss_log("c2d: out of memory"); abort(); }
  *cap = n;
  return q;
}

static Mat mat_id(void) { Mat m = {1, 0, 0, 1, 0, 0}; return m; }
static Mat mat_mul(Mat m, Mat n) {
  Mat r;
  r.a = m.a * n.a + m.c * n.b;
  r.b = m.b * n.a + m.d * n.b;
  r.c = m.a * n.c + m.c * n.d;
  r.d = m.b * n.c + m.d * n.d;
  r.e = m.a * n.e + m.c * n.f + m.e;
  r.f = m.b * n.e + m.d * n.f + m.f;
  return r;
}
static int mat_inv(Mat m, Mat *out) {
  double det = m.a * m.d - m.b * m.c;
  if (det == 0 || !isfinite(det)) return 0;
  Mat r;
  r.a = m.d / det; r.b = -m.b / det; r.c = -m.c / det; r.d = m.a / det;
  r.e = -(r.a * m.e + r.c * m.f);
  r.f = -(r.b * m.e + r.d * m.f);
  *out = r;
  return 1;
}
static double mat_scale(const Mat *m) {
  double sx = hypot(m->a, m->b), sy = hypot(m->c, m->d);
  return sx > sy ? sx : sy;
}
static void mat_apply(const Mat *m, double x, double y, double *ox, double *oy) {
  *ox = m->a * x + m->c * y + m->e;
  *oy = m->b * x + m->d * y + m->f;
}

/* ─────────────────────────────── polylines ───────────────────────────── */
static void poly_reset(Poly *P) { P->np = 0; P->ns = 0; }
static void poly_free(Poly *P) { free(P->p); free(P->s); memset(P, 0, sizeof *P); }
static void poly_pt(Poly *P, double x, double y) {
  P->p = grow(P->p, &P->capp, (P->np + 1) * 2, sizeof(float));
  P->p[P->np * 2] = (float)x;
  P->p[P->np * 2 + 1] = (float)y;
  P->np++;
  P->s[P->ns - 1].n++;
}
static void poly_newsub(Poly *P, double x, double y) {
  P->s = grow(P->s, &P->caps, P->ns + 1, sizeof(Sub));
  Sub *s = &P->s[P->ns++];
  s->start = P->np; s->n = 0; s->closed = 0; s->segs = 0;
  poly_pt(P, x, y);
}
static void poly_copy(Poly *dst, const Poly *src) {
  poly_reset(dst);
  dst->p = grow(dst->p, &dst->capp, src->np * 2 + 2, sizeof(float));
  dst->s = grow(dst->s, &dst->caps, src->ns + 1, sizeof(Sub));
  memcpy(dst->p, src->p, (size_t)src->np * 2 * sizeof(float));
  memcpy(dst->s, src->s, (size_t)src->ns * sizeof(Sub));
  dst->np = src->np;
  dst->ns = src->ns;
}

/* Path building in device space; (x, y) are user space mapped by M. */
static void b_move(Poly *P, const Mat *M, double x, double y) {
  double dx, dy;
  mat_apply(M, x, y, &dx, &dy);
  poly_newsub(P, dx, dy);
}
static void b_line_dev(Poly *P, double dx, double dy) {
  if (!P->ns) { poly_newsub(P, dx, dy); return; }
  poly_pt(P, dx, dy);
  P->s[P->ns - 1].segs++;
}
static void b_line(Poly *P, const Mat *M, double x, double y) {
  double dx, dy;
  mat_apply(M, x, y, &dx, &dy);
  b_line_dev(P, dx, dy);
}
static void last_pt(const Poly *P, double *x, double *y) {
  *x = P->p[(P->np - 1) * 2];
  *y = P->p[(P->np - 1) * 2 + 1];
}
static void b_quad(Poly *P, const Mat *M, double cx, double cy, double x, double y) {
  if (!P->ns) b_move(P, M, cx, cy);
  double x0, y0, x1, y1, x2, y2;
  last_pt(P, &x0, &y0);
  mat_apply(M, cx, cy, &x1, &y1);
  mat_apply(M, x, y, &x2, &y2);
  double ddx = x0 - 2 * x1 + x2, ddy = y0 - 2 * y1 + y2;
  int n = (int)ceil(sqrt(sqrt(ddx * ddx + ddy * ddy) / (4 * TOL)));
  if (n < 1) n = 1;
  if (n > 256) n = 256;
  for (int i = 1; i <= n; i++) {
    double t = (double)i / n, u = 1 - t;
    poly_pt(P, u * u * x0 + 2 * u * t * x1 + t * t * x2, u * u * y0 + 2 * u * t * y1 + t * t * y2);
  }
  P->s[P->ns - 1].segs++;
}
static void b_cubic(Poly *P, const Mat *M, double c1x, double c1y, double c2x, double c2y, double x,
                    double y) {
  if (!P->ns) b_move(P, M, c1x, c1y);
  double x0, y0, x1, y1, x2, y2, x3, y3;
  last_pt(P, &x0, &y0);
  mat_apply(M, c1x, c1y, &x1, &y1);
  mat_apply(M, c2x, c2y, &x2, &y2);
  mat_apply(M, x, y, &x3, &y3);
  double ax = x0 - 2 * x1 + x2, ay = y0 - 2 * y1 + y2;
  double bx = x1 - 2 * x2 + x3, by = y1 - 2 * y2 + y3;
  double L = fmax(sqrt(ax * ax + ay * ay), sqrt(bx * bx + by * by));
  int n = (int)ceil(sqrt(0.75 * L / TOL));
  if (n < 1) n = 1;
  if (n > 256) n = 256;
  for (int i = 1; i <= n; i++) {
    double t = (double)i / n, u = 1 - t;
    double w0 = u * u * u, w1 = 3 * u * u * t, w2 = 3 * u * t * t, w3 = t * t * t;
    poly_pt(P, w0 * x0 + w1 * x1 + w2 * x2 + w3 * x3, w0 * y0 + w1 * y1 + w2 * y2 + w3 * y3);
  }
  P->s[P->ns - 1].segs++;
}
static void b_arc_sweep(Poly *P, const Mat *M, double cx, double cy, double rx, double ry, double rot,
                        double a0, double sweep) {
  double cr = cos(rot), sr = sin(rot);
  double r = fmax(fabs(rx), fabs(ry)) * mat_scale(M);
  double step = r > TOL ? 2 * acos(1 - TOL / r) : 1.0;
  int n = (int)ceil(fabs(sweep) / step);
  int minn = (int)ceil(fabs(sweep) / SS_TAU * 16);
  if (n < minn) n = minn;
  if (n < 1) n = 1;
  if (n > 4096) n = 4096;
  /* Vertices slightly outside the circle so the polygon keeps its area. */
  double h = fabs(sweep) / n;
  double k = h > 1e-6 ? sqrt(h / sin(h)) : 1.0;
  for (int i = 0; i <= n; i++) {
    double t = a0 + sweep * i / n;
    double kk = (i == 0 || i == n) ? 1.0 : k;
    double ex = rx * cos(t) * kk, ey = ry * sin(t) * kk;
    double ux = cx + ex * cr - ey * sr, uy = cy + ex * sr + ey * cr;
    if (i == 0) {
      double dx, dy;
      mat_apply(M, ux, uy, &dx, &dy);
      if (!P->ns) poly_newsub(P, dx, dy);
      else {
        double lx, ly;
        last_pt(P, &lx, &ly);
        if (fabs(lx - dx) > 1e-4 || fabs(ly - dy) > 1e-4) b_line_dev(P, dx, dy);
      }
      continue;
    }
    double dx, dy;
    mat_apply(M, ux, uy, &dx, &dy);
    poly_pt(P, dx, dy);
  }
  if (sweep != 0) P->s[P->ns - 1].segs++;
}
static void b_arc(Poly *P, const Mat *M, double x, double y, double rx, double ry, double rot, double a0,
                  double a1, int ccw) {
  double sweep = a1 - a0;
  if (!ccw) {
    if (sweep >= SS_TAU) sweep = SS_TAU;
    else { sweep = fmod(sweep, SS_TAU); if (sweep < 0) sweep += SS_TAU; }
  } else {
    if (-sweep >= SS_TAU) sweep = -SS_TAU;
    else { sweep = fmod(sweep, SS_TAU); if (sweep > 0) sweep -= SS_TAU; }
  }
  b_arc_sweep(P, M, x, y, rx, ry, rot, a0, sweep);
}
static void b_arc_to(Poly *P, const Mat *M, double x1, double y1, double x2, double y2, double r) {
  if (!P->ns) { b_move(P, M, x1, y1); return; }
  Mat Mi;
  if (!mat_inv(*M, &Mi)) return;
  double dx, dy, x0, y0;
  last_pt(P, &dx, &dy);
  mat_apply(&Mi, dx, dy, &x0, &y0);
  double v1x = x0 - x1, v1y = y0 - y1, v2x = x2 - x1, v2y = y2 - y1;
  double l1 = hypot(v1x, v1y), l2 = hypot(v2x, v2y);
  double cross = v1x * v2y - v1y * v2x;
  if (r <= 0 || l1 < 1e-9 || l2 < 1e-9 || fabs(cross) < 1e-9 * l1 * l2) { b_line(P, M, x1, y1); return; }
  v1x /= l1; v1y /= l1; v2x /= l2; v2y /= l2;
  double cosang = v1x * v2x + v1y * v2y;
  if (cosang > 1) cosang = 1;
  if (cosang < -1) cosang = -1;
  double ang = acos(cosang);
  double dist = r / tan(ang / 2);
  double t1x = x1 + v1x * dist, t1y = y1 + v1y * dist;
  double t2x = x1 + v2x * dist, t2y = y1 + v2y * dist;
  double bx = v1x + v2x, by = v1y + v2y, bl = hypot(bx, by);
  double cd = r / sin(ang / 2);
  double ccx = x1 + bx / bl * cd, ccy = y1 + by / bl * cd;
  double a0 = atan2(t1y - ccy, t1x - ccx), a1 = atan2(t2y - ccy, t2x - ccx);
  double sweep = a1 - a0;
  while (sweep > M_PI) sweep -= SS_TAU;
  while (sweep < -M_PI) sweep += SS_TAU;
  b_line(P, M, t1x, t1y);
  b_arc_sweep(P, M, ccx, ccy, r, r, 0, a0, sweep);
}
static void b_close(Poly *P) {
  if (!P->ns) return;
  Sub *s = &P->s[P->ns - 1];
  if (s->n == 0) return;
  s->closed = 1;
  double x = P->p[s->start * 2], y = P->p[s->start * 2 + 1];
  poly_newsub(P, x, y);
}
static void b_rect(Poly *P, const Mat *M, double x, double y, double w, double h) {
  b_move(P, M, x, y);
  b_line(P, M, x + w, y);
  b_line(P, M, x + w, y + h);
  b_line(P, M, x, y + h);
  b_close(P);
}

static void path_replay(const C2DPath *path, const Mat *M, Poly *P) {
  poly_reset(P);
  for (int i = 0; i < path->n; i++) {
    const double *a = path->v[i].a;
    switch (path->v[i].op) {
      case V_MOVE: b_move(P, M, a[0], a[1]); break;
      case V_LINE: b_line(P, M, a[0], a[1]); break;
      case V_QUAD: b_quad(P, M, a[0], a[1], a[2], a[3]); break;
      case V_CUBIC: b_cubic(P, M, a[0], a[1], a[2], a[3], a[4], a[5]); break;
      case V_ARC: b_arc(P, M, a[0], a[1], a[2], a[3], a[4], a[5], a[6], a[7] != 0); break;
      case V_ARCTO: b_arc_to(P, M, a[0], a[1], a[2], a[3], a[4]); break;
      case V_RECT: b_rect(P, M, a[0], a[1], a[2], a[3]); break;
      case V_CLOSE: b_close(P); break;
    }
  }
}

/* ───────────────────────────── GL resources ──────────────────────────── */
static void ms_alloc(int w, int h) {
  if (!D.ms_fbo) {
    glGenFramebuffers(1, &D.ms_fbo);
    glGenRenderbuffers(1, &D.ms_color);
    glGenRenderbuffers(1, &D.ms_ds);
  }
  w = (w + 255) & ~255;
  h = (h + 255) & ~255;
  if (w < D.ms_w) w = D.ms_w;
  if (h < D.ms_h) h = D.ms_h;
  int samples = (double)w * h <= 2.3e6 ? 8 : 4;
  if (samples > D.max_samples) samples = D.max_samples;
  if (samples < 1) samples = 1;
  D.ms_w = w;
  D.ms_h = h;
  D.samples = samples;
  glBindRenderbuffer(GL_RENDERBUFFER, D.ms_color);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA8, w, h);
  glBindRenderbuffer(GL_RENDERBUFFER, D.ms_ds);
  glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH24_STENCIL8, w, h);
  glBindFramebuffer(GL_FRAMEBUFFER, D.ms_fbo);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, D.ms_color);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, D.ms_ds);
  GLenum st = glCheckFramebufferStatus(GL_FRAMEBUFFER);
  if (st != GL_FRAMEBUFFER_COMPLETE) ss_log("c2d: MSAA framebuffer incomplete: 0x%x", st);
}

static void device_init(void) {
  if (D.ready) return;
  D.prog = ss_program(VS, FS);
  D.u_size = glGetUniformLocation(D.prog, "uSize");
  D.u_mode = glGetUniformLocation(D.prog, "uMode");
  D.u_invx = glGetUniformLocation(D.prog, "uInvX");
  D.u_invy = glGetUniformLocation(D.prog, "uInvY");
  D.u_g0 = glGetUniformLocation(D.prog, "uG0");
  D.u_g1 = glGetUniformLocation(D.prog, "uG1");
  D.u_tex = glGetUniformLocation(D.prog, "uTex");
  D.u_tsz = glGetUniformLocation(D.prog, "uTexSize");
  D.u_lut = glGetUniformLocation(D.prog, "uLut");
  D.u_lutv = glGetUniformLocation(D.prog, "uLutV");
  D.u_blend = glGetUniformLocation(D.prog, "uBlend");
  D.u_dst = glGetUniformLocation(D.prog, "uDst");
  D.copy_prog = ss_program(SS_FULLSCREEN_VERTEX, COPY_FS);
  D.c_tex = glGetUniformLocation(D.copy_prog, "uTex");
  D.c_opaque = glGetUniformLocation(D.copy_prog, "uOpaque");
  D.blur_prog = ss_program(SS_FULLSCREEN_VERTEX, BLUR_FS);
  D.b_tex = glGetUniformLocation(D.blur_prog, "uTex");
  D.b_dir = glGetUniformLocation(D.blur_prog, "uDir");
  D.b_sigma = glGetUniformLocation(D.blur_prog, "uSigma");
  D.b_radius = glGetUniformLocation(D.blur_prog, "uRadius");

  glGenVertexArrays(1, &D.empty_vao);
  glGenVertexArrays(1, &D.vao);
  glGenBuffers(1, &D.vbo);
  glBindVertexArray(D.vao);
  glBindBuffer(GL_ARRAY_BUFFER, D.vbo);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Vtx), (void *)(3 * sizeof(float)));
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 4, GL_UNSIGNED_SHORT, GL_TRUE, sizeof(Vtx), (void *)(5 * sizeof(float)));
  glBindVertexArray(0);

  D.lut_tex = ss_texture(LUT_W, LUT_ROWS, GL_RGBA16F, GL_RGBA, GL_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  memset(D.lut_hash, 0, sizeof D.lut_hash);
  memset(D.lut_used, 0, sizeof D.lut_used);
  D.lut_next = 0;

  D.max_samples = 4;
  glGetIntegerv(GL_MAX_SAMPLES, &D.max_samples);
  D.ms_w = D.ms_h = 0;
  D.owner = NULL;
  D.nv = 0;
  D.next_id = 1;
  memset(&D.key, 0, sizeof D.key);
  D.ready = 1;
}

static void canvas_destroy(C2D *c);

static void device_free(void) {
  if (!D.ready) return;
  if (D.shadow) { canvas_destroy(D.shadow); D.shadow = NULL; }
  glDeleteProgram(D.prog);
  glDeleteProgram(D.copy_prog);
  glDeleteProgram(D.blur_prog);
  glDeleteVertexArrays(1, &D.vao);
  glDeleteVertexArrays(1, &D.empty_vao);
  glDeleteBuffers(1, &D.vbo);
  glDeleteTextures(1, &D.lut_tex);
  if (D.stage_tex) glDeleteTextures(1, &D.stage_tex);
  if (D.btex) glDeleteTextures(1, &D.btex);
  if (D.bfbo) glDeleteFramebuffers(1, &D.bfbo);
  if (D.ms_fbo) {
    glDeleteFramebuffers(1, &D.ms_fbo);
    glDeleteRenderbuffers(1, &D.ms_color);
    glDeleteRenderbuffers(1, &D.ms_ds);
  }
  free(D.v);
  free(D.fu);
  free(D.dsh);
  poly_free(&D.tmp);
  poly_free(&D.tmp2);
  memset(&D, 0, sizeof D);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

/* ───────────────────────────── draw plumbing ─────────────────────────── */
static void set_blend(int op, int blend_read) {
  if (blend_read || op == OP_CLEAR) { glDisable(GL_BLEND); return; }
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  switch (op) {
    case C2D_LIGHTER: glBlendFuncSeparate(GL_ONE, GL_ONE, GL_ONE, GL_ONE); break;
    case C2D_MULTIPLY: glBlendFuncSeparate(GL_DST_COLOR, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
    case C2D_SCREEN: glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_COLOR, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
    case C2D_DESTINATION_OUT: glBlendFuncSeparate(GL_ZERO, GL_ONE_MINUS_SRC_ALPHA, GL_ZERO, GL_ONE_MINUS_SRC_ALPHA); break;
    default: glBlendFuncSeparate(GL_ONE, GL_ONE_MINUS_SRC_ALPHA, GL_ONE, GL_ONE_MINUS_SRC_ALPHA); break;
  }
}

static void bind_scratch(const C2D *c) {
  glBindFramebuffer(GL_FRAMEBUFFER, D.ms_fbo);
  glViewport(0, 0, c->w, c->h);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
}

/* Keep valid textures on the LUT / destination units for every draw. */
static void bind_aux(GLuint dst) {
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, D.lut_tex);
  glActiveTexture(GL_TEXTURE2);
  glBindTexture(GL_TEXTURE_2D, dst ? dst : D.lut_tex);
  glActiveTexture(GL_TEXTURE0);
}

static void upload_draw(void) {
  glBindVertexArray(D.vao);
  glBindBuffer(GL_ARRAY_BUFFER, D.vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)(D.nv * sizeof(Vtx)), D.v, GL_STREAM_DRAW);
  glDrawArrays(GL_TRIANGLES, 0, D.nv);
  D.nv = 0;
}

static void apply_key(const C2D *c, const Key *k) {
  bind_scratch(c);
  glUseProgram(D.prog);
  glUniform2f(D.u_size, (float)c->w, (float)c->h);
  glUniform1i(D.u_mode, k->mode);
  glUniform3f(D.u_invx, k->inv[0], k->inv[2], k->inv[4]);
  glUniform3f(D.u_invy, k->inv[1], k->inv[3], k->inv[5]);
  glUniform4f(D.u_g0, k->g[0], k->g[1], k->g[2], k->g[3]);
  glUniform2f(D.u_g1, k->g[4], k->g[5]);
  glUniform2f(D.u_tsz, k->tsz[0], k->tsz[1]);
  glUniform1f(D.u_lutv, k->lutv);
  glUniform1i(D.u_blend, k->blend_read);
  glUniform1i(D.u_tex, 0);
  glUniform1i(D.u_lut, 1);
  glUniform1i(D.u_dst, 2);
  bind_aux(k->blend_read ? c->tex : 0);
  glBindTexture(GL_TEXTURE_2D, k->tex ? k->tex : D.lut_tex);
  if (k->tex) {
    GLint minf = k->filter == 2 ? GL_LINEAR_MIPMAP_LINEAR : k->filter == 1 ? GL_LINEAR : GL_NEAREST;
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, minf);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, k->filter ? GL_LINEAR : GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, k->wrap ? GL_REPEAT : GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, k->wrap ? GL_REPEAT : GL_CLAMP_TO_EDGE);
  }
  glEnable(GL_DEPTH_TEST);
  glDepthFunc(GL_GREATER);
  glDepthMask(GL_TRUE);
  switch (k->stencil) {
    case S_NONE: glDisable(GL_STENCIL_TEST); break;
    case S_CLIP:
      glEnable(GL_STENCIL_TEST);
      glStencilMask(0);
      glStencilFunc(GL_EQUAL, CLIP_BIT, CLIP_BIT);
      glStencilOp(GL_KEEP, GL_KEEP, GL_KEEP);
      break;
    case S_COVER:
      glEnable(GL_STENCIL_TEST);
      glStencilMask(0x7F);
      glStencilFunc(GL_NOTEQUAL, 0, 0x7F);
      glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
      break;
    case S_COVER_CLIP:
      glEnable(GL_STENCIL_TEST);
      glStencilMask(0x7F);
      glStencilFunc(GL_LESS, CLIP_BIT, 0xFF);
      glStencilOp(GL_ZERO, GL_ZERO, GL_ZERO);
      break;
  }
  set_blend(k->op, k->blend_read);
}

static void flush(void) {
  if (!D.nv || !D.owner) { D.nv = 0; return; }
  apply_key(D.owner, &D.key);
  upload_draw();
  D.owner->dirty = 1;
}

void c2d_flush(void) {
  if (D.ready) flush();
}

static void resolve(C2D *c) {
  if (D.owner != c) return;
  flush();
  if (!c->dirty) return;
  glBindFramebuffer(GL_READ_FRAMEBUFFER, D.ms_fbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, c->fbo);
  glDisable(GL_SCISSOR_TEST);
  glBlitFramebuffer(0, 0, c->w, c->h, 0, 0, c->w, c->h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, D.ms_fbo);
  c->dirty = 0;
  c->ver++;
}

static void copy_tex(GLuint tex, int opaque) {
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glUseProgram(D.copy_prog);
  glUniform1i(D.c_tex, 0);
  glUniform1i(D.c_opaque, opaque);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, tex);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
  glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
  glBindVertexArray(D.empty_vao);
  glDrawArrays(GL_TRIANGLES, 0, 3);
}

static void clear_ids(void) {
  glDepthMask(GL_TRUE);
  glClearDepth(0.0);
  glClear(GL_DEPTH_BUFFER_BIT);
  glClearDepth(1.0);
  D.next_id = 1;
}

static void rebuild_clip(C2D *c);

/* Make `c` the canvas in the MSAA scratch. */
static void target(C2D *c) {
  if (D.owner == c) return;
  flush();
  if (D.owner) resolve(D.owner);
  if (c->w > D.ms_w || c->h > D.ms_h) ms_alloc(c->w, c->h);
  bind_scratch(c);
  copy_tex(c->tex, 0);
  glDepthMask(GL_TRUE);
  glStencilMask(0xFF);
  glClearStencil(0);
  glClear(GL_STENCIL_BUFFER_BIT);
  clear_ids();
  D.owner = c;
  c->dirty = 0;
  if (c->st.nclip) rebuild_clip(c);
}

static float next_z(void) {
  if (D.next_id >= MAX_ID) {
    flush();
    bind_scratch(D.owner);
    clear_ids();
  }
  return (float)(D.next_id++) * Z_STEP;
}

static void use_key(const Key *k) {
  if (D.nv && memcmp(k, &D.key, sizeof *k) != 0) flush();
  D.key = *k;
}

static void vtx(float x, float y, float u, float v) {
  D.v = grow(D.v, &D.capv, D.nv + 1, sizeof(Vtx));
  Vtx *p = &D.v[D.nv++];
  p->x = x; p->y = y; p->z = D.z; p->u = u; p->v = v;
  for (int i = 0; i < 4; i++) {
    float c = D.col[i] < 0 ? 0 : D.col[i] > 1 ? 1 : D.col[i];
    p->c[i] = (uint16_t)(c * 65535.0f + 0.5f);
  }
}
static void tri_dev(float ax, float ay, float bx, float by, float cx, float cy) {
  vtx(ax, ay, 0, 0); vtx(bx, by, 0, 0); vtx(cx, cy, 0, 0);
}
static void tri_user(double ax, double ay, double bx, double by, double cx, double cy) {
  const Mat *m = &D.M;
  vtx((float)(m->a * ax + m->c * ay + m->e), (float)(m->b * ax + m->d * ay + m->f), 0, 0);
  vtx((float)(m->a * bx + m->c * by + m->e), (float)(m->b * bx + m->d * by + m->f), 0, 0);
  vtx((float)(m->a * cx + m->c * cy + m->e), (float)(m->b * cx + m->d * cy + m->f), 0, 0);
}

/* ─────────────────────────────── gradients ───────────────────────────── */
static uint32_t paint_hash(const C2DPaint *p) {
  uint32_t h = 0x811c9dc5u;
  const unsigned char *b = (const unsigned char *)p->stop_t;
  for (size_t i = 0; i < sizeof(float) * (size_t)p->nstops; i++) { h ^= b[i]; h *= 0x01000193u; }
  b = (const unsigned char *)p->stop_c;
  for (size_t i = 0; i < sizeof(C2DColor) * (size_t)p->nstops; i++) { h ^= b[i]; h *= 0x01000193u; }
  return h | 1u;
}

static float lut_row(const C2DPaint *p) {
  uint32_t h = paint_hash(p);
  for (int i = 0; i < LUT_ROWS; i++)
    if (D.lut_used[i] && D.lut_hash[i] == h) return (i + 0.5f) / LUT_ROWS;
  int row = D.lut_next;
  D.lut_next = (D.lut_next + 1) % LUT_ROWS;
  flush();
  float data[LUT_W * 4];
  for (int i = 0; i < LUT_W; i++) {
    float t = (float)i / (LUT_W - 1);
    C2DColor c;
    if (t <= p->stop_t[0]) c = p->stop_c[0];
    else if (t >= p->stop_t[p->nstops - 1]) c = p->stop_c[p->nstops - 1];
    else {
      int j = 0;
      while (j + 1 < p->nstops && p->stop_t[j + 1] < t) j++;
      /* stops j and j+1 bracket t; equal offsets give a hard step */
      float t0 = p->stop_t[j], t1 = p->stop_t[j + 1];
      float u = t1 > t0 ? (t - t0) / (t1 - t0) : 1.0f;
      const C2DColor *a = &p->stop_c[j], *b = &p->stop_c[j + 1];
      c.r = a->r + (b->r - a->r) * u;
      c.g = a->g + (b->g - a->g) * u;
      c.b = a->b + (b->b - a->b) * u;
      c.a = a->a + (b->a - a->a) * u;
    }
    data[i * 4] = c.r * c.a;
    data[i * 4 + 1] = c.g * c.a;
    data[i * 4 + 2] = c.b * c.a;
    data[i * 4 + 3] = c.a;
  }
  glActiveTexture(GL_TEXTURE1);
  glBindTexture(GL_TEXTURE_2D, D.lut_tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, row, LUT_W, 1, GL_RGBA, GL_FLOAT, data);
  glActiveTexture(GL_TEXTURE0);
  D.lut_hash[row] = h;
  D.lut_used[row] = 1;
  return (row + 0.5f) / LUT_ROWS;
}

/* ─────────────────────────────── sources ─────────────────────────────── */
/* Make sure src->tex holds src's pixels (and mipmaps when asked). */
static void prepare_source(C2D *src, int mips) {
  if (D.owner == src) resolve(src);
  if (mips && src->mip_ver != src->ver + 1) {
    flush();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, src->tex);
    glGenerateMipmap(GL_TEXTURE_2D);
    src->mip_ver = src->ver + 1;
  }
}

/* Fill a Key + vertex colour for drawing on c with paint p. Returns 0 when
 * nothing would be drawn. */
static int setup_paint(C2D *c, const C2DPaint *p, float alpha_mul, Key *k) {
  const State *s = &c->st;
  memset(k, 0, sizeof *k);
  float ga = s->alpha * alpha_mul;
  k->op = s->op;
  k->stencil = s->nclip ? S_CLIP : S_NONE;
  k->blend_read = s->op == C2D_OVERLAY ? 1 : (s->op == C2D_MULTIPLY && !c->opaque) ? 2 : 0;
  if (p->kind == C2D_PAINT_COLOR) {
    float a = p->color.a * ga;
    if (a <= 0 && s->op != C2D_DESTINATION_OUT) return 0;
    k->mode = M_COLOR;
    D.col[0] = p->color.r * a; D.col[1] = p->color.g * a; D.col[2] = p->color.b * a; D.col[3] = a;
    return 1;
  }
  if (ga <= 0) return 0;
  D.col[0] = D.col[1] = D.col[2] = D.col[3] = ga;
  Mat inv;
  if (!mat_inv(s->m, &inv)) return 0;
  k->inv[0] = (float)inv.a; k->inv[1] = (float)inv.b; k->inv[2] = (float)inv.c;
  k->inv[3] = (float)inv.d; k->inv[4] = (float)inv.e; k->inv[5] = (float)inv.f;
  if (p->kind == C2D_PAINT_PATTERN) {
    if (!p->image) return 0;
    prepare_source(p->image, 0);
    k->mode = M_PATTERN;
    k->tex = p->image->tex;
    k->filter = s->smooth ? 1 : 0;
    k->wrap = 1;
    k->tsz[0] = (float)p->image->w;
    k->tsz[1] = (float)p->image->h;
    return 1;
  }
  if (p->nstops == 0) return 0;
  if (p->kind == C2D_PAINT_LINEAR) {
    if (p->x0 == p->x1 && p->y0 == p->y1) return 0;
    k->mode = M_LINEAR;
  } else {
    if (p->x0 == p->x1 && p->y0 == p->y1 && p->r0 == p->r1) return 0;
    if (p->r0 < 0 || p->r1 < 0) return 0;
    k->mode = M_RADIAL;
  }
  k->g[0] = (float)p->x0; k->g[1] = (float)p->y0; k->g[2] = (float)p->x1; k->g[3] = (float)p->y1;
  k->g[4] = (float)p->r0; k->g[5] = (float)p->r1;
  k->lutv = lut_row(p);
  return 1;
}

/* After geometry for a shape drawn with a destination-reading blend. */
static void begin_shape(C2D *c, Key *k) {
  if (k->blend_read) {
    flush();
    resolve(c);
  }
  use_key(k);
  D.z = next_z();
}
static void end_shape(void) {
  if (D.key.blend_read) flush();
}

/* ──────────────────────────────── clipping ───────────────────────────── */
static int poly_bbox(const Poly *P, float *x0, float *y0, float *x1, float *y1) {
  if (!P->np) return 0;
  float a = 1e30f, b = 1e30f, cc = -1e30f, d = -1e30f;
  for (int i = 0; i < P->np; i++) {
    float x = P->p[i * 2], y = P->p[i * 2 + 1];
    if (x < a) a = x;
    if (y < b) b = y;
    if (x > cc) cc = x;
    if (y > d) d = y;
  }
  *x0 = a; *y0 = b; *x1 = cc; *y1 = d;
  return 1;
}

/* Winding of P into the low stencil bits (colour and depth untouched). */
static void stencil_winding(const C2D *c, const Poly *P, int rule) {
  bind_scratch(c);
  glUseProgram(D.prog);
  glUniform2f(D.u_size, (float)c->w, (float)c->h);
  glUniform1i(D.u_mode, M_COLOR);
  glUniform1i(D.u_blend, 0);
  bind_aux(0);
  glBindTexture(GL_TEXTURE_2D, D.lut_tex);
  glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
  glDisable(GL_DEPTH_TEST);
  glDepthMask(GL_FALSE);
  glDisable(GL_BLEND);
  glEnable(GL_STENCIL_TEST);
  glStencilFunc(GL_ALWAYS, 0, 0xFF);
  if (rule == C2D_EVENODD) {
    glStencilMask(0x01);
    glStencilOp(GL_KEEP, GL_KEEP, GL_INVERT);
  } else {
    glStencilMask(0x7F);
    glStencilOpSeparate(GL_FRONT, GL_KEEP, GL_KEEP, GL_INCR_WRAP);
    glStencilOpSeparate(GL_BACK, GL_KEEP, GL_KEEP, GL_DECR_WRAP);
  }
  D.nv = 0;
  D.z = 0;
  for (int i = 0; i < P->ns; i++) {
    const Sub *s = &P->s[i];
    if (s->n < 3) continue;
    const float *p = P->p + s->start * 2;
    for (int j = 1; j + 1 < s->n; j++)
      tri_dev(p[0], p[1], p[j * 2], p[j * 2 + 1], p[j * 2 + 2], p[j * 2 + 3]);
  }
  if (D.nv) upload_draw();
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glDepthMask(GL_TRUE);
}

static void apply_clip(C2D *c, const Clip *cl) {
  stencil_winding(c, &cl->poly, cl->rule);
  /* Clear the clip bit where the winding is zero, over the whole canvas. */
  glStencilMask(CLIP_BIT);
  glStencilFunc(GL_EQUAL, 0, 0x7F);
  glStencilOp(GL_KEEP, GL_KEEP, GL_ZERO);
  glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_FALSE);
  D.z = 0;
  float w = (float)c->w, h = (float)c->h;
  tri_dev(0, 0, w, 0, w, h);
  tri_dev(0, 0, w, h, 0, h);
  upload_draw();
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glStencilMask(0x7F);
  glClearStencil(0);
  glClear(GL_STENCIL_BUFFER_BIT);
}

static void rebuild_clip(C2D *c) {
  flush();
  bind_scratch(c);
  glStencilMask(0xFF);
  glClearStencil(c->st.nclip ? CLIP_BIT : 0);
  glClear(GL_STENCIL_BUFFER_BIT);
  glClearStencil(0);
  for (int i = 0; i < c->st.nclip; i++) apply_clip(c, &c->clips[i]);
}

static void add_clip(C2D *c, const Poly *P, int rule) {
  c->clips = grow(c->clips, &c->capclips, c->st.nclip + 1, sizeof(Clip));
  while (c->nclipinit <= c->st.nclip) memset(&c->clips[c->nclipinit++], 0, sizeof(Clip));
  Clip *cl = &c->clips[c->st.nclip];
  poly_copy(&cl->poly, P);
  cl->rule = rule;
  c->st.nclip++;
  if (D.owner == c) {
    flush();
    if (c->st.nclip == 1) {
      bind_scratch(c);
      glStencilMask(CLIP_BIT);
      glClearStencil(CLIP_BIT);
      glClear(GL_STENCIL_BUFFER_BIT);
      glClearStencil(0);
    }
    apply_clip(c, cl);
  }
}

/* ───────────────────────────────── fills ─────────────────────────────── */
static int turn_ok(float ax, float ay, float bx, float by, int *sign) {
  float cr = ax * by - ay * bx;
  if (fabsf(cr) <= 1e-6f * (fabsf(ax) + fabsf(ay)) * (fabsf(bx) + fabsf(by))) return 1;
  int sg = cr > 0 ? 1 : -1;
  if (!*sign) *sign = sg;
  return sg == *sign;
}

/* Convex, simple contour? (consistent turn sign, and each coordinate's
 * direction flips at most twice round the loop) */
static int sub_convex(const float *p, int n) {
  if (n < 3) return 0;
  int sign = 0, have = 0, xf = 0, yf = 0, xs0 = 0, ys0 = 0, xs = 0, ys = 0;
  float fx = 0, fy = 0, px = 0, py = 0;
  for (int i = 0; i < n; i++) {
    int j = (i + 1) % n;
    float ex = p[j * 2] - p[i * 2], ey = p[j * 2 + 1] - p[i * 2 + 1];
    if (fabsf(ex) + fabsf(ey) < 1e-5f) continue;
    if (have) {
      if (!turn_ok(px, py, ex, ey, &sign)) return 0;
    } else {
      fx = ex; fy = ey; have = 1;
    }
    int sx = ex > 1e-6f ? 1 : ex < -1e-6f ? -1 : 0;
    int sy = ey > 1e-6f ? 1 : ey < -1e-6f ? -1 : 0;
    if (sx) { if (!xs0) xs0 = sx; else if (sx != xs) xf++; xs = sx; }
    if (sy) { if (!ys0) ys0 = sy; else if (sy != ys) yf++; ys = sy; }
    px = ex; py = ey;
  }
  if (!have || !turn_ok(px, py, fx, fy, &sign)) return 0;
  if (xs && xs != xs0) xf++;
  if (ys && ys != ys0) yf++;
  return xf <= 2 && yf <= 2;
}

static void shadow_draw(C2D *c, const Poly *P, int rule, int stroke);

static void fill_poly(C2D *c, const Poly *P, int rule, const C2DPaint *paint, int op_override) {
  int subs = 0, last = -1;
  for (int i = 0; i < P->ns; i++)
    if (P->s[i].n >= 3) { subs++; last = i; }
  if (!subs) return;
  if (op_override != OP_CLEAR && c->st.shadow_c.a > 0 &&
      (c->st.shadow_blur > 0 || c->st.shadow_x != 0 || c->st.shadow_y != 0))
    shadow_draw(c, P, rule, 0);
  target(c);
  Key k;
  if (op_override == OP_CLEAR) {
    memset(&k, 0, sizeof k);
    k.op = OP_CLEAR;
    k.stencil = c->st.nclip ? S_CLIP : S_NONE;
    k.mode = M_COLOR;
    D.col[0] = D.col[1] = D.col[2] = 0;
    D.col[3] = c->opaque ? 1.0f : 0.0f;
  } else if (!setup_paint(c, paint, 1, &k)) {
    return;
  }
  const Sub *s = &P->s[last];
  if (subs == 1 && sub_convex(P->p + s->start * 2, s->n)) {
    begin_shape(c, &k);
    const float *p = P->p + s->start * 2;
    for (int j = 1; j + 1 < s->n; j++)
      tri_dev(p[0], p[1], p[j * 2], p[j * 2 + 1], p[j * 2 + 2], p[j * 2 + 3]);
    end_shape();
    return;
  }
  /* stencil, then cover */
  float col[4];
  memcpy(col, D.col, sizeof col);
  flush();
  if (k.blend_read) resolve(c);
  stencil_winding(c, P, rule);
  c->dirty = 1;
  float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
  poly_bbox(P, &x0, &y0, &x1, &y1);
  x0 = floorf(x0) - 1; y0 = floorf(y0) - 1; x1 = ceilf(x1) + 1; y1 = ceilf(y1) + 1;
  k.stencil = c->st.nclip ? S_COVER_CLIP : S_COVER;
  memcpy(D.col, col, sizeof col);
  D.key = k;
  D.z = next_z();
  tri_dev(x0, y0, x1, y0, x1, y1);
  tri_dev(x0, y0, x1, y1, x0, y1);
  flush();
}

/* ──────────────────────────────── strokes ────────────────────────────── */
typedef struct { double hw, miter; int cap, join; double seg_step, dscale; } Pen;

static void disc_fan(double cx, double cy, double ax, double ay, double sweep, double step) {
  /* fan around (cx,cy) from vector a rotating by sweep */
  int n = (int)ceil(fabs(sweep) / step);
  if (n < 1) n = 1;
  double px = cx + ax, py = cy + ay;
  for (int i = 1; i <= n; i++) {
    double t = sweep * i / n, ct = cos(t), st = sin(t);
    double qx = cx + ax * ct - ay * st, qy = cy + ax * st + ay * ct;
    tri_user(cx, cy, px, py, qx, qy);
    px = qx; py = qy;
  }
}

static void stroke_join(const Pen *pen, double vx, double vy, double d0x, double d0y, double d1x, double d1y) {
  double cr = d0x * d1y - d0y * d1x, dt = d0x * d1x + d0y * d1y;
  if (fabs(cr) < 1e-9 && dt > 0) return;
  /* A wedge narrower than ~0.1 px (flattened curves) needs no join. */
  if (dt > 0 && pen->hw * pen->dscale * atan2(fabs(cr), dt) < 0.1) return;
  double s = cr > 0 ? -1 : 1;
  double n0x = -d0y * pen->hw * s, n0y = d0x * pen->hw * s;
  double n1x = -d1y * pen->hw * s, n1y = d1x * pen->hw * s;
  double ax = vx + n0x, ay = vy + n0y, bx = vx + n1x, by = vy + n1y;
  if (pen->join == C2D_ROUND_JOIN) {
    disc_fan(vx, vy, n0x, n0y, atan2(cr, dt), pen->seg_step);
    return;
  }
  if (pen->join == C2D_MITER) {
    double cos_half = sqrt(fmax(0.0, (1 + dt) / 2));
    if (cos_half > 1e-6 && 1 / cos_half <= pen->miter) {
      double mx = n0x + n1x, my = n0y + n1y, ml = hypot(mx, my);
      if (ml > 1e-12) {
        double len = pen->hw / cos_half;
        double tx = vx + mx / ml * len, ty = vy + my / ml * len;
        tri_user(vx, vy, ax, ay, tx, ty);
        tri_user(vx, vy, tx, ty, bx, by);
        return;
      }
    }
  }
  tri_user(vx, vy, ax, ay, bx, by);
}

static void stroke_cap(const Pen *pen, double px, double py, double dx, double dy) {
  /* (dx,dy) points away from the line, out of the end */
  double nx = -dy * pen->hw, ny = dx * pen->hw;
  if (pen->cap == C2D_ROUND) {
    disc_fan(px, py, nx, ny, -M_PI, pen->seg_step);
  } else if (pen->cap == C2D_SQUARE) {
    double ex = dx * pen->hw, ey = dy * pen->hw;
    tri_user(px + nx, py + ny, px - nx, py - ny, px - nx + ex, py - ny + ey);
    tri_user(px + nx, py + ny, px - nx + ex, py - ny + ey, px + nx + ex, py + ny + ey);
  }
}

/* One polyline in user space. */
static void stroke_line(const Pen *pen, const float *u, int n, int closed, int segs) {
  if (n == 1) {
    if (!segs) return;
    if (pen->cap == C2D_ROUND) disc_fan(u[0], u[1], pen->hw, 0, SS_TAU, pen->seg_step);
    else if (pen->cap == C2D_SQUARE) {
      double h = pen->hw;
      tri_user(u[0] - h, u[1] - h, u[0] + h, u[1] - h, u[0] + h, u[1] + h);
      tri_user(u[0] - h, u[1] - h, u[0] + h, u[1] + h, u[0] - h, u[1] + h);
    }
    return;
  }
  int nseg = closed ? n : n - 1;
  for (int i = 0; i < nseg; i++) {
    int j = (i + 1) % n;
    double ax = u[i * 2], ay = u[i * 2 + 1], bx = u[j * 2], by = u[j * 2 + 1];
    double dx = bx - ax, dy = by - ay, l = hypot(dx, dy);
    if (l <= 0) continue;
    double nx = -dy / l * pen->hw, ny = dx / l * pen->hw;
    tri_user(ax + nx, ay + ny, ax - nx, ay - ny, bx - nx, by - ny);
    tri_user(ax + nx, ay + ny, bx - nx, by - ny, bx + nx, by + ny);
  }
  int j0 = closed ? 0 : 1, j1 = closed ? n : n - 1;
  for (int i = j0; i < j1; i++) {
    int a = (i - 1 + n) % n, b = (i + 1) % n;
    double vx = u[i * 2], vy = u[i * 2 + 1];
    double d0x = vx - u[a * 2], d0y = vy - u[a * 2 + 1];
    double d1x = u[b * 2] - vx, d1y = u[b * 2 + 1] - vy;
    double l0 = hypot(d0x, d0y), l1 = hypot(d1x, d1y);
    if (l0 <= 0 || l1 <= 0) continue;
    stroke_join(pen, vx, vy, d0x / l0, d0y / l0, d1x / l1, d1y / l1);
  }
  if (!closed) {
    double sx = u[0] - u[2], sy = u[1] - u[3], sl = hypot(sx, sy);
    double ex = u[(n - 1) * 2] - u[(n - 2) * 2], ey = u[(n - 1) * 2 + 1] - u[(n - 2) * 2 + 1];
    double el = hypot(ex, ey);
    double gap = hypot(u[0] - u[(n - 1) * 2], u[1] - u[(n - 1) * 2 + 1]);
    if (gap <= 1e-5 * (fabs(u[0]) + fabs(u[1]) + 1) && n > 2 && pen->cap == C2D_BUTT) {
      /* A curve that comes back to its start (arc 0..2π): join the ends
       * smoothly as the browser's exact curve would. */
      if (sl > 0 && el > 0) {
        Pen p2 = *pen;
        p2.join = C2D_ROUND_JOIN;
        double ca = (-sx / sl) * (ex / el) + (-sy / sl) * (ey / el);
        if (ca > 0.8) stroke_join(&p2, u[0], u[1], ex / el, ey / el, -sx / sl, -sy / sl);
      }
      return;
    }
    if (sl > 0) stroke_cap(pen, u[0], u[1], sx / sl, sy / sl);
    if (el > 0) stroke_cap(pen, u[(n - 1) * 2], u[(n - 1) * 2 + 1], ex / el, ey / el);
  }
}

/* Split a polyline by the dash pattern and stroke each dash. */
static void stroke_dashed(const Pen *pen, const State *st, const float *u, int n, int closed) {
  float pat[32];
  int np = st->ndash;
  double total = 0;
  for (int i = 0; i < np; i++) { pat[i] = st->dash[i]; total += st->dash[i]; }
  if (np % 2) { for (int i = 0; i < np; i++) pat[np + i] = pat[i]; total *= 2; np *= 2; }
  if (total <= 0) { stroke_line(pen, u, n, closed, 1); return; }
  double off = fmod(st->dash_off, total);
  if (off < 0) off += total;
  int idx = 0;
  while (off >= pat[idx]) { off -= pat[idx]; idx = (idx + 1) % np; }
  double left = pat[idx] - off;
  int on = (idx % 2) == 0;
  int nseg = closed ? n : n - 1;
  int dn = 0;
  if (on) {
    D.dsh = grow(D.dsh, &D.capdsh, 2, sizeof(float));
    D.dsh[0] = u[0]; D.dsh[1] = u[1]; dn = 1;
  }
  for (int i = 0; i < nseg; i++) {
    int j = (i + 1) % n;
    double ax = u[i * 2], ay = u[i * 2 + 1], bx = u[j * 2], by = u[j * 2 + 1];
    double l = hypot(bx - ax, by - ay), pos = 0;
    while (l - pos > left) {
      pos += left;
      double t = pos / l, x = ax + (bx - ax) * t, y = ay + (by - ay) * t;
      if (on) {
        D.dsh = grow(D.dsh, &D.capdsh, (dn + 1) * 2, sizeof(float));
        D.dsh[dn * 2] = (float)x; D.dsh[dn * 2 + 1] = (float)y; dn++;
        stroke_line(pen, D.dsh, dn, 0, 1);
        dn = 0;
      } else {
        D.dsh = grow(D.dsh, &D.capdsh, 2, sizeof(float));
        D.dsh[0] = (float)x; D.dsh[1] = (float)y; dn = 1;
      }
      on = !on;
      idx = (idx + 1) % np;
      left = pat[idx];
    }
    left -= l - pos;
    if (on) {
      D.dsh = grow(D.dsh, &D.capdsh, (dn + 1) * 2, sizeof(float));
      D.dsh[dn * 2] = (float)bx; D.dsh[dn * 2 + 1] = (float)by; dn++;
    }
  }
  if (on && dn > 1) stroke_line(pen, D.dsh, dn, 0, 1);
}

static void stroke_poly(C2D *c, const Poly *P, const C2DPaint *paint) {
  State *st = &c->st;
  if (!(st->lw > 0)) return;
  Mat Mi;
  if (!mat_inv(st->m, &Mi)) return;
  if (st->shadow_c.a > 0 && (st->shadow_blur > 0 || st->shadow_x != 0 || st->shadow_y != 0))
    shadow_draw(c, P, 0, 1);
  double det = fabs(st->m.a * st->m.d - st->m.b * st->m.c);
  double sc = sqrt(det);
  double devw = st->lw * sc;
  float amul = 1;
  Pen pen;
  pen.hw = st->lw / 2;
  if (devw < 1) { amul = (float)devw; pen.hw = 0.5 / sc; }
  pen.miter = st->miter;
  pen.cap = st->cap;
  pen.join = st->join;
  pen.dscale = mat_scale(&st->m);
  double rdev = pen.hw * pen.dscale;
  pen.seg_step = rdev > TOL ? 2 * acos(1 - TOL / rdev) : M_PI / 2;
  if (pen.seg_step > M_PI / 4) pen.seg_step = M_PI / 4;
  target(c);
  Key k;
  if (!setup_paint(c, paint, amul, &k)) return;
  begin_shape(c, &k);
  D.M = st->m;
  for (int i = 0; i < P->ns; i++) {
    const Sub *s = &P->s[i];
    if (!s->n) continue;
    /* to user space, dropping repeated points */
    D.fu = grow(D.fu, &D.capfu, s->n * 2 + 2, sizeof(float));
    int n = 0;
    for (int j = 0; j < s->n; j++) {
      double dx = P->p[(s->start + j) * 2], dy = P->p[(s->start + j) * 2 + 1], x, y;
      mat_apply(&Mi, dx, dy, &x, &y);
      if (n && fabs(x - D.fu[(n - 1) * 2]) < 1e-7 * (1 + fabs(x)) &&
          fabs(y - D.fu[(n - 1) * 2 + 1]) < 1e-7 * (1 + fabs(y)))
        continue;
      D.fu[n * 2] = (float)x;
      D.fu[n * 2 + 1] = (float)y;
      n++;
    }
    int closed = s->closed;
    if (closed && n > 1 && D.fu[0] == D.fu[(n - 1) * 2] && D.fu[1] == D.fu[(n - 1) * 2 + 1]) n--;
    if (closed && n == 1) closed = 0;
    if (st->ndash && n > 1) stroke_dashed(&pen, st, D.fu, n, closed);
    else stroke_line(&pen, D.fu, n, closed, s->segs);
  }
  end_shape();
}

/* ──────────────────────────────── shadows ────────────────────────────── */
static C2D *canvas_make(int w, int h, int internal);

static void shadow_draw(C2D *c, const Poly *P, int rule, int stroke) {
  if (!D.shadow) D.shadow = canvas_make(c->w, c->h, 1);
  C2D *T = D.shadow;
  if (T->w != c->w || T->h != c->h) c2d_resize(T, c->w, c->h);
  else {
    if (D.owner == T) { D.nv = 0; D.owner = NULL; }
    glBindFramebuffer(GL_FRAMEBUFFER, T->fbo);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    glClearColor(0, 0, 0, 0);
    glClear(GL_COLOR_BUFFER_BIT);
  }
  State keep = T->st;
  T->st = c->st;
  T->st.nclip = 0;
  T->st.op = C2D_SOURCE_OVER;
  T->st.shadow_c.a = 0;
  const C2DPaint *src = stroke ? &c->st.stroke : &c->st.fill;
  C2DColor sc = c->st.shadow_c;
  if (src->kind == C2D_PAINT_COLOR) sc.a *= src->color.a;
  C2DPaint sp = c2d_solid(sc);
  if (stroke) stroke_poly(T, P, &sp);
  else fill_poly(T, P, rule, &sp, 0);
  T->st = keep;
  c2d_blur(T, c->st.shadow_blur / 2);
  c2d_save(c);
  c2d_set_transform(c, 1, 0, 0, 1, 0, 0);
  c->st.shadow_c.a = 0;
  c->st.alpha = 1;
  c->st.smooth = 1;
  c2d_draw_image(c, T, c->st.shadow_x, c->st.shadow_y);
  c2d_restore(c);
}

void c2d_blur(C2D *c, double sigma) {
  if (!(sigma > 0.01)) return;
  flush();
  if (D.owner == c) { resolve(c); D.owner = NULL; }
  if (!D.btex || D.bw != c->w || D.bh != c->h) {
    if (D.btex) glDeleteTextures(1, &D.btex);
    if (D.bfbo) glDeleteFramebuffers(1, &D.bfbo);
    D.btex = ss_texture(c->w, c->h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
    D.bfbo = ss_fbo(D.btex);
    D.bw = c->w;
    D.bh = c->h;
  }
  int radius = (int)ceil(sigma * 3);
  if (radius > 256) radius = 256;
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glViewport(0, 0, c->w, c->h);
  glUseProgram(D.blur_prog);
  glUniform1i(D.b_tex, 0);
  glUniform1f(D.b_sigma, (float)sigma);
  glUniform1i(D.b_radius, radius);
  glActiveTexture(GL_TEXTURE0);
  glBindVertexArray(D.empty_vao);
  for (int pass = 0; pass < 2; pass++) {
    glBindFramebuffer(GL_FRAMEBUFFER, pass ? c->fbo : D.bfbo);
    glBindTexture(GL_TEXTURE_2D, pass ? D.btex : c->tex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glUniform2f(D.b_dir, pass ? 0.0f : 1.0f, pass ? 1.0f : 0.0f);
    glDrawArrays(GL_TRIANGLES, 0, 3);
  }
  c->ver++;
}

/* ─────────────────────────────── canvases ────────────────────────────── */
static void state_default(State *s) {
  memset(s, 0, sizeof *s);
  s->m = mat_id();
  s->alpha = 1;
  s->op = C2D_SOURCE_OVER;
  s->fill = c2d_solid(c2d_rgba(0, 0, 0, 1));
  s->stroke = c2d_solid(c2d_rgba(0, 0, 0, 1));
  s->lw = 1;
  s->miter = 10;
  s->cap = C2D_BUTT;
  s->join = C2D_MITER;
  s->smooth = 1;
  s->smooth_q = C2D_SMOOTH_LOW;
}

static void canvas_alloc(C2D *c) {
  c->tex = ss_texture(c->w, c->h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glGenFramebuffers(1, &c->fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, c->fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, c->tex, 0);
  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glClearColor(0, 0, 0, c->opaque ? 1.0f : 0.0f);
  glClear(GL_COLOR_BUFFER_BIT);
  c->ver++;
}

static void clips_free(C2D *c) {
  for (int i = 0; i < c->nclipinit; i++) poly_free(&c->clips[i].poly);
  free(c->clips);
  c->clips = NULL;
  c->capclips = c->nclipinit = 0;
}

static C2D *canvas_make(int w, int h, int internal) {
  device_init();
  C2D *c = calloc(1, sizeof *c);
  c->w = w < 1 ? 1 : w;
  c->h = h < 1 ? 1 : h;
  c->internal = internal;
  state_default(&c->st);
  canvas_alloc(c);
  if (!internal) D.users++;
  return c;
}

static void canvas_destroy(C2D *c) {
  if (D.owner == c) { D.nv = 0; D.owner = NULL; }
  glDeleteFramebuffers(1, &c->fbo);
  glDeleteTextures(1, &c->tex);
  poly_free(&c->path);
  clips_free(c);
  free(c->stack);
  free(c);
}

C2D *c2d_new(int w, int h) { return canvas_make(w, h, 0); }

C2D *c2d_new_main(const ArtCtx *ctx) {
  C2D *c = canvas_make(ctx->w, ctx->h, 0);
  c2d_set_opaque(c, 1);
  c2d_set_transform(c, ctx->dpr, 0, 0, ctx->dpr, 0, 0);
  return c;
}

void c2d_free(C2D *c) {
  if (!c) return;
  int internal = c->internal;
  canvas_destroy(c);
  if (!internal && --D.users <= 0) device_free();
}

void c2d_resize(C2D *c, int w, int h) {
  if (D.owner == c) { D.nv = 0; D.owner = NULL; }
  glDeleteFramebuffers(1, &c->fbo);
  glDeleteTextures(1, &c->tex);
  c->w = w < 1 ? 1 : w;
  c->h = h < 1 ? 1 : h;
  c->dirty = 0;
  c->mip_ver = 0;
  canvas_alloc(c);
  state_default(&c->st);
  c->nstack = 0;
  poly_reset(&c->path);
}

void c2d_resize_main(C2D *c, const ArtCtx *ctx) {
  c2d_resize(c, ctx->w, ctx->h);
  c2d_set_transform(c, ctx->dpr, 0, 0, ctx->dpr, 0, 0);
}

int c2d_width(const C2D *c) { return c->w; }
int c2d_height(const C2D *c) { return c->h; }

void c2d_set_opaque(C2D *c, int opaque) {
  if (c->opaque == !!opaque) return;
  c->opaque = !!opaque;
  if (opaque && D.owner != c) {
    /* a fresh opaque canvas is black, not transparent */
    glBindFramebuffer(GL_FRAMEBUFFER, c->fbo);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_FALSE, GL_FALSE, GL_FALSE, GL_TRUE);
    glClearColor(0, 0, 0, 1);
    glClear(GL_COLOR_BUFFER_BIT);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  }
}

void c2d_present(C2D *c) {
  if (D.owner == c) resolve(c);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
  glViewport(0, 0, c->w, c->h);
  copy_tex(c->tex, 1);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, 0);
  glBindVertexArray(0);
  glUseProgram(0);
}

/* ───────────────────────────────── state ─────────────────────────────── */
void c2d_save(C2D *c) {
  c->stack = grow(c->stack, &c->capstack, c->nstack + 1, sizeof(State));
  c->stack[c->nstack++] = c->st;
}

void c2d_restore(C2D *c) {
  if (!c->nstack) return;
  int had = c->st.nclip;
  c->st = c->stack[--c->nstack];
  if (c->st.nclip != had && D.owner == c) rebuild_clip(c);
}

void c2d_set_transform(C2D *c, double a, double b, double cc, double d, double e, double f) {
  Mat m = {a, b, cc, d, e, f};
  c->st.m = m;
}
void c2d_reset_transform(C2D *c) { c->st.m = mat_id(); }
void c2d_transform(C2D *c, double a, double b, double cc, double d, double e, double f) {
  Mat m = {a, b, cc, d, e, f};
  c->st.m = mat_mul(c->st.m, m);
}
void c2d_translate(C2D *c, double x, double y) { c2d_transform(c, 1, 0, 0, 1, x, y); }
void c2d_rotate(C2D *c, double a) { c2d_transform(c, cos(a), sin(a), -sin(a), cos(a), 0, 0); }
void c2d_scale(C2D *c, double x, double y) { c2d_transform(c, x, 0, 0, y, 0, 0); }
void c2d_get_transform(const C2D *c, double m[6]) {
  m[0] = c->st.m.a; m[1] = c->st.m.b; m[2] = c->st.m.c;
  m[3] = c->st.m.d; m[4] = c->st.m.e; m[5] = c->st.m.f;
}

void c2d_global_alpha(C2D *c, double a) {
  if (a >= 0 && a <= 1) c->st.alpha = (float)a;
}
void c2d_composite(C2D *c, C2DOp op) { c->st.op = op; }
void c2d_composite_str(C2D *c, const char *op) {
  static const char *const names[] = {"source-over", "lighter", "multiply", "screen", "overlay", "destination-out"};
  for (int i = 0; i < SS_COUNT(names); i++)
    if (strcmp(op, names[i]) == 0) { c->st.op = (C2DOp)i; return; }
}
void c2d_line_width(C2D *c, double w) {
  if (w > 0 && isfinite(w)) c->st.lw = (float)w;
}
void c2d_line_cap(C2D *c, C2DCap cap) { c->st.cap = cap; }
void c2d_line_join(C2D *c, C2DJoin join) { c->st.join = join; }
void c2d_miter_limit(C2D *c, double l) {
  if (l > 0) c->st.miter = (float)l;
}
void c2d_line_dash(C2D *c, const double *seg, int n) {
  if (n > 16) n = 16;
  for (int i = 0; i < n; i++)
    if (!(seg[i] >= 0) || !isfinite(seg[i])) return;
  c->st.ndash = n;
  for (int i = 0; i < n; i++) c->st.dash[i] = (float)seg[i];
}
void c2d_line_dash_offset(C2D *c, double o) { c->st.dash_off = (float)o; }
void c2d_image_smoothing(C2D *c, int on) { c->st.smooth = !!on; }
void c2d_image_smoothing_quality(C2D *c, C2DSmooth q) { c->st.smooth_q = q; }
void c2d_shadow(C2D *c, C2DColor col, double blur, double ox, double oy) {
  c->st.shadow_c = col;
  c->st.shadow_blur = (float)(blur > 0 ? blur : 0);
  c->st.shadow_x = (float)ox;
  c->st.shadow_y = (float)oy;
}
void c2d_shadow_none(C2D *c) {
  memset(&c->st.shadow_c, 0, sizeof c->st.shadow_c);
  c->st.shadow_blur = c->st.shadow_x = c->st.shadow_y = 0;
}

/* ──────────────────────────────── colours ────────────────────────────── */
C2DColor c2d_rgba(double r, double g, double b, double a) {
  C2DColor c = {(float)r, (float)g, (float)b, (float)a};
  return c;
}
C2DColor c2d_rgba8(int r, int g, int b, double a) { return c2d_rgba(r / 255.0, g / 255.0, b / 255.0, a); }

static int hexv(int ch) {
  if (ch >= '0' && ch <= '9') return ch - '0';
  ch = tolower(ch);
  if (ch >= 'a' && ch <= 'f') return ch - 'a' + 10;
  return 0;
}

static double clamp01(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static double hue2rgb(double p, double q, double t) {
  if (t < 0) t += 1;
  if (t > 1) t -= 1;
  if (t < 1.0 / 6) return p + (q - p) * 6 * t;
  if (t < 0.5) return q;
  if (t < 2.0 / 3) return p + (q - p) * (2.0 / 3 - t) * 6;
  return p;
}

C2DColor c2d_css(const char *s) {
  C2DColor out = {0, 0, 0, 1};
  if (!s) return out;
  while (isspace((unsigned char)*s)) s++;
  if (*s == '#') {
    s++;
    size_t n = strlen(s);
    while (n && isspace((unsigned char)s[n - 1])) n--;
    if (n == 3 || n == 4) {
      out.r = hexv(s[0]) * 17 / 255.0f;
      out.g = hexv(s[1]) * 17 / 255.0f;
      out.b = hexv(s[2]) * 17 / 255.0f;
      if (n == 4) out.a = hexv(s[3]) * 17 / 255.0f;
    } else if (n == 6 || n == 8) {
      out.r = (hexv(s[0]) * 16 + hexv(s[1])) / 255.0f;
      out.g = (hexv(s[2]) * 16 + hexv(s[3])) / 255.0f;
      out.b = (hexv(s[4]) * 16 + hexv(s[5])) / 255.0f;
      if (n == 8) out.a = (hexv(s[6]) * 16 + hexv(s[7])) / 255.0f;
    }
    return out;
  }
  if (strncmp(s, "transparent", 11) == 0) return c2d_rgba(0, 0, 0, 0);
  if (strncmp(s, "white", 5) == 0) return c2d_rgba(1, 1, 1, 1);
  if (strncmp(s, "black", 5) == 0) return out;
  int hsl = strncmp(s, "hsl", 3) == 0;
  const char *p = strchr(s, '(');
  if (!p) return out;
  p++;
  double v[4] = {0, 0, 0, 1};
  int pct[4] = {0, 0, 0, 0};
  int n = 0;
  while (*p && *p != ')' && n < 4) {
    while (*p && (isspace((unsigned char)*p) || *p == ',' || *p == '/')) p++;
    if (!*p || *p == ')') break;
    char *end;
    v[n] = strtod(p, &end);
    if (end == p) break;
    p = end;
    if (*p == '%') { pct[n] = 1; p++; }
    else if (strncmp(p, "deg", 3) == 0) p += 3;
    n++;
  }
  double a = v[3];
  if (n < 4) a = 1;
  else if (pct[3]) a = v[3] / 100;
  if (hsl) {
    double h = fmod(v[0], 360) / 360;
    if (h < 0) h += 1;
    double sat = clamp01(v[1] / 100), l = clamp01(v[2] / 100);
    double q = l < 0.5 ? l * (1 + sat) : l + sat - l * sat, pp = 2 * l - q;
    out.r = (float)hue2rgb(pp, q, h + 1.0 / 3);
    out.g = (float)hue2rgb(pp, q, h);
    out.b = (float)hue2rgb(pp, q, h - 1.0 / 3);
  } else {
    double rgb[3];
    for (int i = 0; i < 3; i++) rgb[i] = clamp01(pct[i] ? v[i] / 100 : v[i] / 255);
    out.r = (float)rgb[0];
    out.g = (float)rgb[1];
    out.b = (float)rgb[2];
  }
  out.a = (float)clamp01(a);
  return out;
}

C2DPaint c2d_solid(C2DColor col) {
  C2DPaint p;
  memset(&p, 0, sizeof p);
  p.kind = C2D_PAINT_COLOR;
  p.color = col;
  return p;
}
C2DPaint c2d_linear_gradient(double x0, double y0, double x1, double y1) {
  C2DPaint p;
  memset(&p, 0, sizeof p);
  p.kind = C2D_PAINT_LINEAR;
  p.x0 = x0; p.y0 = y0; p.x1 = x1; p.y1 = y1;
  return p;
}
C2DPaint c2d_radial_gradient(double x0, double y0, double r0, double x1, double y1, double r1) {
  C2DPaint p;
  memset(&p, 0, sizeof p);
  p.kind = C2D_PAINT_RADIAL;
  p.x0 = x0; p.y0 = y0; p.r0 = r0; p.x1 = x1; p.y1 = y1; p.r1 = r1;
  return p;
}
void c2d_add_stop(C2DPaint *g, double t, C2DColor col) {
  if (g->nstops >= C2D_MAX_STOPS || !(t >= 0 && t <= 1)) return;
  /* keep sorted; equal offsets stay in insertion order */
  int i = g->nstops;
  while (i > 0 && g->stop_t[i - 1] > t) {
    g->stop_t[i] = g->stop_t[i - 1];
    g->stop_c[i] = g->stop_c[i - 1];
    i--;
  }
  g->stop_t[i] = (float)t;
  g->stop_c[i] = col;
  g->nstops++;
}
void c2d_add_stop_css(C2DPaint *g, double t, const char *css) { c2d_add_stop(g, t, c2d_css(css)); }
C2DPaint c2d_pattern(C2D *image) {
  C2DPaint p;
  memset(&p, 0, sizeof p);
  p.kind = C2D_PAINT_PATTERN;
  p.image = image;
  return p;
}

void c2d_fill_color(C2D *c, C2DColor col) { c->st.fill = c2d_solid(col); }
void c2d_stroke_color(C2D *c, C2DColor col) { c->st.stroke = c2d_solid(col); }
void c2d_fill_css(C2D *c, const char *css) { c->st.fill = c2d_solid(c2d_css(css)); }
void c2d_stroke_css(C2D *c, const char *css) { c->st.stroke = c2d_solid(c2d_css(css)); }
void c2d_fill_paint(C2D *c, const C2DPaint *p) { c->st.fill = *p; }
void c2d_stroke_paint(C2D *c, const C2DPaint *p) { c->st.stroke = *p; }

/* ───────────────────────────────── paths ─────────────────────────────── */
void c2d_begin_path(C2D *c) { poly_reset(&c->path); }
void c2d_move_to(C2D *c, double x, double y) { b_move(&c->path, &c->st.m, x, y); }
void c2d_line_to(C2D *c, double x, double y) { b_line(&c->path, &c->st.m, x, y); }
void c2d_quadratic_curve_to(C2D *c, double cx, double cy, double x, double y) {
  b_quad(&c->path, &c->st.m, cx, cy, x, y);
}
void c2d_bezier_curve_to(C2D *c, double c1x, double c1y, double c2x, double c2y, double x, double y) {
  b_cubic(&c->path, &c->st.m, c1x, c1y, c2x, c2y, x, y);
}
void c2d_arc(C2D *c, double x, double y, double r, double a0, double a1, int ccw) {
  if (r < 0) return;
  b_arc(&c->path, &c->st.m, x, y, r, r, 0, a0, a1, ccw);
}
void c2d_arc_to(C2D *c, double x1, double y1, double x2, double y2, double r) {
  b_arc_to(&c->path, &c->st.m, x1, y1, x2, y2, r);
}
void c2d_ellipse(C2D *c, double x, double y, double rx, double ry, double rot, double a0, double a1, int ccw) {
  if (rx < 0 || ry < 0) return;
  b_arc(&c->path, &c->st.m, x, y, rx, ry, rot, a0, a1, ccw);
}
void c2d_rect(C2D *c, double x, double y, double w, double h) { b_rect(&c->path, &c->st.m, x, y, w, h); }
void c2d_close_path(C2D *c) { b_close(&c->path); }

void c2d_fill(C2D *c) { fill_poly(c, &c->path, C2D_NONZERO, &c->st.fill, 0); }
void c2d_fill_rule(C2D *c, C2DRule rule) { fill_poly(c, &c->path, rule, &c->st.fill, 0); }
void c2d_stroke(C2D *c) { stroke_poly(c, &c->path, &c->st.stroke); }
void c2d_clip(C2D *c) { add_clip(c, &c->path, C2D_NONZERO); }
void c2d_clip_rule(C2D *c, C2DRule rule) { add_clip(c, &c->path, rule); }

void c2d_fill_rect(C2D *c, double x, double y, double w, double h) {
  poly_reset(&D.tmp);
  b_rect(&D.tmp, &c->st.m, x, y, w, h);
  fill_poly(c, &D.tmp, C2D_NONZERO, &c->st.fill, 0);
}
void c2d_stroke_rect(C2D *c, double x, double y, double w, double h) {
  poly_reset(&D.tmp);
  b_rect(&D.tmp, &c->st.m, x, y, w, h);
  stroke_poly(c, &D.tmp, &c->st.stroke);
}
void c2d_clear_rect(C2D *c, double x, double y, double w, double h) {
  poly_reset(&D.tmp);
  b_rect(&D.tmp, &c->st.m, x, y, w, h);
  fill_poly(c, &D.tmp, C2D_NONZERO, NULL, OP_CLEAR);
}

/* Path2D */
C2DPath *c2d_path_new(void) { return calloc(1, sizeof(C2DPath)); }
void c2d_path_free(C2DPath *p) {
  if (!p) return;
  free(p->v);
  free(p);
}
void c2d_path_reset(C2DPath *p) { p->n = 0; }
static void verb(C2DPath *p, int op, double a0, double a1, double a2, double a3, double a4, double a5,
                 double a6, double a7) {
  p->v = grow(p->v, &p->cap, p->n + 1, sizeof(Verb));
  Verb *v = &p->v[p->n++];
  v->op = op;
  v->a[0] = a0; v->a[1] = a1; v->a[2] = a2; v->a[3] = a3;
  v->a[4] = a4; v->a[5] = a5; v->a[6] = a6; v->a[7] = a7;
}
void c2d_path_move_to(C2DPath *p, double x, double y) { verb(p, V_MOVE, x, y, 0, 0, 0, 0, 0, 0); }
void c2d_path_line_to(C2DPath *p, double x, double y) { verb(p, V_LINE, x, y, 0, 0, 0, 0, 0, 0); }
void c2d_path_quadratic_curve_to(C2DPath *p, double cx, double cy, double x, double y) {
  verb(p, V_QUAD, cx, cy, x, y, 0, 0, 0, 0);
}
void c2d_path_bezier_curve_to(C2DPath *p, double c1x, double c1y, double c2x, double c2y, double x, double y) {
  verb(p, V_CUBIC, c1x, c1y, c2x, c2y, x, y, 0, 0);
}
void c2d_path_arc(C2DPath *p, double x, double y, double r, double a0, double a1, int ccw) {
  if (r < 0) return;
  verb(p, V_ARC, x, y, r, r, 0, a0, a1, ccw ? 1 : 0);
}
void c2d_path_arc_to(C2DPath *p, double x1, double y1, double x2, double y2, double r) {
  verb(p, V_ARCTO, x1, y1, x2, y2, r, 0, 0, 0);
}
void c2d_path_ellipse(C2DPath *p, double x, double y, double rx, double ry, double rot, double a0, double a1,
                      int ccw) {
  if (rx < 0 || ry < 0) return;
  verb(p, V_ARC, x, y, rx, ry, rot, a0, a1, ccw ? 1 : 0);
}
void c2d_path_rect(C2DPath *p, double x, double y, double w, double h) { verb(p, V_RECT, x, y, w, h, 0, 0, 0, 0); }
void c2d_path_close(C2DPath *p) { verb(p, V_CLOSE, 0, 0, 0, 0, 0, 0, 0, 0); }

void c2d_fill_path(C2D *c, const C2DPath *p, C2DRule rule) {
  path_replay(p, &c->st.m, &D.tmp2);
  fill_poly(c, &D.tmp2, rule, &c->st.fill, 0);
}
void c2d_stroke_path(C2D *c, const C2DPath *p) {
  path_replay(p, &c->st.m, &D.tmp2);
  stroke_poly(c, &D.tmp2, &c->st.stroke);
}
void c2d_clip_path(C2D *c, const C2DPath *p, C2DRule rule) {
  path_replay(p, &c->st.m, &D.tmp2);
  add_clip(c, &D.tmp2, rule);
}

/* ──────────────────────────────── images ─────────────────────────────── */
void c2d_draw_image_sub(C2D *c, C2D *src, double sx, double sy, double sw, double sh, double dx, double dy,
                        double dw, double dh) {
  if (!src || sw == 0 || sh == 0 || dw == 0 || dh == 0) return;
  State *st = &c->st;
  if (st->alpha <= 0) return;
  /* device size of one source pixel → filtering */
  double sxs = hypot(st->m.a, st->m.b) * fabs(dw / sw), sys = hypot(st->m.c, st->m.d) * fabs(dh / sh);
  double ratio = sxs < sys ? sxs : sys;
  int mode = M_IMAGE, filter = st->smooth ? 1 : 0;
  if (st->smooth && ratio < 0.75) filter = 2;
  if (st->smooth && st->smooth_q == C2D_SMOOTH_HIGH && ratio > 1.05) mode = M_BICUBIC;
  target(c);
  prepare_source(src, filter == 2);
  Key k;
  memset(&k, 0, sizeof k);
  k.mode = mode;
  k.op = st->op;
  k.stencil = st->nclip ? S_CLIP : S_NONE;
  k.blend_read = st->op == C2D_OVERLAY ? 1 : (st->op == C2D_MULTIPLY && !c->opaque) ? 2 : 0;
  k.tex = src->tex;
  k.filter = filter;
  D.col[0] = D.col[1] = D.col[2] = D.col[3] = st->alpha;
  begin_shape(c, &k);
  double u0 = sx / src->w, u1 = (sx + sw) / src->w;
  double v0 = 1 - sy / src->h, v1 = 1 - (sy + sh) / src->h;
  double x[4], y[4];
  mat_apply(&st->m, dx, dy, &x[0], &y[0]);
  mat_apply(&st->m, dx + dw, dy, &x[1], &y[1]);
  mat_apply(&st->m, dx + dw, dy + dh, &x[2], &y[2]);
  mat_apply(&st->m, dx, dy + dh, &x[3], &y[3]);
  vtx((float)x[0], (float)y[0], (float)u0, (float)v0);
  vtx((float)x[1], (float)y[1], (float)u1, (float)v0);
  vtx((float)x[2], (float)y[2], (float)u1, (float)v1);
  vtx((float)x[0], (float)y[0], (float)u0, (float)v0);
  vtx((float)x[2], (float)y[2], (float)u1, (float)v1);
  vtx((float)x[3], (float)y[3], (float)u0, (float)v1);
  end_shape();
}

void c2d_draw_image_scaled(C2D *c, C2D *src, double dx, double dy, double dw, double dh) {
  if (!src) return;
  c2d_draw_image_sub(c, src, 0, 0, src->w, src->h, dx, dy, dw, dh);
}

void c2d_draw_image(C2D *c, C2D *src, double dx, double dy) {
  if (!src) return;
  c2d_draw_image_sub(c, src, 0, 0, src->w, src->h, dx, dy, src->w, src->h);
}

void c2d_put_image_data(C2D *c, const uint8_t *rgba, int w, int h, int dx, int dy) {
  if (w <= 0 || h <= 0) return;
  flush();
  if (!D.stage_tex || D.stage_w < w || D.stage_h < h) {
    if (D.stage_tex) glDeleteTextures(1, &D.stage_tex);
    D.stage_w = w > D.stage_w ? w : D.stage_w;
    D.stage_h = h > D.stage_h ? h : D.stage_h;
    D.stage_tex = ss_texture(D.stage_w, D.stage_h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_NEAREST,
                             GL_CLAMP_TO_EDGE, NULL);
  }
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, D.stage_tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
  if (D.owner == c) {
    bind_scratch(c);
    c->dirty = 1;
  } else {
    glBindFramebuffer(GL_FRAMEBUFFER, c->fbo);
    glViewport(0, 0, c->w, c->h);
    glDisable(GL_SCISSOR_TEST);
    glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
    c->ver++;
  }
  glUseProgram(D.prog);
  glUniform2f(D.u_size, (float)c->w, (float)c->h);
  glUniform1i(D.u_mode, M_PUT);
  glUniform1i(D.u_blend, 0);
  glUniform1i(D.u_tex, 0);
  glUniform1i(D.u_lut, 1);
  glUniform1i(D.u_dst, 2);
  bind_aux(0);
  glBindTexture(GL_TEXTURE_2D, D.stage_tex);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_CULL_FACE);
  float u1 = (float)w / D.stage_w, v1 = (float)h / D.stage_h;
  float x0 = (float)dx, y0 = (float)dy, x1 = (float)(dx + w), y1 = (float)(dy + h);
  D.nv = 0;
  D.z = 0;
  D.col[0] = D.col[1] = D.col[2] = D.col[3] = 1;
  vtx(x0, y0, 0, 0); vtx(x1, y0, u1, 0); vtx(x1, y1, u1, v1);
  vtx(x0, y0, 0, 0); vtx(x1, y1, u1, v1); vtx(x0, y1, 0, v1);
  upload_draw();
}
