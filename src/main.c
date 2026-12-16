/* TBox - a cover-art game launcher for the original Xbox */
#include <SDL.h>
#include <SDL_image.h>
#include <SDL_ttf.h>
#include <hal/xbox.h>
#include <hal/video.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "gfx.h"
#include "games.h"
#include "ui.h"
#include "ftp.h"
#include "artdl.h"

#define VERSION "0.15"

#define STATE_FILE "D:\\tbox.txt"
#define CONFIG_FILE "D:\\tbox.cfg"
#define COVERS_DIR "D:\\covers"
#define BOOT_FILE "D:\\tbox_starting.txt"

extern unsigned char font_ttf[];
extern unsigned int font_ttf_len;

/* ---- games and state ---- */

static Game *games;
static int n_games;
static Game *apps;
static int n_apps;
static int sel;
static float pos;             /* animated selection position */
enum { VIEW_CAROUSEL, VIEW_GRID, VIEW_LIST, VIEW_COUNT };
static int view = VIEW_CAROUSEL;
static int video_res = RES_AUTO;
static int pos_x = 20, pos_y = 20;   /* screen position: index into POS_NAMES, 20 = centred */
static const char *const VIEW_NAMES[] = { "Carousel", "Grid", "List" };
#define MAX_PATHS 32
static char paths[MAX_PATHS][260];   /* extra folders from tbox.cfg */
static int n_paths;
static int ftp_on = 1;
static char dash_path[300];   /* dashboard= in tbox.cfg */
static bool software_render;
static int auto_art = 1;
static bool art_checked;
static char ftp_user[64] = "xbox", ftp_pass[64] = "xbox";
static char last_xbe[300];

/* ---- the power button's light ----
 * The front panel's controller takes a 4-step sequence: the high 4 bits are
 * red for each step, the low 4 bits green; red and green together is orange. */
enum { LED_DEFAULT, LED_SOLID, LED_FLASH, LED_ALTERNATE, LED_CYCLE, LED_PATTERNS };
static const char *const LED_PATTERN_NAMES[] = { "Xbox default", "Solid", "Flashing", "Alternate two colors", "Cycle all colors" };
static const char *const LED_COLOR_NAMES[] = { "Green", "Red", "Orange", "Off" };
static int led_pattern = LED_DEFAULT, led_c1 = 0, led_c2 = 1;

static unsigned led_bits(int color) { return color == 0 ? 0x01 : color == 1 ? 0x10 : color == 2 ? 0x11 : 0; }

static void led_apply(void) {
	if (led_pattern == LED_DEFAULT) {
		HalWriteSMBusValue(0x20, 0x07, FALSE, 0);   /* back to automatic */
		return;
	}
	int steps[4];
	switch (led_pattern) {
	case LED_SOLID: steps[0] = steps[1] = steps[2] = steps[3] = led_c1; break;
	case LED_FLASH: steps[0] = steps[1] = led_c1; steps[2] = steps[3] = 3; break;
	case LED_ALTERNATE: steps[0] = steps[1] = led_c1; steps[2] = steps[3] = led_c2; break;
	default: steps[0] = 0; steps[1] = 2; steps[2] = 1; steps[3] = 2; break;
	}
	unsigned seq = 0;
	for (int i = 0; i < 4; i++) seq |= led_bits(steps[i]) << i;
	HalWriteSMBusValue(0x20, 0x08, FALSE, seq);
	HalWriteSMBusValue(0x20, 0x07, FALSE, 1);
}

static void save_state(void);
static void led_changed(int v) { (void)v; led_apply(); save_state(); }
static unsigned anim;

enum { MODE_BROWSE, MODE_PROMPT, MODE_MENU, MODE_MESSAGE, MODE_CREDITS };
static int mode = MODE_BROWSE;
static float prompt_t;
static char message[400];

static void save_state(void) {
	FILE *f = fopen(STATE_FILE, "w");
	if (!f) return;
	if (n_games && sel < n_games) fprintf(f, "last=%s\n", games[sel].xbe);
	fprintf(f, "view=%d\n", view);
	fprintf(f, "video=%d\n", video_res);
	fprintf(f, "position=%d,%d\n", pos_x - 20, pos_y - 20);
	fprintf(f, "led=%d,%d,%d\n", led_pattern, led_c1, led_c2);
	fclose(f);
}

static void load_state(void) {
	FILE *f = fopen(STATE_FILE, "r");
	if (f) {
		char line[400];
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (!strncmp(line, "last=", 5)) snprintf(last_xbe, sizeof(last_xbe), "%s", line + 5);
			else if (!strncmp(line, "view=", 5)) { view = atoi(line + 5); if (view < 0 || view >= VIEW_COUNT) view = 0; }
			else if (!strncmp(line, "position=", 9)) {
				int x = 0, y = 0;
				sscanf(line + 9, "%d,%d", &x, &y);
				if (x < -20 || x > 20) x = 0;
				if (y < -20 || y > 20) y = 0;
				pos_x = x + 20;
				pos_y = y + 20;
			}
			else if (!strncmp(line, "video=", 6)) { video_res = atoi(line + 6); if (video_res < 0 || video_res >= RES_COUNT) video_res = 0; }
			else if (!strncmp(line, "led=", 4)) {
				sscanf(line + 4, "%d,%d,%d", &led_pattern, &led_c1, &led_c2);
				if (led_pattern < 0 || led_pattern >= LED_PATTERNS) led_pattern = 0;
				if (led_c1 < 0 || led_c1 > 3) led_c1 = 0;
				if (led_c2 < 0 || led_c2 > 3) led_c2 = 0;
			}
		}
		fclose(f);
	}
	f = fopen(CONFIG_FILE, "r");
	if (f) {
		char line[400];
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (!strncmp(line, "path=", 5) && line[5] && n_paths < MAX_PATHS)
				snprintf(paths[n_paths++], sizeof(paths[0]), "%s", line + 5);
			else if (!strncmp(line, "ftp=", 4)) ftp_on = atoi(line + 4) != 0;
			else if (!strncmp(line, "boxart=", 7)) auto_art = atoi(line + 7) != 0;
			else if (!strncmp(line, "dashboard=", 10) && line[10]) snprintf(dash_path, sizeof(dash_path), "%s", line + 10);
			else if (!strncmp(line, "renderer=", 9)) software_render = !strncmp(line + 9, "software", 8);
			else if (!strncmp(line, "ftp_user=", 9) && line[9]) snprintf(ftp_user, sizeof(ftp_user), "%s", line + 9);
			else if (!strncmp(line, "ftp_pass=", 9) && line[9]) snprintf(ftp_pass, sizeof(ftp_pass), "%s", line + 9);
		}
		fclose(f);
	}
}

/* rewrites tbox.cfg's path= lines, keeping everything else in it */
static void save_paths(void) {
	char *keep = NULL;
	size_t kn = 0;
	FILE *f = fopen(CONFIG_FILE, "r");
	if (f) {
		fseek(f, 0, SEEK_END);
		long sz = ftell(f);
		fseek(f, 0, SEEK_SET);
		keep = malloc(sz + 1);
		char line[400];
		if (keep)
			while (fgets(line, sizeof(line), f)) {
				if (!strncmp(line, "path=", 5) || !strncmp(line, "ftp=", 4) || !strncmp(line, "boxart=", 7)) continue;
				size_t l = strlen(line);
				if (kn + l <= (size_t)sz) { memcpy(keep + kn, line, l); kn += l; }
			}
		fclose(f);
	}
	f = fopen(CONFIG_FILE, "w");
	if (f) {
		if (keep && kn) {
			fwrite(keep, 1, kn, f);
			if (keep[kn - 1] != '\n') fputc('\n', f);
		}
		for (int i = 0; i < n_paths; i++) fprintf(f, "path=%s\n", paths[i]);
		fprintf(f, "ftp=%d\n", ftp_on);
		fprintf(f, "boxart=%d\n", auto_art);
		fclose(f);
	}
	free(keep);
}

/* ---- covers, loaded on a background thread ---- */

#define COVER_W 190
#define COVER_H 270
#define REFL_H 64
static int KEEP_RANGE = 16;   /* covers kept loaded each side of the selection */

typedef struct {
	Tex *tex, *refl;
	bool tried;
} Cover;
static Cover *covers;

static SDL_mutex *load_lock;
static SDL_cond *load_cond;
static int load_want = -1;        /* index the loader should do next */
static int load_done = -1;        /* index it finished */
static SDL_Surface *load_result;  /* scaled art, or NULL if none */
static bool load_busy;

static int loader(void *unused) {
	(void)unused;
	for (;;) {
		SDL_LockMutex(load_lock);
		while (load_want < 0 || load_done >= 0) SDL_CondWait(load_cond, load_lock);
		int i = load_want;
		load_want = -1;
		load_busy = true;
		Game g = games[i];
		SDL_UnlockMutex(load_lock);

		SDL_Surface *art = game_art(&g, COVERS_DIR), *out = NULL;
		if (art) {
			float aspect = (float)art->w / art->h;
			if (aspect > 0.6f && aspect < 0.85f) out = surf_scale(art, COVER_W, COVER_H);
			else {
				/* square title images go inside a case, see make_cover */
				int s = COVER_W - 16;
				int w = aspect >= 1 ? s : (int)(s * aspect), h = aspect >= 1 ? (int)(s / aspect) : s;
				out = surf_scale(art, w, h);
				if (out) out->userdata = (void *)1;   /* marks "needs a case" */
			}
			SDL_FreeSurface(art);
		}

		SDL_LockMutex(load_lock);
		load_result = out;
		load_done = i;
		load_busy = false;
		SDL_UnlockMutex(load_lock);
	}
	return 0;
}

static SDL_Surface *text_surface(const char *s, int size, SDL_Color c) {
	static TTF_Font *fonts[40];
	if (size >= 40) size = 39;
	if (!fonts[size]) fonts[size] = TTF_OpenFontRW(SDL_RWFromConstMem(font_ttf, font_ttf_len), 1, size);
	return fonts[size] ? TTF_RenderUTF8_Blended(fonts[size], s, c) : NULL;
}

/* splits a name into lines that fit width w */
static int wrap_lines(const char *text, int size, int w, char lines[][96], int max) {
	SDL_Color c = { 255, 255, 255, 255 };
	char line[96] = "", word[96], tryl[200];
	int n = 0;
	const char *p = text;
	while (*p && n < max) {
		while (*p == ' ') p++;
		int k = 0;
		while (p[k] && p[k] != ' ' && k < 95) k++;
		if (!k) break;
		memcpy(word, p, k);
		word[k] = 0;
		p += k;
		snprintf(tryl, sizeof(tryl), "%s%s%s", line, *line ? " " : "", word);
		SDL_Surface *m = text_surface(tryl, size, c);
		bool fits = m && m->w <= w;
		if (m) SDL_FreeSurface(m);
		if (!fits && *line) {
			snprintf(lines[n++], 96, "%s", line);
			snprintf(line, sizeof(line), "%s", word);
		} else snprintf(line, sizeof(line), "%.95s", tryl);
	}
	if (*line && n < max) snprintf(lines[n++], 96, "%s", line);
	return n;
}

/* a card for games without box art: the game's own title image on top, its
   name underneath, and a thin Xbox-green line along the bottom */
static SDL_Surface *make_case(const Game *g, SDL_Surface *art) {
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, COVER_W, COVER_H, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s) return NULL;
	Uint32 *px = s->pixels;
	int pitch = s->pitch / 4;
	for (int y = 0; y < COVER_H; y++) {
		float t = (float)y / COVER_H;
		Uint32 c = 0xFF000000u | (int)(0x22 - 0x10 * t) << 16 | (int)(0x2C - 0x12 * t) << 8 | (int)(0x28 - 0x11 * t);
		if (y >= COVER_H - 4) c = 0xFF4FB52Eu;                         /* green line */
		for (int x = 0; x < COVER_W; x++) {
			bool edge = x == 0 || x == COVER_W - 1 || y == 0;
			px[y * pitch + x] = edge && y < COVER_H - 4 ? 0xFF3A4A42u : c;
		}
	}
	SDL_Color name_col = { 225, 236, 229, 255 };
	int top = 8, area_top, area_h;
	if (art) {
		SDL_Rect d = { (COVER_W - art->w) / 2, top + (COVER_W - 16 - art->h) / 2, art->w, art->h };
		SDL_SetSurfaceBlendMode(art, SDL_BLENDMODE_BLEND);
		SDL_BlitSurface(art, NULL, s, &d);
		area_top = top + COVER_W - 16 + 4;
		area_h = COVER_H - 4 - area_top;
	} else {
		area_top = 10;
		area_h = COVER_H - 24;
	}
	/* the name, wrapped and centred in the space left */
	int size = art ? 16 : 22;
	char lines[6][96];
	int n = wrap_lines(g->title, size, COVER_W - 18, lines, art ? 3 : 6);
	int lh = (int)(size * 1.2f);
	int y = area_top + (area_h - n * lh) / 2;
	for (int i = 0; i < n; i++) {
		SDL_Surface *ls = text_surface(lines[i], size, name_col);
		if (!ls) continue;
		SDL_Rect src = { 0, 0, ls->w > COVER_W - 12 ? COVER_W - 12 : ls->w, ls->h };
		SDL_Rect d = { (COVER_W - src.w) / 2, y + i * lh, src.w, src.h };
		SDL_BlitSurface(ls, &src, s, &d);
		SDL_FreeSurface(ls);
	}
	return s;
}

static void cover_set(int i, SDL_Surface *art) {
	SDL_Surface *s = art;
	if (!art || art->userdata) {
		if (art) art->userdata = NULL;
		s = make_case(&games[i], art);
		if (art) SDL_FreeSurface(art);
	}
	if (!s) return;
	covers[i].tex = gfx_texture(s);
	gfx_tex_blend(covers[i].tex, false);
	SDL_Surface *r = surf_reflection(s, REFL_H);
	if (r) {
		covers[i].refl = gfx_texture(r);
		SDL_FreeSurface(r);
	}
	SDL_FreeSurface(s);
}

static void cover_free(int i) {
	gfx_tex_free(covers[i].tex);
	gfx_tex_free(covers[i].refl);
	covers[i].tex = covers[i].refl = NULL;
	covers[i].tried = false;
}

static void covers_update(void) {
	if (!n_games) return;
	SDL_LockMutex(load_lock);
	if (load_done >= 0) {
		int i = load_done;
		SDL_Surface *s = load_result;
		load_done = -1;
		load_result = NULL;
		SDL_UnlockMutex(load_lock);
		if (abs(i - sel) <= KEEP_RANGE) cover_set(i, s);
		else { if (s) SDL_FreeSurface(s); covers[i].tried = false; }
		SDL_LockMutex(load_lock);
	}
	if (load_want < 0 && !load_busy && load_done < 0) {
		/* nearest cover not yet loaded, working outwards from the selection */
		for (int d = 0; d <= KEEP_RANGE; d++) {
			int c[2] = { sel + d, sel - d };
			for (int k = 0; k < (d ? 2 : 1); k++) {
				int i = c[k];
				if (i < 0 || i >= n_games || covers[i].tried) continue;
				covers[i].tried = true;
				load_want = i;
				SDL_CondSignal(load_cond);
				goto queued;
			}
		}
	}
queued:
	SDL_UnlockMutex(load_lock);
	/* free covers far away */
	for (int i = 0; i < n_games; i++)
		if (abs(i - sel) > KEEP_RANGE + 6 && covers[i].tried && covers[i].tex) cover_free(i);
}

/* ---- drawing ---- */

static void draw_cover(int i, float cx, float cy, float scale, unsigned char shade, unsigned char alpha, bool refl) {
	float w = COVER_W * scale, h = COVER_H * scale;
	float x = cx - w / 2, y = cy - h / 2;
	/* drop shadow */
	if (gfx_fast()) gfx_rect(x + 4, y + 6, w, h, 0x00000060);
	else gfx_round_rect(x + 4, y + 6, w, h, 6, 0x00000050, 0x00000070);
	if (covers[i].tex) {
		/* opaque covers skip blending, which is much faster in software */
		gfx_image(covers[i].tex, x, y, w, h, shade, alpha);
	}
	else gfx_round_rect(x, y, w, h, 4, 0x26302CFF, 0x1A201EFF);
	if (refl && covers[i].refl) gfx_image(covers[i].refl, x, y + h + 3, w, REFL_H * scale, shade, alpha);
}

static void draw_top(void) {
	SYSTEMTIME t;
	GetLocalTime(&t);
	char clock[32];
	int h = t.wHour % 12;
	snprintf(clock, sizeof(clock), "%d:%02d %s", h ? h : 12, t.wMinute, t.wHour < 12 ? "AM" : "PM");
	text_draw(28, 18, clock, 18, C_TEXT_DIM, ALIGN_LEFT);
	if (ftp_on && ftp_ready() && ftp_listening()) {
		float cw = text_width(clock, 18);
		char f[48];
		snprintf(f, sizeof(f), "FTP %s", ftp_status());
		text_draw(28 + cw + 14, 21, f, 14, ftp_clients() ? C_ACCENT : 0x7F9486FFu, ALIGN_LEFT);
	}
	if (artdl_busy()) {
		int d, t, fo;
		artdl_progress(&d, &t, &fo);
		char b[48];
		snprintf(b, sizeof(b), "Box art %d / %d", d, t);
		text_draw(SCREEN_W - 28, 44, b, 14, 0x7F9486FFu, ALIGN_RIGHT);
	}
	float tw = text_width("Box", 26) + text_width("T", 26);
	text_draw(SCREEN_W / 2 - tw / 2, 12, "T", 26, C_ACCENT, ALIGN_LEFT);
	text_draw(SCREEN_W / 2 - tw / 2 + text_width("T", 26), 12, "Box", 26, C_TEXT, ALIGN_LEFT);
	if (n_games) {
		char c[32];
		snprintf(c, sizeof(c), "%d / %d", sel + 1, n_games);
		text_draw(SCREEN_W - 28, 18, c, 18, C_ACCENT, ALIGN_RIGHT);
	}
}

static void draw_title_block(float y) {
	if (!n_games) return;
	Game *g = &games[sel];
	text_draw_fit(SCREEN_W / 2, y, g->title, 24, C_TEXT, ALIGN_CENTER, SCREEN_W - 80);
	char sub[64];
	if (g->title_id) snprintf(sub, sizeof(sub), "%08X  -  %c:", g->title_id, g->xbe[0]);
	else snprintf(sub, sizeof(sub), "%c:", g->xbe[0]);
	text_draw(SCREEN_W / 2, y + 30, sub, 14, C_TEXT_DIM, ALIGN_CENTER);
}

static void draw_carousel(void) {
	float cy = 205 + OY;
	/* far covers first, the selected one last */
	for (int d = 5; d >= 0; d--)
		for (int side = -1; side <= 1; side += 2) {
			if (d == 0 && side > 0) continue;
			int i = (int)floorf(pos + 0.5f) + d * side;
			if (i < 0 || i >= n_games) continue;
			float off = i - pos, a = fabsf(off);
			if (a > 4.6f) continue;
			float sgn = off < 0 ? -1 : 1;
			float k = SCREEN_W / 640.f;   /* wider screens spread the covers out */
			float x = a < 1 ? sgn * a * 175 * k : sgn * (175 * k + (a - 1) * 92 * k);
			float scale = a < 1 ? 1 - 0.38f * a : 0.62f - 0.04f * (a - 1);
			unsigned char shade = (unsigned char)(a < 1 ? 255 - 100 * a : 155 - 15 * (a - 1));
			unsigned char alpha = a > 3.6f ? (unsigned char)(255 * (4.6f - a)) : 255;
			draw_cover(i, SCREEN_W / 2 + x, cy + (1 - scale) * 30, scale, shade, alpha, true);
		}
	draw_title_block(388 + OY);
}

static int GRID_COLS = 5;
#define GRID_W 102
#define GRID_H 145
#define GRID_GX 16
#define GRID_GY 22
static float grid_scroll, hl_x, hl_y;
static bool hl_ready;

static void draw_grid(void) {
	float total = GRID_COLS * GRID_W + (GRID_COLS - 1) * GRID_GX, x0 = (SCREEN_W - total) / 2, y0 = 66 + OY;
	int row = sel / GRID_COLS, rows = (n_games + GRID_COLS - 1) / GRID_COLS;
	float target = row - 0.5f;
	if (target < 0) target = 0;
	if (target > rows - 2) target = rows - 2 > 0 ? rows - 2 : 0;
	grid_scroll += (target - grid_scroll) * 0.25f;
	float tx = x0 + (sel % GRID_COLS) * (GRID_W + GRID_GX), ty = y0 + (row - target) * (GRID_H + GRID_GY);
	if (!hl_ready) { hl_x = tx; hl_y = ty; hl_ready = true; }
	hl_x += (tx - hl_x) * 0.3f;
	hl_y += (ty - hl_y) * 0.3f;
	gfx_round_rect(hl_x - 7, hl_y - 7, GRID_W + 14, GRID_H + 14, 10, C_ACCENT, C_ACCENT_DK);
	int first = (int)grid_scroll * GRID_COLS - GRID_COLS;
	for (int i = first < 0 ? 0 : first; i < n_games && i < first + GRID_COLS * 5; i++) {
		float x = x0 + (i % GRID_COLS) * (GRID_W + GRID_GX), y = y0 + (i / GRID_COLS - grid_scroll) * (GRID_H + GRID_GY);
		if (y < 40 - GRID_H || y > 380 + OY) continue;
		float s = (float)GRID_W / COVER_W;
		unsigned char alpha = 255;
		if (y > 330 + OY) alpha = (unsigned char)(255 * (380 + OY - y) / 50);
		draw_cover(i, x + GRID_W / 2, y + GRID_H / 2, s, i == sel ? 255 : 200, alpha, false);
	}
	draw_title_block(392 + OY);
}

static float list_scroll;

static void draw_list(void) {
	float x = 36 + OX, y0 = 62 + OY, rh = 26, w = 330;
	int rows = 12;
	float target = sel - rows / 2;
	if (target > n_games - rows) target = n_games - rows;
	if (target < 0) target = 0;
	list_scroll += (target - list_scroll) * 0.3f;
	draw_panel(x - 10, y0 - 8, w + 20, rows * rh + 16);
	/* rows only partly inside are skipped (SDL 2.0.9's software clip rects crash) */
	for (int i = (int)list_scroll - 1; i < n_games && i < list_scroll + rows + 1; i++) {
		if (i < 0) continue;
		float y = y0 + (i - list_scroll) * rh;
		if (y < y0 - 4 || y + rh > y0 + rows * rh + 4) continue;
		if (i == sel) gfx_round_rect(x - 4, y, w + 8, rh - 2, 7, C_ACCENT, C_ACCENT_DK);
		text_draw_fit(x + 6, y + 4, games[i].title, 16, i == sel ? C_TEXT : C_TEXT_DIM, ALIGN_LEFT, w - 14);
	}
	draw_cover(sel, 492 + OX, 205 + OY, 0.95f, 255, 255, true);
	draw_title_block(398 + OY);
}

static void draw_hints(void) {
	float x = 30, y = SCREEN_H - 34;
	if (mode == MODE_PROMPT) {
		x = hint(x, y, BTN_A, "Start");
		hint(x, y, BTN_B, "Back");
		return;
	}
	if (mode == MODE_MENU) { menu_hints(x, y); return; }
	if (mode == MODE_MESSAGE || mode == MODE_CREDITS) { hint(x, y, BTN_B, "Close"); return; }
	if (!n_games) { hint(x, y, BTN_START, "Menu"); return; }
	x = hint(x, y, BTN_A, "Select");
	x = hint(x, y, BTN_Y, VIEW_NAMES[(view + 1) % VIEW_COUNT]);
	x = hint(x, y, BTN_X, "Random");
	x = hint(x, y, BTN_LR, "Letter");
	hint(x, y, BTN_START, "Menu");
}

static void draw_prompt(void) {
	Game *g = &games[sel];
	float e = 1 - (1 - prompt_t) * (1 - prompt_t);
	gfx_rect(0, 0, SCREEN_W, SCREEN_H, (0x060A08 << 8) | (unsigned)(0xD8 * e));
	float bob = sinf(anim * 0.05f) * 5;
	draw_cover(sel, 170 + OX, 222 + OY + bob, 1.12f, 255, (unsigned char)(255 * e), false);

	float tx = 320 + OX, tw = 640 - 320 - 34, ty = 92 + OY + (1 - e) * 16;
	static int size = 26, size_for = -1;
	if (size_for != sel) {
		size_for = sel;
		static const int sizes[] = { 26, 23, 20, 18, 16 };
		for (int k = 0; k < 5; k++) {
			bool wide;
			size = sizes[k];
			if (text_wrap_count(g->title, size, tw, &wide) <= 3 && !wide) break;
		}
	}
	unsigned char a = (unsigned char)(255 * e);
	int lines = text_draw_wrapped(tx, ty, g->title, size, (C_TEXT & 0xFFFFFF00) | a, tw, 3);
	float y = ty + lines * size * 1.22f + 14;
	if (g->title_id) {
		char id[16];
		snprintf(id, sizeof(id), "%08X", g->title_id);
		float pw = text_width(id, 15) + 22;
		gfx_round_rect(tx, y, pw, 26, 13, C_ACCENT_DK, C_ACCENT_DK);
		text_draw(tx + 11, y + 4, id, 15, C_TEXT, ALIGN_LEFT);
		y += 36;
	}
	text_draw_fit(tx, y, g->dir, 14, (C_TEXT_DIM & 0xFFFFFF00) | a, ALIGN_LEFT, tw);
	float by = 300 + OY, bw = (tw - 12) / 2;
	button_box(tx, by, bw, BTN_A, "Start", 0x4FC23AFF, 0x2E8A20FF, a);
	button_box(tx + bw + 12, by, bw, BTN_B, "Back", 0x5B6660FF, 0x353D39FF, a);
}

static void draw_message(void) {
	float w = 460, h = 170, x = (SCREEN_W - w) / 2, y = 140 + OY;
	draw_panel(x, y, w, h);
	text_draw_wrapped(x + 26, y + 26, message, 18, C_TEXT, w - 52, 5);
}

static const char *const CREDITS[] = {
	"#TBox " VERSION,
	"A cover-art game launcher for the original Xbox.",
	"",
	"#Built with",
	"nxdk, the open-source Xbox development kit (XboxDev contributors)",
	"SDL2, SDL2_image and SDL2_ttf (Sam Lantinga and contributors, zlib licence)",
	"FreeType, libpng, libjpeg-turbo and zlib",
	"Liberation Sans font (SIL Open Font License 1.1)",
	"mbedTLS (Apache License 2.0)",
	"",
	"#Art",
	"Your own files first, then covers from the xemu project's xdb database",
	"(collected from MobyGames), then the title image inside each game.",
};

static void draw_credits(void) {
	float w = 560, h = 330, x = (SCREEN_W - w) / 2, y = 64 + OY;
	draw_panel(x, y, w, h);
	float ty = y + 22;
	for (unsigned i = 0; i < sizeof(CREDITS) / sizeof(CREDITS[0]); i++) {
		const char *s = CREDITS[i];
		if (s[0] == '#') { text_draw(x + 26, ty, s + 1, 18, C_ACCENT, ALIGN_LEFT); ty += 26; }
		else if (*s) { text_draw_fit(x + 26, ty, s, 14, C_TEXT_DIM, ALIGN_LEFT, w - 52); ty += 20; }
		else ty += 10;
	}
}

/* ---- actions ---- */

static void launch(const char *xbe) {
	char dev[400];
	if (!dos_to_device(xbe, dev, sizeof(dev))) {
		snprintf(message, sizeof(message), "Couldn't find the drive for %s.", xbe);
		mode = MODE_MESSAGE;
		return;
	}
	save_state();
	/* a short fade so the switch doesn't look like a crash */
	for (int i = 0; i <= 12; i++) {
		gfx_rect(0, 0, SCREEN_W, SCREEN_H, (unsigned)(i * 21));
		gfx_present();
	}
	gfx_shutdown();
	XLaunchXBE(dev);
	snprintf(message, sizeof(message), "Couldn't start %s.", xbe);
	mode = MODE_MESSAGE;
}

static void set_sel(int i) {
	if (!n_games) return;
	if (i < 0) i = 0;
	if (i >= n_games) i = n_games - 1;
	sel = i;
}

static char first_letter(int i) {
	char c = games[i].sort[0];
	if (c >= 'a' && c <= 'z') c -= 32;
	return (c >= 'A' && c <= 'Z') ? c : '#';
}

/* main menu */
static void act_view(int v) { (void)v; save_state(); }
static void act_apps(int v);
static void act_credits(int v) { (void)v; menu_close_all(); mode = MODE_CREDITS; }

static char ftp_line[96], ftp_hint[160];
/* the network always starts (box art needs it); the FTP server only if it's on */
static bool net_started;
static void net_begin(void) {
	if (net_started) return;
	net_started = true;
	ftp_start(ftp_user, ftp_pass, ftp_on);
}
static void ftp_changed(int v) {
	(void)v;
	save_paths();
	if (ftp_on) ftp_listen();
}

static void act_ftp(int v) {
	(void)v;
	Menu *m = menu_push("FTP");
	menu_toggle(m, "FTP server", &ftp_on, ftp_changed, "Turning it off takes effect the next time TBox starts.");
	snprintf(ftp_line, sizeof(ftp_line), "Address: %s", ftp_status());
	snprintf(ftp_hint, sizeof(ftp_hint), "Connect from your PC with FileZilla or WinSCP to %s, port 21.", ftp_status());
	menu_text(m, ftp_line, ftp_hint);
	snprintf(ftp_line + 48, 48, "User %s, password %s", ftp_user, ftp_pass);
	menu_text(m, ftp_line + 48, "Change these with ftp_user= and ftp_pass= lines in tbox.cfg.");
	menu_text(m, "/C, /E, /F ... are your drives", "Each drive shows as a folder at the top level.");
}

/* starts TBox again, to switch video mode */
static void act_restart_tbox(int v) {
	(void)v;
	save_state();
	char self[300];
	int n = XeImageFileName->Length < sizeof(self) - 1 ? XeImageFileName->Length : sizeof(self) - 1;
	memcpy(self, XeImageFileName->Buffer, n);
	self[n] = 0;
	gfx_shutdown();
	XLaunchXBE(self);
}

static char video_line[64];
static void video_changed(int v) { (void)v; save_state(); }

/* -40 .. +40 in steps of 2 */
static char pos_text[41][8];
static const char *POS_NAMES[41];
static void position_changed(int v) {
	(void)v;
	gfx_set_offset((pos_x - 20) * 2, (pos_y - 20) * 2);
	save_state();
}

static void act_video(int v) {
	(void)v;
	Menu *m = menu_push("Video");
	menu_enum(m, "Resolution", &video_res, RES_NAMES, RES_COUNT, video_changed,
	          "720p and 1080i need them turned on in your Xbox's video settings and an HD AV cable.");
	snprintf(video_line, sizeof(video_line), "Showing now: %s", gfx_mode_name());
	menu_text(m, video_line, "Widescreen comes from your Xbox's video settings; 720p and 1080i are always widescreen.");
	menu_action(m, "Restart TBox to switch", act_restart_tbox, 0, NULL);
	if (gfx_fast()) {
		if (!POS_NAMES[0])
			for (int i = 0; i < 41; i++) {
				int d = (i - 20) * 2;
				snprintf(pos_text[i], sizeof(pos_text[i]), d ? "%+d" : "Centre", d);
				POS_NAMES[i] = pos_text[i];
			}
		menu_header(m, "Picture position");
		menu_enum(m, "Left / right", &pos_x, POS_NAMES, 41, position_changed, "Moves the whole picture, if your TV or scaler cuts off one side.");
		menu_enum(m, "Up / down", &pos_y, POS_NAMES, 41, position_changed, "Moves the whole picture up or down.");
	}
}

/* ---- box art ---- */

static char art_line[96];

/* starts downloading art for every game that has none; force = even if it was
   checked already this session */
static void art_fetch_missing(void) {
	if (artdl_busy() || !n_games || !ftp_ready()) return;
	unsigned *ids = malloc(n_games * sizeof(unsigned));
	if (!ids) return;
	int n = 0;
	for (int i = 0; i < n_games; i++) {
		if (!games[i].title_id || game_has_art_file(&games[i], COVERS_DIR)) continue;
		bool dup = false;
		for (int k = 0; k < n; k++) if (ids[k] == games[i].title_id) dup = true;
		if (!dup) ids[n++] = games[i].title_id;
	}
	if (n) artdl_start(ids, n, COVERS_DIR);
	free(ids);
}

/* covers that just arrived replace the cards on screen */
static void art_update(void) {
	if (auto_art && !art_checked && n_games && ftp_ready()) {
		art_checked = true;
		art_fetch_missing();
	}
	unsigned got[32];
	int n = artdl_take_finished(got, 32);
	for (int k = 0; k < n; k++)
		for (int i = 0; i < n_games; i++)
			if (games[i].title_id == got[k] && covers[i].tried) cover_free(i);
}

static void act_art_now(int v) {
	(void)v;
	if (!ftp_ready()) { snprintf(message, sizeof(message), "The network isn't connected (%s).", ftp_status()); menu_close_all(); mode = MODE_MESSAGE; return; }
	if (artdl_busy()) { snprintf(message, sizeof(message), "Box art is already downloading."); menu_close_all(); mode = MODE_MESSAGE; return; }
	art_fetch_missing();
	snprintf(message, sizeof(message), artdl_busy() ? "Downloading box art. Covers appear as they arrive; you can keep using TBox."
	                                                : "Every game already has box art, or has no title ID to look up.");
	menu_close_all();
	mode = MODE_MESSAGE;
}

static void art_changed(int v) { (void)v; save_paths(); }

static void act_art(int v) {
	(void)v;
	Menu *m = menu_push("Box art");
	menu_toggle(m, "Download missing box art", &auto_art, art_changed,
	            "When TBox starts, it fetches covers for games that have none, from the xemu project's open Xbox database.");
	menu_action(m, "Download box art now", act_art_now, 0, "Looks up every game without a cover, by title ID.");
	int d, t, f;
	artdl_progress(&d, &t, &f);
	if (artdl_busy()) snprintf(art_line, sizeof(art_line), "Downloading: %d of %d", d, t);
	else if (t) snprintf(art_line, sizeof(art_line), "Last time: found %d of %d", f, t);
	else snprintf(art_line, sizeof(art_line), "Covers are saved in TBox's covers folder");
	menu_text(m, art_line, "Saved as <title ID>.jpg in the covers folder next to TBox. Your own art in a game's folder always comes first.");
}

static void act_light(int v) {
	(void)v;
	Menu *m = menu_push("Power light");
	menu_enum(m, "Pattern", &led_pattern, LED_PATTERN_NAMES, LED_PATTERNS, led_changed,
	          "The light around the power button. Changes show right away.");
	menu_enum(m, "Color", &led_c1, LED_COLOR_NAMES, 4, led_changed, "Used by Solid, Flashing and Alternate.");
	menu_enum(m, "Second color", &led_c2, LED_COLOR_NAMES, 4, led_changed, "Used by Alternate.");
	menu_text(m, "Kept until the Xbox turns off", "TBox sets it again each time it starts. The eject button has no light of its own.");
}
/* the dashboard to leave to: when TBox is the one the Xbox boots, "the
   dashboard" would just be TBox again, so it's the backup (UnleashX) */
static void act_dashboard(int v) {
	(void)v;
	char path[300] = "E:\\Dashboards\\UnleashX\\default.xbe";
	FILE *f = fopen("C:\\tboxboot.cfg", "r");
	if (f) {
		char line[400];
		while (fgets(line, sizeof(line), f)) {
			line[strcspn(line, "\r\n")] = 0;
			if (!strncmp(line, "backup=", 7) && line[7]) snprintf(path, sizeof(path), "%s", line + 7);
		}
		fclose(f);
	}
	if (dash_path[0]) snprintf(path, sizeof(path), "%s", dash_path);
	DWORD a = GetFileAttributesA(path);
	if (a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY)) { menu_close_all(); mode = MODE_BROWSE; launch(path); return; }
	save_state();
	gfx_shutdown();
	XLaunchXBE(NULL);
}
static void act_restart(int v) { (void)v; save_state(); gfx_shutdown(); HalReturnToFirmware(HalRebootRoutine); }
static void act_off(int v) { (void)v; save_state(); HalInitiateShutdown(); }
static void act_rescan(int v);
static void act_folders(int v);
static void act_launch_app(int i) { menu_close_all(); mode = MODE_BROWSE; launch(apps[i].xbe); }

static void open_main_menu(void) {
	Menu *m = menu_push("Menu");
	menu_enum(m, "View", &view, VIEW_NAMES, VIEW_COUNT, act_view, "How games are shown. Y also switches.");
	menu_action(m, "Apps", act_apps, 0, "Programs in Apps, Dashboards and Emulators folders.");
	menu_action(m, "Game folders", act_folders, 0, "Add or remove folders TBox looks in for games.");
	menu_action(m, "Look for games again", act_rescan, 0, "Scans the Games folders on every drive.");
	menu_action(m, "Box art", act_art, 0, "Download covers for your games.");
	menu_action(m, "Video", act_video, 0, "Resolution: 480, 720p or 1080i.");
	menu_action(m, "FTP", act_ftp, 0, "Copy games and files from your PC over the network.");
	menu_action(m, "Power light", act_light, 0, "Change the color of the light around the power button.");
	menu_action(m, "Credits", act_credits, 0, NULL);
	menu_header(m, "Power");
	menu_action(m, "Exit to dashboard", act_dashboard, 0, "Opens your backup dashboard (UnleashX) if it's in E:\\Dashboards\\UnleashX, otherwise the one your Xbox boots.");
	menu_action(m, "Restart", act_restart, 0, NULL);
	menu_action(m, "Turn off", act_off, 0, NULL);
	mode = MODE_MENU;
}

static void act_apps(int v) {
	(void)v;
	if (!apps) n_apps = apps_scan(&apps);
	Menu *m = menu_push("Apps");
	if (!n_apps) menu_text(m, "No apps found", "TBox looks in Apps, Applications, Dashboards and Emulators folders on each drive.");
	for (int i = 0; i < n_apps && i < MENU_MAX - 1; i++) menu_action(m, apps[i].title, act_launch_app, i, apps[i].dir);
}

/* ---- game folders ---- */

#define FOLDERS_TITLE "Game folders"

static bool same_path(const char *a, const char *b) {
	for (;; a++, b++) {
		char x = *a, y = *b;
		if (x >= 'a' && x <= 'z') x -= 32;
		if (y >= 'a' && y <= 'z') y -= 32;
		if (x != y) return false;
		if (!x) return true;
	}
}
static bool folders_changed;
static void act_browse_drives(int v);
static void act_folder_pick(int i);

static void act_remove_folder(int i) {
	for (int k = i; k < n_paths - 1; k++) memcpy(paths[k], paths[k + 1], sizeof(paths[0]));
	n_paths--;
	save_paths();
	folders_changed = true;
	menu_pop();          /* the folder's own menu */
	menu_pop();          /* the old list */
	act_folders(0);
}

static void act_folder_options(int i) {
	Menu *m = menu_push(paths[i]);
	menu_action(m, "Remove this folder", act_remove_folder, i, "TBox stops looking here. Nothing on the drive is deleted.");
}

static void act_folders(int v) {
	(void)v;
	Menu *m = menu_push(FOLDERS_TITLE);
	menu_header(m, "Always");
	menu_text(m, "The Games folder on every drive", "E:\\Games, F:\\Games, G:\\Games and any other drive's Games folder.");
	menu_header(m, "Added");
	if (!n_paths) menu_text(m, "None yet", NULL);
	for (int i = 0; i < n_paths; i++) menu_action(m, paths[i], act_folder_options, i, "Select to remove it.");
	menu_header(m, "");
	if (n_paths < MAX_PATHS) menu_action(m, "Add a folder...", act_browse_drives, 0, "Pick a drive, then the folder that holds your games.");
}

/* a folder browser: each level is a menu titled with its path */
static void browse(const char *path) {
	Menu *m = menu_push(path);
	menu_action(m, "Add this folder", act_folder_pick, -1, "TBox will look for games in the folders inside it.");
	menu_header(m, "Folders");
	char pat[300];
	snprintf(pat, sizeof(pat), "%s\\*", path);
	WIN32_FIND_DATA fd;
	HANDLE h = FindFirstFile(pat, &fd);
	int count = 0;
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
			if (m->n >= MENU_MAX) break;
			menu_action(m, fd.cFileName, act_folder_pick, m->n, NULL);
			count++;
		} while (FindNextFile(h, &fd));
		FindClose(h);
	}
	if (!count) menu_text(m, "No folders here", NULL);
}

static void act_browse_drive(int letter) {
	char p[4] = { (char)letter, ':', 0, 0 };
	browse(p);
}

static void act_browse_drives(int v) {
	(void)v;
	char letters[16];
	int n = drives_list(letters);
	Menu *m = menu_push("Pick a drive");
	if (!n) menu_text(m, "No drives found", NULL);
	for (int i = 0; i < n; i++) {
		char label[8] = { letters[i], ':', 0 };
		menu_action(m, label, act_browse_drive, letters[i], NULL);
	}
}

static void act_folder_pick(int item) {
	Menu *m = menu_top();
	if (!m) return;
	if (item >= 0) {
		/* into a sub-folder */
		char p[300];
		snprintf(p, sizeof(p), "%s\\%s", m->title, m->items[item].label);
		browse(p);
		return;
	}
	/* add the folder this menu shows */
	char chosen[264];
	snprintf(chosen, sizeof(chosen), "%s", m->title);
	bool dup = false;
	for (int i = 0; i < n_paths; i++)
		if (same_path(paths[i], chosen)) dup = true;
	if (!dup && n_paths < MAX_PATHS) {
		snprintf(paths[n_paths++], sizeof(paths[0]), "%s", chosen);
		save_paths();
		folders_changed = true;
	}
	/* back to the folder list, now showing the new one */
	while (menu_depth() && strcmp(menu_top()->title, FOLDERS_TITLE)) menu_pop();
	menu_pop();
	act_folders(0);
}

static void scan(void);
static void act_rescan(int v) { (void)v; menu_close_all(); mode = MODE_BROWSE; scan(); art_checked = false; }

static void scan(void) {
	/* stay on the same game after a rescan */
	if (n_games && sel < n_games) snprintf(last_xbe, sizeof(last_xbe), "%s", games[sel].xbe);
	if (covers) {
		for (int i = 0; i < n_games; i++) cover_free(i);
		free(covers);
		covers = NULL;
	}
	SDL_LockMutex(load_lock);
	/* let a load in progress finish before the list changes */
	while (load_busy || load_want >= 0) { SDL_UnlockMutex(load_lock); SDL_Delay(5); SDL_LockMutex(load_lock); }
	if (load_result) SDL_FreeSurface(load_result);
	load_result = NULL;
	load_done = -1;
	free(games);
	games = NULL;
	char extra[MAX_PATHS * 262] = "";
	for (int i = 0; i < n_paths; i++) { strcat(extra, paths[i]); strcat(extra, "\n"); }
	n_games = games_scan(&games, extra);
	covers = calloc(n_games ? n_games : 1, sizeof(Cover));
	SDL_UnlockMutex(load_lock);
	sel = 0;
	for (int i = 0; i < n_games; i++)
		if (!strcmp(games[i].xbe, last_xbe)) { sel = i; break; }
	pos = sel;
	grid_scroll = sel / GRID_COLS;
	list_scroll = sel;
	hl_ready = false;
}

/* ---- main ---- */

int main(void) {
	load_state();
	/* drives and FTP first: if the picture ever fails, tbox.cfg can still be
	   fixed over FTP */
	drives_mount();
	net_begin();
	/* if the last start never got its picture up, fall back: first to the
	   automatic video mode, then to the software renderer */
	int failed_starts = 0;
	FILE *bf = fopen(BOOT_FILE, "r");
	if (bf) { if (fscanf(bf, "%d", &failed_starts) != 1) failed_starts = 1; fclose(bf); }
	if (failed_starts >= 1) video_res = RES_AUTO;
	if (failed_starts >= 2) software_render = true;
	bf = fopen(BOOT_FILE, "w");
	if (bf) { fprintf(bf, "%d\n", failed_starts + 1); fclose(bf); }
	if (!gfx_init(video_res, software_render) && !gfx_init(video_res, true)) { XReboot(); return 1; }
	if (SCREEN_W > 640) GRID_COLS = 7;
	if (!strncmp(gfx_mode_name(), "1080", 4)) KEEP_RANGE = 10;   /* 1080i's screen buffers take a lot of the Xbox's memory */
	gfx_set_offset((pos_x - 20) * 2, (pos_y - 20) * 2);
	IMG_Init(IMG_INIT_JPG | IMG_INIT_PNG);
	pad_init();
	if (led_pattern != LED_DEFAULT) led_apply();

	load_lock = SDL_CreateMutex();
	load_cond = SDL_CreateCond();
	SDL_CreateThread(loader, "covers", NULL);

	/* a first frame while the drives are scanned */
	gfx_background();
	text_draw(SCREEN_W / 2, 220 + OY, "Looking for games...", 20, C_TEXT_DIM, ALIGN_CENTER);
	gfx_present();
	scan();

	for (;;) {
		anim++;
		text_frame();
		Input in;
		pad_read(&in);
		covers_update();
		art_update();

		switch (mode) {
		case MODE_MENU:
			if (!menu_input(&in) && mode == MODE_MENU) {
				mode = MODE_BROWSE;
				if (folders_changed) { folders_changed = false; scan(); }
			}
			break;
		case MODE_MESSAGE:
		case MODE_CREDITS:
			if (in.down & (BTN_B | BTN_A | BTN_START)) mode = MODE_BROWSE;
			break;
		case MODE_PROMPT:
			if (prompt_t < 1) prompt_t += 0.1f;
			if (in.down & BTN_B) mode = MODE_BROWSE;
			else if (in.down & BTN_A && prompt_t > 0.5f) launch(games[sel].xbe);
			break;
		default: {
			if (in.down & BTN_START) { open_main_menu(); break; }
			if (!n_games) break;
			if (in.down & BTN_A) { mode = MODE_PROMPT; prompt_t = 0; break; }
			if (in.down & BTN_Y) { view = (view + 1) % VIEW_COUNT; hl_ready = false; save_state(); }
			if (in.down & BTN_X && n_games > 1) {
				int r;
				do r = rand() % n_games; while (r == sel);
				set_sel(r);
			}
			if (in.down & (BTN_L | BTN_R)) {
				char cur = first_letter(sel);
				int i = sel;
				if (in.down & BTN_R) { while (i < n_games - 1 && first_letter(i) == cur) i++; }
				else {
					if (i > 0 && first_letter(i - 1) != cur) i--;
					char c = first_letter(i);
					while (i > 0 && first_letter(i - 1) == c) i--;
				}
				set_sel(i);
			}
			int dx = (in.rep & BTN_RIGHT ? 1 : 0) - (in.rep & BTN_LEFT ? 1 : 0);
			int dy = (in.rep & BTN_DOWN ? 1 : 0) - (in.rep & BTN_UP ? 1 : 0);
			if (view == VIEW_GRID) { set_sel(sel + dx); if (dy) { int t = sel + dy * GRID_COLS; if (t >= 0 && t < n_games) set_sel(t); else if (dy > 0) set_sel(n_games - 1); } }
			else if (view == VIEW_LIST) { set_sel(sel + dy); if (dx) set_sel(sel + dx * 10); }
			else { set_sel(sel + dx); if (dy) set_sel(sel + dy * 10); }
		} break;
		}

		pos += (sel - pos) * 0.22f;
		if (fabsf(sel - pos) < 0.002f) pos = sel;

		bool modal = mode == MODE_MENU || mode == MODE_MESSAGE || mode == MODE_CREDITS;
		static bool snap_ok;
		if (modal && snap_ok && !gfx_fast()) {
			gfx_draw_snapshot();
			draw_top();
			if (mode == MODE_MENU) menu_draw();
			else if (mode == MODE_MESSAGE) draw_message();
			else draw_credits();
			draw_hints();
			gfx_present();
			continue;
		}
		if (!modal) snap_ok = false;
		gfx_background();
		if (!n_games) {
			text_draw(SCREEN_W / 2, 190 + OY, "No games found", 26, C_TEXT, ALIGN_CENTER);
			text_draw_wrapped(120 + OX, 232 + OY, "TBox looks in the Games folder on each drive (E:\\Games, F:\\Games, G:\\Games...). Each game needs its own folder with a default.xbe inside.", 16, C_TEXT_DIM, 400, 4);
		} else if (view == VIEW_GRID) draw_grid();
		else if (view == VIEW_LIST) draw_list();
		else draw_carousel();
		draw_top();
		if (modal) {
			if (gfx_fast()) gfx_rect(0, 0, SCREEN_W, SCREEN_H, 0x060A08C8);
			else {
				/* the first frame of a menu: keep a dark copy of the games behind it */
				gfx_snapshot();
				snap_ok = true;
				gfx_draw_snapshot();
				draw_top();
			}
			if (mode == MODE_MENU) menu_draw();
			else if (mode == MODE_MESSAGE) draw_message();
			else draw_credits();
		} else if (mode == MODE_PROMPT) draw_prompt();
		draw_hints();
		gfx_present();
		/* the picture works: this start counts as a good one */
		if (anim == 90) { DeleteFileA(BOOT_FILE); if (failed_starts) save_state(); }
	}
	return 0;
}
