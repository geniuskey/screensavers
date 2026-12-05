#ifndef SS_PRESENT_H
#define SS_PRESENT_H

#include "ss.h"

typedef struct {
  GLuint fbo, tex, depth;
  int w, h;
} SSTarget;

void ss_present_init(void);                       /* once per GL context */
void ss_target_resize(SSTarget *t, int w, int h);
void ss_target_bind(SSTarget *t);                 /* sets ss_screen_fbo */
void ss_target_present(SSTarget *t, GLuint dst_fbo, int win_w, int win_h, float fade);
void ss_target_free(SSTarget *t);

#endif
