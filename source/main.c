#include <switch.h>

#include <stdio.h>
#include <string.h>

#include "util.h"
#include "server.h"
#include "core.h"
#include "progress.h"
#include "kaihen.h"

/* ---- look ----------------------------------------------------------------- */

/* Black screen, Nintendo red for the mark and the labels, grey log. */
#define C_RED    "\x1b[31;1m"
#define C_REDDIM "\x1b[41m"
#define C_DIM    "\x1b[37m"
#define C_WHITE  "\x1b[97m"
#define C_OFF    "\x1b[0m"
#define C_CLR    "\x1b[2J\x1b[H"

#define HEAD_ROWS 16      /* header lines; the log takes the rest */
#define STATUS_ROW 7
#define BAR_CELLS 18

/* 5x5 block letters, one glyph per letter: N S 2 M C P */
#define GLYPHS 6
static const char* const kGlyph[GLYPHS][5] = {
    { "#   #", "##  #", "# # #", "#  ##", "#   #" },  /* N */
    { " ####", "#    ", " ### ", "    #", "#### " },  /* S */
    { " ### ", "    #", " ### ", "#    ", "#### " },  /* 2 */
    { "#   #", "## ##", "# # #", "#   #", "#   #" },  /* M */
    { " ####", "#    ", "#    ", "#    ", " ####" },  /* C */
    { "#### ", "#   #", "#### ", "#    ", "#    " },  /* P */
};

/* ---- state ---------------------------------------------------------------- */

static char g_conn[240];

static void fill_conn(void) {
    char mounts[96];
    snprintf(mounts, sizeof mounts, "sd rw | nand %s | sys %s",
             g_has_nand ? "rw" : "-",
             !g_has_sys ? "-" : (g_config.allow_sys_write ? "rw" : "ro"));

    char auth[32];
    if (g_config.token[0]) snprintf(auth, sizeof auth, "%s", "token");
    else snprintf(auth, sizeof auth, "\x1b[32;1mOPEN\x1b[37m");

    snprintf(g_conn, sizeof g_conn, C_RED "  http://%s:%d/" C_DIM "  (%s, %s)" C_OFF,
             g_ip, g_config.port, auth, mounts);
}

/* ---- status --------------------------------------------------------------- */

static void status_text(char* out, size_t cap) {
    Progress p;
    if (!progress_get(&p)) {
        char peer[80];
        if (server_client(peer, sizeof peer)) {
            snprintf(out, cap, "\x1b[32;1m  connected to %s" C_OFF, peer);
        } else {
            snprintf(out, cap, C_DIM "  idle" C_OFF C_DIM "   -   " C_RED "waiting" C_DIM " for a connection" C_OFF);
        }
        return;
    }

    int pct = progress_percent(&p);
    uint64_t speed = progress_speed(&p);
    int filled = pct * BAR_CELLS / 100;
    if (filled > BAR_CELLS) filled = BAR_CELLS;
    if (filled < 0) filled = 0;

    char bar[BAR_CELLS + 1];
    memset(bar, '-', BAR_CELLS);
    bar[BAR_CELLS] = '\0';
    for (int i = 0; i < filled; i++) bar[i] = '#';

    char name[64];
    snprintf(name, sizeof name, "%s", p.name);
    if (strlen(name) > 22) { name[19] = '.'; name[20] = '.'; name[21] = '.'; name[22] = '\0'; }

    /* direction: green "TO CONSOLE" for a write, "FROM CONSOLE" for a read */
    const char* dir = p.upload ? "\x1b[32;1m  TO CONSOLE  " : "\x1b[32;1m  FROM CONSOLE";

    if (p.finished) {
        snprintf(out, cap, "%s " C_WHITE "%-22s" "%s 100%% " C_DIM "[%s]%s",
                 dir, name,
                 p.failed ? "\x1b[31;1m" : "\x1b[32;1m", bar,
                 p.failed ? "  failed" : "  done");
        return;
    }

    snprintf(out, cap,
             "%s " C_WHITE "%-22s" C_RED " %3d%% " C_DIM "[%s] %llu.%01llu MB/s" C_OFF,
             dir, name, pct, bar,
             (unsigned long long)(speed / 1048576),
             (unsigned long long)((speed / 104857) % 10));
}

/* ---- frame ---------------------------------------------------------------- */

/* The whole screen is rebuilt in one go: the console's window and cursor
 * handling is not worth gambling on, and 12 lines of header are cheap. */
static void draw_frame(void) {
    static char hist[40 * 200];
    char status[200];

    status_text(status, sizeof status);

    mutexLock(&g_draw_mutex);
    printf(C_CLR);
    for (int row = 0; row < 5; row++) {
        char line[GLYPHS * 8 + 4];
        int n = 0;
        line[n++] = ' ';
        line[n++] = ' ';
        for (int g = 0; g < GLYPHS; g++) {
            for (int c = 0; c < 5; c++) line[n++] = kGlyph[g][row][c] == '#' ? '#' : ' ';
            if (g + 1 < GLYPHS) { line[n++] = ' '; line[n++] = ' '; line[n++] = ' '; }
        }
        line[n] = '\0';
        printf(C_RED "%s" C_OFF "\n", line);
    }
    printf("\n");
    printf(C_DIM "  file server + MCP host for Nintendo Switch 2  v0.4.0" C_OFF "\n");
    printf("\n");
    printf("%s\n", g_conn);
    printf("\n");
    printf("%s\n", status);
    printf("\n");
    if (g_config.allow_sys_write)
        printf("\x1b[31;1m  ! sysNAND write ON: a bad sysNAND write can brick the console, be careful\x1b[0m\n");
    printf(C_DIM "  ---------------------------------------------------------------------------" C_OFF "\n");
    printf(C_DIM "  [ + ] exit    [ Y ] refresh   [ X ] system NAND write: %s" C_OFF "\n",
           g_config.allow_sys_write ? "\x1b[32;1mON" : "\x1b[31;1mOFF\x1b[37m");
    printf("\n");

    const int rows = g_console ? g_console->consoleHeight : 45;
    int want = rows - HEAD_ROWS - 2;   /* spare lines so the last newline can't scroll the header away */
    if (want < 0) want = 0;
    if (want > 40) want = 40;
    const size_t got = log_tail(hist, (size_t)want);
    const size_t first = got > (size_t)want ? got - (size_t)want : 0;
    for (size_t i = first; i < got; i++) {
        if (i + 1 < got) printf(C_DIM "%s" C_OFF "\n", hist + i * 200);
        else printf(C_DIM "%s" C_OFF, hist + i * 200);
    }

    consoleUpdate(NULL);
    mutexUnlock(&g_draw_mutex);
}

/* ---- hen ------------------------------------------------------------------ */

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

    core_init();
    query_hen();

    server_refresh_ip();
    fill_conn();
    draw_frame();

    padConfigureInput(1, HidNpadStyleSet_NpadStandard);
    PadState pad;
    padInitializeDefault(&pad);

    u64 last = 0;
    while (appletMainLoop()) {
        const u64 now = svcGetSystemTick();
        if (now - last > 19200000ULL / 10) {  /* ~10 fps */
            last = now;
            draw_frame();
        }

        padUpdate(&pad);
        const u64 k = padGetButtonsDown(&pad);
        if (k & HidNpadButton_Plus)
            break;
        if (k & HidNpadButton_Y) {
            server_refresh_ip();
            fill_conn();
        }
        if (k & HidNpadButton_X) {
            g_config.allow_sys_write = !g_config.allow_sys_write;
            config_save(&g_config);
            logmsg("[set] system NAND write %s", g_config.allow_sys_write ? "ON (sys: rw)" : "OFF (sys: ro)");
            fill_conn();
        }

        svcSleepThread(16 * 1000 * 1000LL);
    }

    logmsg("[app] shutting down");
    draw_frame();
    core_shutdown();

    consoleExit(NULL);
    return 0;
}
