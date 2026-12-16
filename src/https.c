/* A small HTTPS client (TLS 1.2 via mbedTLS) for fetching box art. */
#include "https.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
/* mbedTLS is built as plain C (see the Makefile): hide Windows from its headers */
#pragma push_macro("_WIN32")
#pragma push_macro("_MSC_VER")
#undef _WIN32
#undef _MSC_VER
#include "mbedtls/ssl.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#pragma pop_macro("_MSC_VER")
#pragma pop_macro("_WIN32")

#ifdef NXDK
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#include <xboxkrnl/xboxkrnl.h>
#include "ftp.h"
#define CLOSESOCK(fd) do { closesocket(fd); net_sock_count(-1); } while (0)
#else
#include <sys/socket.h>
#include <sys/select.h>
#include <netdb.h>
#include <unistd.h>
#define CLOSESOCK close
#endif

#define TIMEOUT_S 20
#define MAX_BODY (8 * 1024 * 1024)

/* entropy for the TLS keys: timer counters that differ every call */
int mbedtls_hardware_poll(void *data, unsigned char *out, size_t len, size_t *olen) {
	(void)data;
	static unsigned long long mix = 0x9E3779B97F4A7C15ull;
	for (size_t i = 0; i < len; i++) {
#ifdef NXDK
		unsigned long long t = (unsigned long long)KeQueryPerformanceCounter() ^ ((unsigned long long)KeTickCount << 40);
#else
		unsigned int lo, hi;
		__asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
		unsigned long long t = (unsigned long long)hi << 32 | lo;
#endif
		unsigned long long sp = (unsigned long long)(size_t)&t;
		mix ^= t + sp + (mix << 6) + (mix >> 2);
		mix *= 0xBF58476D1CE4E5B9ull;
		out[i] = (unsigned char)(mix >> 56);
	}
	*olen = len;
	return 0;
}

static int ci_ncmp(const char *a, const char *b, size_t n) {
	for (size_t i = 0; i < n; i++) {
		int x = tolower((unsigned char)a[i]), y = tolower((unsigned char)b[i]);
		if (x != y || !x) return x - y;
	}
	return 0;
}

static int wait_for(int fd, bool write) {
	fd_set fds;
	FD_ZERO(&fds);
	FD_SET(fd, &fds);
	struct timeval tv = { TIMEOUT_S, 0 };
	return select(fd + 1, write ? NULL : &fds, write ? &fds : NULL, NULL, &tv);
}

static int bio_send(void *ctx, const unsigned char *buf, size_t len) {
	int fd = *(int *)ctx;
	if (wait_for(fd, true) <= 0) return MBEDTLS_ERR_SSL_TIMEOUT;
	int n = send(fd, buf, len, 0);
	return n < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : n;
}

static int bio_recv(void *ctx, unsigned char *buf, size_t len) {
	int fd = *(int *)ctx;
	if (wait_for(fd, false) <= 0) return MBEDTLS_ERR_SSL_TIMEOUT;
	int n = recv(fd, buf, len, 0);
	return n < 0 ? MBEDTLS_ERR_SSL_INTERNAL_ERROR : n;
}

static int tcp_connect(const char *host) {
	struct addrinfo hints, *res = NULL;
	memset(&hints, 0, sizeof(hints));
	hints.ai_family = AF_INET;
	hints.ai_socktype = SOCK_STREAM;
	if (getaddrinfo(host, "443", &hints, &res) != 0 || !res) return -1;
	int fd = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
#ifdef NXDK
	if (fd >= 0) net_sock_count(1);
#endif
	if (fd >= 0 && connect(fd, res->ai_addr, res->ai_addrlen) != 0) { CLOSESOCK(fd); fd = -1; }
	freeaddrinfo(res);
	return fd;
}

/* turns a chunked body into a plain one, in place; returns the new length */
static size_t dechunk(unsigned char *b, size_t n) {
	size_t in = 0, out = 0;
	while (in < n) {
		size_t sz = 0;
		while (in < n && isxdigit(b[in])) { sz = sz * 16 + (isdigit(b[in]) ? b[in] - '0' : (tolower(b[in]) - 'a' + 10)); in++; }
		while (in < n && b[in] != '\n') in++;
		in++;
		if (!sz || in + sz > n) break;
		memmove(b + out, b + in, sz);
		out += sz;
		in += sz + 2;
	}
	return out;
}

int https_get(const char *host, const char *path, unsigned char **body, size_t *body_len, int *status) {
	*body = NULL;
	*body_len = 0;
	*status = 0;
	int fd = tcp_connect(host);
	if (fd < 0) return HTTPS_ERR_CONNECT;

	mbedtls_entropy_context entropy;
	mbedtls_ctr_drbg_context drbg;
	mbedtls_ssl_context ssl;
	mbedtls_ssl_config conf;
	mbedtls_entropy_init(&entropy);
	mbedtls_ctr_drbg_init(&drbg);
	mbedtls_ssl_init(&ssl);
	mbedtls_ssl_config_init(&conf);

	int ret = HTTPS_ERR_TLS;
	unsigned char *buf = NULL;
	size_t used = 0, cap = 0;

	if (mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"TBox", 4)) goto done;
	if (mbedtls_ssl_config_defaults(&conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT)) goto done;
	mbedtls_ssl_conf_authmode(&conf, MBEDTLS_SSL_VERIFY_NONE);
	mbedtls_ssl_conf_rng(&conf, mbedtls_ctr_drbg_random, &drbg);
	if (mbedtls_ssl_setup(&ssl, &conf)) goto done;
	if (mbedtls_ssl_set_hostname(&ssl, host)) goto done;
	mbedtls_ssl_set_bio(&ssl, &fd, bio_send, bio_recv, NULL);

	int r;
	while ((r = mbedtls_ssl_handshake(&ssl)) != 0)
		if (r != MBEDTLS_ERR_SSL_WANT_READ && r != MBEDTLS_ERR_SSL_WANT_WRITE) goto done;

	char req[600];
	int rl = snprintf(req, sizeof(req), "GET %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: TBox\r\nAccept: */*\r\nConnection: close\r\n\r\n", path, host);
	for (int sent = 0; sent < rl;) {
		r = mbedtls_ssl_write(&ssl, (const unsigned char *)req + sent, rl - sent);
		if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
		if (r <= 0) goto done;
		sent += r;
	}

	ret = HTTPS_ERR_READ;
	for (;;) {
		if (cap - used < 16384) {
			if (cap >= MAX_BODY) goto done;
			size_t nc = cap ? cap * 2 : 65536;
			unsigned char *nb = realloc(buf, nc + 1);
			if (!nb) goto done;
			buf = nb;
			cap = nc;
		}
		r = mbedtls_ssl_read(&ssl, buf + used, cap - used);
		if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
		if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == 0) break;
		if (r < 0) { if (used) break; goto done; }
		used += r;
	}
	buf[used] = 0;

	/* "HTTP/1.1 200 OK" ... blank line ... body */
	ret = HTTPS_ERR_HTTP;
	if (used < 12 || strncmp((char *)buf, "HTTP/", 5)) goto done;
	*status = atoi((char *)buf + 9);
	unsigned char *hdr_end = (unsigned char *)strstr((char *)buf, "\r\n\r\n");
	if (!hdr_end) goto done;
	size_t hlen = hdr_end + 4 - buf;
	bool chunked = false;
	for (unsigned char *p = buf; p < hdr_end; p++)
		if ((*p == 'T' || *p == 't') && !ci_ncmp((char *)p, "transfer-encoding: chunked", 26)) chunked = true;
	size_t blen = used - hlen;
	memmove(buf, buf + hlen, blen);
	if (chunked) blen = dechunk(buf, blen);
	*body = buf;
	*body_len = blen;
	buf = NULL;
	ret = 0;

done:
	mbedtls_ssl_close_notify(&ssl);
	CLOSESOCK(fd);
	free(buf);
	mbedtls_ssl_free(&ssl);
	mbedtls_ssl_config_free(&conf);
	mbedtls_ctr_drbg_free(&drbg);
	mbedtls_entropy_free(&entropy);
	return ret;
}
