#ifndef NS2MCP_CORE_H
#define NS2MCP_CORE_H

#include <switch.h>
#include <stdbool.h>

#include "util.h"

/* Shared state (defined in core.c). */
extern Config          g_config;
extern volatile bool   g_running;
extern Mutex           g_draw_mutex;
extern PrintConsole*   g_console;
extern bool            g_has_nand;
extern bool            g_has_sys;
extern bool            g_has_psm;
extern bool            g_has_setsys;
extern bool            g_has_ns;

/* Initialises logging, config, BIS mounts, psm/setsys/ns, capture, titles,
 * nifm, sockets and starts the HTTP server. The caller must have created the
 * console (NRO) and, for plugins, called fsInitialize()/fsdevMountSdmc().
 * Returns true if the server started. */
bool core_init(void);

/* Stops the server and releases everything core_init opened. */
void core_shutdown(void);

#endif
