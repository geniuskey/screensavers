/*
 * ss3d.h — the small part of three.js the gallery's 3D works rely on,
 * rebuilt on raw OpenGL 3.3 core. Header-only (static inline); include it
 * after ss.h from an artwork that was a ThreeArtwork in the gallery.
 *
 *   maths        S3Mat (column-major float[16], like three's Matrix4.elements),
 *                perspective / lookAt / multiply / rotations / inverse,
 *                S3Camera = PerspectiveCamera + lookAt (+ rotateZ roll),
 *                orbit helpers for the gallery's az/el/dist cameras.
 *   programs     s3_program(): ShaderMaterial GLSL with three's prelude
 *                (projectionMatrix, modelViewMatrix, viewMatrix, modelMatrix,
 *                normalMatrix, cameraPosition, `position`/`normal`/`uv`) so
 *                material shaders paste verbatim; s3_set_matrices() feeds them.
 *   textures     s3_srgb_lut(): a palette ramp as SRGB8_ALPHA8, i.e. a
 *                DataTexture with colorSpace = SRGBColorSpace (decoded to
 *                linear on sampling, filtered in linear).
 *   targets      S3Target: an RGBA16F colour texture (+ depth, + optional
 *                4× MSAA resolved by blit) — WebGLRenderTarget(HalfFloatType).
 *   post         S3Bloom: UnrealBloomPass (r187) pass-for-pass: luminosity
 *                high-pass at half res, 5 mips of separable gaussians
 *                (kernels 6,10,14,18,22, paired bilinear taps), composite
 *                with factors 1,.8,.6,.4,.2 lerped by radius, ×3 strength,
 *                then added onto the input.
 *                S3Output: OutputPass — tone mapping (ACES filmic, AgX,
 *                Neutral, Reinhard, Linear) × exposure, then sRGB OETF.
 *                s3_pass(): a ShaderPass (fullscreen triangle, vUv 0..1).
 *   geometry     s3_sphere(): SphereGeometry (same vertices and indices).
 *
 * Colour management follows three's defaults: every colour the scene sees is
 * linear sRGB (use s3_hex_linear() for `new Color('#hex')`), the scene renders
 * into a half-float target, and only the OutputPass encodes to sRGB.
 */
#ifndef SS3D_H
#define SS3D_H

#include "ss.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifndef GL_PROGRAM_POINT_SIZE
#define GL_PROGRAM_POINT_SIZE 0x8642
#endif

/* ─────────────────────────────── maths ──────────────────────────────── */

typedef struct { float m[16]; } S3Mat;   /* column-major: m[col*4 + row] */

static inline void s3_v3_set(float *o, double x, double y, double z) {
  o[0] = (float)x; o[1] = (float)y; o[2] = (float)z;
}
static inline float s3_v3_dot(const float *a, const float *b) {
  return a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
}
static inline void s3_v3_cross(float *o, const float *a, const float *b) {
  float x = a[1] * b[2] - a[2] * b[1], y = a[2] * b[0] - a[0] * b[2], z = a[0] * b[1] - a[1] * b[0];
  o[0] = x; o[1] = y; o[2] = z;
}
static inline float s3_v3_len(const float *a) { return sqrtf(s3_v3_dot(a, a)); }
static inline void s3_v3_norm(float *a) {
  float l = s3_v3_len(a);
  if (l > 0) { a[0] /= l; a[1] /= l; a[2] /= l; }
}

static inline S3Mat s3_identity(void) {
  S3Mat r;
  memset(&r, 0, sizeof r);
  r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1;
  return r;
}

/* a * b (apply b first). */
static inline S3Mat s3_mul(S3Mat a, S3Mat b) {
  S3Mat r;
  for (int c = 0; c < 4; c++)
    for (int row = 0; row < 4; row++) {
      float s = 0;
      for (int k = 0; k < 4; k++) s += a.m[k * 4 + row] * b.m[c * 4 + k];
      r.m[c * 4 + row] = s;
    }
  return r;
}

static inline S3Mat s3_translate(double x, double y, double z) {
  S3Mat r = s3_identity();
  r.m[12] = (float)x; r.m[13] = (float)y; r.m[14] = (float)z;
  return r;
}
static inline S3Mat s3_scale(double x, double y, double z) {
  S3Mat r = s3_identity();
  r.m[0] = (float)x; r.m[5] = (float)y; r.m[10] = (float)z;
  return r;
}
static inline S3Mat s3_rot_x(double a) {
  S3Mat r = s3_identity();
  float c = (float)cos(a), s = (float)sin(a);
  r.m[5] = c; r.m[6] = s; r.m[9] = -s; r.m[10] = c;
  return r;
}
static inline S3Mat s3_rot_y(double a) {
  S3Mat r = s3_identity();
  float c = (float)cos(a), s = (float)sin(a);
  r.m[0] = c; r.m[2] = -s; r.m[8] = s; r.m[10] = c;
  return r;
}
static inline S3Mat s3_rot_z(double a) {
  S3Mat r = s3_identity();
  float c = (float)cos(a), s = (float)sin(a);
  r.m[0] = c; r.m[1] = s; r.m[4] = -s; r.m[5] = c;
  return r;
}
/* Rotation about a unit axis (Matrix4.makeRotationAxis). */
static inline S3Mat s3_rot_axis(const float *ax, double angle) {
  S3Mat r = s3_identity();
  float c = (float)cos(angle), s = (float)sin(angle), t = 1 - c;
  float x = ax[0], y = ax[1], z = ax[2];
  r.m[0] = t * x * x + c;     r.m[4] = t * x * y - s * z; r.m[8] = t * x * z + s * y;
  r.m[1] = t * x * y + s * z; r.m[5] = t * y * y + c;     r.m[9] = t * y * z - s * x;
  r.m[2] = t * x * z - s * y; r.m[6] = t * y * z + s * x; r.m[10] = t * z * z + c;
  return r;
}

/* PerspectiveCamera.updateProjectionMatrix (zoom 1, no film offset). fov: vertical degrees. */
static inline S3Mat s3_perspective(double fov_deg, double aspect, double near, double far) {
  double top = near * tan(fov_deg * M_PI / 360.0), height = 2 * top;
  double width = aspect * height, left = -0.5 * width;
  double right = left + width, bottom = top - height;
  S3Mat r;
  memset(&r, 0, sizeof r);
  r.m[0] = (float)(2 * near / (right - left));
  r.m[5] = (float)(2 * near / (top - bottom));
  r.m[8] = (float)((right + left) / (right - left));
  r.m[9] = (float)((top + bottom) / (top - bottom));
  r.m[10] = (float)(-(far + near) / (far - near));
  r.m[11] = -1;
  r.m[14] = (float)(-2 * far * near / (far - near));
  return r;
}

/* Camera world matrix for Object3D.lookAt (camera looks down its −Z). */
static inline S3Mat s3_look_world(const float *eye, const float *target, const float *up) {
  float z[3] = {eye[0] - target[0], eye[1] - target[1], eye[2] - target[2]};
  if (s3_v3_dot(z, z) == 0) z[2] = 1;
  s3_v3_norm(z);
  float x[3];
  s3_v3_cross(x, up, z);
  if (s3_v3_dot(x, x) == 0) {
    if (fabsf(up[2]) == 1) z[0] += 0.0001f; else z[2] += 0.0001f;
    s3_v3_norm(z);
    s3_v3_cross(x, up, z);
  }
  s3_v3_norm(x);
  float y[3];
  s3_v3_cross(y, z, x);
  S3Mat r = s3_identity();
  r.m[0] = x[0]; r.m[1] = x[1]; r.m[2] = x[2];
  r.m[4] = y[0]; r.m[5] = y[1]; r.m[6] = y[2];
  r.m[8] = z[0]; r.m[9] = z[1]; r.m[10] = z[2];
  r.m[12] = eye[0]; r.m[13] = eye[1]; r.m[14] = eye[2];
  return r;
}

/* Inverse of a rigid transform (rotation + translation). */
static inline S3Mat s3_rigid_inverse(S3Mat w) {
  S3Mat r = s3_identity();
  for (int i = 0; i < 3; i++)
    for (int j = 0; j < 3; j++) r.m[j * 4 + i] = w.m[i * 4 + j];
  for (int i = 0; i < 3; i++)
    r.m[12 + i] = -(r.m[i] * w.m[12] + r.m[4 + i] * w.m[13] + r.m[8 + i] * w.m[14]);
  return r;
}

/* General 4×4 inverse. */
static inline S3Mat s3_inverse(S3Mat a) {
  const float *m = a.m;
  float inv[16];
  inv[0] = m[5] * m[10] * m[15] - m[5] * m[11] * m[14] - m[9] * m[6] * m[15] + m[9] * m[7] * m[14] + m[13] * m[6] * m[11] - m[13] * m[7] * m[10];
  inv[4] = -m[4] * m[10] * m[15] + m[4] * m[11] * m[14] + m[8] * m[6] * m[15] - m[8] * m[7] * m[14] - m[12] * m[6] * m[11] + m[12] * m[7] * m[10];
  inv[8] = m[4] * m[9] * m[15] - m[4] * m[11] * m[13] - m[8] * m[5] * m[15] + m[8] * m[7] * m[13] + m[12] * m[5] * m[11] - m[12] * m[7] * m[9];
  inv[12] = -m[4] * m[9] * m[14] + m[4] * m[10] * m[13] + m[8] * m[5] * m[14] - m[8] * m[6] * m[13] - m[12] * m[5] * m[10] + m[12] * m[6] * m[9];
  inv[1] = -m[1] * m[10] * m[15] + m[1] * m[11] * m[14] + m[9] * m[2] * m[15] - m[9] * m[3] * m[14] - m[13] * m[2] * m[11] + m[13] * m[3] * m[10];
  inv[5] = m[0] * m[10] * m[15] - m[0] * m[11] * m[14] - m[8] * m[2] * m[15] + m[8] * m[3] * m[14] + m[12] * m[2] * m[11] - m[12] * m[3] * m[10];
  inv[9] = -m[0] * m[9] * m[15] + m[0] * m[11] * m[13] + m[8] * m[1] * m[15] - m[8] * m[3] * m[13] - m[12] * m[1] * m[11] + m[12] * m[3] * m[9];
  inv[13] = m[0] * m[9] * m[14] - m[0] * m[10] * m[13] - m[8] * m[1] * m[14] + m[8] * m[2] * m[13] + m[12] * m[1] * m[10] - m[12] * m[2] * m[9];
  inv[2] = m[1] * m[6] * m[15] - m[1] * m[7] * m[14] - m[5] * m[2] * m[15] + m[5] * m[3] * m[14] + m[13] * m[2] * m[7] - m[13] * m[3] * m[6];
  inv[6] = -m[0] * m[6] * m[15] + m[0] * m[7] * m[14] + m[4] * m[2] * m[15] - m[4] * m[3] * m[14] - m[12] * m[2] * m[7] + m[12] * m[3] * m[6];
  inv[10] = m[0] * m[5] * m[15] - m[0] * m[7] * m[13] - m[4] * m[1] * m[15] + m[4] * m[3] * m[13] + m[12] * m[1] * m[7] - m[12] * m[3] * m[5];
  inv[14] = -m[0] * m[5] * m[14] + m[0] * m[6] * m[13] + m[4] * m[1] * m[14] - m[4] * m[2] * m[13] - m[12] * m[1] * m[6] + m[12] * m[2] * m[5];
  inv[3] = -m[1] * m[6] * m[11] + m[1] * m[7] * m[10] + m[5] * m[2] * m[11] - m[5] * m[3] * m[10] - m[9] * m[2] * m[7] + m[9] * m[3] * m[6];
  inv[7] = m[0] * m[6] * m[11] - m[0] * m[7] * m[10] - m[4] * m[2] * m[11] + m[4] * m[3] * m[10] + m[8] * m[2] * m[7] - m[8] * m[3] * m[6];
  inv[11] = -m[0] * m[5] * m[11] + m[0] * m[7] * m[9] + m[4] * m[1] * m[11] - m[4] * m[3] * m[9] - m[8] * m[1] * m[7] + m[8] * m[3] * m[5];
  inv[15] = m[0] * m[5] * m[10] - m[0] * m[6] * m[9] - m[4] * m[1] * m[10] + m[4] * m[2] * m[9] + m[8] * m[1] * m[6] - m[8] * m[2] * m[5];
  float det = m[0] * inv[0] + m[1] * inv[4] + m[2] * inv[8] + m[3] * inv[12];
  S3Mat r;
  float id = det != 0 ? 1.0f / det : 0.0f;
  for (int i = 0; i < 16; i++) r.m[i] = inv[i] * id;
  return r;
}

/* Normal matrix = transpose(inverse(upper 3×3 of modelView)), column-major 3×3. */
static inline void s3_normal_matrix(S3Mat mv, float out[9]) {
  S3Mat inv = s3_inverse(mv);
  for (int c = 0; c < 3; c++)
    for (int r = 0; r < 3; r++) out[c * 3 + r] = inv.m[r * 4 + c];
}

/* ────────────────────────────── camera ──────────────────────────────── */

typedef struct {
  double fov, aspect, near, far;   /* PerspectiveCamera(fov, aspect, near, far) */
  float pos[3];
  S3Mat world, view, proj;
} S3Camera;

static inline void s3_camera_init(S3Camera *c, double fov, double aspect, double near, double far) {
  memset(c, 0, sizeof *c);
  c->fov = fov; c->aspect = aspect; c->near = near; c->far = far;
  c->world = c->view = s3_identity();
  c->proj = s3_perspective(fov, aspect, near, far);
}
static inline void s3_camera_aspect(S3Camera *c, double aspect) {
  c->aspect = aspect;
  c->proj = s3_perspective(c->fov, c->aspect, c->near, c->far);
}
/* camera.position.set(eye); camera.up.set(up); camera.lookAt(target). */
static inline void s3_camera_look(S3Camera *c, const float *eye, const float *target, const float *up) {
  memcpy(c->pos, eye, sizeof c->pos);
  c->world = s3_look_world(eye, target, up);
  c->view = s3_rigid_inverse(c->world);
}
/* camera.rotateZ(angle): roll about the camera's own viewing axis. */
static inline void s3_camera_roll(S3Camera *c, double angle) {
  c->world = s3_mul(c->world, s3_rot_z(angle));
  c->view = s3_rigid_inverse(c->world);
}

/* The gallery's orbit cameras: azimuth/elevation/distance about the origin. */
static inline void s3_orbit_zup(double az, double el, double d, float *eye) {   /* up = +Z (001, 018) */
  s3_v3_set(eye, d * cos(el) * cos(az), d * cos(el) * sin(az), d * sin(el));
}
static inline void s3_orbit_yup(double az, double el, double d, float *eye) {   /* up = +Y (042) */
  s3_v3_set(eye, d * cos(el) * sin(az), d * sin(el), d * cos(el) * cos(az));
}
/* Auto-rotation as the gallery does it: update() adds orbit·dt to az; render()
 * extrapolates by orbit·alpha·dt between steps. orbit in degrees/second. */
static inline double s3_orbit_step(double az, double orbit_deg, double dt) {
  return az + orbit_deg * M_PI / 180.0 * dt;
}
static inline double s3_wrap_angle(double a) {   /* fold into (−π, π] */
  double t = fmod(fmod(a, SS_TAU) + SS_TAU, SS_TAU);
  return t > M_PI ? t - SS_TAU : t;
}

/* ─────────────────────────────── colour ─────────────────────────────── */

/* new Color('#rrggbb') with ColorManagement: linear sRGB. */
static inline void s3_hex_linear(const char *hex, float out[3]) {
  ss_hex(hex, out);
  for (int i = 0; i < 3; i++) out[i] = (float)ss_srgb_to_linear(out[i]);
}
/* new Color(srgbToLinear(sampleRamp(stops, t))) */
static inline void s3_ramp_linear(const Palette *p, double t, float out[3]) {
  ss_sample_ramp(p->stops, p->nstops, t, out);
  for (int i = 0; i < 3; i++) out[i] = (float)ss_srgb_to_linear(out[i]);
}

/* rampTexture(stops) as a DataTexture with colorSpace = SRGBColorSpace, linear filtering. */
static inline GLuint s3_srgb_lut(const char *const *stops, int n) {
  uint8_t data[256 * 4];
  ss_ramp_texture(stops, n, 256, data);
  return ss_texture(256, 1, GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, data);
}
static inline void s3_update_srgb_lut(GLuint tex, const char *const *stops, int n) {
  uint8_t data[256 * 4];
  ss_ramp_texture(stops, n, 256, data);
  glBindTexture(GL_TEXTURE_2D, tex);
  glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
  glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 256, 1, GL_RGBA, GL_UNSIGNED_BYTE, data);
}

/* ────────────────────────────── programs ────────────────────────────── */

/* What three.js puts in front of a ShaderMaterial (WebGL2). */
static const char *S3_VS_PRELUDE =
    "#version 300 es\n"
    "#define attribute in\n"
    "#define varying out\n"
    "#define texture2D texture\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform mat4 modelMatrix;\n"
    "uniform mat4 modelViewMatrix;\n"
    "uniform mat4 projectionMatrix;\n"
    "uniform mat4 viewMatrix;\n"
    "uniform mat3 normalMatrix;\n"
    "uniform vec3 cameraPosition;\n"
    "uniform bool isOrthographic;\n"
    "in vec3 position;\n"
    "in vec3 normal;\n"
    "in vec2 uv;\n";
static const char *S3_FS_PRELUDE =
    "#version 300 es\n"
    "#define varying in\n"
    "#define texture2D texture\n"
    "precision highp float;\n"
    "precision highp int;\n"
    "precision highp sampler2D;\n"
    "uniform mat4 viewMatrix;\n"
    "uniform vec3 cameraPosition;\n"
    "uniform bool isOrthographic;\n";
/* For GLSL1-style ShaderMaterials (gl_FragColor, no `out` of their own). */
static const char *S3_FS_GLSL1 =
    "layout(location = 0) out highp vec4 pc_fragColor;\n"
    "#define gl_FragColor pc_fragColor\n";

static inline char *s3__cat(const char *a, const char *b, const char *c) {
  size_t la = strlen(a), lb = b ? strlen(b) : 0, lc = strlen(c);
  char *s = (char *)malloc(la + lb + lc + 2);
  memcpy(s, a, la);
  if (lb) memcpy(s + la, b, lb);
  memcpy(s + la + lb, c, lc);
  s[la + lb + lc] = 0;
  return s;
}
static inline const char *s3__skip_version(const char *src) {
  const char *v = strstr(src, "#version");
  if (!v) return src;
  const char *nl = strchr(v, '\n');
  return nl ? nl + 1 : "";
}

/* Link a ShaderMaterial. vs/fs: the material's shaders verbatim (no #version).
 * glsl3: 1 for glslVersion: GLSL3 (the fragment declares its own `out`),
 * 0 for classic gl_FragColor shaders. `position`=0, `normal`=1, `uv`=2. */
static inline GLuint s3_program(const char *vs, const char *fs, int glsl3) {
  char *v = s3__cat(S3_VS_PRELUDE, NULL, s3__skip_version(vs));
  char *f = s3__cat(S3_FS_PRELUDE, glsl3 ? NULL : S3_FS_GLSL1, s3__skip_version(fs));
  GLuint p = glCreateProgram();
  GLuint a = ss_shader(GL_VERTEX_SHADER, v), b = ss_shader(GL_FRAGMENT_SHADER, f);
  free(v);
  free(f);
  glAttachShader(p, a);
  glAttachShader(p, b);
  glBindAttribLocation(p, 0, "position");
  glBindAttribLocation(p, 1, "normal");
  glBindAttribLocation(p, 2, "uv");
  glLinkProgram(p);
  glDeleteShader(a);
  glDeleteShader(b);
  GLint ok = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &ok);
  if (!ok) {
    char log[4096];
    glGetProgramInfoLog(p, sizeof log, NULL, log);
    ss_log("program link error:\n%s", log);
  }
  return p;
}

/* A ShaderPass fragment (GLSL1 style, `varying vec2 vUv`, gl_FragColor). */
static inline GLuint s3_pass_program(const char *fs) {
  char *f = s3__cat(S3_FS_PRELUDE, S3_FS_GLSL1, s3__skip_version(fs));
  GLuint p = ss_program(SS_FULLSCREEN_VERTEX, f);
  free(f);
  return p;
}

/* Upload the object's matrices the way three does for every draw. */
static inline void s3_set_matrices(GLuint prog, const S3Camera *cam, S3Mat model) {
  S3Mat mv = s3_mul(cam->view, model);
  float nm[9];
  s3_normal_matrix(mv, nm);
  glUniformMatrix4fv(glGetUniformLocation(prog, "projectionMatrix"), 1, GL_FALSE, cam->proj.m);
  glUniformMatrix4fv(glGetUniformLocation(prog, "modelViewMatrix"), 1, GL_FALSE, mv.m);
  glUniformMatrix4fv(glGetUniformLocation(prog, "viewMatrix"), 1, GL_FALSE, cam->view.m);
  glUniformMatrix4fv(glGetUniformLocation(prog, "modelMatrix"), 1, GL_FALSE, model.m);
  glUniformMatrix3fv(glGetUniformLocation(prog, "normalMatrix"), 1, GL_FALSE, nm);
  glUniform3fv(glGetUniformLocation(prog, "cameraPosition"), 1, cam->pos);
}

/* ────────────────────────────── targets ─────────────────────────────── */

typedef struct {
  int w, h, depth, samples;
  GLuint tex, fbo, depth_rb;       /* resolved, sampleable */
  GLuint ms_fbo, ms_color, ms_depth;
} S3Target;

static inline void s3_target_free(S3Target *t) {
  if (t->tex) glDeleteTextures(1, &t->tex);
  if (t->fbo) glDeleteFramebuffers(1, &t->fbo);
  if (t->depth_rb) glDeleteRenderbuffers(1, &t->depth_rb);
  if (t->ms_fbo) glDeleteFramebuffers(1, &t->ms_fbo);
  if (t->ms_color) glDeleteRenderbuffers(1, &t->ms_color);
  if (t->ms_depth) glDeleteRenderbuffers(1, &t->ms_depth);
  t->tex = t->fbo = t->depth_rb = t->ms_fbo = t->ms_color = t->ms_depth = 0;
}

/* WebGLRenderTarget(w, h, { type: HalfFloatType, depthBuffer, samples }). */
static inline void s3_target_init(S3Target *t, int w, int h, int depth, int samples) {
  s3_target_free(t);
  t->w = w < 1 ? 1 : w;
  t->h = h < 1 ? 1 : h;
  t->depth = depth;
  t->samples = samples;
  t->tex = ss_texture(t->w, t->h, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  t->fbo = ss_fbo(t->tex);
  if (depth && !samples) {
    glGenRenderbuffers(1, &t->depth_rb);
    glBindRenderbuffer(GL_RENDERBUFFER, t->depth_rb);
    glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH_COMPONENT24, t->w, t->h);
    glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->depth_rb);
  }
  if (samples) {
    glGenFramebuffers(1, &t->ms_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, t->ms_fbo);
    glGenRenderbuffers(1, &t->ms_color);
    glBindRenderbuffer(GL_RENDERBUFFER, t->ms_color);
    glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_RGBA16F, t->w, t->h);
    glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, t->ms_color);
    if (depth) {
      glGenRenderbuffers(1, &t->ms_depth);
      glBindRenderbuffer(GL_RENDERBUFFER, t->ms_depth);
      glRenderbufferStorageMultisample(GL_RENDERBUFFER, samples, GL_DEPTH_COMPONENT24, t->w, t->h);
      glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, t->ms_depth);
    }
  }
  glBindRenderbuffer(GL_RENDERBUFFER, 0);
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}

/* Bind for scene drawing (the multisampled buffer if any) and clear. */
static inline void s3_target_begin(const S3Target *t, const float *clear_rgb) {
  glBindFramebuffer(GL_FRAMEBUFFER, t->ms_fbo ? t->ms_fbo : t->fbo);
  glViewport(0, 0, t->w, t->h);
  glClearColor(clear_rgb ? clear_rgb[0] : 0, clear_rgb ? clear_rgb[1] : 0, clear_rgb ? clear_rgb[2] : 0, 1);
  glDepthMask(GL_TRUE);
  glClear(GL_COLOR_BUFFER_BIT | (t->depth ? GL_DEPTH_BUFFER_BIT : 0));
}
/* Resolve MSAA into the sampleable texture (no-op without samples). */
static inline void s3_target_end(const S3Target *t) {
  if (!t->ms_fbo) return;
  glBindFramebuffer(GL_READ_FRAMEBUFFER, t->ms_fbo);
  glBindFramebuffer(GL_DRAW_FRAMEBUFFER, t->fbo);
  glBlitFramebuffer(0, 0, t->w, t->h, 0, 0, t->w, t->h, GL_COLOR_BUFFER_BIT, GL_NEAREST);
  glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
}

/* ─────────────────────────────── passes ─────────────────────────────── */

/* Run a fullscreen pass with `prog` (already bound, uniforms set) reading
 * `src` on unit 0 into `dst_fbo`. Blending and depth are disabled. */
static inline void s3_pass_bind(GLuint prog, GLint src_loc, GLuint src, GLuint dst_fbo, int w, int h) {
  glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
  glViewport(0, 0, w, h);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_CULL_FACE);
  glDepthMask(GL_FALSE);
  glUseProgram(prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, src);
  if (src_loc >= 0) glUniform1i(src_loc, 0);
}
static inline void s3_pass(GLuint prog, GLint src_loc, GLuint src, GLuint dst_fbo, int w, int h) {
  s3_pass_bind(prog, src_loc, src, dst_fbo, w, h);
  ss_fullscreen();
}

/* ─────────────────────────── UnrealBloomPass ────────────────────────── */

#define S3_BLOOM_MIPS 5

typedef struct {
  int w, h;                       /* resolution passed to the pass */
  int mw[S3_BLOOM_MIPS], mh[S3_BLOOM_MIPS];
  GLuint bright_tex, bright_fbo;
  GLuint htex[S3_BLOOM_MIPS], hfbo[S3_BLOOM_MIPS], vtex[S3_BLOOM_MIPS], vfbo[S3_BLOOM_MIPS];
  GLuint high, blur[S3_BLOOM_MIPS], composite, copy;
  int pairs[S3_BLOOM_MIPS];
  float center[S3_BLOOM_MIPS], offsets[S3_BLOOM_MIPS][12], weights[S3_BLOOM_MIPS][12];
} S3Bloom;

static const char *S3_BLOOM_HIGH_FS =
    "float luminance(const in vec3 rgb) {\n"
    "  const vec3 weights = vec3(0.2126729, 0.7151522, 0.0721750);\n"
    "  return dot(weights, rgb);\n"
    "}\n"
    "uniform sampler2D tDiffuse;\n"
    "uniform vec3 defaultColor;\n"
    "uniform float defaultOpacity;\n"
    "uniform float luminosityThreshold;\n"
    "uniform float smoothWidth;\n"
    "varying vec2 vUv;\n"
    "void main() {\n"
    "  vec4 texel = texture2D( tDiffuse, vUv );\n"
    "  float v = luminance( texel.xyz );\n"
    "  vec4 outputColor = vec4( defaultColor.rgb, defaultOpacity );\n"
    "  float alpha = smoothstep( luminosityThreshold, luminosityThreshold + smoothWidth, v );\n"
    "  gl_FragColor = mix( outputColor, texel, alpha );\n"
    "}\n";
static const char *S3_BLOOM_BLUR_FS =
    "varying vec2 vUv;\n"
    "uniform sampler2D colorTexture;\n"
    "uniform vec2 invSize;\n"
    "uniform vec2 direction;\n"
    "uniform float centerWeight;\n"
    "uniform float gaussianOffsets[KERNEL_PAIRS];\n"
    "uniform float gaussianWeights[KERNEL_PAIRS];\n"
    "void main() {\n"
    "  vec3 diffuseSum = texture2D( colorTexture, vUv ).rgb * centerWeight;\n"
    "  for ( int i = 0; i < KERNEL_PAIRS; i ++ ) {\n"
    "    vec2 uvOffset = direction * invSize * gaussianOffsets[ i ];\n"
    "    vec3 sample1 = texture2D( colorTexture, vUv + uvOffset ).rgb;\n"
    "    vec3 sample2 = texture2D( colorTexture, vUv - uvOffset ).rgb;\n"
    "    diffuseSum += ( sample1 + sample2 ) * gaussianWeights[ i ];\n"
    "  }\n"
    "  gl_FragColor = vec4( diffuseSum, 1.0 );\n"
    "}\n";
static const char *S3_BLOOM_COMPOSITE_FS =
    "#define NUM_MIPS 5\n"
    "varying vec2 vUv;\n"
    "uniform sampler2D blurTexture1;\n"
    "uniform sampler2D blurTexture2;\n"
    "uniform sampler2D blurTexture3;\n"
    "uniform sampler2D blurTexture4;\n"
    "uniform sampler2D blurTexture5;\n"
    "uniform float bloomStrength;\n"
    "uniform float bloomRadius;\n"
    "uniform float bloomFactors[NUM_MIPS];\n"
    "uniform vec3 bloomTintColors[NUM_MIPS];\n"
    "float lerpBloomFactor( const in float factor ) {\n"
    "  float mirrorFactor = 1.2 - factor;\n"
    "  return mix( factor, mirrorFactor, bloomRadius );\n"
    "}\n"
    "void main() {\n"
    "  vec3 bloom = 3.0 * bloomStrength * (\n"
    "    lerpBloomFactor( bloomFactors[ 0 ] ) * bloomTintColors[ 0 ] * texture2D( blurTexture1, vUv ).rgb +\n"
    "    lerpBloomFactor( bloomFactors[ 1 ] ) * bloomTintColors[ 1 ] * texture2D( blurTexture2, vUv ).rgb +\n"
    "    lerpBloomFactor( bloomFactors[ 2 ] ) * bloomTintColors[ 2 ] * texture2D( blurTexture3, vUv ).rgb +\n"
    "    lerpBloomFactor( bloomFactors[ 3 ] ) * bloomTintColors[ 3 ] * texture2D( blurTexture4, vUv ).rgb +\n"
    "    lerpBloomFactor( bloomFactors[ 4 ] ) * bloomTintColors[ 4 ] * texture2D( blurTexture5, vUv ).rgb\n"
    "  );\n"
    "  float bloomAlpha = max( bloom.r, max( bloom.g, bloom.b ) );\n"
    "  gl_FragColor = vec4( bloom, bloomAlpha );\n"
    "}\n";
static const char *S3_COPY_FS =
    "uniform float opacity;\n"
    "uniform sampler2D tDiffuse;\n"
    "varying vec2 vUv;\n"
    "void main() {\n"
    "  vec4 texel = texture2D( tDiffuse, vUv );\n"
    "  gl_FragColor = opacity * texel;\n"
    "}\n";

static inline void s3__bloom_targets(S3Bloom *b, int w, int h) {
  int rx = (int)floor(w / 2.0 + 0.5), ry = (int)floor(h / 2.0 + 0.5);
  if (rx < 1) rx = 1;
  if (ry < 1) ry = 1;
  b->w = w; b->h = h;
  b->bright_tex = ss_texture(rx, ry, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  b->bright_fbo = ss_fbo(b->bright_tex);
  for (int i = 0; i < S3_BLOOM_MIPS; i++) {
    b->mw[i] = rx; b->mh[i] = ry;
    b->htex[i] = ss_texture(rx, ry, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
    b->hfbo[i] = ss_fbo(b->htex[i]);
    b->vtex[i] = ss_texture(rx, ry, GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
    b->vfbo[i] = ss_fbo(b->vtex[i]);
    rx = (int)floor(rx / 2.0 + 0.5); ry = (int)floor(ry / 2.0 + 0.5);
    if (rx < 1) rx = 1;
    if (ry < 1) ry = 1;
  }
  glBindFramebuffer(GL_FRAMEBUFFER, ss_screen_fbo);
}
static inline void s3__bloom_free_targets(S3Bloom *b) {
  glDeleteTextures(1, &b->bright_tex);
  glDeleteFramebuffers(1, &b->bright_fbo);
  glDeleteTextures(S3_BLOOM_MIPS, b->htex);
  glDeleteFramebuffers(S3_BLOOM_MIPS, b->hfbo);
  glDeleteTextures(S3_BLOOM_MIPS, b->vtex);
  glDeleteFramebuffers(S3_BLOOM_MIPS, b->vfbo);
}

static inline void s3_bloom_init(S3Bloom *b, int w, int h) {
  static const int KERNELS[S3_BLOOM_MIPS] = {6, 10, 14, 18, 22};
  memset(b, 0, sizeof *b);
  s3__bloom_targets(b, w, h);
  b->high = s3_pass_program(S3_BLOOM_HIGH_FS);
  for (int i = 0; i < S3_BLOOM_MIPS; i++) {
    int k = KERNELS[i];
    double sigma = k / 3.0, coef[32];
    for (int j = 0; j < k; j++) coef[j] = 0.39894 * exp(-0.5 * j * j / (sigma * sigma)) / sigma;
    int np = 0;
    for (int j = 1; j < k; j += 2) {
      double wa = coef[j], wb = j + 1 < k ? coef[j + 1] : 0, wsum = wa + wb;
      b->offsets[i][np] = (float)((j * wa + (j + 1) * wb) / wsum);
      b->weights[i][np] = (float)wsum;
      np++;
    }
    b->pairs[i] = np;
    b->center[i] = (float)coef[0];
    char def[48];
    snprintf(def, sizeof def, "#define KERNEL_PAIRS %d\n", np);
    char *src = s3__cat(def, NULL, S3_BLOOM_BLUR_FS);
    b->blur[i] = s3_pass_program(src);
    free(src);
  }
  b->composite = s3_pass_program(S3_BLOOM_COMPOSITE_FS);
  b->copy = s3_pass_program(S3_COPY_FS);
}
static inline void s3_bloom_resize(S3Bloom *b, int w, int h) {
  if (w == b->w && h == b->h) return;
  s3__bloom_free_targets(b);
  s3__bloom_targets(b, w, h);
}
static inline void s3_bloom_destroy(S3Bloom *b) {
  s3__bloom_free_targets(b);
  glDeleteProgram(b->high);
  for (int i = 0; i < S3_BLOOM_MIPS; i++) glDeleteProgram(b->blur[i]);
  glDeleteProgram(b->composite);
  glDeleteProgram(b->copy);
}

/* UnrealBloomPass.render(): reads `src` (the composer's read buffer) and adds
 * the bloom onto `src_fbo` in place (needsSwap = false). */
static inline void s3_bloom_apply(S3Bloom *b, GLuint src, GLuint src_fbo, int src_w, int src_h,
                                  double strength, double radius, double threshold) {
  /* 1. bright areas */
  glUseProgram(b->high);
  glUniform1f(glGetUniformLocation(b->high, "luminosityThreshold"), (float)threshold);
  glUniform1f(glGetUniformLocation(b->high, "smoothWidth"), 0.01f);
  glUniform3f(glGetUniformLocation(b->high, "defaultColor"), 0, 0, 0);
  glUniform1f(glGetUniformLocation(b->high, "defaultOpacity"), 0);
  s3_pass(b->high, glGetUniformLocation(b->high, "tDiffuse"), src, b->bright_fbo, b->mw[0], b->mh[0]);
  /* 2. blur all mips progressively */
  GLuint input = b->bright_tex;
  for (int i = 0; i < S3_BLOOM_MIPS; i++) {
    GLuint p = b->blur[i];
    glUseProgram(p);
    glUniform2f(glGetUniformLocation(p, "invSize"), 1.0f / b->mw[i], 1.0f / b->mh[i]);
    glUniform1f(glGetUniformLocation(p, "centerWeight"), b->center[i]);
    glUniform1fv(glGetUniformLocation(p, "gaussianOffsets"), b->pairs[i], b->offsets[i]);
    glUniform1fv(glGetUniformLocation(p, "gaussianWeights"), b->pairs[i], b->weights[i]);
    GLint dir = glGetUniformLocation(p, "direction"), tex = glGetUniformLocation(p, "colorTexture");
    glUniform2f(dir, 1, 0);
    s3_pass(p, tex, input, b->hfbo[i], b->mw[i], b->mh[i]);
    glUniform2f(dir, 0, 1);
    s3_pass(p, tex, b->htex[i], b->vfbo[i], b->mw[i], b->mh[i]);
    input = b->vtex[i];
  }
  /* 3. composite into h[0] */
  static const float FACTORS[S3_BLOOM_MIPS] = {1.0f, 0.8f, 0.6f, 0.4f, 0.2f};
  static const float TINTS[S3_BLOOM_MIPS * 3] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
  GLuint c = b->composite;
  glUseProgram(c);
  glUniform1f(glGetUniformLocation(c, "bloomStrength"), (float)strength);
  glUniform1f(glGetUniformLocation(c, "bloomRadius"), (float)radius);
  glUniform1fv(glGetUniformLocation(c, "bloomFactors"), S3_BLOOM_MIPS, FACTORS);
  glUniform3fv(glGetUniformLocation(c, "bloomTintColors"), S3_BLOOM_MIPS, TINTS);
  static const char *NAMES[S3_BLOOM_MIPS] = {"blurTexture1", "blurTexture2", "blurTexture3", "blurTexture4",
                                             "blurTexture5"};
  for (int i = 0; i < S3_BLOOM_MIPS; i++) {
    glActiveTexture(GL_TEXTURE1 + i);
    glBindTexture(GL_TEXTURE_2D, b->vtex[i]);
    glUniform1i(glGetUniformLocation(c, NAMES[i]), 1 + i);
  }
  s3_pass(c, -1, 0, b->hfbo[0], b->mw[0], b->mh[0]);
  for (int i = 0; i < S3_BLOOM_MIPS; i++) {
    glActiveTexture(GL_TEXTURE1 + i);
    glBindTexture(GL_TEXTURE_2D, 0);
  }
  /* 4. additive blend over the input (AdditiveBlending, premultipliedAlpha) */
  glUseProgram(b->copy);
  glUniform1f(glGetUniformLocation(b->copy, "opacity"), 1.0f);
  s3_pass_bind(b->copy, glGetUniformLocation(b->copy, "tDiffuse"), b->htex[0], src_fbo, src_w, src_h);
  glEnable(GL_BLEND);
  glBlendEquation(GL_FUNC_ADD);
  glBlendFunc(GL_ONE, GL_ONE);
  ss_fullscreen();
  glDisable(GL_BLEND);
}

/* ───────────────────────────── OutputPass ───────────────────────────── */

typedef enum { S3_TONE_NONE, S3_TONE_LINEAR, S3_TONE_REINHARD, S3_TONE_ACES, S3_TONE_AGX, S3_TONE_NEUTRAL } S3Tone;

static const char *S3_OUTPUT_FS =
    "#define saturate(a) clamp(a, 0.0, 1.0)\n"
    "uniform sampler2D tDiffuse;\n"
    "uniform float toneMappingExposure;\n"
    "uniform int uTone;\n"
    "uniform int uSrgb;\n"
    "varying vec2 vUv;\n"
    "vec3 LinearToneMapping( vec3 color ) { return saturate( toneMappingExposure * color ); }\n"
    "vec3 ReinhardToneMapping( vec3 color ) {\n"
    "  color *= toneMappingExposure;\n"
    "  return saturate( color / ( vec3( 1.0 ) + color ) );\n"
    "}\n"
    "vec3 RRTAndODTFit( vec3 v ) {\n"
    "  vec3 a = v * ( v + 0.0245786 ) - 0.000090537;\n"
    "  vec3 b = v * ( 0.983729 * v + 0.4329510 ) + 0.238081;\n"
    "  return a / b;\n"
    "}\n"
    "vec3 ACESFilmicToneMapping( vec3 color ) {\n"
    "  const mat3 ACESInputMat = mat3(\n"
    "    vec3( 0.59719, 0.07600, 0.02840 ),\n"
    "    vec3( 0.35458, 0.90834, 0.13383 ),\n"
    "    vec3( 0.04823, 0.01566, 0.83777 ) );\n"
    "  const mat3 ACESOutputMat = mat3(\n"
    "    vec3(  1.60475, -0.10208, -0.00327 ),\n"
    "    vec3( -0.53108,  1.10813, -0.07276 ),\n"
    "    vec3( -0.07367, -0.00605,  1.07602 ) );\n"
    "  color *= toneMappingExposure / 0.6;\n"
    "  color = ACESInputMat * color;\n"
    "  color = RRTAndODTFit( color );\n"
    "  color = ACESOutputMat * color;\n"
    "  return saturate( color );\n"
    "}\n"
    "const mat3 LINEAR_REC2020_TO_LINEAR_SRGB = mat3(\n"
    "  vec3( 1.6605, - 0.1246, - 0.0182 ),\n"
    "  vec3( - 0.5876, 1.1329, - 0.1006 ),\n"
    "  vec3( - 0.0728, - 0.0083, 1.1187 ) );\n"
    "const mat3 LINEAR_SRGB_TO_LINEAR_REC2020 = mat3(\n"
    "  vec3( 0.6274, 0.0691, 0.0164 ),\n"
    "  vec3( 0.3293, 0.9195, 0.0880 ),\n"
    "  vec3( 0.0433, 0.0113, 0.8956 ) );\n"
    "vec3 agxDefaultContrastApprox( vec3 x ) {\n"
    "  vec3 x2 = x * x;\n"
    "  vec3 x4 = x2 * x2;\n"
    "  return + 15.5 * x4 * x2 - 40.14 * x4 * x + 31.96 * x4 - 6.868 * x2 * x + 0.4298 * x2 + 0.1191 * x - 0.00232;\n"
    "}\n"
    "vec3 AgXToneMapping( vec3 color ) {\n"
    "  const mat3 AgXInsetMatrix = mat3(\n"
    "    vec3( 0.856627153315983, 0.137318972929847, 0.11189821299995 ),\n"
    "    vec3( 0.0951212405381588, 0.761241990602591, 0.0767994186031903 ),\n"
    "    vec3( 0.0482516061458583, 0.101439036467562, 0.811302368396859 ) );\n"
    "  const mat3 AgXOutsetMatrix = mat3(\n"
    "    vec3( 1.1271005818144368, - 0.1413297634984383, - 0.14132976349843826 ),\n"
    "    vec3( - 0.11060664309660323, 1.157823702216272, - 0.11060664309660294 ),\n"
    "    vec3( - 0.016493938717834573, - 0.016493938717834257, 1.2519364065950405 ) );\n"
    "  const float AgxMinEv = - 12.47393;\n"
    "  const float AgxMaxEv = 4.026069;\n"
    "  color *= toneMappingExposure;\n"
    "  color = LINEAR_SRGB_TO_LINEAR_REC2020 * color;\n"
    "  color = AgXInsetMatrix * color;\n"
    "  color = max( color, 1e-10 );\n"
    "  color = log2( color );\n"
    "  color = ( color - AgxMinEv ) / ( AgxMaxEv - AgxMinEv );\n"
    "  color = clamp( color, 0.0, 1.0 );\n"
    "  color = agxDefaultContrastApprox( color );\n"
    "  color = AgXOutsetMatrix * color;\n"
    "  color = pow( max( vec3( 0.0 ), color ), vec3( 2.2 ) );\n"
    "  color = LINEAR_REC2020_TO_LINEAR_SRGB * color;\n"
    "  color = clamp( color, 0.0, 1.0 );\n"
    "  return color;\n"
    "}\n"
    "vec3 NeutralToneMapping( vec3 color ) {\n"
    "  const float StartCompression = 0.8 - 0.04;\n"
    "  const float Desaturation = 0.15;\n"
    "  color *= toneMappingExposure;\n"
    "  float x = min( color.r, min( color.g, color.b ) );\n"
    "  float offset = x < 0.08 ? x - 6.25 * x * x : 0.04;\n"
    "  color -= offset;\n"
    "  float peak = max( color.r, max( color.g, color.b ) );\n"
    "  if ( peak < StartCompression ) return color;\n"
    "  float d = 1. - StartCompression;\n"
    "  float newPeak = 1. - d * d / ( peak + d - StartCompression );\n"
    "  color *= newPeak / peak;\n"
    "  float g = 1. - 1. / ( Desaturation * ( peak - newPeak ) + 1. );\n"
    "  return mix( color, vec3( newPeak ), g );\n"
    "}\n"
    "vec4 sRGBTransferOETF( in vec4 value ) {\n"
    "  return vec4( mix( pow( value.rgb, vec3( 0.41666 ) ) * 1.055 - vec3( 0.055 ), value.rgb * 12.92,\n"
    "    vec3( lessThanEqual( value.rgb, vec3( 0.0031308 ) ) ) ), value.a );\n"
    "}\n"
    "void main() {\n"
    "  gl_FragColor = texture2D( tDiffuse, vUv );\n"
    "  if (uTone == 1) gl_FragColor.rgb = LinearToneMapping( gl_FragColor.rgb );\n"
    "  else if (uTone == 2) gl_FragColor.rgb = ReinhardToneMapping( gl_FragColor.rgb );\n"
    "  else if (uTone == 3) gl_FragColor.rgb = ACESFilmicToneMapping( gl_FragColor.rgb );\n"
    "  else if (uTone == 4) gl_FragColor.rgb = AgXToneMapping( gl_FragColor.rgb );\n"
    "  else if (uTone == 5) gl_FragColor.rgb = NeutralToneMapping( gl_FragColor.rgb );\n"
    "  if (uSrgb == 1) gl_FragColor = sRGBTransferOETF( gl_FragColor );\n"
    "}\n";

typedef struct { GLuint prog; GLint u_src, u_exp, u_tone, u_srgb; } S3Output;

static inline void s3_output_init(S3Output *o) {
  o->prog = s3_pass_program(S3_OUTPUT_FS);
  o->u_src = glGetUniformLocation(o->prog, "tDiffuse");
  o->u_exp = glGetUniformLocation(o->prog, "toneMappingExposure");
  o->u_tone = glGetUniformLocation(o->prog, "uTone");
  o->u_srgb = glGetUniformLocation(o->prog, "uSrgb");
}
static inline void s3_output_destroy(S3Output *o) { glDeleteProgram(o->prog); }
/* OutputPass: tone map (renderer.toneMapping × toneMappingExposure), then sRGB OETF. */
static inline void s3_output(const S3Output *o, GLuint src, GLuint dst_fbo, int w, int h, S3Tone tone,
                             double exposure) {
  glUseProgram(o->prog);
  glUniform1f(o->u_exp, (float)exposure);
  glUniform1i(o->u_tone, (int)tone);
  glUniform1i(o->u_srgb, 1);
  s3_pass(o->prog, o->u_src, src, dst_fbo, w, h);
}

/* ────────────────────────────── geometry ────────────────────────────── */

typedef struct {
  GLuint vao, vbo, ibo;
  int count;            /* indices */
} S3Mesh;

/* Interleaved position(3) normal(3) uv(2) at locations 0/1/2, u32 indices. */
static inline void s3_mesh_upload(S3Mesh *m, const float *verts, int nverts, const uint32_t *idx, int nidx) {
  glGenVertexArrays(1, &m->vao);
  glBindVertexArray(m->vao);
  glGenBuffers(1, &m->vbo);
  glBindBuffer(GL_ARRAY_BUFFER, m->vbo);
  glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr)nverts * 8 * sizeof(float), verts, GL_STATIC_DRAW);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, 32, (void *)0);
  glEnableVertexAttribArray(1);
  glVertexAttribPointer(1, 3, GL_FLOAT, GL_FALSE, 32, (void *)12);
  glEnableVertexAttribArray(2);
  glVertexAttribPointer(2, 2, GL_FLOAT, GL_FALSE, 32, (void *)24);
  glGenBuffers(1, &m->ibo);
  glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, m->ibo);
  glBufferData(GL_ELEMENT_ARRAY_BUFFER, (GLsizeiptr)nidx * sizeof(uint32_t), idx, GL_STATIC_DRAW);
  glBindVertexArray(0);
  m->count = nidx;
}
static inline void s3_mesh_draw(const S3Mesh *m) {
  glBindVertexArray(m->vao);
  glDrawElements(GL_TRIANGLES, m->count, GL_UNSIGNED_INT, 0);
}
static inline void s3_mesh_free(S3Mesh *m) {
  if (m->vao) glDeleteVertexArrays(1, &m->vao);
  if (m->vbo) glDeleteBuffers(1, &m->vbo);
  if (m->ibo) glDeleteBuffers(1, &m->ibo);
  memset(m, 0, sizeof *m);
}

/* new SphereGeometry(radius, ws, hs) — same vertex order, uvs and winding. */
static inline void s3_sphere(S3Mesh *m, double radius, int ws, int hs) {
  int nv = (ws + 1) * (hs + 1);
  float *v = (float *)malloc((size_t)nv * 8 * sizeof(float));
  uint32_t *idx = (uint32_t *)malloc((size_t)ws * hs * 6 * sizeof(uint32_t));
  int k = 0;
  for (int iy = 0; iy <= hs; iy++) {
    double vv = (double)iy / hs;
    double uoff = iy == 0 ? 0.5 / ws : iy == hs ? -0.5 / ws : 0;
    for (int ix = 0; ix <= ws; ix++) {
      double u = (double)ix / ws;
      double x = -radius * cos(u * SS_TAU) * sin(vv * M_PI);
      double y = radius * cos(vv * M_PI);
      double z = radius * sin(u * SS_TAU) * sin(vv * M_PI);
      float *o = v + k * 8;
      o[0] = (float)x; o[1] = (float)y; o[2] = (float)z;
      float n[3] = {(float)x, (float)y, (float)z};
      s3_v3_norm(n);
      o[3] = n[0]; o[4] = n[1]; o[5] = n[2];
      o[6] = (float)(u + uoff); o[7] = (float)(1 - vv);
      k++;
    }
  }
  int ni = 0;
  for (int iy = 0; iy < hs; iy++)
    for (int ix = 0; ix < ws; ix++) {
      uint32_t a = iy * (ws + 1) + ix + 1, b = iy * (ws + 1) + ix;
      uint32_t c = (iy + 1) * (ws + 1) + ix, d = (iy + 1) * (ws + 1) + ix + 1;
      if (iy != 0) { idx[ni++] = a; idx[ni++] = b; idx[ni++] = d; }
      if (iy != hs - 1) { idx[ni++] = b; idx[ni++] = c; idx[ni++] = d; }
    }
  s3_mesh_upload(m, v, nv, idx, ni);
  free(v);
  free(idx);
}

#endif
