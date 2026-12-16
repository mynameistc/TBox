#pragma once
#include "ui.h"

/* The file manager screen: browse drives, copy, move, rename, delete, make
 * folders, start programs. Copies run on a background thread. */

void files_open(void);
/* returns false when the player leaves the file manager */
bool files_input(const Input *in);
void files_draw(void);
void files_hints(float x, float y);

/* set by main: start a program (DOS path), and show a message */
extern void (*files_launch)(const char *xbe);
extern void (*files_message)(const char *text);
