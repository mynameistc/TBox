#include "gfx.h"
#include <SDL_ttf.h>
#include <hal/video.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include "gpu.h"

extern unsigned char font_ttf[];
extern unsigned int font_ttf_len;

static SDL_Renderer *R;
int SCREEN_W = 640, SCREEN_H = 480;
static bool use_gpu;
static float sx = 1, sy = 1;    /* screen pixels per layout unit (GPU) */

struct Tex {
	SDL_Texture *sw;
	GpuTex *gpu;
	float w, h;         /* layout units */
	bool blend;
};
const char *const RES_NAMES[] = { "Automatic (best your Xbox allows)", "480i / 480p", "720p", "1080i" };
static SDL_Surface *canvas;
static Tex *bg_tex;
static int out_w, out_h;
static int *xmap, *ymap;
static Uint32 *row_buf;
static char mode_name[32];
static Tex *snap_tex;
static bool double_scale;   /* 1080i: the 960x540 canvas doubled exactly */

#define CR(c) ((int)((c) >> 24 & 0xFF))
#define CG(c) ((int)((c) >> 16 & 0xFF))
#define CB(c) ((int)((c) >> 8 & 0xFF))
#define CA(c) ((int)((c) & 0xFF))

const char *gfx_mode_name(void) { return mode_name; }

bool gfx_fast(void) { return use_gpu; }

static bool try_gpu(void);

static void set_mode_name(DWORD enc, bool wide) {
	if (out_h == 1080) snprintf(mode_name, sizeof(mode_name), "1080i");
	else if (out_h == 720) snprintf(mode_name, sizeof(mode_name), "720p");
	else snprintf(mode_name, sizeof(mode_name), "%s%s", (enc & VIDEO_MODE_480P) ? "480p" : "480i", wide ? " wide" : "");
}

static bool init_gpu(int res) {
	/* best first. Automatic picks 1080i (the Xbox's 720p timing came out
	   shifted on a real setup, 1080i didn't), in full 32-bit colour, with
	   16-bit and then 720p only as fallbacks if memory runs short. */
	static const int modes[][3] = { { 1280, 720, 32 }, { 1920, 1080, 32 }, { 1920, 1080, 16 }, { 640, 480, 32 } };
	int order[4] = { 0, 1, 2, 3 };
	int count = 4;
	if (res == RES_1080I || res == RES_AUTO) { order[0] = 1; order[1] = 2; order[2] = 0; order[3] = 3; }
	else if (res == RES_480) { order[0] = 3; count = 1; }
	else if (res == RES_720P) { order[1] = 3; count = 2; }
	for (int i = 0; i < count; i++) {
		const int *m = modes[order[i]];
		if (!XVideoSetMode(m[0], m[1], m[2], REFRESH_DEFAULT)) continue;
		if (try_gpu()) return true;
	}
	return false;
}

static bool try_gpu(void) {
	VIDEO_MODE vm = XVideoGetMode();
	out_w = vm.width;
	out_h = vm.height;
	DWORD enc = XVideoGetEncoderSettings();
	bool wide = out_h >= 720 || (enc & VIDEO_WIDESCREEN);
	SCREEN_W = wide ? 854 : 640;
	SCREEN_H = 480;
	sx = (float)out_w / SCREEN_W;
	sy = (float)out_h / SCREEN_H;
	set_mode_name(enc, wide);
	if (vm.bpp == 16) snprintf(mode_name + strlen(mode_name), sizeof(mode_name) - strlen(mode_name), " 16-bit");
	if (SDL_Init(SDL_INIT_GAMECONTROLLER) < 0) return false;
	return gpu_init(out_w, out_h, vm.bpp);
}

bool gfx_init(int res, bool software) {
	if (!software && init_gpu(res)) {
		use_gpu = true;
		return TTF_Init() >= 0;
	}
	use_gpu = false;
	sx = sy = 1;
	/* the modes to try, best first; the Xbox only offers the ones its video
	   settings (and AV cable) allow */
	static const int modes[][2] = { { 1920, 1080 }, { 1280, 720 }, { 640, 480 } };
	int first = res == RES_1080I ? 0 : res == RES_720P ? 1 : res == RES_480 ? 2 : 0;
	bool set = false;
	for (int i = first; i < 3 && !set; i++) set = XVideoSetMode(modes[i][0], modes[i][1], 32, REFRESH_DEFAULT);
	if (!set) XVideoSetMode(640, 480, 32, REFRESH_DEFAULT);
	VIDEO_MODE vm = XVideoGetMode();
	out_w = vm.width;
	out_h = vm.height;
	DWORD enc = XVideoGetEncoderSettings();
	bool hd = out_h >= 720, wide = hd || (enc & VIDEO_WIDESCREEN);
	SCREEN_W = wide ? 854 : 640;
	SCREEN_H = 480;
	if (out_w == 1920 && out_h == 1080) { SCREEN_W = 960; SCREEN_H = 540; double_scale = true; }
	set_mode_name(enc, wide);

	if (SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMECONTROLLER) < 0) return false;
	canvas = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!canvas) return false;
	R = SDL_CreateSoftwareRenderer(canvas);
	if (!R) return false;
	/* nearest-neighbour maps from the TV's pixels back to the canvas */
	xmap = malloc(out_w * sizeof(int));
	ymap = malloc(out_h * sizeof(int));
	row_buf = malloc(out_w * 4);
	if (!xmap || !ymap || !row_buf) return false;
	for (int x = 0; x < out_w; x++) xmap[x] = x * SCREEN_W / out_w;
	for (int y = 0; y < out_h; y++) ymap[y] = y * SCREEN_H / out_h;
	if (TTF_Init() < 0) return false;
	return true;
}

void gfx_clear(void) {
	if (use_gpu) { gpu_quad(NULL, 0, 0, out_w, out_h, 0x000000FF); return; }
	SDL_SetRenderDrawColor(R, 0, 0, 0, 255);
	SDL_RenderClear(R);
}

void gfx_present(void) {
	if (use_gpu) { gpu_frame_end(); return; }
	SDL_RenderPresent(R);
	XVideoWaitForVBlank();
	Uint8 *fb = (Uint8 *)XVideoGetFB();
	const Uint8 *src = canvas->pixels;
	int spitch = canvas->pitch, dpitch = out_w * 4;
	if (out_w == SCREEN_W && out_h == SCREEN_H) {
		for (int y = 0; y < out_h; y++) memcpy(fb + y * dpitch, src + y * spitch, out_w * 4);
	} else if (double_scale) {
		for (int y = 0; y < SCREEN_H; y++) {
			const Uint32 *s = (const Uint32 *)(src + y * spitch);
			for (int x = 0; x < SCREEN_W; x++) row_buf[2 * x] = row_buf[2 * x + 1] = s[x];
			memcpy(fb + (2 * y) * dpitch, row_buf, out_w * 4);
			memcpy(fb + (2 * y + 1) * dpitch, row_buf, out_w * 4);
		}
	} else {
		/* each canvas row is scaled once into a normal buffer, then copied to
		   every TV row it covers (reading back the framebuffer is slow) */
		int last = -1;
		for (int y = 0; y < out_h; y++) {
			int sy = ymap[y];
			if (sy != last) {
				const Uint32 *s = (const Uint32 *)(src + sy * spitch);
				if (out_w == SCREEN_W) memcpy(row_buf, s, out_w * 4);
				else for (int x = 0; x < out_w; x++) row_buf[x] = s[xmap[x]];
				last = sy;
			}
			memcpy(fb + y * dpitch, row_buf, out_w * 4);
		}
	}
	XVideoFlushFB();
}

static int trim_caches(void);
static unsigned long text_bytes;   /* video memory held by the text cache (GPU) */
#define TEXT_BUDGET (3u * 1024 * 1024)

Tex *gfx_texture(SDL_Surface *s) {
	if (!s) return NULL;
	Tex *t = calloc(1, sizeof(Tex));
	if (!t) return NULL;
	t->w = s->w;
	t->h = s->h;
	t->blend = true;
	if (use_gpu) {
		t->gpu = gpu_tex_create(s);
		/* out of video memory: drop cached text and shapes not on screen this frame, and try again */
		if (!t->gpu && trim_caches()) t->gpu = gpu_tex_create(s);
	}
	else {
		t->sw = SDL_CreateTextureFromSurface(R, s);
		if (t->sw) SDL_SetTextureBlendMode(t->sw, SDL_BLENDMODE_BLEND);
	}
	if (!t->sw && !t->gpu) { free(t); return NULL; }
	return t;
}

void gfx_tex_free(Tex *t) {
	if (!t) return;
	if (t->sw) SDL_DestroyTexture(t->sw);
	if (t->gpu) gpu_tex_free(t->gpu);
	free(t);
}

void gfx_tex_blend(Tex *t, bool blend) { if (t) t->blend = blend; }

/* for textures not drawn this frame: the memory comes back at once */
static void tex_free_now(Tex *t) {
	if (!t) return;
	if (t->sw) SDL_DestroyTexture(t->sw);
	if (t->gpu) gpu_tex_free_now(t->gpu);
	free(t);
}

void gfx_shutdown(void) { if (use_gpu) gpu_shutdown(); }

void gfx_set_offset(int x, int y) { if (use_gpu) gpu_set_offset(x * sx, y * sy); }

/* draws t at layout position and size, tinted */
static void draw_tex(Tex *t, float x, float y, float w, float h, rgba c) {
	if (!t || w <= 0 || h <= 0) return;
	if (use_gpu) { gpu_quad(t->gpu, x * sx, y * sy, w * sx, h * sy, c); return; }
	SDL_SetTextureBlendMode(t->sw, (t->blend || CA(c) < 255) ? SDL_BLENDMODE_BLEND : SDL_BLENDMODE_NONE);
	SDL_SetTextureColorMod(t->sw, CR(c), CG(c), CB(c));
	SDL_SetTextureAlphaMod(t->sw, CA(c));
	SDL_Rect d = { (int)x, (int)y, (int)(w + 0.5f), (int)(h + 0.5f) };
	SDL_RenderCopy(R, t->sw, NULL, &d);
}

void gfx_rect(float x, float y, float w, float h, rgba c) {
	if (use_gpu) { if (w > 0 && h > 0) gpu_quad(NULL, x * sx, y * sy, w * sx, h * sy, c); return; }
	SDL_SetRenderDrawBlendMode(R, CA(c) == 255 ? SDL_BLENDMODE_NONE : SDL_BLENDMODE_BLEND);
	SDL_SetRenderDrawColor(R, CR(c), CG(c), CB(c), CA(c));
	SDL_Rect r = { (int)x, (int)y, (int)(w + 0.5f), (int)(h + 0.5f) };
	SDL_RenderFillRect(R, &r);
}

/* ---- rounded rectangles: drawn once into a texture and kept ---- */

typedef struct { int w, h, r; rgba top, bot; Tex *t; unsigned last; } RR;
#define RR_MAX 64
static RR rr_cache[RR_MAX];
static unsigned frame_no = 0;

static SDL_Surface *make_round(int w, int h, int r, rgba top, rgba bot) {
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s) return NULL;
	Uint32 *px = s->pixels;
	int pitch = s->pitch / 4;
	if (r * 2 > w) r = w / 2;
	if (r * 2 > h) r = h / 2;
	for (int y = 0; y < h; y++) {
		float t = h > 1 ? (float)y / (h - 1) : 0;
		int cr = CR(top) + (int)((CR(bot) - (int)CR(top)) * t);
		int cg = CG(top) + (int)((CG(bot) - (int)CG(top)) * t);
		int cb = CB(top) + (int)((CB(bot) - (int)CB(top)) * t);
		int ca = CA(top) + (int)((CA(bot) - (int)CA(top)) * t);
		for (int x = 0; x < w; x++) {
			float cov = 1;
			float dx = 0, dy = 0;
			if (x < r) dx = r - x - 0.5f; else if (x >= w - r) dx = x - (w - r) + 0.5f;
			if (y < r) dy = r - y - 0.5f; else if (y >= h - r) dy = y - (h - r) + 0.5f;
			if (dx > 0 && dy > 0) {
				float d = sqrtf(dx * dx + dy * dy);
				cov = r - d + 0.5f;
				if (cov < 0) cov = 0; if (cov > 1) cov = 1;
			}
			int a = (int)(ca * cov);
			px[y * pitch + x] = (Uint32)a << 24 | cr << 16 | cg << 8 | cb;
		}
	}
	return s;
}

void gfx_round_rect(float x, float y, float w, float h, int r, rgba top, rgba bot) {
	int iw = (int)(w + 0.5f), ih = (int)(h + 0.5f);
	if (iw <= 0 || ih <= 0) return;
	RR *hit = NULL, *slot = NULL;
	for (int i = 0; i < RR_MAX; i++) {
		RR *e = &rr_cache[i];
		if (e->t && e->w == iw && e->h == ih && e->r == r && e->top == top && e->bot == bot) { hit = e; break; }
		if (!e->t) { if (!slot || slot->t) slot = e; }
		else if (!slot || (slot->t && e->last < slot->last)) slot = e;
	}
	if (!hit) {
		if (slot->t) gfx_tex_free(slot->t);
		slot->t = NULL;
		/* made at layout size (the GPU scales it smoothly): screen-sized
		   copies of big panels would use a lot of memory */
		SDL_Surface *s = make_round(iw, ih, r, top, bot);
		slot->t = gfx_texture(s);
		SDL_FreeSurface(s);
		if (!slot->t) return;
		slot->w = iw; slot->h = ih; slot->r = r; slot->top = top; slot->bot = bot;
		hit = slot;
	}
	hit->last = frame_no;
	draw_tex(hit->t, (int)x, (int)y, iw, ih, 0xFFFFFFFF);
}

void gfx_circle(float cx, float cy, float r, rgba c) {
	gfx_round_rect(cx - r, cy - r, r * 2, r * 2, (int)r, c, c);
}

void gfx_image(Tex *t, float x, float y, float w, float h, unsigned char shade, unsigned char alpha) {
	draw_tex(t, x, y, w, h, (rgba)shade << 24 | (rgba)shade << 16 | (rgba)shade << 8 | alpha);
}

/* dark green-black gradient with a soft glow, made once */
void gfx_background(void) {
	if (!bg_tex) {
		SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ARGB8888);
		Uint32 *px = s->pixels;
		for (int y = 0; y < SCREEN_H; y++)
			for (int x = 0; x < SCREEN_W; x++) {
				float t = (float)y / SCREEN_H;
				float dx = (x - SCREEN_W * 0.5f) / (SCREEN_W * 0.6f), dy = (y - SCREEN_H * 0.42f) / (SCREEN_H * 0.55f);
				float g = 1 - (dx * dx + dy * dy);
				if (g < 0) g = 0;
				int r = (int)(8 + 6 * t + 10 * g);
				int gg = (int)(14 + 4 * t + 46 * g);
				int b = (int)(12 + 6 * t + 14 * g);
				/* a little dither keeps the gradient from banding */
				int n = ((x * 7 + y * 13) ^ (x * y)) & 3;
				gg += n - 1;
				if (gg < 0) gg = 0;
				px[y * (s->pitch / 4) + x] = 0xFF000000u | r << 16 | gg << 8 | b;
			}
		bg_tex = gfx_texture(s);
		SDL_FreeSurface(s);
		gfx_tex_blend(bg_tex, false);
	}
	draw_tex(bg_tex, 0, 0, SCREEN_W, SCREEN_H, 0xFFFFFFFF);
}

void gfx_snapshot(void) {
	if (use_gpu) return;
	if (snap_tex) gfx_tex_free(snap_tex);
	snap_tex = NULL;
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, SCREEN_W, SCREEN_H, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s) return;
	for (int y = 0; y < SCREEN_H; y++) {
		const Uint32 *a = (const Uint32 *)((Uint8 *)canvas->pixels + y * canvas->pitch);
		Uint32 *b = (Uint32 *)((Uint8 *)s->pixels + y * s->pitch);
		for (int x = 0; x < SCREEN_W; x++) {
			Uint32 p = a[x];
			/* about a quarter brightness, nudged toward the theme's dark green */
			b[x] = 0xFF000000u | (((p >> 16 & 255) * 60 >> 8) + 4) << 16 | (((p >> 8 & 255) * 60 >> 8) + 7) << 8 | (((p & 255) * 60 >> 8) + 5);
		}
	}
	snap_tex = gfx_texture(s);
	SDL_FreeSurface(s);
	gfx_tex_blend(snap_tex, false);
}

void gfx_draw_snapshot(void) {
	if (snap_tex) draw_tex(snap_tex, 0, 0, SCREEN_W, SCREEN_H, 0xFFFFFFFF);
	else gfx_rect(0, 0, SCREEN_W, SCREEN_H, 0x060A08FF);
}

/* ---- text ---- */

#define KEY_MAX 160
#define TEXT_CACHE 256
typedef struct { char key[KEY_MAX]; int size; Tex *t; float w, h; unsigned last; unsigned long bytes; } TE;
static TE tcache[TEXT_CACHE];
static TTF_Font *fonts[160];

void text_frame(void) { frame_no++; }

static TTF_Font *font(int size) {
	if (size < 6) size = 6;
	if (size > 159) size = 159;
	if (!fonts[size]) fonts[size] = TTF_OpenFontRW(SDL_RWFromConstMem(font_ttf, font_ttf_len), 1, size);
	return fonts[size];
}

static TE *render(const char *s, int size) {
	if (!s || !*s) return NULL;
	TE *slot = NULL;
	for (int i = 0; i < TEXT_CACHE; i++) {
		TE *e = &tcache[i];
		if (e->t && e->size == size && !strncmp(e->key, s, KEY_MAX - 1)) { e->last = frame_no; return e; }
		if (!e->t) { if (!slot || slot->t) slot = e; }
		else if (!slot || (slot->t && e->last < slot->last)) slot = e;
	}
	if (slot->t) {
		if (slot->last == frame_no) return NULL;
		gfx_tex_free(slot->t);
		slot->t = NULL;
		text_bytes -= slot->bytes;
		slot->bytes = 0;
	}
	/* on the GPU, text is drawn at the screen's own resolution */
	TTF_Font *f = font((int)(size * sy + 0.5f));
	if (!f) return NULL;
	SDL_Color white = { 255, 255, 255, 255 };
	SDL_Surface *surf = TTF_RenderUTF8_Blended(f, s, white);
	if (!surf) return NULL;
	/* keep the text cache within its video memory budget */
	unsigned long need = (unsigned long)((surf->w * 4 + 63) & ~63) * surf->h;
	if (use_gpu)
		while (text_bytes + need > TEXT_BUDGET) {
			TE *old = NULL;
			for (int i = 0; i < TEXT_CACHE; i++)
				if (tcache[i].t && tcache[i].last != frame_no && (!old || tcache[i].last < old->last)) old = &tcache[i];
			if (!old) break;
			gfx_tex_free(old->t);
			old->t = NULL;
			text_bytes -= old->bytes;
			old->bytes = 0;
		}
	slot->t = gfx_texture(surf);
	slot->w = surf->w / sy;
	slot->h = surf->h / sy;
	if (slot->t) { slot->bytes = use_gpu ? need : 0; text_bytes += slot->bytes; }
	SDL_FreeSurface(surf);
	if (!slot->t) return NULL;
	strncpy(slot->key, s, KEY_MAX - 1);
	slot->key[KEY_MAX - 1] = 0;
	slot->size = size;
	slot->last = frame_no;
	return slot;
}

float text_width(const char *s, int size) {
	TE *e = render(s, size);
	return e ? e->w : 0;
}

static void draw_entry(TE *e, float x, float y, float sc, rgba c, int align) {
	float w = e->w * sc, h = e->h * sc;
	if (align == ALIGN_CENTER) x -= w / 2;
	else if (align == ALIGN_RIGHT) x -= w;
	if (!use_gpu) { x = (int)x; y = (int)y; }
	draw_tex(e->t, x, y, w, h, c);
}

void text_draw(float x, float y, const char *s, int size, rgba c, int align) {
	TE *e = render(s, size);
	if (e) draw_entry(e, x, y, 1, c, align);
}

void text_draw_fit(float x, float y, const char *s, int size, rgba c, int align, float max_w) {
	TE *e = render(s, size);
	if (!e) return;
	if (e->w <= max_w) { draw_entry(e, x, y, 1, c, align); return; }
	/* a little too wide: a smaller font keeps it crisp */
	for (int sz = size - 1; sz >= size * 0.8f; sz--) {
		TE *f = render(s, sz);
		if (f && f->w <= max_w) { draw_entry(f, x, y + (size - sz) * 0.5f, 1, c, align); return; }
	}
	char buf[KEY_MAX];
	strncpy(buf, s, KEY_MAX - 4);
	buf[KEY_MAX - 4] = 0;
	int n = strlen(buf);
	while (n > 1) {
		n--;
		while (n > 1 && buf[n - 1] == ' ') n--;
		buf[n] = 0;
		char tmp[KEY_MAX];
		snprintf(tmp, sizeof(tmp), "%s...", buf);
		if (text_width(tmp, size) <= max_w) { text_draw(x, y, tmp, size, c, align); return; }
		if (n > 12) n -= 2;
	}
}

int text_wrap_count(const char *s, int size, float max_w, bool *too_wide) {
	char line[KEY_MAX] = "", word[KEY_MAX], tryl[KEY_MAX];
	int lines = 0;
	if (too_wide) *too_wide = false;
	const char *p = s;
	while (*p) {
		while (*p == ' ') p++;
		int n = 0;
		while (p[n] && p[n] != ' ' && n < KEY_MAX - 1) n++;
		if (!n) break;
		memcpy(word, p, n);
		word[n] = 0;
		p += n;
		if (too_wide && text_width(word, size) > max_w) *too_wide = true;
		snprintf(tryl, sizeof(tryl), "%s%s%s", line, *line ? " " : "", word);
		if (*line && text_width(tryl, size) > max_w) { lines++; snprintf(line, sizeof(line), "%s", word); }
		else snprintf(line, sizeof(line), "%s", tryl);
	}
	if (*line) lines++;
	return lines;
}

int text_draw_wrapped(float x, float y, const char *s, int size, rgba c, float max_w, int max_lines) {
	char line[KEY_MAX] = "", word[KEY_MAX], tryl[KEY_MAX];
	int lines = 0;
	float lh = size * 1.22f;
	const char *p = s;
	while (*p && lines < max_lines) {
		while (*p == ' ') p++;
		int n = 0;
		while (p[n] && p[n] != ' ' && n < KEY_MAX - 1) n++;
		if (!n) break;
		memcpy(word, p, n);
		word[n] = 0;
		p += n;
		snprintf(tryl, sizeof(tryl), "%s%s%s", line, *line ? " " : "", word);
		if (*line && text_width(tryl, size) > max_w) {
			if (lines == max_lines - 1) {
				snprintf(tryl, sizeof(tryl), "%s %s%s", line, word, p);
				text_draw_fit(x, y + lines * lh, tryl, size, c, ALIGN_LEFT, max_w);
				return lines + 1;
			}
			text_draw_fit(x, y + lines * lh, line, size, c, ALIGN_LEFT, max_w);
			lines++;
			snprintf(line, sizeof(line), "%s", word);
		} else snprintf(line, sizeof(line), "%s", tryl);
	}
	if (*line && lines < max_lines) { text_draw_fit(x, y + lines * lh, line, size, c, ALIGN_LEFT, max_w); lines++; }
	return lines;
}

/* frees cached text and shapes that weren't drawn this frame; returns how many */
static int trim_caches(void) {
	int n = 0;
	for (int i = 0; i < TEXT_CACHE; i++)
		if (tcache[i].t && tcache[i].last != frame_no) {
			tex_free_now(tcache[i].t);
			tcache[i].t = NULL;
			text_bytes -= tcache[i].bytes;
			tcache[i].bytes = 0;
			n++;
		}
	for (int i = 0; i < RR_MAX; i++)
		if (rr_cache[i].t && rr_cache[i].last != frame_no) {
			tex_free_now(rr_cache[i].t);
			rr_cache[i].t = NULL;
			n++;
		}
	return n;
}

void gfx_trim(void) { trim_caches(); }

/* ---- surfaces ---- */

SDL_Surface *surf_scale(SDL_Surface *in, int w, int h) {
	if (!in || w <= 0 || h <= 0) return NULL;
	SDL_Surface *src = SDL_ConvertSurfaceFormat(in, SDL_PIXELFORMAT_ARGB8888, 0);
	if (!src) return NULL;
	SDL_Surface *dst = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!dst) { SDL_FreeSurface(src); return NULL; }
	Uint32 *sp = src->pixels, *dp = dst->pixels;
	int spitch = src->pitch / 4, dpitch = dst->pitch / 4;
	float fx = (float)src->w / w, fy = (float)src->h / h;
	for (int y = 0; y < h; y++) {
		int y0 = (int)(y * fy), y1 = (int)((y + 1) * fy);
		if (y1 <= y0) y1 = y0 + 1;
		if (y1 > src->h) y1 = src->h;
		for (int x = 0; x < w; x++) {
			int x0 = (int)(x * fx), x1 = (int)((x + 1) * fx);
			if (x1 <= x0) x1 = x0 + 1;
			if (x1 > src->w) x1 = src->w;
			/* sample at most 4x4 points per output pixel: plenty, and fast */
			int sx = (x1 - x0 + 3) / 4, sy = (y1 - y0 + 3) / 4;
			if (sx < 1) sx = 1;
			if (sy < 1) sy = 1;
			unsigned a = 0, r = 0, g = 0, b = 0, n = 0;
			for (int yy = y0; yy < y1; yy += sy)
				for (int xx = x0; xx < x1; xx += sx) {
					Uint32 p = sp[yy * spitch + xx];
					a += p >> 24; r += p >> 16 & 255; g += p >> 8 & 255; b += p & 255; n++;
				}
			dp[y * dpitch + x] = (a / n) << 24 | (r / n) << 16 | (g / n) << 8 | (b / n);
		}
	}
	SDL_FreeSurface(src);
	return dst;
}

SDL_Surface *surf_reflection(SDL_Surface *src, int h) {
	if (!src) return NULL;
	if (h > src->h) h = src->h;
	SDL_Surface *dst = SDL_CreateRGBSurfaceWithFormat(0, src->w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!dst) return NULL;
	Uint32 *sp = src->pixels, *dp = dst->pixels;
	for (int y = 0; y < h; y++) {
		int a = (int)(80 * (1 - (float)y / h) * (1 - (float)y / h));
		Uint32 *srow = sp + (src->h - 1 - y) * (src->pitch / 4), *drow = dp + y * (dst->pitch / 4);
		for (int x = 0; x < src->w; x++) drow[x] = (srow[x] & 0x00FFFFFF) | (Uint32)a << 24;
	}
	return dst;
}
