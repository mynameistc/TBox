#pragma once
/* controller button pictures, ARGB8888 */
typedef struct { int w, h; const unsigned int *px; } Icon;
extern const Icon icon_a, icon_b, icon_x, icon_y, icon_white, icon_black,
	icon_start, icon_back, icon_lt, icon_rt, icon_dpad_lr;
