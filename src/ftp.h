#pragma once
#include <stdbool.h>

/* Starts the network (using the Xbox's saved network settings) and an FTP
 * server on port 21, both on background threads. */
void ftp_start(const char *user, const char *pass, bool listen_now);
void ftp_listen(void);       /* turn the server on */
void ftp_stop(void);
void ftp_set_login(const char *user, const char *pass);   /* used from the next login */         /* turn it off: stops listening and disconnects clients */
bool ftp_listening(void);

/* "192.168.1.50", "Connecting..." or "No network" */
const char *ftp_status(void);
bool ftp_ready(void);          /* the network is up */
int ftp_clients(void);

void net_sock_count(int delta);   /* other code that opens sockets reports them here */
