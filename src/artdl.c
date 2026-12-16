#include "artdl.h"
#include "https.h"
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <windows.h>

#define HOST "raw.githubusercontent.com"

static SDL_mutex *lock;
static SDL_atomic_t busy;
static unsigned *ids;
static int n_ids, done_n, found_n;
static char dir[260];
#define MAX_FIN 256
static unsigned fin[MAX_FIN];
static int n_fin;

bool artdl_busy(void) { return SDL_AtomicGet(&busy) != 0; }

void artdl_progress(int *done, int *total, int *found) {
	if (!lock) { *done = *total = *found = 0; return; }
	SDL_LockMutex(lock);
	*done = done_n;
	*total = n_ids;
	*found = found_n;
	SDL_UnlockMutex(lock);
}

int artdl_take_finished(unsigned *out, int max) {
	if (!lock) return 0;
	SDL_LockMutex(lock);
	int n = n_fin < max ? n_fin : max;
	memcpy(out, fin, n * sizeof(unsigned));
	memmove(fin, fin + n, (n_fin - n) * sizeof(unsigned));
	n_fin -= n;
	SDL_UnlockMutex(lock);
	return n;
}

/* xdb keeps each title in titles/<publisher letters>/<number>/, e.g.
   4D530004 (Halo) -> titles/MS/004 */
static bool xdb_path(unsigned id, const char *file, char *out, int n) {
	char a = (char)(id >> 24), b = (char)(id >> 16);
	if (a < 'A' || a > 'Z' || ((b < 'A' || b > 'Z') && (b < '0' || b > '9'))) return false;
	snprintf(out, n, "/xemu-project/xdb/main/titles/%c%c/%03u/%s", a, b, id & 0xFFFF, file);
	return true;
}

static int worker(void *unused) {
	(void)unused;
	CreateDirectoryA(dir, NULL);
	for (int i = 0; i < n_ids; i++) {
		unsigned id = ids[i];
		char path[200];
		bool got = false;
		if (xdb_path(id, "cover_front_thumbnail.jpg", path, sizeof(path))) {
			unsigned char *body = NULL;
			size_t len = 0;
			int status = 0;
			/* one retry, for a dropped connection */
			for (int attempt = 0; attempt < 2 && !got; attempt++) {
				int r = https_get(HOST, path, &body, &len, &status);
				if (r == 0 && status == 200 && len > 100 && body[0] == 0xFF && body[1] == 0xD8) {
					char file[300], tmp[300];
					snprintf(file, sizeof(file), "%s\\%08X.jpg", dir, id);
					snprintf(tmp, sizeof(tmp), "%s\\%08X.part", dir, id);
					FILE *f = fopen(tmp, "wb");
					if (f) {
						bool ok = fwrite(body, 1, len, f) == len;
						fclose(f);
						DeleteFileA(file);
						if (ok && MoveFileA(tmp, file)) got = true;
						else DeleteFileA(tmp);
					}
				}
				free(body);
				body = NULL;
				if (r == 0) break;   /* the server answered: no point retrying a 404 */
			}
		}
		SDL_LockMutex(lock);
		done_n++;
		if (got) {
			found_n++;
			if (n_fin < MAX_FIN) fin[n_fin++] = id;
		}
		SDL_UnlockMutex(lock);
	}
	SDL_AtomicSet(&busy, 0);
	return 0;
}

void artdl_start(const unsigned *title_ids, int n, const char *covers_dir) {
	if (artdl_busy() || n <= 0) return;
	if (!lock) lock = SDL_CreateMutex();
	SDL_LockMutex(lock);
	free(ids);
	ids = malloc(n * sizeof(unsigned));
	if (!ids) { SDL_UnlockMutex(lock); return; }
	memcpy(ids, title_ids, n * sizeof(unsigned));
	n_ids = n;
	done_n = found_n = 0;
	snprintf(dir, sizeof(dir), "%s", covers_dir);
	SDL_UnlockMutex(lock);
	SDL_AtomicSet(&busy, 1);
	/* TLS needs a fair amount of stack */
	SDL_Thread *t = SDL_CreateThreadWithStackSize(worker, "artdl", 256 * 1024, NULL);
	if (t) SDL_DetachThread(t);
	else SDL_AtomicSet(&busy, 0);
}
