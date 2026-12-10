#include "core.h"

#include <switch.h>

#include "util.h"
#include "server.h"
#include "titles.h"
#include "capture.h"

Config        g_config;
volatile bool g_running = true;
Mutex         g_draw_mutex;
PrintConsole* g_console = NULL;
bool          g_has_nand = false;
bool          g_has_sys = false;
bool          g_has_psm = false;
bool          g_has_setsys = false;
bool          g_has_ns = false;

static bool g_server_started = false;

static void try_mount_bis(FsBisPartitionId id, const char* name, bool* flag) {
    FsFileSystem fs;
    Result rc = fsOpenBisFileSystem(&fs, id, "");
    if (R_FAILED(rc)) { logmsg("[fs] %s open failed: %x", name, rc); return; }
    int m = fsdevMountDevice(name, fs);
    if (m < 0) { logmsg("[fs] %s mount failed", name); return; }
    *flag = true;
    logmsg("[fs] mounted %s:", name);
}

bool core_init(void) {
    mutexInit(&g_draw_mutex);
    log_init();

    config_load(&g_config);

    try_mount_bis(FsBisPartitionId_User, "nand", &g_has_nand);
    try_mount_bis(FsBisPartitionId_System, "sys", &g_has_sys);

    if (R_SUCCEEDED(psmInitialize())) g_has_psm = true;
    else logmsg("[psm] init failed");
    if (R_SUCCEEDED(setsysInitialize())) g_has_setsys = true;
    else logmsg("[set] init failed");
    if (R_SUCCEEDED(nsInitialize())) g_has_ns = true;
    else logmsg("[ns] init failed");

    capture_init();
    titles_init();

    Result rc = nifmInitialize(NifmServiceType_User);
    if (R_FAILED(rc))
        logmsg("[net] nifmInitialize failed: %x", rc);

    rc = socketInitializeDefault();
    if (R_FAILED(rc)) {
        logmsg("[net] socketInitialize failed: %x", rc);
        logmsg("[net] server will not start");
        return false;
    }

    server_refresh_ip();
    if (server_init(g_config.port)) {
        server_start();
        g_server_started = true;
        return true;
    }
    logmsg("[net] server_init failed");
    return false;
}

void core_shutdown(void) {
    g_running = false;
    if (g_server_started) {
        server_stop();
        g_server_started = false;
    }
    socketExit();
    nifmExit();
    if (g_has_setsys) setsysExit();
    if (g_has_psm) psmExit();
    if (g_has_ns) nsExit();
    titles_exit();
    capture_exit();
}
