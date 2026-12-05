/*
 * c2d — a GPU implementation of the HTML Canvas 2D subset the gallery uses.
 *
 * One C2D is one canvas *and* its CanvasRenderingContext2D: it owns a
 * persistent RGBA8 image (premultiplied, like a browser's backing store) and
 * the drawing state (transform, styles, clip, save/restore stack). Port
 * `ctx.foo(...)` as `c2d_foo(ctx, ...)` almost line for line.
 *
 *   main = c2d_new_main(ctx);          // ctx->w × ctx->h, opaque, setTransform(dpr,…)
 *   sprite = c2d_new(64, 64);          // document.createElement('canvas') + getContext
 *   …draw…
 *   c2d_present(main);                 // at the end of render(): → ss_screen_fbo
 *   c2d_free(main);                    // in destroy()
 *
 * Rendering: the canvas being drawn into lives in a shared multisampled
 * scratch target (8× MSAA when the GPU allows, 4× above ~2.2 Mpx); it is
 * resolved into the canvas texture when another canvas is drawn into, when
 * it is sampled (drawImage / pattern) and at present. Every fill or stroke
 * covers a pixel at most once (no self-overlap darkening), shapes are batched
 * into few draw calls, and the results are kept in 8-bit like a browser.
 *
 * Differences from a browser, all deliberate:
 *   - 'multiply' is exact on opaque canvases (the main one); on transparent
 *     canvases it reads the destination per shape (exact, but slower).
 *   - 'overlay' always reads the destination per shape (exact, slow): use it
 *     for a few large shapes, not for thousands.
 *   - Strokes thinner than one device pixel are drawn one pixel wide with
 *     proportionally less alpha (as Skia's hairlines look).
 *   - Patterns support only 'repeat'. No text, no getImageData.
 *   - Shadows (c2d_shadow) apply to fill/stroke/fillRect/strokeRect only.
 *
 * c2d changes GL state freely (blend, depth, stencil, framebuffer, viewport,
 * program, VAO). Mixing raw GL with c2d is possible: call c2d_flush() first
 * and set all the state you need afterwards.
 */
#ifndef C2D_H
#define C2D_H

#include "ss.h"

typedef struct C2D C2D;          /* a canvas + its 2D context */
typedef struct C2DPath C2DPath;  /* Path2D */

/* Non-premultiplied colour, 0..1. */
typedef struct { float r, g, b, a; } C2DColor;

typedef enum {
  C2D_SOURCE_OVER = 0,
  C2D_LIGHTER,
  C2D_MULTIPLY,
  C2D_SCREEN,
  C2D_OVERLAY,
  C2D_DESTINATION_OUT,
} C2DOp;

typedef enum { C2D_BUTT = 0, C2D_ROUND, C2D_SQUARE } C2DCap;
typedef enum { C2D_MITER = 0, C2D_ROUND_JOIN, C2D_BEVEL } C2DJoin;
typedef enum { C2D_NONZERO = 0, C2D_EVENODD } C2DRule;
typedef enum { C2D_SMOOTH_LOW = 0, C2D_SMOOTH_MEDIUM, C2D_SMOOTH_HIGH } C2DSmooth;

/* fillStyle / strokeStyle values. Build with c2d_solid / c2d_linear_gradient /
 * c2d_radial_gradient / c2d_pattern; pass by pointer, copied on assignment. */
#define C2D_MAX_STOPS 16
typedef enum { C2D_PAINT_COLOR = 0, C2D_PAINT_LINEAR, C2D_PAINT_RADIAL, C2D_PAINT_PATTERN } C2DPaintKind;
typedef struct {
  C2DPaintKind kind;
  C2DColor color;                          /* C2D_PAINT_COLOR */
  double x0, y0, r0, x1, y1, r1;           /* gradient geometry (user space at fill time) */
  int nstops;
  float stop_t[C2D_MAX_STOPS];
  C2DColor stop_c[C2D_MAX_STOPS];
  C2D *image;                              /* C2D_PAINT_PATTERN (repeat) */
} C2DPaint;

/* ─────────────────────────────── canvases ──────────────────────────────── */
/* Transparent offscreen canvas (w, h in device pixels), identity transform. */
C2D *c2d_new(int w, int h);
/* The artwork's canvas: ctx->w × ctx->h, opaque black ({alpha:false}),
 * transform setTransform(dpr, 0, 0, dpr, 0, 0) as the gallery's base class. */
C2D *c2d_new_main(const ArtCtx *ctx);
void c2d_free(C2D *c);
/* canvas.width = w; canvas.height = h: clears the pixels and resets the state. */
void c2d_resize(C2D *c, int w, int h);
/* Like c2d_resize for the main canvas on onResize: new size, transform (dpr…). */
void c2d_resize_main(C2D *c, const ArtCtx *ctx);
int  c2d_width(const C2D *c);
int  c2d_height(const C2D *c);
/* Mark a canvas as opaque (alpha stays 1; enables the fast 'multiply'). */
void c2d_set_opaque(C2D *c, int opaque);
/* Draw the canvas to ss_screen_fbo (ctx->w × ctx->h), alpha ignored. */
void c2d_present(C2D *c);
/* Submit pending batched geometry (needed only before raw GL calls). */
void c2d_flush(void);

/* ───────────────────────────────── state ───────────────────────────────── */
void c2d_save(C2D *c);
void c2d_restore(C2D *c);
void c2d_set_transform(C2D *c, double a, double b, double cc, double d, double e, double f);
void c2d_reset_transform(C2D *c);
void c2d_transform(C2D *c, double a, double b, double cc, double d, double e, double f);
void c2d_translate(C2D *c, double x, double y);
void c2d_rotate(C2D *c, double angle);
void c2d_scale(C2D *c, double x, double y);
/* Current transform as {a, b, c, d, e, f}. */
void c2d_get_transform(const C2D *c, double m[6]);

void c2d_global_alpha(C2D *c, double a);
void c2d_composite(C2D *c, C2DOp op);
/* 'source-over' | 'lighter' | 'multiply' | 'screen' | 'overlay' | 'destination-out' */
void c2d_composite_str(C2D *c, const char *op);
void c2d_line_width(C2D *c, double w);
void c2d_line_cap(C2D *c, C2DCap cap);
void c2d_line_join(C2D *c, C2DJoin join);
void c2d_miter_limit(C2D *c, double limit);
void c2d_line_dash(C2D *c, const double *segments, int n);  /* n = 0: solid */
void c2d_line_dash_offset(C2D *c, double offset);
void c2d_image_smoothing(C2D *c, int enabled);
void c2d_image_smoothing_quality(C2D *c, C2DSmooth q);
/* shadowColor / shadowBlur / shadowOffsetX/Y (device pixels, like the canvas). */
void c2d_shadow(C2D *c, C2DColor color, double blur, double ox, double oy);
void c2d_shadow_none(C2D *c);

/* ──────────────────────────────── colours ──────────────────────────────── */
/* '#rgb' '#rgba' '#rrggbb' '#rrggbbaa', 'rgb(…)'/'rgba(…)' (commas or spaces,
 * '/ a', percentages), 'hsl(…)'/'hsla(…)', 'transparent', 'black', 'white'. */
C2DColor c2d_css(const char *s);
C2DColor c2d_rgba(double r, double g, double b, double a);   /* 0..1 */
C2DColor c2d_rgba8(int r, int g, int b, double a);           /* 0..255, alpha 0..1 */

void c2d_fill_color(C2D *c, C2DColor col);
void c2d_stroke_color(C2D *c, C2DColor col);
void c2d_fill_css(C2D *c, const char *css);
void c2d_stroke_css(C2D *c, const char *css);
void c2d_fill_paint(C2D *c, const C2DPaint *p);
void c2d_stroke_paint(C2D *c, const C2DPaint *p);

C2DPaint c2d_solid(C2DColor col);
C2DPaint c2d_linear_gradient(double x0, double y0, double x1, double y1);
C2DPaint c2d_radial_gradient(double x0, double y0, double r0, double x1, double y1, double r1);
void c2d_add_stop(C2DPaint *g, double offset, C2DColor col);
void c2d_add_stop_css(C2DPaint *g, double offset, const char *css);
/* createPattern(image, 'repeat'): the pattern reads `image` when drawn. */
C2DPaint c2d_pattern(C2D *image);

/* ───────────────────────────────── paths ───────────────────────────────── */
/* The current default path. Points are transformed when they are added. */
void c2d_begin_path(C2D *c);
void c2d_move_to(C2D *c, double x, double y);
void c2d_line_to(C2D *c, double x, double y);
void c2d_quadratic_curve_to(C2D *c, double cx, double cy, double x, double y);
void c2d_bezier_curve_to(C2D *c, double c1x, double c1y, double c2x, double c2y, double x, double y);
void c2d_arc(C2D *c, double x, double y, double r, double a0, double a1, int ccw);
void c2d_arc_to(C2D *c, double x1, double y1, double x2, double y2, double r);
void c2d_ellipse(C2D *c, double x, double y, double rx, double ry, double rot, double a0, double a1, int ccw);
void c2d_rect(C2D *c, double x, double y, double w, double h);
void c2d_close_path(C2D *c);

void c2d_fill(C2D *c);                        /* nonzero */
void c2d_fill_rule(C2D *c, C2DRule rule);     /* fill('evenodd') */
void c2d_stroke(C2D *c);
void c2d_clip(C2D *c);
void c2d_clip_rule(C2D *c, C2DRule rule);

void c2d_fill_rect(C2D *c, double x, double y, double w, double h);
void c2d_stroke_rect(C2D *c, double x, double y, double w, double h);
void c2d_clear_rect(C2D *c, double x, double y, double w, double h);

/* Path2D: points are kept untransformed and transformed when drawn. */
C2DPath *c2d_path_new(void);
void c2d_path_free(C2DPath *p);
void c2d_path_reset(C2DPath *p);              /* = new Path2D() again, keeps memory */
void c2d_path_move_to(C2DPath *p, double x, double y);
void c2d_path_line_to(C2DPath *p, double x, double y);
void c2d_path_quadratic_curve_to(C2DPath *p, double cx, double cy, double x, double y);
void c2d_path_bezier_curve_to(C2DPath *p, double c1x, double c1y, double c2x, double c2y, double x, double y);
void c2d_path_arc(C2DPath *p, double x, double y, double r, double a0, double a1, int ccw);
void c2d_path_arc_to(C2DPath *p, double x1, double y1, double x2, double y2, double r);
void c2d_path_ellipse(C2DPath *p, double x, double y, double rx, double ry, double rot, double a0, double a1, int ccw);
void c2d_path_rect(C2DPath *p, double x, double y, double w, double h);
void c2d_path_close(C2DPath *p);
void c2d_fill_path(C2D *c, const C2DPath *p, C2DRule rule);
void c2d_stroke_path(C2D *c, const C2DPath *p);
void c2d_clip_path(C2D *c, const C2DPath *p, C2DRule rule);

/* ──────────────────────────────── images ───────────────────────────────── */
/* drawImage(src, dx, dy) — src drawn at its pixel size in user units. */
void c2d_draw_image(C2D *c, C2D *src, double dx, double dy);
/* drawImage(src, dx, dy, dw, dh) */
void c2d_draw_image_scaled(C2D *c, C2D *src, double dx, double dy, double dw, double dh);
/* drawImage(src, sx, sy, sw, sh, dx, dy, dw, dh) — s* in src pixels. */
void c2d_draw_image_sub(C2D *c, C2D *src, double sx, double sy, double sw, double sh,
                        double dx, double dy, double dw, double dh);
/* putImageData: `rgba` is w×h non-premultiplied RGBA8 rows, top row first
 * (ImageData.data). Device pixels; ignores transform, alpha, composite, clip. */
void c2d_put_image_data(C2D *c, const uint8_t *rgba, int w, int h, int dx, int dy);

/* Gaussian blur of the whole canvas in place (sigma in device pixels). */
void c2d_blur(C2D *c, double sigma);

#endif
