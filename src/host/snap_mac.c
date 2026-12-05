/*
 * macOS offscreen snapshot tool — verification only, not shipped.
 *
 *   snap <out-prefix> <width> <height> <ref> <seconds> [<seconds>...]
 *
 * Runs reference <ref> of the linked artwork with the same fixed-step runner
 * the screensaver uses (no wall clock) and writes <out-prefix>-<seconds>s.ppm
 * for every requested simulation time. `-q low|medium|high` may precede args.
 */
#include "../core/present.h"

#include <OpenGL/OpenGL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern const ArtDesc ART;

static void write_ppm(const char *path, int w, int h, const unsigned char *rgba) {
  FILE *f = fopen(path, "wb");
  if (!f) { perror(path); return; }
  fprintf(f, "P6\n%d %d\n255\n", w, h);
  for (int y = h - 1; y >= 0; y--)
    for (int x = 0; x < w; x++) fwrite(rgba + (y * w + x) * 4, 1, 3, f);
  fclose(f);
}

int main(int argc, char **argv) {
  Quality q = Q_HIGH;
  int a = 1;
  if (argc > 2 && strcmp(argv[1], "-q") == 0) {
    q = strcmp(argv[2], "low") == 0 ? Q_LOW : strcmp(argv[2], "medium") == 0 ? Q_MEDIUM : Q_HIGH;
    a = 3;
  }
  if (argc - a < 5) {
    fprintf(stderr, "usage: %s [-q low|medium|high] <out-prefix> <w> <h> <ref> <seconds>...\n", argv[0]);
    return 2;
  }
  const char *prefix = argv[a];
  int w = atoi(argv[a + 1]), h = atoi(argv[a + 2]), ref = atoi(argv[a + 3]);

  CGLPixelFormatAttribute attrs[] = {kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_3_2_Core,
                                     kCGLPFAAccelerated, kCGLPFAColorSize, (CGLPixelFormatAttribute)24,
                                     (CGLPixelFormatAttribute)0};
  CGLPixelFormatObj pf;
  GLint npf;
  if (CGLChoosePixelFormat(attrs, &pf, &npf) != kCGLNoError || !pf) {
    attrs[2] = (CGLPixelFormatAttribute)0; /* allow software renderer */
    if (CGLChoosePixelFormat(attrs, &pf, &npf) != kCGLNoError || !pf) { fprintf(stderr, "no pixel format\n"); return 1; }
  }
  CGLContextObj ctx;
  CGLCreateContext(pf, NULL, &ctx);
  CGLSetCurrentContext(ctx);
  fprintf(stderr, "GL %s | %s\n", glGetString(GL_VERSION), glGetString(GL_RENDERER));

  ss_present_init();
  /* The snapshot treats w×h as the drawing buffer directly (dpr 1). */
  SSTarget t = {0};
  ss_target_resize(&t, w, h);
  ss_target_bind(&t);

  SSInstance in;
  ss_inst_start(&in, &ART, w, h, 1.0, ref, q, 0);
  in.phase = 0;
  in.fade = 0;
  fprintf(stderr, "%s %s ref %d seed %u\n", ART.id, ART.title, in.ctx.ref, in.ctx.seed);

  unsigned char *px = malloc((size_t)w * h * 4);
  double dt = in.f.dt;
  for (int i = a + 4; i < argc; i++) {
    double target = atof(argv[i]);
    long steps = (long)floor(target / dt + 0.5);
    while (in.f.frame < steps) {
      ss_target_bind(&t);
      in.art->update(in.st, &in.f);
      in.f.frame++;
      in.f.time = in.f.frame * dt;
    }
    in.f.alpha = 0;
    ss_target_bind(&t);
    ss_inst_render(&in);
    glFinish();
    glBindFramebuffer(GL_FRAMEBUFFER, t.fbo);
    glPixelStorei(GL_PACK_ALIGNMENT, 1);
    glReadPixels(0, 0, w, h, GL_RGBA, GL_UNSIGNED_BYTE, px);
    GLenum err = glGetError();
    if (err) fprintf(stderr, "GL error 0x%x\n", err);
    char path[1024];
    snprintf(path, sizeof path, "%s-%gs.ppm", prefix, target);
    write_ppm(path, w, h, px);
    fprintf(stderr, "wrote %s (frame %ld)\n", path, in.f.frame);
  }
  ss_inst_stop(&in);
  free(px);
  return 0;
}
