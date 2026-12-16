/* TBox boot launcher.
 *
 * Installed as the file the BIOS boots (C:\evoxdash.xbe on EvoX M8). It starts
 * TBox from its own folder, so TBox keeps its settings and covers where they
 * are. Hold B while the Xbox starts to get the backup dashboard instead; if TBox
 * can't be found, the backup starts on its own.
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

static void start(const char *dos) {
	int p = partition(dos[0]);
	if (!p || dos[1] != ':') return;
	char dev[400];
	snprintf(dev, sizeof(dev), "\\Device\\Harddisk0\\Partition%d%s", p, dos + 2);
	XLaunchXBE(dev);   /* returns only if it failed */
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

/* true if B is held on any controller within about a second */
static bool b_held(void) {
	if (SDL_Init(SDL_INIT_GAMECONTROLLER) < 0) return false;
	Uint32 until = SDL_GetTicks() + 1200;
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

int main(void) {
	XVideoSetMode(640, 480, 32, REFRESH_DEFAULT);
	for (unsigned i = 0; i < sizeof(DRIVES) / sizeof(DRIVES[0]); i++) {
		char root[48];
		snprintf(root, sizeof(root), "\\Device\\Harddisk0\\Partition%d\\", DRIVES[i].part);
		if (!nxIsDriveMounted(DRIVES[i].letter)) nxMountDrive(DRIVES[i].letter, root);
	}
	char tbox[300] = "E:\\Apps\\TBox\\default.xbe", backup[300] = "E:\\Dashboards\\UnleashX\\default.xbe";
	read_cfg(tbox, backup, sizeof(tbox));

	debugPrint("\n\n   Starting TBox...\n   (hold B for the backup dashboard)\n");
	bool want_backup = b_held();

	/* an update uploaded while TBox was running waits as default.xbe.new */
	char pending[310];
	snprintf(pending, sizeof(pending), "%s.new", tbox);
	if (exists(pending)) {
		debugPrint("\n   Installing the TBox update...\n");
		SetFileAttributesA(tbox, FILE_ATTRIBUTE_NORMAL);
		DeleteFileA(tbox);
		MoveFileA(pending, tbox);
	}
	if (!want_backup && exists(tbox)) start(tbox);
	if (exists(backup)) {
		debugPrint("\n   Starting the backup dashboard...\n");
		start(backup);
	}
	/* last resort: the old dashboard file, if it was kept next to this one */
	if (exists("C:\\evoxdash_unleashx.xbe")) start("C:\\evoxdash_unleashx.xbe");

	debugPrint("\n   Couldn't find TBox (%s)\n   or the backup dashboard (%s).\n"
	           "   Fix the paths in C:\\tboxboot.cfg over FTP from another boot.\n", tbox, backup);
	for (;;) Sleep(1000);
	return 0;
}
