/*
 * Offscreen render target + final present pass.
 *
 * Artworks draw into the target at the gallery's budgeted resolution; the
 * host then scales it to the window (bilinear) and applies the fade.
 */
#include "present.h"

static GLuint g_blit_prog;
static GLint g_blit_fade, g_blit_tex;

static const char *BLIT_FS =
    "#version 300 es\n"
    "precision highp float;\n"
    "in vec2 vUv;\n"
    "uniform sampler2D uTex;\n"
    "uniform float uFade;\n"
    "out vec4 o;\n"
    "void main() {\n"
    "  vec3 c = texture(uTex, vUv).rgb;\n"
    "  o = vec4(c * (1.0 - uFade), 1.0);\n"
    "}\n";

void ss_present_init(void) {
  if (!ss_empty_vao) glGenVertexArrays(1, &ss_empty_vao);
  if (!g_blit_prog) {
    g_blit_prog = ss_program(SS_FULLSCREEN_VERTEX, BLIT_FS);
    g_blit_fade = glGetUniformLocation(g_blit_prog, "uFade");
    g_blit_tex = glGetUniformLocation(g_blit_prog, "uTex");
  }
}

void ss_target_resize(SSTarget *t, int w, int h) {
  if (t->fbo && t->w == w && t->h == h) return;
  ss_target_free(t);
  t->w = w;
  t->h = h;
  t->tex = ss_texture(w, h, GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, GL_LINEAR, GL_CLAMP_TO_EDGE, NULL);
  glGenRenderbuffers(1, &t->depth);
  glBindRenderbuffer(GL_RENDERBUFFER, t->depth);
  glRenderbufferStorage(GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, w, h);
  glGenFramebuffers(1, &t->fbo);
  glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
  glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, t->tex, 0);
  glFramebufferRenderbuffer(GL_FRAMEBUFFER, GL_DEPTH_STENCIL_ATTACHMENT, GL_RENDERBUFFER, t->depth);
  glViewport(0, 0, w, h);
  glClearColor(0, 0, 0, 1);
  glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT | GL_STENCIL_BUFFER_BIT);
}

void ss_target_bind(SSTarget *t) {
  ss_screen_fbo = t->fbo;
  glBindFramebuffer(GL_FRAMEBUFFER, t->fbo);
}

void ss_target_present(SSTarget *t, GLuint dst_fbo, int win_w, int win_h, float fade) {
  glBindFramebuffer(GL_FRAMEBUFFER, dst_fbo);
  glViewport(0, 0, win_w, win_h);
  glDisable(GL_BLEND);
  glDisable(GL_DEPTH_TEST);
  glDisable(GL_STENCIL_TEST);
  glDisable(GL_SCISSOR_TEST);
  glDisable(GL_CULL_FACE);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glUseProgram(g_blit_prog);
  glActiveTexture(GL_TEXTURE0);
  glBindTexture(GL_TEXTURE_2D, t->tex);
  glUniform1i(g_blit_tex, 0);
  glUniform1f(g_blit_fade, fade);
  ss_fullscreen();
}

void ss_target_free(SSTarget *t) {
  if (t->fbo) glDeleteFramebuffers(1, &t->fbo);
  if (t->tex) glDeleteTextures(1, &t->tex);
  if (t->depth) glDeleteRenderbuffers(1, &t->depth);
  t->fbo = t->tex = t->depth = 0;
}
