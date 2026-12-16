/* TBox's GPU renderer, on pbkit (see gpu.h) */
#include "gpu.h"
#include <pbkit/pbkit.h>
#include <pbkit/pbkit_framebuffer.h>
#include <pbkit/nv_regs.h>
#include <hal/video.h>
#include <xboxkrnl/xboxkrnl.h>
#include <windows.h>
#include <string.h>
#include <stdlib.h>
#include <strings.h>

#define MASK(mask, val) (((val) << (ffs(mask) - 1)) & (mask))
#define MAXRAM 0x03FFAFFF

struct GpuTex {
	void *mem;       /* contiguous, write-combined video memory */
	int w, h, pitch;
};

static int out_w, out_h;
static GpuTex *white;
static GpuTex *bound;
static float off_x, off_y;

void gpu_set_offset(float x, float y) { off_x = x; off_y = y; }

/* textures freed during a frame are released after the GPU finishes it */
#define MAX_DEFER 512
static GpuTex *deferred[MAX_DEFER];
static int n_deferred;

static void load_shaders(void) {
	uint32_t *p;
	static const uint32_t vs_program[] = {
#include "vs.inl"
	};
	p = pb_begin();
	p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_START, 0);
	p = pb_push1(p, NV097_SET_TRANSFORM_EXECUTION_MODE,
	             MASK(NV097_SET_TRANSFORM_EXECUTION_MODE_MODE, NV097_SET_TRANSFORM_EXECUTION_MODE_MODE_PROGRAM)
	             | MASK(NV097_SET_TRANSFORM_EXECUTION_MODE_RANGE_MODE, NV097_SET_TRANSFORM_EXECUTION_MODE_RANGE_MODE_PRIV));
	p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_CXT_WRITE_EN, 0);
	pb_end(p);

	p = pb_begin();
	p = pb_push1(p, NV097_SET_TRANSFORM_PROGRAM_LOAD, 0);
	pb_end(p);
	for (unsigned i = 0; i < sizeof(vs_program) / 16; i++) {
		p = pb_begin();
		pb_push(p++, NV097_SET_TRANSFORM_PROGRAM, 4);
		memcpy(p, &vs_program[i * 4], 4 * 4);
		p += 4;
		pb_end(p);
	}

	p = pb_begin();
#include "ps.inl"
	pb_end(p);
}

/* the state TBox draws with, set at the start of every frame (pbkit changes
   some of it when it switches buffers) */
static void frame_state(void) {
	uint32_t *p = pb_begin();
	p = pb_push1(p, NV097_SET_DEPTH_TEST_ENABLE, 0);
	p = pb_push1(p, NV097_SET_DEPTH_MASK, 0);
	p = pb_push1(p, NV097_SET_STENCIL_TEST_ENABLE, 0);
	p = pb_push1(p, NV097_SET_CULL_FACE_ENABLE, 0);
	p = pb_push1(p, NV097_SET_ALPHA_TEST_ENABLE, 0);
	p = pb_push1(p, NV097_SET_BLEND_ENABLE, 1);
	p = pb_push1(p, NV097_SET_BLEND_FUNC_SFACTOR, NV097_SET_BLEND_FUNC_SFACTOR_V_SRC_ALPHA);
	p = pb_push1(p, NV097_SET_BLEND_FUNC_DFACTOR, NV097_SET_BLEND_FUNC_DFACTOR_V_ONE_MINUS_SRC_ALPHA);
	p = pb_push1(p, NV097_SET_DITHER_ENABLE, 1);
	pb_end(p);

	/* vertex shader constants: c[96] = scale/offset (layout is already in
	   pixels here, so 1,1,0,0), c[97] = the 1,1 the shader uses for z and w */
	p = pb_begin();
	p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_VP_UPLOAD_CONST_ID, 96);
	float c0[4] = { 1, 1, off_x, off_y }, c1[4] = { 1, 1, 0, 0 };
	pb_push(p++, NV20_TCL_PRIMITIVE_3D_VP_UPLOAD_CONST_X, 4);
	memcpy(p, c0, 16);
	p += 4;
	pb_push(p++, NV20_TCL_PRIMITIVE_3D_VP_UPLOAD_CONST_X, 4);
	memcpy(p, c1, 16);
	p += 4;
	/* no vertex arrays: vertices are sent one by one */
	pb_push(p++, NV097_SET_VERTEX_DATA_ARRAY_FORMAT, 16);
	for (int i = 0; i < 16; i++) *(p++) = 2;
	pb_end(p);

	/* texture stages 1-3 off */
	p = pb_begin();
	for (int s = 1; s < 4; s++) {
		p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_ENABLE(s), 0x0003ffc0);
		p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_WRAP(s), 0x00030303);
		p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_FILTER(s), 0x02022000);
	}
	pb_end(p);
	bound = NULL;
}

static void frame_begin(void) {
	pb_wait_for_vbl();
	pb_reset();
	pb_target_back_buffer();
	/* no depth clear: TBox never uses the depth buffer, and with 16-bit
	   colour (1080i) clearing it trips the GPU's "zeta buffer limit" error */
	pb_fill(0, 0, out_w, out_h, 0xff000000);
	frame_state();
}

bool gpu_init(int w, int h, int bpp) {
	out_w = w;
	out_h = h;
	if (bpp == 16) pb_set_color_format(NV097_SET_SURFACE_FORMAT_COLOR_LE_R5G6B5, false);
	if (pb_init()) return false;
	pb_show_front_screen();
	/* pbkit draws into its own buffers now; the one XVideoSetMode made is
	   no longer shown, and at 1080i it's 8 MB worth having back */
	unsigned char *old = XVideoGetFB();
	if (old) MmFreeContiguousMemory(old);
	load_shaders();
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, 16, 1, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s) return false;
	SDL_FillRect(s, NULL, 0xFFFFFFFF);
	white = gpu_tex_create(s);
	SDL_FreeSurface(s);
	if (!white) return false;
	frame_begin();
	return true;
}

void gpu_frame_end(void) {
	while (pb_busy()) {}
	while (pb_finished()) {}
	/* the GPU is done with this frame: release textures dropped during it */
	for (int i = 0; i < n_deferred; i++) {
		MmFreeContiguousMemory(deferred[i]->mem);
		free(deferred[i]);
	}
	n_deferred = 0;
	frame_begin();
}

void gpu_shutdown(void) {
	while (pb_busy()) {}
	pb_kill();
}

GpuTex *gpu_tex_create(SDL_Surface *src) {
	if (!src || src->w <= 0 || src->h <= 0 || src->w > 4096 || src->h > 4096) return NULL;
	SDL_Surface *s = src->format->format == SDL_PIXELFORMAT_ARGB8888 ? src : SDL_ConvertSurfaceFormat(src, SDL_PIXELFORMAT_ARGB8888, 0);
	if (!s) return NULL;
	GpuTex *t = calloc(1, sizeof(GpuTex));
	if (!t) { if (s != src) SDL_FreeSurface(s); return NULL; }
	t->w = s->w;
	t->h = s->h;
	t->pitch = (s->w * 4 + 63) & ~63;   /* the GPU wants 64-byte rows */
	t->mem = MmAllocateContiguousMemoryEx(t->pitch * t->h, 0, MAXRAM, 0, PAGE_READWRITE | PAGE_WRITECOMBINE);
	if (!t->mem) { free(t); if (s != src) SDL_FreeSurface(s); return NULL; }
	for (int y = 0; y < t->h; y++)
		memcpy((Uint8 *)t->mem + y * t->pitch, (Uint8 *)s->pixels + y * s->pitch, s->w * 4);
	if (s != src) SDL_FreeSurface(s);
	return t;
}

void gpu_tex_free(GpuTex *t) {
	if (!t) return;
	if (bound == t) bound = NULL;
	if (n_deferred < MAX_DEFER) { deferred[n_deferred++] = t; return; }
	/* list full (shouldn't happen): wait for the GPU, then free everything */
	while (pb_busy()) {}
	for (int i = 0; i < n_deferred; i++) { MmFreeContiguousMemory(deferred[i]->mem); free(deferred[i]); }
	n_deferred = 0;
	MmFreeContiguousMemory(t->mem);
	free(t);
}

void gpu_tex_free_now(GpuTex *t) {
	if (!t) return;
	if (bound == t) bound = NULL;
	MmFreeContiguousMemory(t->mem);
	free(t);
}

int gpu_tex_w(const GpuTex *t) { return t ? t->w : 0; }
int gpu_tex_h(const GpuTex *t) { return t ? t->h : 0; }

static void bind(GpuTex *t) {
	if (t == bound) return;
	uint32_t *p = pb_begin();
	/* linear A8R8G8B8, one level (same set-up as nxdk's mesh sample) */
	p = pb_push2(p, NV20_TCL_PRIMITIVE_3D_TX_OFFSET(0), (DWORD)t->mem & 0x03ffffff, 0x0001122a);
	p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_NPOT_PITCH(0), t->pitch << 16);
	p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_NPOT_SIZE(0), (t->w << 16) | t->h);
	p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_WRAP(0), 0x00030303);
	p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_ENABLE(0), 0x4003ffc0);
	p = pb_push1(p, NV20_TCL_PRIMITIVE_3D_TX_FILTER(0), 0x04074000);
	pb_end(p);
	bound = t;
}

static uint32_t *vertex(uint32_t *p, float x, float y, float u, float v, const float col[4]) {
	p = pb_push4f(p, NV097_SET_VERTEX_DATA4F_M + 3 * 16, col[0], col[1], col[2], col[3]);   /* diffuse */
	p = pb_push2f(p, NV097_SET_VERTEX_DATA2F_M + 9 * 8, u, v);                                /* texcoord 0 */
	p = pb_push4f(p, NV097_SET_VERTEX_DATA4F_M + 0 * 16, x, y, 0, 1);                         /* position: emits */
	return p;
}

void gpu_quad(GpuTex *t, float x, float y, float w, float h, unsigned color) {
	if (w <= 0 || h <= 0) return;
	if (!t) t = white;
	bind(t);
	float col[4] = { (color >> 24 & 255) / 255.f, (color >> 16 & 255) / 255.f, (color >> 8 & 255) / 255.f, (color & 255) / 255.f };
	/* whole pixels keep text sharp */
	x = (float)(int)(x + 0.5f);
	y = (float)(int)(y + 0.5f);
	float u1 = (float)t->w, v1 = (float)t->h;
	uint32_t *p = pb_begin();
	p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_QUADS);
	p = vertex(p, x, y, 0, 0, col);
	p = vertex(p, x + w, y, u1, 0, col);
	p = vertex(p, x + w, y + h, u1, v1, col);
	p = vertex(p, x, y + h, 0, v1, col);
	p = pb_push1(p, NV097_SET_BEGIN_END, NV097_SET_BEGIN_END_OP_END);
	pb_end(p);
}
