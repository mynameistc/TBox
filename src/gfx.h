#pragma once
#include <SDL.h>
#include <stdbool.h>

#define SCREEN_W 640
#define SCREEN_H 480

typedef unsigned int rgba;   /* 0xRRGGBBAA */

#define ALIGN_LEFT   0
#define ALIGN_CENTER 1
#define ALIGN_RIGHT  2

extern SDL_Renderer *R;

bool gfx_init(void);
void gfx_present(void);
void gfx_clear(void);

SDL_Texture *gfx_texture(SDL_Surface *s);   /* does not free s */
void gfx_rect(float x, float y, float w, float h, rgba c);
void gfx_round_rect(float x, float y, float w, float h, int r, rgba top, rgba bottom);
void gfx_circle(float cx, float cy, float r, rgba c);
void gfx_image(SDL_Texture *t, float x, float y, float w, float h, unsigned char shade, unsigned char alpha);
void gfx_background(void);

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
