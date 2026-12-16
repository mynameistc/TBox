#pragma once
#include <stddef.h>
#include <stdbool.h>

enum { HTTPS_ERR_CONNECT = -1, HTTPS_ERR_TLS = -2, HTTPS_ERR_READ = -3, HTTPS_ERR_HTTP = -4 };

/* GET https://host/path. On success returns 0 with the body (free() it) and
 * the HTTP status; the network must already be up. */
int https_get(const char *host, const char *path, unsigned char **body, size_t *body_len, int *status);
