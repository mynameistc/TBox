#include "files.h"
#include "games.h"
#include "dialogs.h"
#include <windows.h>
#include <SDL.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

void (*files_launch)(const char *xbe);
void (*files_message)(const char *text);

typedef struct {
	char name[64];
	bool dir;
	unsigned long long size;
	bool marked;
} Entry;

static char cwd[300];           /* "" = the list of drives */
static Entry *ents;
static int n_ents, cap_ents, sel;
static float scroll;
static char free_text[64];

/* clipboard */
static char (*clip)[300];
static int n_clip;
static bool clip_move;

/* ---- background job ---- */

enum { JOB_COPY, JOB_MOVE, JOB_DELETE };
static SDL_atomic_t job_busy, job_cancel;
static SDL_mutex *job_lock;
static int job_kind;
static char (*job_src)[300];
static int job_n;
static char job_dst[300];
static unsigned long long job_total, job_done;
static char job_current[80];
static int job_errors;
static bool job_finished;      /* the main thread reports and refreshes */

static void list_dir(void);

/* ---- helpers ---- */

static bool is_dir(const char *p) {
	DWORD a = GetFileAttributesA(p);
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

static bool exists(const char *p) { return GetFileAttributesA(p) != INVALID_FILE_ATTRIBUTES; }

static const char *base_name(const char *p) {
	const char *s = strrchr(p, '\\');
	return s ? s + 1 : p;
}

static void join(char *out, int n, const char *dir, const char *name) {
	int l = strlen(dir);
	snprintf(out, n, "%s%s%s", dir, l && dir[l - 1] == '\\' ? "" : "\\", name);
}

static void fmt_size(unsigned long long b, char *out, int n) {
	if (b < 1024) snprintf(out, n, "%llu B", b);
	else if (b < 1024 * 1024) snprintf(out, n, "%.1f KB", b / 1024.0);
	else if (b < 1024ull * 1024 * 1024) snprintf(out, n, "%.1f MB", b / (1024.0 * 1024));
	else snprintf(out, n, "%.2f GB", b / (1024.0 * 1024 * 1024));
}

static int ci_cmp(const char *a, const char *b) {
	for (;; a++, b++) {
		int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
		if (x != y || !x) return x - y;
	}
}

static int ci_ncmp(const char *a, const char *b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
		if (x != y || !x) return x - y;
	}
	return 0;
}

static int by_name(const void *a, const void *b) {
	const Entry *x = a, *y = b;
	if (x->dir != y->dir) return x->dir ? -1 : 1;
	return ci_cmp(x->name, y->name);
}

/* sizes of a file or a whole folder */
static unsigned long long tree_size(const char *p) {
	if (!is_dir(p)) {
		WIN32_FILE_ATTRIBUTE_DATA fa;
		if (!GetFileAttributesExA(p, GetFileExInfoStandard, &fa)) return 0;
		return (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow;
	}
	unsigned long long total = 0;
	char pat[320];
	join(pat, sizeof(pat), p, "*");
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(pat, &fd);
	if (h == INVALID_HANDLE_VALUE) return 0;
	do {
		if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
		char c[320];
		join(c, sizeof(c), p, fd.cFileName);
		total += (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) ? tree_size(c) : ((unsigned long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow);
	} while (FindNextFileA(h, &fd));
	FindClose(h);
	return total;
}

/* a free name in dir for name: "name", then "name (2)" ... (FATX allows 42 characters) */
static void free_name(const char *dir, const char *name, char *out, int n) {
	join(out, n, dir, name);
	if (!exists(out)) return;
	const char *dot = strrchr(name, '.');
	int stem = dot && dot != name ? (int)(dot - name) : (int)strlen(name);
	for (int k = 2; k < 1000; k++) {
		char nn[64], suffix[12];
		snprintf(suffix, sizeof(suffix), " (%d)", k);
		int room = 42 - (int)strlen(suffix) - (int)(strlen(name) - stem);
		if (room < 1) room = 1;
		snprintf(nn, sizeof(nn), "%.*s%s%s", stem < room ? stem : room, name, suffix, name + stem);
		join(out, n, dir, nn);
		if (!exists(out)) return;
	}
}

static void set_current(const char *p) {
	SDL_LockMutex(job_lock);
	snprintf(job_current, sizeof(job_current), "%s", base_name(p));
	SDL_UnlockMutex(job_lock);
}

static bool copy_file(const char *src, const char *dst) {
	HANDLE in = CreateFileA(src, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (in == INVALID_HANDLE_VALUE) return false;
	HANDLE out = CreateFileA(dst, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (out == INVALID_HANDLE_VALUE) { CloseHandle(in); return false; }
	static unsigned char buf[256 * 1024];
	bool ok = true;
	set_current(src);
	for (;;) {
		if (SDL_AtomicGet(&job_cancel)) { ok = false; break; }
		DWORD got = 0, put = 0;
		if (!ReadFile(in, buf, sizeof(buf), &got, NULL)) { ok = false; break; }
		if (!got) break;
		if (!WriteFile(out, buf, got, &put, NULL) || put != got) { ok = false; break; }
		SDL_LockMutex(job_lock);
		job_done += got;
		SDL_UnlockMutex(job_lock);
	}
	CloseHandle(in);
	CloseHandle(out);
	if (!ok) DeleteFileA(dst);
	return ok;
}

static bool copy_tree(const char *src, const char *dst) {
	if (!is_dir(src)) return copy_file(src, dst);
	if (!CreateDirectoryA(dst, NULL) && !is_dir(dst)) return false;
	char pat[320];
	join(pat, sizeof(pat), src, "*");
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(pat, &fd);
	bool ok = true;
	if (h == INVALID_HANDLE_VALUE) return true;
	do {
		if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
		if (SDL_AtomicGet(&job_cancel)) { ok = false; break; }
		char s[320], d[320];
		join(s, sizeof(s), src, fd.cFileName);
		join(d, sizeof(d), dst, fd.cFileName);
		if (!copy_tree(s, d)) { ok = false; job_errors++; }
	} while (FindNextFileA(h, &fd));
	FindClose(h);
	return ok;
}

static bool delete_tree(const char *p) {
	set_current(p);
	if (!is_dir(p)) {
		SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL);
		return DeleteFileA(p);
	}
	char pat[320];
	join(pat, sizeof(pat), p, "*");
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
			if (SDL_AtomicGet(&job_cancel)) break;
			char c[320];
			join(c, sizeof(c), p, fd.cFileName);
			delete_tree(c);
		} while (FindNextFileA(h, &fd));
		FindClose(h);
	}
	return RemoveDirectoryA(p);
}

static int job_thread(void *unused) {
	(void)unused;
	if (job_kind != JOB_DELETE) {
		unsigned long long total = 0;
		for (int i = 0; i < job_n; i++) total += tree_size(job_src[i]);
		SDL_LockMutex(job_lock);
		job_total = total;
		SDL_UnlockMutex(job_lock);
	}
	for (int i = 0; i < job_n && !SDL_AtomicGet(&job_cancel); i++) {
		const char *src = job_src[i];
		if (job_kind == JOB_DELETE) {
			if (!delete_tree(src)) job_errors++;
			SDL_LockMutex(job_lock);
			job_done++;
			SDL_UnlockMutex(job_lock);
			continue;
		}
		/* never into itself */
		size_t sl = strlen(src);
		if (!ci_ncmp(job_dst, src, sl) && (job_dst[sl] == '\\' || !job_dst[sl])) { job_errors++; continue; }
		char dst[320];
		free_name(job_dst, base_name(src), dst, sizeof(dst));
		/* a move on the same drive is just a rename */
		if (job_kind == JOB_MOVE && toupper((unsigned char)src[0]) == toupper((unsigned char)job_dst[0])) {
			set_current(src);
			if (MoveFileA(src, dst)) {
				SDL_LockMutex(job_lock);
				job_done += tree_size(dst);
				SDL_UnlockMutex(job_lock);
			} else job_errors++;
			continue;
		}
		if (copy_tree(src, dst)) {
			if (job_kind == JOB_MOVE) delete_tree(src);
		} else job_errors++;
	}
	SDL_LockMutex(job_lock);
	job_finished = true;
	SDL_UnlockMutex(job_lock);
	SDL_AtomicSet(&job_busy, 0);
	return 0;
}

static void start_job(int kind, char (*src)[300], int n, const char *dst) {
	if (SDL_AtomicGet(&job_busy) || n <= 0) return;
	if (!job_lock) job_lock = SDL_CreateMutex();
	free(job_src);
	job_src = malloc(n * sizeof(*job_src));
	if (!job_src) return;
	memcpy(job_src, src, n * sizeof(*job_src));
	job_n = n;
	job_kind = kind;
	snprintf(job_dst, sizeof(job_dst), "%s", dst ? dst : "");
	job_total = kind == JOB_DELETE ? (unsigned long long)n : 0;
	job_done = 0;
	job_errors = 0;
	job_current[0] = 0;
	job_finished = false;
	SDL_AtomicSet(&job_cancel, 0);
	SDL_AtomicSet(&job_busy, 1);
	SDL_Thread *t = SDL_CreateThreadWithStackSize(job_thread, "files", 128 * 1024, NULL);
	if (t) SDL_DetachThread(t);
	else SDL_AtomicSet(&job_busy, 0);
}

/* ---- listing ---- */

static void add_entry(const char *name, bool dir, unsigned long long size) {
	if (n_ents == cap_ents) {
		cap_ents = cap_ents ? cap_ents * 2 : 128;
		Entry *ne = realloc(ents, cap_ents * sizeof(Entry));
		if (!ne) return;
		ents = ne;
	}
	Entry *e = &ents[n_ents++];
	snprintf(e->name, sizeof(e->name), "%s", name);
	e->dir = dir;
	e->size = size;
	e->marked = false;
}

static void list_dir(void) {
	n_ents = 0;
	free_text[0] = 0;
	if (!cwd[0]) {
		char letters[16];
		int n = drives_list(letters);
		if (drive_device('C')) add_entry("C:", true, 0);
		for (int i = 0; i < n; i++) { char d[3] = { letters[i], ':', 0 }; add_entry(d, true, 0); }
	} else {
		char pat[320];
		join(pat, sizeof(pat), cwd, "*");
		WIN32_FIND_DATAA fd;
		HANDLE h = FindFirstFileA(pat, &fd);
		if (h != INVALID_HANDLE_VALUE) {
			do {
				if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
				bool d = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
				add_entry(fd.cFileName, d, d ? 0 : ((unsigned long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow));
			} while (FindNextFileA(h, &fd));
			FindClose(h);
		}
		if (n_ents > 1) qsort(ents, n_ents, sizeof(Entry), by_name);
		char root[4] = { cwd[0], ':', '\\', 0 };
		ULARGE_INTEGER avail, total, free_b;
		if (GetDiskFreeSpaceExA(root, &avail, &total, &free_b)) {
			char a[24], t[24];
			fmt_size(free_b.QuadPart, a, sizeof(a));
			fmt_size(total.QuadPart, t, sizeof(t));
			snprintf(free_text, sizeof(free_text), "%s free of %s", a, t);
		}
	}
	if (sel >= n_ents) sel = n_ents ? n_ents - 1 : 0;
}

static void path_of(int i, char *out, int n) {
	if (!cwd[0]) snprintf(out, n, "%s\\", ents[i].name);
	else join(out, n, cwd, ents[i].name);
}

void files_open(void) {
	if (!job_lock) job_lock = SDL_CreateMutex();
	list_dir();
}

/* ---- actions ---- */

static int marked_or_selected(char (**out)[300]) {
	int n = 0;
	for (int i = 0; i < n_ents; i++) if (ents[i].marked) n++;
	bool use_sel = n == 0;
	if (use_sel) n = n_ents ? 1 : 0;
	*out = n ? malloc(n * sizeof(**out)) : NULL;
	if (!*out) return 0;
	int k = 0;
	for (int i = 0; i < n_ents; i++)
		if (use_sel ? i == sel : ents[i].marked) path_of(i, (*out)[k++], 300);
	return k;
}

static void act_clip(int move) {
	free(clip);
	n_clip = marked_or_selected(&clip);
	clip_move = move;
	for (int i = 0; i < n_ents; i++) ents[i].marked = false;
	menu_close_all();
	char msg[120];
	snprintf(msg, sizeof(msg), "Now open the folder you want %s in, press X and choose Paste here.", n_clip == 1 ? "it" : "them");
	if (files_message) files_message(msg);
}

static void act_paste(int unused) {
	(void)unused;
	menu_close_all();
	if (!n_clip || !cwd[0]) return;
	start_job(clip_move ? JOB_MOVE : JOB_COPY, clip, n_clip, cwd);
	if (clip_move) { free(clip); clip = NULL; n_clip = 0; }
}

static void do_delete(int unused) {
	(void)unused;
	char (*list)[300];
	int n = marked_or_selected(&list);
	if (n) start_job(JOB_DELETE, list, n, NULL);
	free(list);
}

static void act_delete(int unused) {
	(void)unused;
	menu_close_all();
	int n = 0;
	for (int i = 0; i < n_ents; i++) if (ents[i].marked) n++;
	char q[200];
	if (n) snprintf(q, sizeof(q), "Delete %d marked items? This can't be undone.", n);
	else snprintf(q, sizeof(q), "Delete \"%s\"%s? This can't be undone.", ents[sel].name, ents[sel].dir ? " and everything in it" : "");
	confirm_open(q, "Delete", do_delete, 0);
}

static bool name_ok(const char *s) {
	if (!*s || strlen(s) > 42) return false;
	for (; *s; s++) if (strchr("\\/:*?\"<>|", *s)) return false;
	return true;
}

static void rename_done(const char *text, int i) {
	if (i < 0 || i >= n_ents) return;
	if (!name_ok(text)) { if (files_message) files_message("That name can't be used. Names can be up to 42 characters, without \\ / : * ? \" < > |"); return; }
	char from[320], to[320];
	path_of(i, from, sizeof(from));
	join(to, sizeof(to), cwd, text);
	if (!MoveFileA(from, to) && files_message) files_message("Couldn't rename it. Is there already something with that name?");
	list_dir();
}

static void act_rename(int unused) {
	(void)unused;
	menu_close_all();
	osk_open("Rename", ents[sel].name, 42, false, rename_done, sel);
}

static void new_folder_done(const char *text, int unused) {
	(void)unused;
	if (!name_ok(text)) { if (files_message) files_message("That name can't be used. Names can be up to 42 characters, without \\ / : * ? \" < > |"); return; }
	char p[320];
	join(p, sizeof(p), cwd, text);
	if (!CreateDirectoryA(p, NULL) && files_message) files_message("Couldn't make the folder. Is there already something with that name?");
	list_dir();
	for (int i = 0; i < n_ents; i++) if (!strcmp(ents[i].name, text)) sel = i;
}

static void act_new_folder(int unused) {
	(void)unused;
	menu_close_all();
	osk_open("New folder", "", 42, false, new_folder_done, 0);
}

static void act_start(int unused) {
	(void)unused;
	menu_close_all();
	char p[320];
	path_of(sel, p, sizeof(p));
	if (files_launch) files_launch(p);
}

static char size_line[64];
static void act_size(int unused) {
	(void)unused;
	char p[320], s[24];
	path_of(sel, p, sizeof(p));
	fmt_size(tree_size(p), s, sizeof(s));
	snprintf(size_line, sizeof(size_line), "%s", s);
	menu_close_all();
	char msg[160];
	snprintf(msg, sizeof(msg), "%s: %s", ents[sel].name, size_line);
	if (files_message) files_message(msg);
}

static bool is_xbe(const char *name) {
	size_t l = strlen(name);
	return l > 4 && !ci_cmp(name + l - 4, ".xbe");
}

static void open_actions(void) {
	bool have = n_ents > 0 && cwd[0];
	int marked = 0;
	for (int i = 0; i < n_ents; i++) if (ents[i].marked) marked++;
	Menu *m = menu_push(marked ? "Marked items" : have ? ents[sel].name : "This folder");
	if (have && !marked && !ents[sel].dir && is_xbe(ents[sel].name)) menu_action(m, "Start", act_start, 0, NULL);
	if (have) {
		menu_action(m, "Copy", act_clip, 0, "Then go to another folder and choose Paste here.");
		menu_action(m, "Move", act_clip, 1, "Then go to another folder and choose Paste here.");
	}
	if (n_clip && cwd[0]) {
		char l[64];
		snprintf(l, sizeof(l), "Paste here (%d item%s)", n_clip, n_clip == 1 ? "" : "s");
		menu_action(m, l, act_paste, 0, clip_move ? "Moves them into this folder." : "Copies them into this folder.");
	}
	if (have && !marked) menu_action(m, "Rename", act_rename, 0, NULL);
	if (have) menu_action(m, "Delete", act_delete, 0, NULL);
	if (cwd[0]) menu_action(m, "New folder", act_new_folder, 0, NULL);
	if (have && !marked) menu_action(m, "Size", act_size, 0, "Adds up everything inside a folder.");
}

/* ---- input and drawing ---- */

static void go_up(void) {
	if (!cwd[0]) return;
	char was[64];
	snprintf(was, sizeof(was), "%s", base_name(cwd));
	char *s = strrchr(cwd, '\\');
	if (s && s > cwd + 2) *s = 0;
	else if (s && s == cwd + 2 && s[1]) s[1] = 0;
	else { snprintf(was, sizeof(was), "%c:", cwd[0]); cwd[0] = 0; }
	list_dir();
	sel = 0;
	for (int i = 0; i < n_ents; i++) if (!ci_cmp(ents[i].name, was)) sel = i;
}

bool files_input(const Input *in) {
	/* a finished job: say how it went, show the folder again */
	if (job_lock) {
		SDL_LockMutex(job_lock);
		bool fin = job_finished;
		job_finished = false;
		SDL_UnlockMutex(job_lock);
		if (fin) {
			list_dir();
			if (SDL_AtomicGet(&job_cancel) && files_message) files_message("Stopped.");
			else if (job_errors && files_message) {
				char msg[120];
				snprintf(msg, sizeof(msg), "Done, but %d item%s couldn't be %s.", job_errors, job_errors == 1 ? "" : "s",
				         job_kind == JOB_DELETE ? "deleted" : job_kind == JOB_MOVE ? "moved" : "copied");
				files_message(msg);
			}
		}
	}
	if (SDL_AtomicGet(&job_busy)) {
		if (in->down & BTN_B) SDL_AtomicSet(&job_cancel, 1);
		return true;
	}
	if (in->down & BTN_START) return false;
	if (in->down & BTN_B) {
		if (!cwd[0]) return false;
		go_up();
		return true;
	}
	int dy = (in->rep & BTN_DOWN ? 1 : 0) - (in->rep & BTN_UP ? 1 : 0);
	int page = (in->rep & BTN_R ? 1 : 0) - (in->rep & BTN_L ? 1 : 0);
	if (dy || page) {
		sel += dy + page * 10;
		if (sel < 0) sel = 0;
		if (sel >= n_ents) sel = n_ents ? n_ents - 1 : 0;
	}
	if (in->down & BTN_Y && cwd[0] && n_ents) {
		ents[sel].marked = !ents[sel].marked;
		if (sel < n_ents - 1) sel++;
	}
	if (in->down & BTN_X && cwd[0]) open_actions();
	if (in->down & BTN_A && n_ents) {
		if (!cwd[0]) { snprintf(cwd, sizeof(cwd), "%s\\", ents[sel].name); sel = 0; list_dir(); }
		else if (ents[sel].dir) { char p[300]; join(p, sizeof(p), cwd, ents[sel].name); snprintf(cwd, sizeof(cwd), "%s", p); sel = 0; list_dir(); }
		else if (is_xbe(ents[sel].name)) act_start(0);
	}
	return true;
}

#define ROWS 12
#define RH 26

void files_draw(void) {
	float x = 40 + OX, y = 58 + OY, w = 560;
	float h = ROWS * RH + 64;
	draw_panel(x, y, w, h);
	text_draw_fit(x + 20, y + 14, cwd[0] ? cwd : "Drives", 20, C_TEXT, ALIGN_LEFT, w - 220);
	if (free_text[0]) text_draw(x + w - 20, y + 18, free_text, 14, C_TEXT_DIM, ALIGN_RIGHT);
	float top = y + 48;
	int target = sel - ROWS / 2;
	if (target > n_ents - ROWS) target = n_ents - ROWS;
	if (target < 0) target = 0;
	scroll += (target - scroll) * 0.35f;
	if (!n_ents) text_draw(x + 24, top + 8, cwd[0] ? "This folder is empty" : "No drives found", 16, C_TEXT_DIM, ALIGN_LEFT);
	for (int i = 0; i < n_ents; i++) {
		float ry = top + (i - scroll) * RH;
		if (ry < top - 4 || ry + RH > top + ROWS * RH + 4) continue;
		Entry *e = &ents[i];
		bool s = i == sel;
		if (s) gfx_round_rect(x + 12, ry, w - 24, RH - 2, 7, C_ACCENT, C_ACCENT_DK);
		else if (e->marked) gfx_round_rect(x + 12, ry, w - 24, RH - 2, 7, 0x2F4A36FFu, 0x2F4A36FFu);
		/* a small mark: folder, program, or file */
		float ix = x + 22, iy = ry + 6;
		if (e->dir) { gfx_rect(ix, iy + 2, 16, 11, s ? 0xFFFFFFFFu : 0xE7C55AFFu); gfx_rect(ix, iy, 7, 3, s ? 0xFFFFFFFFu : 0xE7C55AFFu); }
		else if (is_xbe(e->name)) gfx_circle(ix + 8, iy + 7, 7, s ? 0xFFFFFFFFu : C_ACCENT);
		else gfx_rect(ix + 3, iy, 11, 14, s ? 0xFFFFFFFFu : 0x8FA096FFu);
		if (e->marked) text_draw(x + w - 24, ry + 4, "Marked", 13, C_TEXT, ALIGN_RIGHT);
		char sz[24] = "";
		if (!e->dir) fmt_size(e->size, sz, sizeof(sz));
		if (*sz && !e->marked) text_draw(x + w - 24, ry + 4, sz, 14, s ? C_TEXT : C_TEXT_DIM, ALIGN_RIGHT);
		text_draw_fit(x + 46, ry + 4, e->name, 16, s ? C_TEXT : 0xD6E0D9FF, ALIGN_LEFT, w - 46 - 120);
	}
	if (n_clip) {
		char c[80];
		snprintf(c, sizeof(c), "%d item%s ready to %s", n_clip, n_clip == 1 ? "" : "s", clip_move ? "move" : "paste");
		text_draw(x + 20, y + h - 8 - 18, c, 13, C_ACCENT, ALIGN_LEFT);
	}

	/* a job in progress */
	if (SDL_AtomicGet(&job_busy)) {
		SDL_LockMutex(job_lock);
		unsigned long long d = job_done, t = job_total;
		char cur[80];
		snprintf(cur, sizeof(cur), "%s", job_current);
		SDL_UnlockMutex(job_lock);
		gfx_rect(0, 0, SCREEN_W, SCREEN_H, 0x060A08A0);
		float pw = 440, ph = 150, px = (SCREEN_W - pw) / 2, py = (SCREEN_H - ph) / 2;
		draw_panel(px, py, pw, ph);
		text_draw(px + 24, py + 18, job_kind == JOB_DELETE ? "Deleting" : job_kind == JOB_MOVE ? "Moving" : "Copying", 20, C_TEXT, ALIGN_LEFT);
		text_draw_fit(px + 24, py + 48, cur, 14, C_TEXT_DIM, ALIGN_LEFT, pw - 48);
		float f = t ? (float)((double)d / (double)t) : 0;
		if (f > 1) f = 1;
		gfx_round_rect(px + 24, py + 80, pw - 48, 16, 8, 0x0B100DFFu, 0x0B100DFFu);
		if (f > 0.02f) gfx_round_rect(px + 24, py + 80, (pw - 48) * f, 16, 8, C_ACCENT, C_ACCENT_DK);
		char pr[64];
		if (job_kind == JOB_DELETE) snprintf(pr, sizeof(pr), "%llu of %llu", d, t);
		else { char a[24], b[24]; fmt_size(d, a, sizeof(a)); fmt_size(t, b, sizeof(b)); snprintf(pr, sizeof(pr), "%s of %s", a, b); }
		text_draw(px + pw - 24, py + 106, pr, 14, C_TEXT_DIM, ALIGN_RIGHT);
	}
}

void files_hints(float x, float y) {
	if (SDL_AtomicGet(&job_busy)) { hint(x, y, BTN_B, "Stop"); return; }
	x = hint(x, y, BTN_A, "Open");
	x = hint(x, y, BTN_B, cwd[0] ? "Up" : "Close");
	if (cwd[0]) x = hint(x, y, BTN_X, "Actions");
	if (cwd[0]) x = hint(x, y, BTN_Y, "Mark");
	hint(x, y, BTN_START, "Games");
}
