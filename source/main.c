#include <switch.h>

#include <stdio.h>
#include <string.h>

#include "util.h"
#include "server.h"
#include "core.h"
#include "kaihen.h"

static void print_banner(void) {
    printf("\x1b[2J");
    printf("\x1b[1;36mNS2 MCP\x1b[0m  v0.3.0  -  Switch 2 file server + MCP\n");
    printf("----------------------------------------------\n");
}

static void print_conn_info(void) {
    printf("\x1b[1;33mConnect:\x1b[0m http://%s:%d/\n", g_ip, g_config.port);
    printf("  MCP : POST http://%s:%d/mcp\n", g_ip, g_config.port);
    printf("  Root: %s   Auth: %s\n", g_config.root,
           g_config.token[0] ? "token" : "OPEN (no token!)");
    if (g_config.token[0])
        printf("  Token: %s\n", g_config.token);
    printf("  Header: X-Api-Token: <token>   (or ?token=)\n");
    printf("  Mounts: sdmc rw");
    printf(" | nand %s", g_has_nand ? "rw" : "-");
    printf(" | sys %s\n", !g_has_sys ? "-" : (g_config.allow_sys_write ? "rw" : "ro"));
    printf("----------------------------------------------\n");
    printf("\x1b[1;32m[+ exit]\x1b[0m  [Y reprint info]\n\n");
}

static void query_hen(void) {
    Service ro, hen;
    HenStatus st;
    Result rc = kaihenGetRoSession(&ro);
    if (R_FAILED(rc)) {
        logmsg("[hen] not launched by hbloader (no ldr:ro)");
        return;
    }
    rc = kaihenOpenHomebrewSession(&ro, &hen);
    if (R_FAILED(rc)) {
        logmsg("[hen] could not open homebrew session: %x", rc);
        return;
    }
    if (R_SUCCEEDED(henGetStatus(&hen, &st)))
        logmsg("[hen] OK proto v%u pid %llu", st.protocol_version,
             (unsigned long long)st.process_id);
    else
        logmsg("[hen] henGetStatus failed");
    serviceClose(&hen);
}

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    g_console = consoleInit(NULL);
    print_banner();

    core_init();
    query_hen();

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    print_conn_info();

    while (appletMainLoop()) {
        log_drain();
        mutexLock(&g_draw_mutex);
        consoleUpdate(NULL);
        mutexUnlock(&g_draw_mutex);

        padUpdate(&pad);
        u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus)
            break;
        if (k & HidNpadButton_Y) {
            server_refresh_ip();
            print_conn_info();
        }

        svcSleepThread(16 * 1000 * 1000LL);
    }

    logmsg("[app] shutting down");
    log_drain();
    mutexLock(&g_draw_mutex);
    consoleUpdate(NULL);
    mutexUnlock(&g_draw_mutex);

    core_shutdown();

    consoleExit(NULL);
    return 0;
}
