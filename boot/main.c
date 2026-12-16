/* TBox boot launcher.
 *
 * Installed as the file the BIOS boots (C:\evoxdash.xbe on EvoX M8). It starts
 * TBox from its own folder, so TBox keeps its settings and covers where they
 * are, with nothing shown on screen. The backup dashboard starts instead only
 * if TBox is missing or failed to start three times in a row; TBox's menu can
 * also open it (Power > Backup dashboard).
 *
 * Paths can be changed in C:\tboxboot.cfg:
 *   tbox=E:\Apps\TBox\default.xbe
 *   backup=E:\Dashboards\UnleashX\default.xbe
 */
#include <hal/video.h>
#include <hal/debug.h>
#include <hal/xbox.h>
#include <windows.h>
#include <nxdk/mount.h>
#include <SDL.h>
#include <stdio.h>
#include <string.h>
#include <ctype.h>
#include <stdlib.h>

/* the 8x16 font nxdk's debug screen uses, drawn bigger here */
static const unsigned char FONT[] = {
#include <font_unscii_16.h>
};

static const struct { char letter; int part; } DRIVES[] = {
	{ 'C', 2 }, { 'E', 1 }, { 'F', 6 }, { 'G', 7 }, { 'H', 8 }, { 'I', 9 },
};

static int partition(char letter) {
	letter = toupper((unsigned char)letter);
	for (unsigned i = 0; i < sizeof(DRIVES) / sizeof(DRIVES[0]); i++)
		if (DRIVES[i].letter == letter) return DRIVES[i].part;
	return 0;
}

static bool exists(const char *dos) {
	DWORD a = GetFileAttributesA(dos);
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* true if dos is a whole XBE: the right header, and every section's data
   actually in the file (a cut-off upload fails this) */
static char why[200];   /* what xbe_ok() found, for the log */

static bool xbe_ok(const char *dos) {
	snprintf(why, sizeof(why), "missing");
	if (!exists(dos)) return false;
	FILE *f = fopen(dos, "rb");
	snprintf(why, sizeof(why), "can't open (error %lu)", GetLastError());
	if (!f) return false;
	snprintf(why, sizeof(why), "not an XBE header");
	unsigned char h[0x180];
	bool ok = fread(h, 1, sizeof(h), f) == sizeof(h) && !memcmp(h, "XBEH", 4);
	if (ok) {
		fseek(f, 0, SEEK_END);
		long size = ftell(f);
		unsigned base, nsec, secs;
		memcpy(&base, h + 0x104, 4);
		memcpy(&nsec, h + 0x11C, 4);
		memcpy(&secs, h + 0x120, 4);
		ok = base == 0x10000 && nsec > 0 && nsec < 64 && secs > base;
		for (unsigned i = 0; ok && i < nsec; i++) {
			unsigned char sh[56];
			ok = fseek(f, (long)(secs - base + i * 56), SEEK_SET) == 0 && fread(sh, 1, 56, f) == 56;
			if (!ok) break;
			unsigned raw, rsize;
			memcpy(&raw, sh + 12, 4);
			memcpy(&rsize, sh + 16, 4);
			ok = (unsigned long long)raw + rsize <= (unsigned long long)size;
			if (!ok) snprintf(why, sizeof(why), "cut off: section %u needs %u bytes, file has %ld", i, raw + rsize, size);
		}
		if (ok) snprintf(why, sizeof(why), "ok, %ld bytes", size);
	}
	fclose(f);
	return ok;
}

/* C:\\tboxboot_log.txt says what the launcher decided, last start only */
static FILE *log_fp;
static void logline(const char *a, const char *b) {
	if (!log_fp) log_fp = fopen("C:\\tboxboot_log.txt", "w");
	if (log_fp) { fprintf(log_fp, "%s%s\n", a, b); fflush(log_fp); }
}

static void start(const char *dos) {
	int p = partition(dos[0]);
	if (!p || dos[1] != ':') return;
	char dev[400];
	snprintf(dev, sizeof(dev), "\\Device\\Harddisk0\\Partition%d%s", p, dos + 2);
	logline("starting ", dev);
	if (log_fp) { fclose(log_fp); log_fp = NULL; }
	XLaunchXBE(dev);   /* returns only if it failed */
	logline("  that failed: ", dos);
}

static void read_cfg(char *tbox, char *backup, int n) {
	FILE *f = fopen("C:\\tboxboot.cfg", "r");
	if (!f) return;
	char line[400];
	while (fgets(line, sizeof(line), f)) {
		line[strcspn(line, "\r\n")] = 0;
		if (!strncmp(line, "tbox=", 5) && line[5]) snprintf(tbox, n, "%s", line + 5);
		else if (!strncmp(line, "backup=", 7) && line[7]) snprintf(backup, n, "%s", line + 7);
	}
	fclose(f);
}

/* TBox writes tbox_starting.txt when it starts and deletes it once it's up;
   the number in it counts starts that didn't get that far */
static int failed_starts(const char *tbox) {
	char path[320];
	snprintf(path, sizeof(path), "%s", tbox);
	char *slash = strrchr(path, '\\');
	if (!slash) return 0;
	strcpy(slash + 1, "tbox_starting.txt");
	FILE *f = fopen(path, "r");
	if (!f) return 0;
	int n = 1;
	if (fscanf(f, "%d", &n) != 1) n = 1;
	fclose(f);
	return n;
}

/* true if B is held on any controller during a short look (nothing on screen).
   The launcher used to wait for this; the 0.23 build without SDL wouldn't
   load on a real Xbox (error 13), so it's linked and used again, briefly. */
static bool b_held(void) {
	if (SDL_Init(SDL_INIT_GAMECONTROLLER) < 0) return false;
	Uint32 until = SDL_GetTicks() + 400;
	bool held = false;
	while (!held && SDL_GetTicks() < until) {
		SDL_Event e;
		while (SDL_PollEvent(&e)) {}
		for (int i = 0; i < SDL_NumJoysticks(); i++) {
			if (!SDL_IsGameController(i)) continue;
			SDL_GameController *c = SDL_GameControllerOpen(i);
			if (c && SDL_GameControllerGetButton(c, SDL_CONTROLLER_BUTTON_B)) held = true;
		}
		SDL_Delay(30);
	}
	SDL_Quit();
	return held;
}

/* ---- screen ----
 * The launcher shows its message in the same video mode TBox will use, so a
 * scaler (like an RT4K) only has to lock onto one signal instead of switching
 * 480 -> 1080i a second later. */

static int scr_w, scr_h, scr_scale, text_y;

static void screen_open(const char *tbox) {
	/* TBox's picture setting: tbox.txt next to it, video=0 auto, 1 480, 2 720p, 3 1080i */
	int video = 0;
	char path[320];
	snprintf(path, sizeof(path), "%s", tbox);
	char *slash = strrchr(path, '\\');
	if (slash) {
		strcpy(slash + 1, "tbox.txt");
		FILE *f = fopen(path, "r");
		if (f) {
			char line[64];
			while (fgets(line, sizeof(line), f))
				if (!strncmp(line, "video=", 6)) video = atoi(line + 6);
			fclose(f);
		}
	}
	static const int modes[][2] = { { 1920, 1080 }, { 1280, 720 }, { 640, 480 } };
	int first = video == 2 ? 1 : video == 1 ? 2 : 0;
	bool set = false;
	for (int i = first; i < 3 && !set; i++) set = XVideoSetMode(modes[i][0], modes[i][1], 32, REFRESH_DEFAULT);
	if (!set) XVideoSetMode(640, 480, 32, REFRESH_DEFAULT);
	VIDEO_MODE vm = XVideoGetMode();
	scr_w = vm.width;
	scr_h = vm.height;
	scr_scale = scr_h >= 1080 ? 4 : scr_h >= 720 ? 3 : 2;
	unsigned *fb = (unsigned *)XVideoGetFB();
	for (int i = 0; i < scr_w * scr_h; i++) fb[i] = 0xFF0C120E;
	text_y = scr_h * 2 / 5;
}

/* one centred line of text; NULL just leaves a gap */
static void say(const char *s, unsigned colour) {
	unsigned *fb = (unsigned *)XVideoGetFB();
	int k = scr_scale, len = s ? (int)strlen(s) : 0;
	int x0 = (scr_w - len * 8 * k) / 2;
	if (x0 < 0) x0 = 0;
	for (int i = 0; i < len; i++) {
		const unsigned char *g = FONT + (unsigned char)s[i] * 16;
		for (int row = 0; row < 16; row++)
			for (int col = 0; col < 8; col++) {
				if (!(g[row] & (0x80 >> col))) continue;
				for (int dy = 0; dy < k; dy++) {
					int y = text_y + row * k + dy;
					if (y >= scr_h) continue;
					unsigned *p = fb + y * scr_w + x0 + (i * 8 + col) * k;
					for (int dx = 0; dx < k && x0 + (i * 8 + col) * k + dx < scr_w; dx++) p[dx] = colour;
				}
			}
	}
	text_y += 20 * k;
	XVideoFlushFB();
}

#define C_WHITE 0xFFF2F4F2
#define C_DIM   0xFF7F9486
#define C_GREEN 0xFF5DC23A

int main(void) {
	/* D: is this launcher's own folder (C:\), so this works before anything is mounted */
	{ FILE *f = fopen("D:\\tboxboot_ran.txt", "w"); if (f) { fputs("launcher started\n", f); fclose(f); } }
	for (unsigned i = 0; i < sizeof(DRIVES) / sizeof(DRIVES[0]); i++) {
		char root[48];
		snprintf(root, sizeof(root), "\\Device\\Harddisk0\\Partition%d\\", DRIVES[i].part);
		if (!nxIsDriveMounted(DRIVES[i].letter)) nxMountDrive(DRIVES[i].letter, root);
	}
	char tbox[300] = "E:\\Apps\\TBox\\default.xbe", backup[300] = "E:\\Dashboards\\UnleashX\\default.xbe";
	read_cfg(tbox, backup, sizeof(tbox));

	/* an update uploaded while TBox was running waits as default.xbe.new */
	char pending[310];
	snprintf(pending, sizeof(pending), "%s.new", tbox);
	if (exists(pending) && !xbe_ok(pending)) {
		logline("update thrown away, ", why);
		/* a cut-off upload: keep the TBox that works and throw this away */
		SetFileAttributesA(pending, FILE_ATTRIBUTE_NORMAL);
		DeleteFileA(pending);
	}
	if (exists(pending)) {
		/* keep the old one as default.xbe.old until the new one is in place */
		char old[310];
		snprintf(old, sizeof(old), "%s.old", tbox);
		SetFileAttributesA(old, FILE_ATTRIBUTE_NORMAL);
		DeleteFileA(old);
		MoveFileA(tbox, old);
		if (!MoveFileA(pending, tbox)) MoveFileA(old, tbox);
	}
	/* TBox straight away, unless it's missing or has failed to start three times
	   in a row (it already retries in a safer video mode, then without the GPU) */
	char n[32];
	bool tbox_ok = xbe_ok(tbox);
	logline("TBox: ", tbox);
	logline("  ", why);
	int fails = failed_starts(tbox);
	snprintf(n, sizeof(n), "%d", fails);
	logline("  failed starts in a row: ", n);
	bool want_backup = b_held();
	if (want_backup) logline("B held: ", "backup");
	if (tbox_ok && fails < 3 && !want_backup) start(tbox);
	bool backup_ok = xbe_ok(backup);
	logline("Backup: ", backup);
	logline("  ", why);
	if (backup_ok) start(backup);
	/* last resort: the old dashboard file, if it was kept next to this one */
	if (xbe_ok("C:\\evoxdash_unleashx.xbe")) start("C:\\evoxdash_unleashx.xbe");

	screen_open(tbox);
	say("Couldn't find TBox or the backup dashboard.", C_WHITE);
	say(tbox, C_DIM);
	say(backup, C_DIM);
	say("Fix the paths in C:\\tboxboot.cfg over FTP.", C_DIM);
	for (;;) Sleep(1000);
	return 0;
}
