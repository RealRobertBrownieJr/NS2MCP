#include "progress.h"

#include <switch.h>
#include <stdio.h>
#include <string.h>

#include "util.h"

static Progress     g_p;
static Mutex        g_lock;
static bool         g_lock_ready = false;

static void lock(void) {
    if (!g_lock_ready) { mutexInit(&g_lock); g_lock_ready = true; }
    mutexLock(&g_lock);
}
static void unlock(void) { mutexUnlock(&g_lock); }

void progress_begin(bool upload, const char* canon, uint64_t total) {
    lock();
    memset(&g_p, 0, sizeof g_p);
    g_p.active = true;
    g_p.upload = upload;
    snprintf(g_p.path, sizeof g_p.path, "%s", canon ? canon : "");
    const char* base = canon ? strrchr(canon, '/') : NULL;
    snprintf(g_p.name, sizeof g_p.name, "%s", base ? base + 1 : (canon ? canon : "?"));
    g_p.total   = total;
    g_p.started = svcGetSystemTick();
    unlock();
}

void progress_add(uint64_t n) {
    if (!g_p.active) return;
    lock();
    g_p.done += n;
    unlock();
}

void progress_end(bool ok) {
    lock();
    g_p.active = false;
    g_p.finished = true;
    g_p.failed = !ok;
    if (ok && g_p.total && g_p.done < g_p.total) g_p.done = g_p.total;
    g_p.until = svcGetSystemTick() + 19200000ULL * 4;  /* 4 s */
    unlock();
}

bool progress_get(Progress* out) {
    bool shown;
    if (!g_lock_ready) return false;
    lock();
    if (g_p.finished && svcGetSystemTick() > g_p.until) g_p.finished = false;
    shown = g_p.active || g_p.finished;
    if (shown) *out = g_p;
    unlock();
    return shown;
}

uint64_t progress_speed(const Progress* p) {
    const uint64_t now = svcGetSystemTick();
    if (now <= p->started) return 0;
    /* 19.2 MHz ticks */
    return (uint64_t)((double)p->done * 19200000.0 / (double)(now - p->started));
}

int progress_percent(const Progress* p) {
    if (!p->total) return 100;
    const uint64_t pct = p->done * 100 / p->total;
    return pct > 100 ? 100 : (int)pct;
}
