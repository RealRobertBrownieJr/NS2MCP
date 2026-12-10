/* Headless kaiHEN plugin: runs the file server + MCP endpoint as a background
 * process that starts with HEN and survives game launches.
 *
 * Install as /kaihen/plugins/ns2mcp_plugin.nso. Built by Makefile.plugin.
 */
#include <switch.h>
#include <kaihen/plugin.h>

#include "core.h"
#include "util.h"

/* A plugin has no applet and no services until pluginRuntimeInitialize(). */
u32    __nx_applet_type = AppletType_None;
size_t __nx_heap_size = 0x1000000;   /* 16 MiB: enough for base64/SB, small map */
u32    __nx_fs_num_sessions = 8;     /* server + mounts use FS concurrently */

void __appInit(void) {}
void __appExit(void) {}

int main(void) {
    Handle ready = INVALID_HANDLE;
    Result rc = pluginRuntimeInitialize(&ready);
    if (R_FAILED(rc))
        return 1;

    /* The plugin owns its FS sessions and SD mount. Keep this minimal: the
     * bootstrap only waits ~5s for ready, and seedsowFS's acquisition memory
     * handover is happening at the same time. */
    fsInitialize();
    fsdevMountSdmc();

    /* Signal ready before any heavy setup so HEN is not delayed. */
    if (ready != INVALID_HANDLE)
        svcSignalEvent(ready);

    /* Let the HEN start / FS-resource handover settle before we ask for
     * sockets, BIS mounts and title enumeration. Doing these first used to
     * collide with seedsowFS's `acquisition.retire()` memory RPC. */
    svcSleepThread(1500ULL * 1000 * 1000);

    core_init();

    /* Run until the process is torn down at shutdown/reboot. The server runs
     * on its own thread; this loop just keeps the process alive. */
    while (g_running)
        svcSleepThread(1000ULL * 1000 * 1000);   /* 1s */

    core_shutdown();
    if (g_has_nand) fsdevUnmountDevice("nand");
    if (g_has_sys) fsdevUnmountDevice("sys");
    fsdevUnmountDevice("sdmc");
    fsExit();

    pluginRuntimeExit();
    return 0;
}
