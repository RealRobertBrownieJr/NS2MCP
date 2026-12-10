#ifndef NS2MCP_PROGRESS_H
#define NS2MCP_PROGRESS_H

#include <stdbool.h>
#include <stdint.h>

/* One transfer at a time (the server is single connection). The worker thread
 * updates it, the main thread draws it. */

typedef struct {
    bool     active;
    bool     upload;      /* true: receiving, false: sending */
    char     name[192];   /* file name, basename only */
    char     path[320];   /* canonical path, for the log line at the end */
    uint64_t done;
    uint64_t total;       /* 0 when the length isn't known up front */
    uint64_t started;     /* svcGetSystemTick() at the start */
    bool     finished;    /* still shown for a moment after the end */
    bool     failed;
    uint64_t until;       /* tick the finished line goes away at */
} Progress;

void progress_begin(bool upload, const char* canon, uint64_t total);
void progress_add(uint64_t n);
void progress_end(bool ok);
/* Copies the state; false if nothing is active. */
bool progress_get(Progress* out);

/* Text helpers used by the UI: bytes/s over the elapsed time, percent (0-100,
 * 100 if the total is unknown). */
uint64_t progress_speed(const Progress* p);
int      progress_percent(const Progress* p);

#endif
