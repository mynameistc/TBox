#pragma once
#include <stdbool.h>
#include <SDL.h>

/* Drawing with the Xbox's graphics chip (NV2A) through pbkit: textured quads
 * with a colour tint and alpha blending, drawn into a back buffer that's
 * swapped in at vertical blank, so there's no tearing. */

typedef struct GpuTex GpuTex;

/* out_w/out_h: the video mode already set with XVideoSetMode; bpp 16 or 32 */
bool gpu_init(int out_w, int out_h, int bpp);
void gpu_frame_end(void);
void gpu_shutdown(void);
void gpu_set_offset(float x, float y);   /* moves the whole picture, in pixels */       /* show what was drawn at the next vblank, start the next frame */

GpuTex *gpu_tex_create(SDL_Surface *s);   /* any format; copied into video memory */
void gpu_tex_free(GpuTex *t);             /* freed once the GPU is done with it */
void gpu_tex_free_now(GpuTex *t);         /* only for textures not drawn this frame */
int gpu_tex_w(const GpuTex *t);
int gpu_tex_h(const GpuTex *t);

/* x, y, w, h in screen pixels; color 0xRRGGBBAA tints the texture (NULL = plain colour) */
void gpu_quad(GpuTex *t, float x, float y, float w, float h, unsigned color);
