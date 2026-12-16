#pragma once
#include "gfx.h"

/* theme: Xbox green on near-black */
#define C_TEXT      0xF2F7F3FFu
#define C_TEXT_DIM  0xA8B8AEFFu
#define C_ACCENT    0x5DC23AFFu
#define C_ACCENT_DK 0x2C7A1CFFu

/* buttons, as bits */
enum {
	BTN_A = 1 << 0, BTN_B = 1 << 1, BTN_X = 1 << 2, BTN_Y = 1 << 3,
	BTN_START = 1 << 4, BTN_BACK = 1 << 5, BTN_L = 1 << 6, BTN_R = 1 << 7,
	BTN_WHITE = 1 << 8, BTN_BLACK = 1 << 9,
	BTN_UP = 1 << 10, BTN_DOWN = 1 << 11, BTN_LEFT = 1 << 12, BTN_RIGHT = 1 << 13,
	BTN_LR = 1 << 20,      /* glyph only: "L / R" */
	BTN_DPAD_LR = 1 << 21, /* glyph only: left/right */
};

typedef struct {
	unsigned held, down, rep;   /* rep = pressed now, or held long enough to repeat */
} Input;

void pad_init(void);
void pad_read(Input *in);

void draw_panel(float x, float y, float w, float h);
float hint(float x, float y, unsigned button, const char *label);
void hints_flush(float center_x);   /* draws the hints given this frame, centred */
void button_glyph(float x, float y, unsigned button, unsigned char alpha);
void button_box(float x, float y, float w, unsigned button, const char *label, rgba top, rgba bot, unsigned char alpha);

/* settings-style menus */
#define MENU_MAX 200
typedef enum { MI_HEADER, MI_ACTION, MI_ENUM, MI_TOGGLE, MI_TEXT, MI_INFO } MenuType;
typedef struct {
	MenuType type;
	char label[96];
	char value[64];     /* MI_INFO: shown on the right */
	const char *hint;
	int *val;
	const char *const *names;
	int count;
	void (*fn)(int);
	int arg;
} MenuItem;
typedef struct {
	char title[264];
	MenuItem items[MENU_MAX];
	int n, sel;
	float scroll;
} Menu;

Menu *menu_push(const char *title);
void menu_header(Menu *m, const char *label);
void menu_action(Menu *m, const char *label, void (*fn)(int), int arg, const char *hint);
void menu_enum(Menu *m, const char *label, int *val, const char *const *names, int count, void (*changed)(int), const char *hint);
void menu_toggle(Menu *m, const char *label, int *val, void (*changed)(int), const char *hint);
void menu_text(Menu *m, const char *label, const char *hint);
void menu_value(Menu *m, const char *value);   /* a value shown on the right of the last item */
void menu_info(Menu *m, const char *label, const char *value, const char *hint);   /* label ... value, not selectable */
bool menu_input(const Input *in);   /* false once the last menu closes */
void menu_draw(void);
void menu_hints(float x, float y);
void menu_close_all(void);
void menu_pop(void);
Menu *menu_top(void);
int menu_depth(void);
