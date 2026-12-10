#ifndef NS2MCP_SERVER_H
#define NS2MCP_SERVER_H

#include "util.h"

extern char g_ip[32];

bool server_init(int port);
void server_start(void);
void server_stop(void);
void server_refresh_ip(void);
/* The client on the connection being served, if any (for the banner). */
void server_note_client(const char* ip, int port);
void server_clear_client(void);
/* Copies "ip:port"; false when nobody is connected. */
bool server_client(char* out, size_t cap);

#endif
