#include "games.h"
#include <SDL_image.h>
#include <windows.h>
#include <xboxkrnl/xboxkrnl.h>
#include <nxdk/mount.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

/* the usual drive letters on a modded Xbox */
static const struct { char letter; int part; } DRIVES[] = {
	{ 'C', 2 }, { 'E', 1 }, { 'F', 6 }, { 'G', 7 }, { 'H', 8 }, { 'I', 9 },
	{ 'J', 10 }, { 'K', 11 }, { 'L', 12 }, { 'M', 13 }, { 'N', 14 },
};
#define NDRIVES (int)(sizeof(DRIVES) / sizeof(DRIVES[0]))
static bool mounted[NDRIVES];
static char devices[NDRIVES][48];

void drives_mount(void) {
	for (int i = 0; i < NDRIVES; i++) {
		snprintf(devices[i], sizeof(devices[i]), "\\Device\\Harddisk0\\Partition%d", DRIVES[i].part);
		char p[64];
		snprintf(p, sizeof(p), "%s\\", devices[i]);
		mounted[i] = nxIsDriveMounted(DRIVES[i].letter) || nxMountDrive(DRIVES[i].letter, p);
		/* a letter that mounted but has nothing behind it is no use */
		if (mounted[i]) {
			char root[8];
			snprintf(root, sizeof(root), "%c:\\*", DRIVES[i].letter);
			WIN32_FIND_DATA fd;
			HANDLE h = FindFirstFile(root, &fd);
			if (h == INVALID_HANDLE_VALUE && GetLastError() != ERROR_FILE_NOT_FOUND && GetLastError() != ERROR_NO_MORE_FILES) mounted[i] = false;
			if (h != INVALID_HANDLE_VALUE) FindClose(h);
		}
	}
}

int drives_list(char *letters) {
	int n = 0;
	for (int i = 0; i < NDRIVES; i++)
		if (mounted[i] && DRIVES[i].letter != 'C') letters[n++] = DRIVES[i].letter;
	letters[n] = 0;
	return n;
}

const char *drive_device(char letter) {
	letter = toupper((unsigned char)letter);
	for (int i = 0; i < NDRIVES; i++)
		if (DRIVES[i].letter == letter && mounted[i]) return devices[i];
	return NULL;
}

static unsigned long space_status;   /* why the last drive_space() failed, for the screen */

/* opens path (an object path like \Device\Harddisk0\Partition1\ or \??\E:\) and asks for its size */
static bool space_query(const char *path, bool full, unsigned long long *free_bytes, unsigned long long *total_bytes) {
	ANSI_STRING name;
	RtlInitAnsiString(&name, path);
	OBJECT_ATTRIBUTES oa;
	InitializeObjectAttributes(&oa, &name, OBJ_CASE_INSENSITIVE, NULL, NULL);
	IO_STATUS_BLOCK io;
	HANDLE h;
	NTSTATUS st = NtOpenFile(&h, FILE_LIST_DIRECTORY | SYNCHRONIZE, &oa, &io, FILE_SHARE_READ | FILE_SHARE_WRITE,
	                         FILE_SYNCHRONOUS_IO_NONALERT | FILE_DIRECTORY_FILE | FILE_OPEN_FOR_FREE_SPACE_QUERY);
	if (!NT_SUCCESS(st)) { space_status = (unsigned long)st; return false; }
	unsigned long long unit, total, avail;
	if (full) {
		FILE_FS_FULL_SIZE_INFORMATION fs;
		memset(&fs, 0, sizeof(fs));
		st = NtQueryVolumeInformationFile(h, &io, &fs, sizeof(fs), FileFsFullSizeInformation);
		unit = (unsigned long long)fs.BytesPerSector * fs.SectorsPerAllocationUnit;
		total = fs.TotalAllocationUnits.QuadPart;
		avail = fs.ActualAvailableAllocationUnits.QuadPart;
	} else {
		FILE_FS_SIZE_INFORMATION fs;
		memset(&fs, 0, sizeof(fs));
		st = NtQueryVolumeInformationFile(h, &io, &fs, sizeof(fs), FileFsSizeInformation);
		unit = (unsigned long long)fs.BytesPerSector * fs.SectorsPerAllocationUnit;
		total = fs.TotalAllocationUnits.QuadPart;
		avail = fs.AvailableAllocationUnits.QuadPart;
	}
	NtClose(h);
	if (!NT_SUCCESS(st)) { space_status = (unsigned long)st; return false; }
	if (!unit || !total) { space_status = 0xE0000001; return false; }   /* answered, but with nothing */
	*total_bytes = unit * total;
	*free_bytes = unit * avail;
	return true;
}

bool drive_space(char letter, unsigned long long *free_bytes, unsigned long long *total_bytes) {
	letter = toupper((unsigned char)letter);
	char path[64];
	const char *dev = drive_device(letter);
	space_status = 0xE0000002;   /* drive not mounted */
	for (int full = 0; full < 2; full++) {
		if (dev) {
			snprintf(path, sizeof(path), "%s\\", dev);
			if (space_query(path, full, free_bytes, total_bytes)) return true;
		}
		snprintf(path, sizeof(path), "\\??\\%c:\\", letter);
		if (space_query(path, full, free_bytes, total_bytes)) return true;
	}
	char root[4] = { letter, ':', '\\', 0 };
	ULARGE_INTEGER avail, total, freeb;
	if (GetDiskFreeSpaceExA(root, &avail, &total, &freeb) && total.QuadPart) {
		*free_bytes = freeb.QuadPart;
		*total_bytes = total.QuadPart;
		return true;
	}
	return false;
}

unsigned long drive_space_error(void) { return space_status; }

bool dos_to_device(const char *dos, char *out, int n) {
	if (!dos || !dos[0] || dos[1] != ':') return false;
	const char *dev = drive_device(dos[0]);
	if (!dev) return false;
	snprintf(out, n, "%s%s", dev, dos + 2);
	return true;
}

static int ci_cmp(const char *a, const char *b) {
	for (;; a++, b++) {
		int x = tolower((unsigned char)*a), y = tolower((unsigned char)*b);
		if (x != y || !x) return x - y;
	}
}

static bool file_exists(const char *p) {
	DWORD a = GetFileAttributes(p);
	return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

/* ---- XBE ---- */

static unsigned rd32(const unsigned char *p) { return p[0] | p[1] << 8 | p[2] << 16 | (unsigned)p[3] << 24; }

/* reads the XBE's headers (title, title ID, sections) */
static unsigned char *xbe_headers(const char *path, unsigned *len) {
	FILE *f = fopen(path, "rb");
	if (!f) return NULL;
	unsigned char hdr[0x178];
	if (fread(hdr, 1, sizeof(hdr), f) != sizeof(hdr) || memcmp(hdr, "XBEH", 4)) { fclose(f); return NULL; }
	unsigned size = rd32(hdr + 0x108);
	if (size < sizeof(hdr) || size > 256 * 1024) { fclose(f); return NULL; }
	unsigned char *buf = malloc(size);
	if (!buf) { fclose(f); return NULL; }
	fseek(f, 0, SEEK_SET);
	if (fread(buf, 1, size, f) != size) { free(buf); fclose(f); return NULL; }
	fclose(f);
	*len = size;
	return buf;
}

static void utf16_to_utf8(const unsigned char *w, int max, char *out, int n) {
	int o = 0;
	for (int i = 0; i < max; i++) {
		unsigned c = w[i * 2] | w[i * 2 + 1] << 8;
		if (!c) break;
		if (c < 0x80) { if (o + 1 >= n) break; out[o++] = (char)c; }
		else if (c < 0x800) { if (o + 2 >= n) break; out[o++] = 0xC0 | c >> 6; out[o++] = 0x80 | (c & 0x3F); }
		else { if (o + 3 >= n) break; out[o++] = 0xE0 | c >> 12; out[o++] = 0x80 | (c >> 6 & 0x3F); out[o++] = 0x80 | (c & 0x3F); }
	}
	out[o] = 0;
}

static bool xbe_info(const char *path, char *title, int n, unsigned *title_id) {
	unsigned len;
	unsigned char *h = xbe_headers(path, &len);
	if (!h) return false;
	unsigned base = rd32(h + 0x104), cert = rd32(h + 0x118) - base;
	bool ok = false;
	if (cert + 0x0C + 80 <= len) {
		*title_id = rd32(h + cert + 8);
		utf16_to_utf8(h + cert + 0x0C, 40, title, n);
		/* trim */
		int l = strlen(title);
		while (l && title[l - 1] == ' ') title[--l] = 0;
		ok = l > 0;
	}
	free(h);
	return ok;
}

/* ---- XPR title images (DXT1/3/5 or 32-bit) ---- */

static void rgb565(unsigned c, int *r, int *g, int *b) {
	*r = (c >> 11 & 31) * 255 / 31; *g = (c >> 5 & 63) * 255 / 63; *b = (c & 31) * 255 / 31;
}

static void dxt_block(const unsigned char *blk, int fmt, Uint32 out[16]) {
	const unsigned char *col = fmt == 1 ? blk : blk + 8;
	unsigned c0 = col[0] | col[1] << 8, c1 = col[2] | col[3] << 8;
	int r[4], g[4], b[4], a3 = 255;
	rgb565(c0, &r[0], &g[0], &b[0]);
	rgb565(c1, &r[1], &g[1], &b[1]);
	if (fmt != 1 || c0 > c1) {
		for (int i = 0; i < 3; i++) {
			int *v = i == 0 ? r : i == 1 ? g : b;
			v[2] = (2 * v[0] + v[1]) / 3; v[3] = (v[0] + 2 * v[1]) / 3;
		}
	} else {
		r[2] = (r[0] + r[1]) / 2; g[2] = (g[0] + g[1]) / 2; b[2] = (b[0] + b[1]) / 2;
		r[3] = g[3] = b[3] = 0;
		a3 = 0;
	}
	unsigned bits = rd32(col + 4);
	int alpha[16];
	if (fmt == 3) {
		for (int i = 0; i < 16; i++) alpha[i] = ((blk[i / 2] >> (i & 1) * 4) & 15) * 17;
	} else if (fmt == 5) {
		int a0 = blk[0], a1 = blk[1], av[8];
		av[0] = a0; av[1] = a1;
		if (a0 > a1) for (int i = 1; i < 7; i++) av[i + 1] = ((7 - i) * a0 + i * a1) / 7;
		else { for (int i = 1; i < 5; i++) av[i + 1] = ((5 - i) * a0 + i * a1) / 5; av[6] = 0; av[7] = 255; }
		unsigned long long ab = 0;
		for (int i = 0; i < 6; i++) ab |= (unsigned long long)blk[2 + i] << (8 * i);
		for (int i = 0; i < 16; i++) alpha[i] = av[ab >> (3 * i) & 7];
	} else for (int i = 0; i < 16; i++) alpha[i] = 255;
	for (int i = 0; i < 16; i++) {
		int k = bits >> (2 * i) & 3;
		int a = alpha[i];
		if (fmt == 1 && k == 3 && !a3) a = 0;
		out[i] = (Uint32)a << 24 | r[k] << 16 | g[k] << 8 | b[k];
	}
}

/* undo the Xbox's swizzled (Morton order) layout for 32-bit textures */
static unsigned swz_index(unsigned x, unsigned y, unsigned w, unsigned h) {
	unsigned off = 0, o = 0;
	for (unsigned bit = 1; bit < w || bit < h; bit <<= 1) {
		if (bit < w) { if (x & bit) off |= 1u << o; o++; }
		if (bit < h) { if (y & bit) off |= 1u << o; o++; }
	}
	return off;
}

static SDL_Surface *xpr_decode(const unsigned char *d, unsigned len) {
	if (len < 32 || memcmp(d, "XPR0", 4)) return NULL;
	unsigned total = rd32(d + 4), hsize = rd32(d + 8);
	if (total > len) total = len;
	unsigned fmtw = rd32(d + 12 + 12);
	int code = fmtw >> 8 & 0xFF;
	int w = 1 << (fmtw >> 20 & 15), h = 1 << (fmtw >> 24 & 15);
	if (w < 4 || h < 4 || w > 1024 || h > 1024 || hsize >= total) return NULL;
	const unsigned char *px = d + hsize;
	unsigned avail = total - hsize;
	SDL_Surface *s = SDL_CreateRGBSurfaceWithFormat(0, w, h, 32, SDL_PIXELFORMAT_ARGB8888);
	if (!s) return NULL;
	Uint32 *out = s->pixels;
	int pitch = s->pitch / 4;
	if (code == 0x0C || code == 0x0E || code == 0x0F) {
		int fmt = code == 0x0C ? 1 : code == 0x0E ? 3 : 5, bs = fmt == 1 ? 8 : 16;
		if ((unsigned)(w / 4 * h / 4 * bs) > avail) { SDL_FreeSurface(s); return NULL; }
		Uint32 blk[16];
		for (int by = 0; by < h / 4; by++)
			for (int bx = 0; bx < w / 4; bx++) {
				dxt_block(px + (by * (w / 4) + bx) * bs, fmt, blk);
				for (int i = 0; i < 16; i++) out[(by * 4 + i / 4) * pitch + bx * 4 + i % 4] = blk[i];
			}
	} else if (code == 0x06 || code == 0x07 || code == 0x12) {
		if ((unsigned)(w * h * 4) > avail) { SDL_FreeSurface(s); return NULL; }
		for (int y = 0; y < h; y++)
			for (int x = 0; x < w; x++) {
				unsigned i = code == 0x12 ? (unsigned)(y * w + x) : swz_index(x, y, w, h);
				Uint32 p = rd32(px + i * 4);
				if (code == 0x07) p |= 0xFF000000u;
				out[y * pitch + x] = p;
			}
	} else { SDL_FreeSurface(s); return NULL; }
	return s;
}

static SDL_Surface *xbe_title_image(const char *path) {
	unsigned len;
	unsigned char *h = xbe_headers(path, &len);
	if (!h) return NULL;
	unsigned base = rd32(h + 0x104), n = rd32(h + 0x11C), secs = rd32(h + 0x120) - base;
	SDL_Surface *img = NULL;
	for (int pass = 0; pass < 2 && !img; pass++) {
		const char *want = pass ? "$$XSIMAGE" : "$$XTIMAGE";
		for (unsigned i = 0; i < n && i < 64; i++) {
			unsigned sh = secs + i * 56;
			if (sh + 56 > len) break;
			unsigned name = rd32(h + sh + 20) - base;
			if (name + 10 > len || memcmp(h + name, want, 9) || h[name + 9]) continue;
			unsigned raw = rd32(h + sh + 12), size = rd32(h + sh + 16);
			if (!size || size > 4 * 1024 * 1024) break;
			unsigned char *d = malloc(size);
			FILE *f = d ? fopen(path, "rb") : NULL;
			if (f) {
				fseek(f, raw, SEEK_SET);
				if (fread(d, 1, size, f) == size) img = xpr_decode(d, size);
				fclose(f);
			}
			free(d);
			break;
		}
	}
	free(h);
	return img;
}

/* ---- scanning ---- */

typedef struct { Game *v; int n, cap; } List;

static void add(List *l, const char *dir, const char *xbe, const char *folder_name) {
	if (l->n == l->cap) {
		l->cap = l->cap ? l->cap * 2 : 64;
		Game *nv = realloc(l->v, l->cap * sizeof(Game));
		if (!nv) return;
		l->v = nv;
	}
	Game *g = &l->v[l->n];
	memset(g, 0, sizeof(*g));
	snprintf(g->dir, sizeof(g->dir), "%s", dir);
	snprintf(g->xbe, sizeof(g->xbe), "%s", xbe);
	if (!xbe_info(xbe, g->title, sizeof(g->title), &g->title_id))
		snprintf(g->title, sizeof(g->title), "%s", folder_name);
	/* the same game twice (a copy on two drives) only shows once */
	for (int i = 0; i < l->n; i++)
		if (!ci_cmp(l->v[i].xbe, g->xbe)) return;
	const char *t = g->title;
	if ((t[0] == 'T' || t[0] == 't') && (t[1] == 'h' || t[1] == 'H') && (t[2] == 'e' || t[2] == 'E') && t[3] == ' ') t += 4;
	snprintf(g->sort, sizeof(g->sort), "%s", t);
	l->n++;
}

/* every folder under root that has a default.xbe; folders without one are
   looked into once more, for collections sorted into sub-folders */
static void scan_dir(List *l, const char *root, int depth) {
	char pat[300];
	snprintf(pat, sizeof(pat), "%s\\*", root);
	WIN32_FIND_DATA fd;
	HANDLE h = FindFirstFile(pat, &fd);
	if (h == INVALID_HANDLE_VALUE) return;
	do {
		if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) || fd.cFileName[0] == '.') continue;
		char dir[260], xbe[300];
		snprintf(dir, sizeof(dir), "%s\\%s", root, fd.cFileName);
		snprintf(xbe, sizeof(xbe), "%s\\default.xbe", dir);
		if (file_exists(xbe)) add(l, dir, xbe, fd.cFileName);
		else if (depth > 0) scan_dir(l, dir, depth - 1);
	} while (FindNextFile(h, &fd));
	FindClose(h);
}

static int by_title(const void *a, const void *b) { return ci_cmp(((const Game *)a)->sort, ((const Game *)b)->sort); }

static void scan_roots(List *l, const char *const *names, int count) {
	for (int i = 0; i < NDRIVES; i++) {
		if (!mounted[i] || DRIVES[i].letter == 'C') continue;
		for (int k = 0; k < count; k++) {
			char root[64];
			snprintf(root, sizeof(root), "%c:\\%s", DRIVES[i].letter, names[k]);
			scan_dir(l, root, 1);
		}
	}
}

int games_scan(Game **out, const char *extra) {
	List l = { 0 };
	static const char *const roots[] = { "Games" };
	scan_roots(&l, roots, 1);
	/* extra folders from tbox.cfg, one per line */
	while (extra && *extra) {
		const char *e = strchr(extra, '\n');
		int n = e ? (int)(e - extra) : (int)strlen(extra);
		char p[260];
		if (n > 0 && n < (int)sizeof(p)) {
			memcpy(p, extra, n);
			p[n] = 0;
			while (n && (p[n - 1] == '\\' || p[n - 1] == '\r' || p[n - 1] == ' ')) p[--n] = 0;
			if (n) scan_dir(&l, p, 1);
		}
		extra = e ? e + 1 : NULL;
	}
	if (l.n) qsort(l.v, l.n, sizeof(Game), by_title);
	*out = l.v;
	return l.n;
}

int apps_scan(Game **out) {
	List l = { 0 };
	static const char *const roots[] = { "Apps", "Applications", "Dashboards", "Emulators" };
	scan_roots(&l, roots, 4);
	if (l.n) qsort(l.v, l.n, sizeof(Game), by_title);
	*out = l.v;
	return l.n;
}

/* ---- art ---- */

static SDL_Surface *try_image(const char *base) {
	static const char *const ext[] = { ".jpg", ".png", ".jpeg", ".bmp" };
	char p[320];
	for (int i = 0; i < 4; i++) {
		snprintf(p, sizeof(p), "%s%s", base, ext[i]);
		if (file_exists(p)) {
			SDL_Surface *s = IMG_Load(p);
			if (s) return s;
		}
	}
	return NULL;
}

static bool any_image(const char *base) {
	static const char *const ext[] = { ".jpg", ".png", ".jpeg", ".bmp" };
	char p[320];
	for (int i = 0; i < 4; i++) {
		snprintf(p, sizeof(p), "%s%s", base, ext[i]);
		if (file_exists(p)) return true;
	}
	return false;
}

bool game_has_art_file(const Game *g, const char *covers_dir) {
	char p[320];
	static const char *const local[] = {
		"_resources\\artwork\\poster", "_resources\\artwork\\cover", "cover", "poster", "folder", "boxart",
	};
	for (int i = 0; i < 6; i++) {
		snprintf(p, sizeof(p), "%s\\%s", g->dir, local[i]);
		if (any_image(p)) return true;
	}
	snprintf(p, sizeof(p), "%s\\default.tbn", g->dir);
	if (file_exists(p)) return true;
	if (covers_dir && *covers_dir) {
		if (g->title_id) {
			snprintf(p, sizeof(p), "%s\\%08X", covers_dir, g->title_id);
			if (any_image(p)) return true;
		}
		snprintf(p, sizeof(p), "%s\\%s", covers_dir, g->title);
		if (any_image(p)) return true;
	}
	return false;
}

SDL_Surface *game_art(const Game *g, const char *covers_dir) {
	char p[320];
	SDL_Surface *s;
	/* XBMC4Gamers / XBMC style art kept next to the game */
	static const char *const local[] = {
		"_resources\\artwork\\poster", "_resources\\artwork\\cover", "cover", "poster", "folder", "boxart",
	};
	for (int i = 0; i < 6; i++) {
		snprintf(p, sizeof(p), "%s\\%s", g->dir, local[i]);
		if ((s = try_image(p))) return s;
	}
	snprintf(p, sizeof(p), "%s\\default.tbn", g->dir);
	if (file_exists(p) && (s = IMG_Load(p))) return s;
	/* TBox's own covers folder: by title ID, then by title */
	if (covers_dir && *covers_dir) {
		if (g->title_id) {
			snprintf(p, sizeof(p), "%s\\%08X", covers_dir, g->title_id);
			if ((s = try_image(p))) return s;
		}
		snprintf(p, sizeof(p), "%s\\%s", covers_dir, g->title);
		if ((s = try_image(p))) return s;
	}
	return xbe_title_image(g->xbe);
}
