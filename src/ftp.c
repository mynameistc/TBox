/* A small FTP server for TBox.
 *
 * The root lists the drives as folders (/C, /E, /F ...), and /E/Games/Halo
 * is E:\Games\Halo. Listings are in the plain Unix "ls -l" format every FTP
 * client understands, with sane dates even when the Xbox clock isn't.
 */
#include "ftp.h"
#include "games.h"
#include <lwip/opt.h>
#include <lwip/sockets.h>
#include <lwip/netif.h>
#include <lwip/ip4_addr.h>
#include <nxdk/net.h>
#include <windows.h>
#include <SDL.h>
#include <stdio.h>
#include <stdarg.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

extern struct netif *g_pnetif;

static char ftp_user[64] = "xbox", ftp_pass[64] = "xbox";
static volatile int state;      /* 0 starting, 1 ready, -1 no network */
static volatile bool want_listen, listening;
static char ip_text[32] = "";
static SDL_atomic_t n_clients;

#define MAX_CLIENTS 6
#define BUF_SIZE (64 * 1024)

const char *ftp_status(void) {
	if (state == 1) return ip_text;
	return state < 0 ? "No network" : "Connecting...";
}
bool ftp_ready(void) { return state == 1; }
int ftp_clients(void) { return SDL_AtomicGet(&n_clients); }

/* open control connections, so turning the server off can hang up on them */
static SDL_mutex *track_lock;
static int tracked[MAX_CLIENTS] = { -1, -1, -1, -1, -1, -1 };
static void track(int s, bool add) {
	SDL_LockMutex(track_lock);
	for (int i = 0; i < MAX_CLIENTS; i++) {
		if (add && tracked[i] < 0) { tracked[i] = s; break; }
		if (!add && tracked[i] == s) { tracked[i] = -1; break; }
	}
	SDL_UnlockMutex(track_lock);
}

/* ---- one client ---- */

typedef struct {
	int ctrl;
	int pasv;              /* listening socket for passive mode, or -1 */
	struct sockaddr_in port_addr;
	bool port_set;
	bool logged_in, user_ok;
	char cwd[300];         /* FTP path, always starting with / */
	char rnfr[300];
	long long rest;
	unsigned local_ip;     /* our address, as the client sees it */
	char line[600];
	char *buf;
} Client;

static void reply(Client *c, const char *fmt, ...) {
	char out[700];
	va_list ap;
	va_start(ap, fmt);
	int n = vsnprintf(out, sizeof(out) - 2, fmt, ap);
	va_end(ap);
	if (n < 0) return;
	if (n > (int)sizeof(out) - 3) n = sizeof(out) - 3;
	out[n++] = '\r';
	out[n++] = '\n';
	send(c->ctrl, out, n, 0);
}

/* ---- sockets ----
 * lwIP has a fixed table of sockets; every one opened is counted so the log can
 * say how many were in use when a connection was refused. */
static SDL_atomic_t open_socks;
void net_sock_count(int delta) { SDL_AtomicAdd(&open_socks, delta); }
static int sock_new(int domain, int type, int proto) {
	int s = socket(domain, type, proto);
	if (s >= 0) net_sock_count(1);
	return s;
}
static int sock_accept(int ls, struct sockaddr *a, socklen_t *al) {
	int s = accept(ls, a, al);
	if (s >= 0) net_sock_count(1);
	return s;
}
static void sock_close(int s) {
	if (s < 0) return;
	closesocket(s);
	net_sock_count(-1);
}

/* waits up to secs for s to be readable (or writable); false on timeout or error,
   so a client that vanishes mid-transfer can't hold its sockets for ever */
static bool wait_sock(int s, bool write, int secs) {
	fd_set fds;
	FD_ZERO(&fds);
	FD_SET(s, &fds);
	struct timeval tv = { secs, 0 };
	return select(s + 1, write ? NULL : &fds, write ? &fds : NULL, NULL, &tv) > 0;
}

static bool send_all(int s, const char *p, int n) {
	while (n > 0) {
		if (!wait_sock(s, true, 30)) return false;
		int k = send(s, p, n, 0);
		if (k <= 0) return false;
		p += k;
		n -= k;
	}
	return true;
}

/* reads one command line; false when the client has gone */
static bool read_line(Client *c) {
	int n = 0;
	for (;;) {
		char ch;
		/* a client silent for 10 minutes has gone */
		if (!wait_sock(c->ctrl, false, 600)) return false;
		int k = recv(c->ctrl, &ch, 1, 0);
		if (k <= 0) return false;
		if (ch == '\n') break;
		if (ch != '\r' && n < (int)sizeof(c->line) - 1) c->line[n++] = ch;
	}
	c->line[n] = 0;
	return true;
}

/* ---- paths ---- */

/* resolves an FTP path (absolute or relative to cwd) into a clean absolute one */
static void ftp_resolve(const Client *c, const char *arg, char *out, int n) {
	char tmp[700];
	if (!arg || !*arg) snprintf(tmp, sizeof(tmp), "%s", c->cwd);
	else if (arg[0] == '/' || arg[0] == '\\') snprintf(tmp, sizeof(tmp), "%s", arg);
	else snprintf(tmp, sizeof(tmp), "%s/%s", c->cwd, arg);
	for (char *p = tmp; *p; p++) if (*p == '\\') *p = '/';
	/* walk the parts, handling . and .. */
	char parts[32][128];
	int np = 0;
	char *s = tmp;
	while (*s) {
		while (*s == '/') s++;
		if (!*s) break;
		char *e = strchr(s, '/');
		int l = e ? (int)(e - s) : (int)strlen(s);
		if (l == 1 && s[0] == '.') {}
		else if (l == 2 && s[0] == '.' && s[1] == '.') { if (np) np--; }
		else if (np < 32) { snprintf(parts[np], sizeof(parts[np]), "%.*s", l, s); np++; }
		s += l;
	}
	int o = 0;
	out[0] = 0;
	for (int i = 0; i < np && o < n - 2; i++) o += snprintf(out + o, n - o, "/%s", parts[i]);
	if (!np) snprintf(out, n, "/");
}

/* "/E/Games/Halo" -> "E:\Games\Halo"; "/" and bad drives give false. A bare
 * drive gives "E:\" so it can be listed. */
static bool to_dos(const char *ftp, char *out, int n) {
	if (ftp[0] != '/' || !ftp[1]) return false;
	char letter = toupper((unsigned char)ftp[1]);
	if (ftp[2] && ftp[2] != '/') return false;
	if (!drive_device(letter)) return false;
	const char *rest = ftp + 2;
	if (!*rest) snprintf(out, n, "%c:\\", letter);
	else {
		snprintf(out, n, "%c:%s", letter, rest);
		for (char *p = out; *p; p++) if (*p == '/') *p = '\\';
	}
	return true;
}

static bool is_dir(const char *dos) {
	DWORD a = GetFileAttributesA(dos);
	return a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY);
}

/* ---- data connections ---- */

static const char *base_of(const char *p) { const char *b = strrchr(p, '\\'); return b ? b + 1 : p; }
static void ftp_log(const char *fmt, ...);

static int open_data(Client *c) {
	int s = -1;
	if (c->pasv >= 0) {
		fd_set fds;
		FD_ZERO(&fds);
		FD_SET(c->pasv, &fds);
		struct timeval tv = { 20, 0 };
		int r = select(c->pasv + 1, &fds, NULL, NULL, &tv);
		if (r > 0) s = sock_accept(c->pasv, NULL, NULL);
		if (s < 0) ftp_log("data connection: %s (errno %d, %d sockets open, %d clients)", r > 0 ? "accept failed" : r == 0 ? "nothing connected in 20 s" : "select failed", errno, SDL_AtomicGet(&open_socks), SDL_AtomicGet(&n_clients));
		sock_close(c->pasv);
		c->pasv = -1;
	} else if (c->port_set) {
		s = sock_new(AF_INET, SOCK_STREAM, 0);
		if (s >= 0 && connect(s, (struct sockaddr *)&c->port_addr, sizeof(c->port_addr)) < 0) { sock_close(s); s = -1; }
		c->port_set = false;
	}
	return s;
}

static void cmd_pasv(Client *c, bool extended) {
	if (c->pasv >= 0) sock_close(c->pasv);
	c->pasv = sock_new(AF_INET, SOCK_STREAM, 0);
	struct sockaddr_in a;
	memset(&a, 0, sizeof(a));
	a.sin_family = AF_INET;
	a.sin_addr.s_addr = htonl(INADDR_ANY);
	a.sin_port = 0;
	if (c->pasv < 0 || bind(c->pasv, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(c->pasv, 1) < 0) {
		if (c->pasv >= 0) sock_close(c->pasv);
		c->pasv = -1;
		reply(c, "425 Can't open a passive connection.");
		return;
	}
	socklen_t len = sizeof(a);
	getsockname(c->pasv, (struct sockaddr *)&a, &len);
	unsigned port = ntohs(a.sin_port), ip = ntohl(c->local_ip);
	if (extended) reply(c, "229 Entering Extended Passive Mode (|||%u|)", port);
	else reply(c, "227 Entering Passive Mode (%u,%u,%u,%u,%u,%u)", ip >> 24 & 255, ip >> 16 & 255, ip >> 8 & 255, ip & 255, port >> 8, port & 255);
}

static void cmd_port(Client *c, const char *arg) {
	unsigned h[6];
	if (sscanf(arg, "%u,%u,%u,%u,%u,%u", &h[0], &h[1], &h[2], &h[3], &h[4], &h[5]) != 6) { reply(c, "501 Bad PORT."); return; }
	memset(&c->port_addr, 0, sizeof(c->port_addr));
	c->port_addr.sin_family = AF_INET;
	c->port_addr.sin_addr.s_addr = htonl(h[0] << 24 | h[1] << 16 | h[2] << 8 | h[3]);
	c->port_addr.sin_port = htons(h[4] << 8 | h[5]);
	c->port_set = true;
	if (c->pasv >= 0) { sock_close(c->pasv); c->pasv = -1; }
	reply(c, "200 PORT OK.");
}

/* ---- listings ---- */

static const char *const MONTHS[] = { "Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec" };

static void fmt_time(const FILETIME *ft, char *out, int n) {
	SYSTEMTIME t;
	if (!ft || !FileTimeToSystemTime(ft, &t) || t.wMonth < 1 || t.wMonth > 12 || t.wDay < 1 || t.wDay > 31 ||
	    t.wHour > 23 || t.wMinute > 59 || t.wYear < 1980 || t.wYear > 2099) {
		snprintf(out, n, "Jan  1  2001");   /* a date the client can always read */
		return;
	}
	SYSTEMTIME now;
	GetSystemTime(&now);
	long age = (now.wYear - t.wYear) * 12 + (now.wMonth - t.wMonth);
	if (age >= 0 && age < 6) snprintf(out, n, "%s %2u %02u:%02u", MONTHS[t.wMonth - 1], t.wDay, t.wHour, t.wMinute);
	else snprintf(out, n, "%s %2u  %4u", MONTHS[t.wMonth - 1], t.wDay, t.wYear);
}

static int list_line(char *out, int n, bool dir, unsigned long long size, const FILETIME *ft, const char *name, bool names_only) {
	if (names_only) return snprintf(out, n, "%s\r\n", name);
	char when[32];
	fmt_time(ft, when, sizeof(when));
	return snprintf(out, n, "%s 1 xbox xbox %12llu %s %s\r\n", dir ? "drwxr-xr-x" : "-rw-r--r--", size, when, name);
}

static void cmd_list(Client *c, const char *arg, bool names_only) {
	/* clients often pass flags like -la; skip them */
	while (arg && *arg == '-') {
		while (*arg && *arg != ' ') arg++;
		while (*arg == ' ') arg++;
	}
	char path[300], dos[320];
	ftp_resolve(c, arg, path, sizeof(path));
	bool root = !strcmp(path, "/");
	if (!root && !to_dos(path, dos, sizeof(dos))) { reply(c, "550 No such folder."); return; }
	if (!root && !is_dir(dos)) {
		/* LIST of a single file */
		WIN32_FILE_ATTRIBUTE_DATA fa;
		if (!GetFileAttributesExA(dos, GetFileExInfoStandard, &fa)) { reply(c, "550 Not found."); return; }
	}
	reply(c, "150 Here comes the listing.");
	int s = open_data(c);
	if (s < 0) { reply(c, "425 Can't open the data connection."); return; }
	char *b = c->buf;
	int used = 0;
#define FLUSH() do { if (used && !send_all(s, b, used)) goto fail; used = 0; } while (0)
	if (root) {
		char letters[16];
		int k = drives_list(letters);
		/* C: is listed too, it holds the dashboard */
		if (drive_device('C')) used += list_line(b + used, BUF_SIZE - used, true, 0, NULL, "C", names_only);
		for (int i = 0; i < k; i++) {
			char nm[2] = { letters[i], 0 };
			used += list_line(b + used, BUF_SIZE - used, true, 0, NULL, nm, names_only);
		}
	} else if (!is_dir(dos)) {
		WIN32_FILE_ATTRIBUTE_DATA fa;
		GetFileAttributesExA(dos, GetFileExInfoStandard, &fa);
		const char *nm = strrchr(dos, '\\');
		used += list_line(b, BUF_SIZE, false, (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow, &fa.ftLastWriteTime, nm ? nm + 1 : dos, names_only);
	} else {
		char pat[340];
		int l = strlen(dos);
		snprintf(pat, sizeof(pat), "%s%s*", dos, l && dos[l - 1] == '\\' ? "" : "\\");
		WIN32_FIND_DATAA fd;
		HANDLE h = FindFirstFileA(pat, &fd);
		if (h != INVALID_HANDLE_VALUE) {
			do {
				if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
				if (BUF_SIZE - used < 600) FLUSH();
				bool d = fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY;
				used += list_line(b + used, BUF_SIZE - used, d, d ? 0 : ((unsigned long long)fd.nFileSizeHigh << 32 | fd.nFileSizeLow),
				                  &fd.ftLastWriteTime, fd.cFileName, names_only);
			} while (FindNextFileA(h, &fd));
			FindClose(h);
		}
	}
	FLUSH();
	sock_close(s);
	reply(c, "226 Done.");
	return;
fail:
	sock_close(s);
	reply(c, "426 Listing interrupted.");
#undef FLUSH
}

/* ---- files ---- */

static void cmd_retr(Client *c, const char *arg) {
	char path[300], dos[320];
	ftp_resolve(c, arg, path, sizeof(path));
	if (!to_dos(path, dos, sizeof(dos)) || is_dir(dos)) { c->rest = 0; reply(c, "550 Not a file."); return; }
	HANDLE f = CreateFileA(dos, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE) { c->rest = 0; reply(c, "550 Can't open the file."); return; }
	if (c->rest) {
		LARGE_INTEGER o;
		o.QuadPart = c->rest;
		SetFilePointerEx(f, o, NULL, FILE_BEGIN);
		c->rest = 0;
	}
	reply(c, "150 Sending.");
	int s = open_data(c);
	if (s < 0) { CloseHandle(f); reply(c, "425 Can't open the data connection."); return; }
	bool ok = true;
	for (;;) {
		DWORD got = 0;
		if (!ReadFile(f, c->buf, BUF_SIZE, &got, NULL)) { ok = false; break; }
		if (!got) break;
		if (!send_all(s, c->buf, got)) { ok = false; break; }
	}
	CloseHandle(f);
	sock_close(s);
	reply(c, ok ? "226 Sent." : "426 Transfer stopped.");
}

/* a line in D:\ftp_log.txt, for working out failed transfers */
static void ftp_log(const char *fmt, ...) {
	static SDL_mutex *lk;
	if (!lk) lk = SDL_CreateMutex();
	char line[400];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(line, sizeof(line), fmt, ap);
	va_end(ap);
	SDL_LockMutex(lk);
	FILE *f = fopen("D:\\ftp_log.txt", "a");
	if (f) { fprintf(f, "%s\n", line); fclose(f); }
	SDL_UnlockMutex(lk);
}

/* uploads go to a temporary file first, so a failed upload never leaves a
   half-written copy in place of the file that was there */
static void cmd_stor(Client *c, const char *arg, bool append) {
	char path[300], dos[320], tmp[340];
	ftp_resolve(c, arg, path, sizeof(path));
	if (!to_dos(path, dos, sizeof(dos)) || is_dir(dos)) { c->rest = 0; reply(c, "553 Can't write there."); return; }
	bool resume = append || c->rest;
	snprintf(tmp, sizeof(tmp), "%s.part", dos);
	const char *target = resume ? dos : tmp;
	HANDLE f = CreateFileA(target, GENERIC_WRITE, 0, NULL, resume ? OPEN_ALWAYS : CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, NULL);
	if (f == INVALID_HANDLE_VALUE) {
		ftp_log("STOR %s: can't create (error %lu)", dos, GetLastError());
		c->rest = 0;
		reply(c, "553 Can't create the file (error %lu).", GetLastError());
		return;
	}
	if (resume) {
		LARGE_INTEGER o;
		o.QuadPart = append ? 0 : c->rest;
		SetFilePointerEx(f, o, NULL, append ? FILE_END : FILE_BEGIN);
		if (!append) SetEndOfFile(f);
	}
	c->rest = 0;
	reply(c, "150 Ready.");
	int s = open_data(c);
	if (s < 0) {
		CloseHandle(f);
		if (!resume) DeleteFileA(tmp);
		ftp_log("STOR %s: no data connection", dos);
		reply(c, "425 Can't open the data connection.");
		return;
	}
	unsigned long long total = 0;
	int why = 0;           /* 1 network, 2 disk */
	unsigned long err = 0;
	for (;;) {
		if (!wait_sock(s, false, 30)) { why = 1; err = 116; break; }   /* nothing for 30 s */
		int got = recv(s, c->buf, BUF_SIZE, 0);
		if (got < 0) { why = 1; err = errno; break; }
		if (!got) break;
		DWORD w = 0;
		if (!WriteFile(f, c->buf, got, &w, NULL) || w != (DWORD)got) { why = 2; err = GetLastError(); break; }
		total += got;
	}
	CloseHandle(f);
	sock_close(s);
	if (!why && !resume) {
		/* swap the new file in */
		SetFileAttributesA(dos, FILE_ATTRIBUTE_NORMAL);
		DeleteFileA(dos);
		if (!MoveFileA(tmp, dos)) {
			/* the old file is in use (TBox itself, say): keep the new one as
			   <name>.new, which the TBox launcher swaps in at the next start */
			char nw[340];
			snprintf(nw, sizeof(nw), "%s.new", dos);
			DeleteFileA(nw);
			if (MoveFileA(tmp, nw)) { ftp_log("STOR %s: in use, saved as .new", dos); reply(c, "226 Saved. It replaces the file in use when the Xbox restarts."); return; }
			why = 3;
			err = GetLastError();
		}
	}
	if (!why) { reply(c, "226 Saved."); return; }
	if (!resume && why != 3) DeleteFileA(tmp);
	ftp_log("STOR %s: %s after %llu bytes (error %lu)", dos, why == 1 ? "connection lost" : why == 2 ? "couldn't write" : "couldn't replace the old file", total, err);
	if (why == 1) reply(c, "426 The connection dropped after %llu bytes (error %lu).", total, err);
	else if (why == 2) reply(c, "451 Couldn't write to the drive after %llu bytes (error %lu). Is it full?", total, err);
	else reply(c, "451 Saved as %s.part, but couldn't replace the old file (error %lu).", base_of(dos), err);
}

/* deletes a folder and everything in it */
static bool remove_tree(const char *dos) {
	char pat[340];
	snprintf(pat, sizeof(pat), "%s\\*", dos);
	WIN32_FIND_DATAA fd;
	HANDLE h = FindFirstFileA(pat, &fd);
	if (h != INVALID_HANDLE_VALUE) {
		do {
			if (!strcmp(fd.cFileName, ".") || !strcmp(fd.cFileName, "..")) continue;
			char p[340];
			snprintf(p, sizeof(p), "%s\\%s", dos, fd.cFileName);
			if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) remove_tree(p);
			else { SetFileAttributesA(p, FILE_ATTRIBUTE_NORMAL); DeleteFileA(p); }
		} while (FindNextFileA(h, &fd));
		FindClose(h);
	}
	return RemoveDirectoryA(dos);
}

static void cmd_size_mdtm(Client *c, const char *arg, bool mdtm) {
	char path[300], dos[320];
	ftp_resolve(c, arg, path, sizeof(path));
	WIN32_FILE_ATTRIBUTE_DATA fa;
	if (!to_dos(path, dos, sizeof(dos)) || !GetFileAttributesExA(dos, GetFileExInfoStandard, &fa) || (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) {
		reply(c, "550 Not a file.");
		return;
	}
	if (!mdtm) { reply(c, "213 %llu", (unsigned long long)fa.nFileSizeHigh << 32 | fa.nFileSizeLow); return; }
	SYSTEMTIME t;
	if (!FileTimeToSystemTime(&fa.ftLastWriteTime, &t) || t.wYear < 1980 || t.wYear > 2099 || t.wMonth < 1 || t.wMonth > 12 || t.wHour > 23)
		reply(c, "213 20010101000000");
	else reply(c, "213 %04u%02u%02u%02u%02u%02u", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
}

/* ---- the command loop ---- */

static int client_thread(void *arg) {
	Client *c = arg;
	c->buf = malloc(BUF_SIZE);
	snprintf(c->cwd, sizeof(c->cwd), "/");
	reply(c, "220 TBox FTP ready.");
	while (c->buf && read_line(c)) {
		char *cmd = c->line, *a = strchr(c->line, ' ');
		if (a) { *a++ = 0; while (*a == ' ') a++; } else a = "";
		for (char *p = cmd; *p; p++) *p = toupper((unsigned char)*p);
		#define IS(x) (!strcmp(cmd, x))

		if (IS("USER")) { c->user_ok = !strcmp(a, ftp_user); c->logged_in = false; reply(c, "331 Password, please."); continue; }
		if (IS("PASS")) {
			if (c->user_ok && !strcmp(a, ftp_pass)) { c->logged_in = true; reply(c, "230 Welcome to TBox."); }
			else { SDL_Delay(1000); reply(c, "530 Wrong name or password."); }
			continue;
		}
		if (IS("QUIT")) { reply(c, "221 Bye."); break; }
		if (IS("NOOP")) { reply(c, "200 OK."); continue; }
		if (IS("SYST")) { reply(c, "215 UNIX Type: L8"); continue; }
		if (IS("FEAT")) {
			const char *f = "211-Features:\r\n SIZE\r\n MDTM\r\n REST STREAM\r\n UTF8\r\n EPSV\r\n PASV\r\n211 End\r\n";
			send(c->ctrl, f, strlen(f), 0);
			continue;
		}
		if (IS("OPTS")) { reply(c, "200 OK."); continue; }
		if (!c->logged_in) { reply(c, "530 Please log in."); continue; }

		if (IS("PWD") || IS("XPWD")) { reply(c, "257 \"%s\" is the current folder.", c->cwd); }
		else if (IS("CWD") || IS("XCWD") || IS("CDUP") || IS("XCUP")) {
			char p[300], dos[320];
			ftp_resolve(c, IS("CDUP") || IS("XCUP") ? ".." : a, p, sizeof(p));
			if (!strcmp(p, "/") || (to_dos(p, dos, sizeof(dos)) && is_dir(dos))) {
				snprintf(c->cwd, sizeof(c->cwd), "%s", p);
				reply(c, "250 Now in \"%s\".", c->cwd);
			} else reply(c, "550 No such folder.");
		}
		else if (IS("TYPE") || IS("MODE") || IS("STRU")) reply(c, "200 OK.");
		else if (IS("PASV")) cmd_pasv(c, false);
		else if (IS("EPSV")) cmd_pasv(c, true);
		else if (IS("PORT")) cmd_port(c, a);
		else if (IS("LIST")) cmd_list(c, a, false);
		else if (IS("NLST")) cmd_list(c, a, true);
		else if (IS("REST")) { c->rest = atoll(a); reply(c, "350 Restarting at %lld.", c->rest); }
		else if (IS("RETR")) cmd_retr(c, a);
		else if (IS("STOR")) cmd_stor(c, a, false);
		else if (IS("APPE")) cmd_stor(c, a, true);
		else if (IS("SIZE")) cmd_size_mdtm(c, a, false);
		else if (IS("MDTM")) cmd_size_mdtm(c, a, true);
		else if (IS("MKD") || IS("XMKD")) {
			char p[300], dos[320];
			ftp_resolve(c, a, p, sizeof(p));
			if (to_dos(p, dos, sizeof(dos)) && CreateDirectoryA(dos, NULL)) reply(c, "257 \"%s\" made.", p);
			else reply(c, "550 Couldn't make the folder.");
		}
		else if (IS("RMD") || IS("XRMD")) {
			char p[300], dos[320];
			ftp_resolve(c, a, p, sizeof(p));
			/* a bare drive can't be removed */
			if (strlen(p) > 2 && to_dos(p, dos, sizeof(dos)) && is_dir(dos) && remove_tree(dos)) reply(c, "250 Removed.");
			else reply(c, "550 Couldn't remove the folder.");
		}
		else if (IS("DELE")) {
			char p[300], dos[320];
			ftp_resolve(c, a, p, sizeof(p));
			if (to_dos(p, dos, sizeof(dos)) && !is_dir(dos)) {
				SetFileAttributesA(dos, FILE_ATTRIBUTE_NORMAL);
				if (DeleteFileA(dos)) { reply(c, "250 Deleted."); continue; }
			}
			reply(c, "550 Couldn't delete the file.");
		}
		else if (IS("RNFR")) {
			char dos[320];
			ftp_resolve(c, a, c->rnfr, sizeof(c->rnfr));
			if (to_dos(c->rnfr, dos, sizeof(dos)) && GetFileAttributesA(dos) != INVALID_FILE_ATTRIBUTES) reply(c, "350 Ready for the new name.");
			else { c->rnfr[0] = 0; reply(c, "550 Not found."); }
		}
		else if (IS("RNTO")) {
			char p[300], from[320], to[320];
			ftp_resolve(c, a, p, sizeof(p));
			if (c->rnfr[0] && to_dos(c->rnfr, from, sizeof(from)) && to_dos(p, to, sizeof(to)) && MoveFileA(from, to)) reply(c, "250 Renamed.");
			else reply(c, "550 Couldn't rename it.");
			c->rnfr[0] = 0;
		}
		else if (IS("ABOR")) reply(c, "226 Nothing to stop.");
		else if (IS("SITE")) reply(c, "200 OK.");
		else reply(c, "502 %s isn't supported.", cmd);
		#undef IS
	}
	if (c->pasv >= 0) sock_close(c->pasv);
	sock_close(c->ctrl);
	free(c->buf);
	free(c);
	SDL_AtomicAdd(&n_clients, -1);
	return 0;
}

/* ---- start-up ---- */

static int server_thread(void *unused) {
	(void)unused;
	/* the Xbox's own network settings first; if it has none saved, plain DHCP */
	int r = nxNetInit(NULL);
	if (r == -1 && !g_pnetif) {
		nx_net_parameters_t p;
		memset(&p, 0, sizeof(p));
		p.ipv4_mode = NX_NET_DHCP;
		p.ipv6_mode = NX_NET_DHCP;
		r = nxNetInit(&p);
	}
	if (!g_pnetif || r == -1) { state = -1; return 0; }
	/* DHCP keeps trying after nxNetInit gives up waiting; give it a minute */
	for (int i = 0; i < 120 && ip4_addr_isany_val(*netif_ip4_addr(g_pnetif)); i++) SDL_Delay(500);
	if (ip4_addr_isany_val(*netif_ip4_addr(g_pnetif))) { state = -1; return 0; }
	snprintf(ip_text, sizeof(ip_text), "%s", ip4addr_ntoa(netif_ip4_addr(g_pnetif)));
	state = 1;    /* the network is up; the server itself runs while it's wanted */

	for (;;) {
		while (!want_listen) SDL_Delay(250);
		int ls = sock_new(AF_INET, SOCK_STREAM, 0);
		struct sockaddr_in a;
		memset(&a, 0, sizeof(a));
		a.sin_family = AF_INET;
		a.sin_addr.s_addr = htonl(INADDR_ANY);
		a.sin_port = htons(21);
		int yes = 1;
		setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
		if (ls < 0 || bind(ls, (struct sockaddr *)&a, sizeof(a)) < 0 || listen(ls, 4) < 0) {
			if (ls >= 0) sock_close(ls);
			listening = false;
			SDL_Delay(1000);
			continue;
		}
		listening = true;
		while (want_listen) {
			/* wake up now and then to see if the server was turned off */
			fd_set fds;
			FD_ZERO(&fds);
			FD_SET(ls, &fds);
			struct timeval tv = { 0, 400000 };
			if (select(ls + 1, &fds, NULL, NULL, &tv) <= 0) continue;
			struct sockaddr_in peer;
			socklen_t pl = sizeof(peer);
			int s = sock_accept(ls, (struct sockaddr *)&peer, &pl);
			if (s < 0) { SDL_Delay(100); continue; }
			if (SDL_AtomicGet(&n_clients) >= MAX_CLIENTS) {
				const char *busy = "421 Too many connections, try again soon.\r\n";
				send(s, busy, strlen(busy), 0);
				sock_close(s);
				continue;
			}
			Client *c = calloc(1, sizeof(Client));
			if (!c) { sock_close(s); continue; }
			c->ctrl = s;
			c->pasv = -1;
			struct sockaddr_in me;
			socklen_t ml = sizeof(me);
			getsockname(s, (struct sockaddr *)&me, &ml);
			c->local_ip = me.sin_addr.s_addr;
			SDL_AtomicAdd(&n_clients, 1);
			track(s, true);
			SDL_Thread *t = SDL_CreateThread(client_thread, "ftp-client", c);
			if (t) SDL_DetachThread(t);
			else { track(s, false); sock_close(s); free(c); SDL_AtomicAdd(&n_clients, -1); }
		}
		/* turned off: stop listening and hang up on everyone */
		sock_close(ls);
		listening = false;
		SDL_LockMutex(track_lock);
		for (int i = 0; i < MAX_CLIENTS; i++) if (tracked[i] >= 0) shutdown(tracked[i], SHUT_RDWR);
		SDL_UnlockMutex(track_lock);
	}
	return 0;
}

void ftp_start(const char *user, const char *pass, bool listen_now) {
	if (user && *user) snprintf(ftp_user, sizeof(ftp_user), "%s", user);
	if (pass && *pass) snprintf(ftp_pass, sizeof(ftp_pass), "%s", pass);
	want_listen = listen_now;
	track_lock = SDL_CreateMutex();
	SDL_Thread *t = SDL_CreateThread(server_thread, "ftp", NULL);
	if (t) SDL_DetachThread(t);
}

void ftp_listen(void) { want_listen = true; }
void ftp_set_login(const char *user, const char *pass) {
	if (user && *user) snprintf(ftp_user, sizeof(ftp_user), "%s", user);
	if (pass && *pass) snprintf(ftp_pass, sizeof(ftp_pass), "%s", pass);
}
void ftp_stop(void) { want_listen = false; }
bool ftp_listening(void) { return listening; }
