#include "ui.h"
#include <string.h>
#include <stdio.h>

/* ---- controller ---- */

#define MAX_PADS 4
static SDL_GameController *pads[MAX_PADS];
static unsigned prev;
static int hold_frames[32];

void pad_init(void) {
	SDL_GameControllerEventState(SDL_ENABLE);
}

static void open_pads(void);
static bool pads_opened;

static void open_pads(void) {
	pads_opened = true;
	for (int i = 0; i < SDL_NumJoysticks() && i < MAX_PADS; i++)
		if (!pads[i] && SDL_IsGameController(i)) pads[i] = SDL_GameControllerOpen(i);
}

void pad_read(Input *in) {
	if (!pads_opened) open_pads();
	SDL_Event e;
	while (SDL_PollEvent(&e)) {
		if (e.type == SDL_CONTROLLERDEVICEADDED) open_pads();
		else if (e.type == SDL_CONTROLLERDEVICEREMOVED) {
			for (int i = 0; i < MAX_PADS; i++)
				if (pads[i] && !SDL_GameControllerGetAttached(pads[i])) { SDL_GameControllerClose(pads[i]); pads[i] = NULL; }
		}
	}
	unsigned b = 0;
	for (int i = 0; i < MAX_PADS; i++) {
		SDL_GameController *p = pads[i];
		if (!p) continue;
#define B(sdl, bit) if (SDL_GameControllerGetButton(p, sdl)) b |= bit
		B(SDL_CONTROLLER_BUTTON_A, BTN_A);
		B(SDL_CONTROLLER_BUTTON_B, BTN_B);
		B(SDL_CONTROLLER_BUTTON_X, BTN_X);
		B(SDL_CONTROLLER_BUTTON_Y, BTN_Y);
		B(SDL_CONTROLLER_BUTTON_START, BTN_START);
		B(SDL_CONTROLLER_BUTTON_BACK, BTN_BACK);
		B(SDL_CONTROLLER_BUTTON_LEFTSHOULDER, BTN_WHITE);
		B(SDL_CONTROLLER_BUTTON_RIGHTSHOULDER, BTN_BLACK);
		B(SDL_CONTROLLER_BUTTON_DPAD_UP, BTN_UP);
		B(SDL_CONTROLLER_BUTTON_DPAD_DOWN, BTN_DOWN);
		B(SDL_CONTROLLER_BUTTON_DPAD_LEFT, BTN_LEFT);
		B(SDL_CONTROLLER_BUTTON_DPAD_RIGHT, BTN_RIGHT);
#undef B
		if (SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_TRIGGERLEFT) > 12000) b |= BTN_L;
		if (SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_TRIGGERRIGHT) > 12000) b |= BTN_R;
		int ax = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTX), ay = SDL_GameControllerGetAxis(p, SDL_CONTROLLER_AXIS_LEFTY);
		if (ax < -16000) b |= BTN_LEFT;
		if (ax > 16000) b |= BTN_RIGHT;
		if (ay < -16000) b |= BTN_UP;
		if (ay > 16000) b |= BTN_DOWN;
	}
#ifdef HOST_TEST
	{ extern unsigned host_buttons(void); b |= host_buttons(); }
#endif
	in->held = b;
	in->down = b & ~prev;
	in->rep = in->down;
	for (int i = 0; i < 32; i++) {
		unsigned bit = 1u << i;
		if (b & bit) {
			hold_frames[i]++;
			/* repeat after a short wait, faster the longer it's held */
			int f = hold_frames[i];
			if (f > 18 && ((f < 60 && f % 5 == 0) || (f >= 60 && f % 2 == 0))) in->rep |= bit;
		} else hold_frames[i] = 0;
	}
	prev = b;
}

/* ---- pieces ---- */

void draw_panel(float x, float y, float w, float h) {
	gfx_round_rect(x - 2, y - 2, w + 4, h + 4, 16, C_ACCENT, C_ACCENT_DK);
	gfx_round_rect(x, y, w, h, 14, 0x1C2620F8u, 0x101612F8u);
}

static rgba fade(rgba c, unsigned char a) {
	return (c & 0xFFFFFF00u) | ((c & 0xFF) * a / 255);
}

/* a glossy domed face button, like the jewel buttons on the Xbox controller */
static void face_button(float x, float y, const char *t, rgba hi, rgba base, rgba dark, rgba letter, unsigned char a) {
	gfx_circle(x + 11, y + 12, 11, fade(0x00000070, a));            /* soft shadow */
	gfx_round_rect(x, y, 22, 22, 11, fade(dark, a), fade(dark, a));  /* rim */
	gfx_round_rect(x + 1.5f, y + 1.5f, 19, 19, 9, fade(hi, a), fade(base, a));
	gfx_round_rect(x + 5, y + 2.5f, 12, 7, 4, fade(0xFFFFFF60, a), fade(0xFFFFFF08, a));  /* shine */
	text_draw(x + 11, y + 3, t, 14, fade(letter, a), ALIGN_CENTER);
}

static void pill_button(float x, float y, float w, const char *t, rgba hi, rgba lo, rgba rim, rgba letter, unsigned char a) {
	gfx_round_rect(x, y + 2, w, 18, 9, fade(rim, a), fade(rim, a));
	gfx_round_rect(x + 1.5f, y + 3.5f, w - 3, 15, 7, fade(hi, a), fade(lo, a));
	text_draw(x + w / 2, y + 4, t, 11, fade(letter, a), ALIGN_CENTER);
}

static void trigger(float x, float y, const char *t, unsigned char a) {
	gfx_round_rect(x, y + 1, 18, 20, 6, fade(0x0C0E0DFF, a), fade(0x0C0E0DFF, a));
	gfx_round_rect(x + 1.5f, y + 2.5f, 15, 17, 5, fade(0x6A706CFF, a), fade(0x2A2E2BFF, a));
	text_draw(x + 9, y + 4, t, 12, fade(0xF2F4F2FF, a), ALIGN_CENTER);
}

static void dpad_lr(float x, float y, unsigned char a) {
	/* a little d-pad with its left and right arms lit */
	gfx_circle(x + 11, y + 11, 11, fade(0x2E3431FF, a));
	gfx_round_rect(x + 8, y + 2, 6, 18, 2, fade(0x7A827DFF, a), fade(0x555C58FF, a));
	gfx_round_rect(x + 2, y + 8, 18, 6, 2, fade(0xE6ECE8FF, a), fade(0xB9C2BCFF, a));
	gfx_circle(x + 11, y + 11, 2, fade(0x2A2E2BFF, a));
}

void button_glyph(float x, float y, unsigned btn, unsigned char a) {
	/* x,y = top-left of a 22px-high glyph */
	switch (btn) {
	case BTN_A: face_button(x, y, "A", 0x8EE35FFF, 0x3D9A1FFF, 0x1D4A0FFF, 0xFFFFFFFF, a); return;
	case BTN_B: face_button(x, y, "B", 0xFF7A7AFF, 0xC4202AFF, 0x5E0E12FF, 0xFFFFFFFF, a); return;
	case BTN_X: face_button(x, y, "X", 0x7FB0FFFF, 0x2357C4FF, 0x0F275EFF, 0xFFFFFFFF, a); return;
	case BTN_Y: face_button(x, y, "Y", 0xFFE680FF, 0xE0A810FF, 0x6A4E05FF, 0x3A2A00FF, a); return;
	case BTN_WHITE: face_button(x, y, "", 0xFFFFFFFF, 0xC9CFCBFF, 0x5A605CFF, 0, a); return;
	case BTN_BLACK: face_button(x, y, "", 0x5A605CFF, 0x141615FF, 0x000000FF, 0, a); return;
	case BTN_START: pill_button(x, y, 50, "START", 0xF4F6F4FF, 0xB4BCB6FF, 0x3A3F3CFF, 0x1A201DFF, a); return;
	case BTN_BACK: pill_button(x, y, 46, "BACK", 0x5A605CFF, 0x1E2220FF, 0x0C0E0DFF, 0xF2F4F2FF, a); return;
	case BTN_LR: trigger(x, y, "L", a); trigger(x + 21, y, "R", a); return;
	case BTN_DPAD_LR: dpad_lr(x, y, a); return;
	default: pill_button(x, y, 26, "?", 0xF4F6F4FF, 0xB4BCB6FF, 0x3A3F3CFF, 0x1A201DFF, a); return;
	}
}

static float glyph_w(unsigned btn) {
	switch (btn) {
	case BTN_START: return 50;
	case BTN_BACK: return 46;
	case BTN_LR: return 39;
	default: return btn & (BTN_A | BTN_B | BTN_X | BTN_Y | BTN_WHITE | BTN_BLACK | BTN_DPAD_LR) ? 22 : 26;
	}
}

/* hints are collected during the frame and drawn centred by hints_flush() */
#define HINT_MAX 10
static struct { unsigned btn; char label[32]; float y; } hq[HINT_MAX];
static int nhq;

float hint(float x, float y, unsigned btn, const char *label) {
	if (nhq < HINT_MAX) {
		hq[nhq].btn = btn;
		snprintf(hq[nhq].label, sizeof(hq[nhq].label), "%s", label);
		hq[nhq].y = y;
		nhq++;
	}
	return x + glyph_w(btn) + 7 + text_width(label, 16) + 26;
}

void hints_flush(float center_x) {
	float w = 0;
	for (int i = 0; i < nhq; i++) w += glyph_w(hq[i].btn) + 7 + text_width(hq[i].label, 16) + (i ? 26 : 0);
	float x = center_x - w / 2;
	for (int i = 0; i < nhq; i++) {
		button_glyph(x, hq[i].y, hq[i].btn, 255);
		x += glyph_w(hq[i].btn) + 7;
		text_draw(x, hq[i].y + 2, hq[i].label, 16, C_TEXT, ALIGN_LEFT);
		x += text_width(hq[i].label, 16) + 26;
	}
	nhq = 0;
}

void button_box(float x, float y, float w, unsigned btn, const char *label, rgba top, rgba bot, unsigned char a) {
	gfx_round_rect(x, y, w, 44, 22, (top & 0xFFFFFF00) | a, (bot & 0xFFFFFF00) | a);
	float tw = 22 + 10 + text_width(label, 20);
	float x0 = x + (w - tw) / 2;
	button_glyph(x0, y + 11, btn, a);
	text_draw(x0 + 32, y + 10, label, 20, (C_TEXT & 0xFFFFFF00) | a, ALIGN_LEFT);
}

/* ---- menus ---- */

#define STACK 12
static Menu stack[STACK];
static int depth;

#define PX ((SCREEN_W - PW) / 2)
#define PY (60 + OY)
#define PW 460
#define PH 360
#define ROW_H 30
#define ROWS 8

/* info rows can be moved onto (so long lists scroll), they just do nothing */
static bool selectable(const MenuItem *it) { return it->type != MI_HEADER && it->type != MI_TEXT; }

Menu *menu_push(const char *title) {
	if (depth == STACK) depth--;
	Menu *m = &stack[depth++];
	memset(m, 0, sizeof(*m));
	snprintf(m->title, sizeof(m->title), "%s", title);
	return m;
}

static MenuItem *add(Menu *m, MenuType t, const char *label, const char *hint) {
	if (m->n == MENU_MAX) return &m->items[MENU_MAX - 1];
	MenuItem *it = &m->items[m->n++];
	memset(it, 0, sizeof(*it));
	it->type = t;
	snprintf(it->label, sizeof(it->label), "%s", label);
	it->hint = hint;
	/* the first selectable item starts selected */
	if (!selectable(&m->items[m->sel]) && selectable(it)) m->sel = m->n - 1;
	return it;
}

void menu_header(Menu *m, const char *label) { add(m, MI_HEADER, label, NULL); }
void menu_text(Menu *m, const char *label, const char *hint) { add(m, MI_TEXT, label, hint); }
void menu_value(Menu *m, const char *value) {
	if (m->n) snprintf(m->items[m->n - 1].value, sizeof(m->items[0].value), "%s", value ? value : "");
}

void menu_info(Menu *m, const char *label, const char *value, const char *hint) {
	MenuItem *it = add(m, MI_INFO, label, hint);
	snprintf(it->value, sizeof(it->value), "%s", value ? value : "");
}

void menu_action(Menu *m, const char *label, void (*fn)(int), int arg, const char *hint) {
	MenuItem *it = add(m, MI_ACTION, label, hint);
	it->fn = fn;
	it->arg = arg;
}

void menu_enum(Menu *m, const char *label, int *val, const char *const *names, int count, void (*changed)(int), const char *hint) {
	MenuItem *it = add(m, MI_ENUM, label, hint);
	it->val = val;
	it->names = names;
	it->count = count;
	it->fn = changed;
}

static const char *const ONOFF[] = { "Off", "On" };
void menu_toggle(Menu *m, const char *label, int *val, void (*changed)(int), const char *hint) {
	MenuItem *it = add(m, MI_TOGGLE, label, hint);
	it->val = val;
	it->names = ONOFF;
	it->count = 2;
	it->fn = changed;
}

void menu_close_all(void) { depth = 0; }
void menu_pop(void) { if (depth) depth--; }
Menu *menu_top(void) { return depth ? &stack[depth - 1] : NULL; }
int menu_depth(void) { return depth; }

bool menu_input(const Input *in) {
	if (!depth) return false;
	Menu *m = &stack[depth - 1];
	if (in->down & BTN_B) { depth--; return depth > 0; }
	int dy = (in->rep & BTN_DOWN ? 1 : 0) - (in->rep & BTN_UP ? 1 : 0);
	if (dy) {
		int i = m->sel;
		for (int k = 0; k < m->n; k++) {
			i += dy;
			if (i < 0 || i >= m->n) break;
			if (selectable(&m->items[i])) { m->sel = i; break; }
		}
	}
	MenuItem *it = &m->items[m->sel];
	if (!selectable(it)) return true;
	int dx = (in->rep & BTN_RIGHT ? 1 : 0) - (in->rep & BTN_LEFT ? 1 : 0);
	if ((it->type == MI_ENUM || it->type == MI_TOGGLE) && (dx || in->down & BTN_A)) {
		int v = *it->val + (dx ? dx : 1);
		if (v < 0) v = it->count - 1;
		if (v >= it->count) v = 0;
		*it->val = v;
		if (it->fn) it->fn(v);
	} else if (it->type == MI_ACTION && in->down & BTN_A && it->fn) {
		it->fn(it->arg);
	}
	return depth > 0;
}

void menu_draw(void) {
	if (!depth) return;
	Menu *m = &stack[depth - 1];
	draw_panel(PX, PY, PW, PH);
	text_draw_fit(PX + 24, PY + 16, m->title, 22, C_TEXT, ALIGN_LEFT, PW - 48);
	float top = PY + 54, lx = PX + 20, rx = PX + PW - 22;
	/* keep the selection in view */
	int target = m->sel - ROWS / 2;
	if (target > m->n - ROWS) target = m->n - ROWS;
	if (target < 0) target = 0;
	m->scroll += (target - m->scroll) * 0.35f;
	for (int i = 0; i < m->n; i++) {
		MenuItem *it = &m->items[i];
		float y = top + (i - m->scroll) * ROW_H;
		/* rows only partly inside are skipped (SDL 2.0.9's software clip rects crash) */
		if (y < top - 4 || y + ROW_H > top + ROWS * ROW_H + 4) continue;
		if (it->type == MI_HEADER) {
			text_draw(lx, y + 8, it->label, 15, C_ACCENT, ALIGN_LEFT);
			float tw = text_width(it->label, 15);
			gfx_rect(lx + tw + 10, y + 17, rx - lx - tw - 10, 1, 0x5DC23A60);
			continue;
		}
		bool s = i == m->sel;
		if (s) gfx_round_rect(lx - 8, y + 2, rx - lx + 16, ROW_H - 3, 9, C_ACCENT, C_ACCENT_DK);
		char val[64] = "";
		if (it->type == MI_ENUM || it->type == MI_TOGGLE) {
			int v = *it->val;
			if (v < 0) v = 0;
			if (v >= it->count) v = it->count - 1;
			snprintf(val, sizeof(val), "%s", it->names[v]);
		} else snprintf(val, sizeof(val), "%s", it->value);   /* info rows, and actions that show a value */
		float label_w = rx - lx - 6;
		if (*val) {
			float vw = text_width(val, 16);
			if (vw > (rx - lx) * 0.5f) vw = (rx - lx) * 0.5f;
			label_w -= vw + 30;
			text_draw_fit(rx, y + 6, val, 16, s ? C_TEXT : C_TEXT_DIM, ALIGN_RIGHT, (rx - lx) * 0.5f);
			if (s && (it->type == MI_ENUM || it->type == MI_TOGGLE)) text_draw(rx - vw - 10, y + 6, "<", 16, C_TEXT, ALIGN_RIGHT);
		} else if (it->type == MI_ACTION) {
			text_draw(rx, y + 6, ">", 16, s ? C_TEXT : C_TEXT_DIM, ALIGN_RIGHT);
			label_w -= 20;
		}
		text_draw_fit(lx + 6, y + 6, it->label, 16, s ? C_TEXT : (it->type == MI_TEXT || it->type == MI_INFO) ? C_TEXT_DIM : 0xD6E0D9FF, ALIGN_LEFT, label_w);
	}
	MenuItem *it = &m->items[m->sel];
	if (it->hint) {
		gfx_rect(PX + 20, PY + PH - 58, PW - 40, 1, 0x5DC23A40);
		text_draw_wrapped(PX + 24, PY + PH - 50, it->hint, 14, C_TEXT_DIM, PW - 48, 2);
	}
}

void menu_hints(float x, float y) {
	if (!depth) return;
	Menu *m = &stack[depth - 1];
	MenuItem *it = &m->items[m->sel];
	if (it->type == MI_ENUM || it->type == MI_TOGGLE) x = hint(x, y, BTN_DPAD_LR, "Change");
	else if (it->type == MI_ACTION) x = hint(x, y, BTN_A, "Select");
	hint(x, y, BTN_B, "Back");
}
