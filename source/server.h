#ifndef NS2MCP_SERVER_H
#define NS2MCP_SERVER_H

#include "util.h"

extern char g_ip[32];

bool server_init(int port);
void server_start(void);
void server_stop(void);
void server_refresh_ip(void);

#endif
