#include "dialogs.h"
#include <string.h>
#include <stdio.h>

/* ---- keyboard ---- */

#define KB_COLS 10
#define KB_ROWS 5      /* four rows of characters, then the action row */
static const char *const KEYS_LOWER[4] = { "1234567890", "qwertyuiop", "asdfghjkl-", "zxcvbnm_.'" };
static const char *const KEYS_UPPER[4] = { "!@#$%^&()+", "QWERTYUIOP", "ASDFGHJKL=", "ZXCVBNM,;~" };
static const char *const KEYS_IP[4]    = { "1234567890", ".         ", "          ", "          " };
enum { ACT_SHIFT, ACT_SPACE, ACT_DELETE, ACT_DONE, ACT_COUNT };
static const char *const ACT_NAMES[ACT_COUNT] = { "Shift", "Space", "Delete", "Done" };

static bool kb_on, kb_shift, kb_ip;
static char kb_title[96], kb_text[128];
static int kb_len, kb_cur, kb_max, kb_row, kb_col, kb_arg;
static void (*kb_done)(const char *, int);

void osk_open(const char *title, const char *initial, int max_len, bool ip_only,
              void (*done)(const char *, int), int arg) {
	snprintf(kb_title, sizeof(kb_title), "%s", title);
	snprintf(kb_text, sizeof(kb_text), "%s", initial ? initial : "");
	kb_max = max_len < (int)sizeof(kb_text) - 1 ? max_len : (int)sizeof(kb_text) - 1;
	kb_text[kb_max] = 0;
	kb_len = kb_cur = strlen(kb_text);
	kb_row = 1;
	kb_col = 0;
	kb_shift = false;
	kb_ip = ip_only;
	if (ip_only) kb_row = 0;
	kb_done = done;
	kb_arg = arg;
	kb_on = true;
}

bool osk_active(void) { return kb_on; }

static char key_at(int r, int c) {
	const char *const *rows = kb_ip ? KEYS_IP : kb_shift ? KEYS_UPPER : KEYS_LOWER;
	char ch = rows[r][c];
	return ch == ' ' ? 0 : ch;
}

static void type_char(char ch) {
	if (kb_len >= kb_max) return;
	memmove(kb_text + kb_cur + 1, kb_text + kb_cur, kb_len - kb_cur + 1);
	kb_text[kb_cur++] = ch;
	kb_len++;
}

static void delete_char(void) {
	if (!kb_cur) return;
	memmove(kb_text + kb_cur - 1, kb_text + kb_cur, kb_len - kb_cur + 1);
	kb_cur--;
	kb_len--;
}

static void finish(void) {
	kb_on = false;
	if (kb_done) kb_done(kb_text, kb_arg);
}

/* on the action row, the 10 columns map onto 4 wide keys */
static int act_of_col(int c) { return c * ACT_COUNT / KB_COLS; }
static int col_of_act(int a) { return a * KB_COLS / ACT_COUNT; }

void osk_input(const Input *in) {
	if (!kb_on) return;
	if (in->down & BTN_B) { kb_on = false; return; }
	if (in->down & BTN_START) { finish(); return; }
	if (in->rep & BTN_X) delete_char();
	if (in->down & BTN_Y && !kb_ip) kb_shift = !kb_shift;
	if (in->rep & BTN_L && kb_cur > 0) kb_cur--;
	if (in->rep & BTN_R && kb_cur < kb_len) kb_cur++;

	int dx = (in->rep & BTN_RIGHT ? 1 : 0) - (in->rep & BTN_LEFT ? 1 : 0);
	int dy = (in->rep & BTN_DOWN ? 1 : 0) - (in->rep & BTN_UP ? 1 : 0);
	if (kb_row == 4) {
		int a = act_of_col(kb_col) + dx;
		if (a < 0) a = ACT_COUNT - 1;
		if (a >= ACT_COUNT) a = 0;
		kb_col = col_of_act(a);
	} else {
		kb_col = (kb_col + dx + KB_COLS) % KB_COLS;
	}
	if (dy) {
		/* skip blank keys (the IP pad) */
		for (int tries = 0; tries < KB_ROWS; tries++) {
			kb_row = (kb_row + dy + KB_ROWS) % KB_ROWS;
			if (kb_row == 4 || key_at(kb_row, kb_col)) break;
		}
	}
	if (kb_row < 4 && !key_at(kb_row, kb_col)) kb_col = 0;

	if (in->down & BTN_A) {
		if (kb_row < 4) {
			char ch = key_at(kb_row, kb_col);
			if (ch) type_char(ch);
		} else {
			switch (act_of_col(kb_col)) {
			case ACT_SHIFT: if (!kb_ip) kb_shift = !kb_shift; break;
			case ACT_SPACE: if (!kb_ip) type_char(' '); break;
			case ACT_DELETE: delete_char(); break;
			case ACT_DONE: finish(); break;
			}
		}
	}
}

void osk_draw(void) {
	if (!kb_on) return;
	gfx_rect(0, 0, SCREEN_W, SCREEN_H, 0x060A08B0);
	float kw = 44, kh = 36, g = 6;
	float w = KB_COLS * kw + (KB_COLS - 1) * g + 48, h = 360;
	float x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2 - 8;
	draw_panel(x, y, w, h);
	text_draw_fit(x + 24, y + 16, kb_title, 20, C_TEXT, ALIGN_LEFT, w - 48);

	/* the text, with a cursor */
	float fx = x + 24, fy = y + 50, fw = w - 48;
	gfx_round_rect(fx, fy, fw, 38, 8, 0x0B100DFFu, 0x0B100DFFu);
	char before[128];
	snprintf(before, sizeof(before), "%.*s", kb_cur, kb_text);
	float tw = text_width(kb_text, 20), cw = text_width(before, 20);
	float shift = tw > fw - 24 ? tw - (fw - 24) : 0;   /* long text scrolls left */
	if (cw - shift < 0) shift = cw;
	text_draw(fx + 12 - shift, fy + 8, kb_text, 20, C_TEXT, ALIGN_LEFT);
	if ((SDL_GetTicks() / 500) % 2 == 0) gfx_rect(fx + 12 + cw - shift, fy + 7, 2, 24, C_ACCENT);
	char count[24];
	snprintf(count, sizeof(count), "%d / %d", kb_len, kb_max);
	text_draw(fx + fw, fy + 42, count, 12, C_TEXT_DIM, ALIGN_RIGHT);

	float ky = fy + 64;
	for (int r = 0; r < 4; r++)
		for (int c = 0; c < KB_COLS; c++) {
			char ch = key_at(r, c);
			if (!ch) continue;
			float kx = x + 24 + c * (kw + g), yy = ky + r * (kh + g);
			bool s = r == kb_row && c == kb_col;
			gfx_round_rect(kx, yy, kw, kh, 7, s ? C_ACCENT : 0x2A3530FFu, s ? C_ACCENT_DK : 0x1E2722FFu);
			char t[2] = { ch, 0 };
			text_draw(kx + kw / 2, yy + 8, t, 18, C_TEXT, ALIGN_CENTER);
		}
	float ay = ky + 4 * (kh + g), aw = (KB_COLS * kw + (KB_COLS - 1) * g - (ACT_COUNT - 1) * g) / ACT_COUNT;
	for (int a = 0; a < ACT_COUNT; a++) {
		if (kb_ip && (a == ACT_SHIFT || a == ACT_SPACE)) continue;
		float ax = x + 24 + a * (aw + g);
		bool s = kb_row == 4 && act_of_col(kb_col) == a;
		bool on = a == ACT_SHIFT && kb_shift;
		gfx_round_rect(ax, ay, aw, kh, 7, s ? C_ACCENT : on ? 0x3C5A45FFu : 0x2A3530FFu, s ? C_ACCENT_DK : on ? 0x2C4535FFu : 0x1E2722FFu);
		text_draw(ax + aw / 2, ay + 9, ACT_NAMES[a], 16, C_TEXT, ALIGN_CENTER);
	}
}

void osk_hints(float x, float y) {
	x = hint(x, y, BTN_A, "Type");
	x = hint(x, y, BTN_X, "Delete");
	if (!kb_ip) x = hint(x, y, BTN_Y, "Shift");
	x = hint(x, y, BTN_LR, "Cursor");
	x = hint(x, y, BTN_START, "Done");
	hint(x, y, BTN_B, "Cancel");
}

/* ---- yes / no ---- */

static bool cf_on;
static int cf_sel, cf_arg;
static char cf_text[300], cf_yes[40];
static void (*cf_fn)(int);

void confirm_open(const char *question, const char *yes_label, void (*fn)(int), int arg) {
	snprintf(cf_text, sizeof(cf_text), "%s", question);
	snprintf(cf_yes, sizeof(cf_yes), "%s", yes_label ? yes_label : "Yes");
	cf_fn = fn;
	cf_arg = arg;
	cf_sel = 1;   /* "Cancel" is selected first */
	cf_on = true;
}

bool confirm_active(void) { return cf_on; }

void confirm_input(const Input *in) {
	if (!cf_on) return;
	if (in->down & BTN_B) { cf_on = false; return; }
	if (in->rep & (BTN_LEFT | BTN_RIGHT)) cf_sel = !cf_sel;
	if (in->down & BTN_A) {
		cf_on = false;
		if (cf_sel == 0 && cf_fn) cf_fn(cf_arg);
	}
}

void confirm_draw(void) {
	if (!cf_on) return;
	gfx_rect(0, 0, SCREEN_W, SCREEN_H, 0x060A08B0);
	float w = 440, h = 190, x = (SCREEN_W - w) / 2, y = (SCREEN_H - h) / 2 - 10;
	draw_panel(x, y, w, h);
	text_draw_wrapped(x + 26, y + 24, cf_text, 18, C_TEXT, w - 52, 4);
	float bw = (w - 52 - 12) / 2, by = y + h - 64;
	for (int i = 0; i < 2; i++) {
		bool s = cf_sel == i;
		float bx = x + 26 + i * (bw + 12);
		gfx_round_rect(bx, by, bw, 40, 20, s ? (i ? 0x6B7570FFu : 0xD8434AFFu) : 0x2A3530FFu, s ? (i ? 0x454E4AFFu : 0x9E242BFFu) : 0x1E2722FFu);
		text_draw(bx + bw / 2, by + 10, i ? "Cancel" : cf_yes, 18, C_TEXT, ALIGN_CENTER);
	}
}

void confirm_hints(float x, float y) {
	x = hint(x, y, BTN_DPAD_LR, "Choose");
	x = hint(x, y, BTN_A, "OK");
	hint(x, y, BTN_B, "Cancel");
}
