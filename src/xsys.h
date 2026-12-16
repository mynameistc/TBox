#pragma once
#include <stdbool.h>

/* The Xbox's own settings and sensors: temperatures and fan (through the
 * system management controller), the console's saved settings (video, audio,
 * language, time zone), the clock, and the network settings. */

typedef struct {
	int cpu_temp, board_temp;      /* degrees C, or -1 if unknown */
	int fan;                       /* percent, or -1 */
	char hw[32];                   /* "1.0", "1.1", "1.2-1.5", "1.6" ... */
	char kernel[32];
	char serial[16];
	char mac[20];
	char region[24];
	char tv[16];                   /* NTSC-M, NTSC-J, PAL */
	char dvd_region[16];
	char av_pack[24];
} XSysInfo;

void xsys_read(XSysInfo *info, bool sensors_only);

/* fan: 0 = automatic, otherwise a percentage (the controller works in 2% steps) */
void xsys_set_fan(int percent);

/* console settings, as the Xbox dashboard stores them */
enum { XV_480P = 1, XV_720P = 2, XV_1080I = 4 };
enum { XA_STEREO, XA_MONO, XA_SURROUND };
enum { XS_NORMAL, XS_WIDESCREEN, XS_LETTERBOX };
typedef struct {
	int hd_modes;          /* XV_* bits */
	int screen;            /* XS_* */
	int audio;             /* XA_* */
	bool dolby, dts;
	int language;          /* 1 English, 2 Japanese, 3 German, 4 French, 5 Spanish, 6 Italian, 7 Korean, 8 Chinese, 9 Portuguese */
	int tz;                /* index into xsys_zones, or -1 if it's something else */
	bool dst;
} XSettings;

bool xsys_get_settings(XSettings *s);
bool xsys_set_video(int hd_modes, int screen);
bool xsys_set_audio(int audio, bool dolby, bool dts);
bool xsys_set_language(int language);
bool xsys_set_time_zone(int zone, bool dst);
bool xsys_set_clock(int year, int month, int day, int hour, int minute);   /* local time */

extern const char *const XSYS_ZONE_NAMES[];
extern const int XSYS_ZONE_COUNT;

/* network settings (used the next time TBox starts) */
typedef struct {
	bool manual;
	char ip[16], mask[16], gateway[16], dns1[16], dns2[16];
} XNet;
bool xsys_get_net(XNet *n);
bool xsys_set_net(const XNet *n);
