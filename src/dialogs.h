#pragma once
#include "ui.h"

/* On-screen keyboard. done() gets the text when the player picks Done. */
void osk_open(const char *title, const char *initial, int max_len, bool ip_only,
              void (*done)(const char *text, int arg), int arg);
bool osk_active(void);
void osk_input(const Input *in);
void osk_draw(void);
void osk_hints(float x, float y);

/* A yes/no question. fn(arg) runs on yes. */
void confirm_open(const char *question, const char *yes_label, void (*fn)(int), int arg);
bool confirm_active(void);
void confirm_input(const Input *in);
void confirm_draw(void);
void confirm_hints(float x, float y);
