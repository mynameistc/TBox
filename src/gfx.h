#pragma once
#include <SDL.h>
#include <stdbool.h>

/* TBox draws on a 480-line canvas: 640 wide, or 854 for widescreen. It's
 * scaled to whatever the TV gets: 480i/p, 720p or 1080i. */
extern int SCREEN_W, SCREEN_H;
#define OX ((SCREEN_W - 640) / 2)   /* shifts 4:3 layouts to the middle */
#define OY ((SCREEN_H - 480) / 2)   /* and 480-line layouts down, on a 540-line canvas */

enum { RES_AUTO, RES_480, RES_720P, RES_1080I, RES_COUNT };
extern const char *const RES_NAMES[];

typedef unsigned int rgba;   /* 0xRRGGBBAA */

#define ALIGN_LEFT   0
#define ALIGN_CENTER 1
#define ALIGN_RIGHT  2

/* a picture ready to draw; w and h are its size in layout units */
typedef struct Tex Tex;

/* software: SDL's software renderer on the CPU (the fallback); otherwise the GPU */
bool gfx_init(int res, bool software);
bool gfx_fast(void);
void gfx_shutdown(void);
void gfx_trim(void);   /* frees cached text and shapes not in use this frame */
void gfx_set_offset(int x, int y);   /* screen position, in layout units */            /* before starting another program */                 /* true on the GPU: no need for shortcuts like snapshots */
const char *gfx_mode_name(void);   /* "1080i", "720p", "480p" ... */
void gfx_present(void);
void gfx_clear(void);

Tex *gfx_texture(SDL_Surface *s);   /* does not free s */
void gfx_tex_free(Tex *t);
void gfx_tex_blend(Tex *t, bool blend);   /* software renderer: skip blending for opaque pictures */
void gfx_rect(float x, float y, float w, float h, rgba c);
void gfx_round_rect(float x, float y, float w, float h, int r, rgba top, rgba bottom);
void gfx_circle(float cx, float cy, float r, rgba c);
void gfx_image(Tex *t, float x, float y, float w, float h, unsigned char shade, unsigned char alpha);
void gfx_background(void);
/* a darkened copy of what's on screen, drawn behind menus so the games
   behind them aren't redrawn every frame */
void gfx_snapshot(void);
void gfx_draw_snapshot(void);

/* text, drawn with Liberation Sans Bold */
void text_frame(void);
float text_width(const char *s, int size);
void text_draw(float x, float y, const char *s, int size, rgba c, int align);
void text_draw_fit(float x, float y, const char *s, int size, rgba c, int align, float max_w);
int text_draw_wrapped(float x, float y, const char *s, int size, rgba c, float max_w, int max_lines);
int text_wrap_count(const char *s, int size, float max_w, bool *word_too_wide);

/* surfaces */
SDL_Surface *surf_scale(SDL_Surface *src, int w, int h);   /* box filter, ARGB8888 out */
SDL_Surface *surf_reflection(SDL_Surface *src, int h);
