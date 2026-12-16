#pragma once
#include <stdbool.h>

/* Starts the network (using the Xbox's saved network settings) and an FTP
 * server on port 21, both on background threads. */
void ftp_start(const char *user, const char *pass);

/* "192.168.1.50", "Connecting..." or "No network" */
const char *ftp_status(void);
bool ftp_ready(void);
int ftp_clients(void);
