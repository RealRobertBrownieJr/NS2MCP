#include "util.h"

#include <switch.h>

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <sys/stat.h>

/* =========================================================================== */
/* string builder                                                              */
/* =========================================================================== */
void sb_init(SB* s) { s->buf = NULL; s->len = 0; s->cap = 0; s->oom = false; }

void sb_free(SB* s) { free(s->buf); sb_init(s); }

static void sb_reserve(SB* s, size_t extra) {
    if (s->oom) return;
    size_t need = s->len + extra + 1;
    if (need <= s->cap) return;
    size_t nc = s->cap ? s->cap : 256;
    while (nc < need) {
        if (nc > (size_t)1 << 30) { s->oom = true; return; }
        nc <<= 1;
    }
    char* nb = (char*)realloc(s->buf, nc);
    if (!nb) { s->oom = true; return; }
    s->buf = nb;
    s->cap = nc;
    if (s->len == 0) s->buf[0] = '\0';
}

void sb_putc(SB* s, char c) {
    sb_reserve(s, 1);
    if (s->oom) return;
    s->buf[s->len++] = c;
    s->buf[s->len] = '\0';
}

void sb_putmem(SB* s, const void* p, size_t n) {
    sb_reserve(s, n);
    if (s->oom) return;
    memcpy(s->buf + s->len, p, n);
    s->len += n;
    s->buf[s->len] = '\0';
}

void sb_puts(SB* s, const char* str) { sb_putmem(s, str, strlen(str)); }

void sb_printf(SB* s, const char* fmt, ...) {
    va_list ap, ap2;
    va_start(ap, fmt);
    va_copy(ap2, ap);
    int n = vsnprintf(NULL, 0, fmt, ap);
    va_end(ap);
    if (n <= 0) { va_end(ap2); return; }
    sb_reserve(s, (size_t)n);
    if (!s->oom) {
        vsnprintf(s->buf + s->len, (size_t)n + 1, fmt, ap2);
        s->len += (size_t)n;
    }
    va_end(ap2);
}

static void sb_put_escaped(SB* s, const char* str, size_t n) {
    sb_putc(s, '"');
    for (size_t i = 0; i < n; i++) {
        unsigned char c = (unsigned char)str[i];
        switch (c) {
            case '"':  sb_puts(s, "\\\""); break;
            case '\\': sb_puts(s, "\\\\"); break;
            case '\n': sb_puts(s, "\\n");  break;
            case '\r': sb_puts(s, "\\r");  break;
            case '\t': sb_puts(s, "\\t");  break;
            case '\b': sb_puts(s, "\\b");  break;
            case '\f': sb_puts(s, "\\f");  break;
            default:
                if (c < 0x20) {
                    char b[8];
                    snprintf(b, sizeof b, "\\u%04x", c);
                    sb_puts(s, b);
                } else {
                    sb_putc(s, (char)c);
                }
        }
    }
    sb_putc(s, '"');
}

void sb_json_str(SB* s, const char* str) { sb_put_escaped(s, str, strlen(str)); }
void sb_json_cstr(SB* s, const char* str, size_t n) { sb_put_escaped(s, str, n); }

/* =========================================================================== */
/* base64                                                                      */
/* =========================================================================== */
static const char B64C[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

size_t b64_encoded_size(size_t n) { return 4 * ((n + 2) / 3) + 1; }

size_t b64_encode(const unsigned char* in, size_t n, char* out) {
    size_t o = 0, i = 0;
    while (i + 2 < n) {
        unsigned v = ((unsigned)in[i] << 16) | ((unsigned)in[i + 1] << 8) | in[i + 2];
        out[o++] = B64C[(v >> 18) & 63];
        out[o++] = B64C[(v >> 12) & 63];
        out[o++] = B64C[(v >> 6) & 63];
        out[o++] = B64C[v & 63];
        i += 3;
    }
    if (i < n) {
        unsigned v = ((unsigned)in[i] << 16);
        int rem = (int)(n - i);
        if (rem == 2) v |= ((unsigned)in[i + 1] << 8);
        out[o++] = B64C[(v >> 18) & 63];
        out[o++] = B64C[(v >> 12) & 63];
        out[o++] = (rem == 2) ? B64C[(v >> 6) & 63] : '=';
        out[o++] = '=';
    }
    out[o] = '\0';
    return o;
}

static int b64_val(char c) {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+') return 62;
    if (c == '/') return 63;
    return -1;
}

long b64_decode(const char* in, unsigned char* out, size_t out_max) {
    size_t o = 0;
    int quad = 0;
    unsigned acc = 0;
    for (const char* p = in; *p; p++) {
        char c = *p;
        if (c == '=' || c == '\r' || c == '\n' || c == ' ' || c == '\t') continue;
        int v = b64_val(c);
        if (v < 0) return -1;
        acc = (acc << 6) | (unsigned)v;
        quad++;
        if (quad == 4) {
            if (o + 3 > out_max) return -1;
            out[o++] = (unsigned char)((acc >> 16) & 0xFF);
            out[o++] = (unsigned char)((acc >> 8) & 0xFF);
            out[o++] = (unsigned char)(acc & 0xFF);
            acc = 0;
            quad = 0;
        }
    }
    if (quad == 2) {
        if (o + 1 > out_max) return -1;
        out[o++] = (unsigned char)((acc >> 4) & 0xFF);
    } else if (quad == 3) {
        if (o + 2 > out_max) return -1;
        out[o++] = (unsigned char)((acc >> 10) & 0xFF);
        out[o++] = (unsigned char)((acc >> 2) & 0xFF);
    } else if (quad == 1) {
        return -1;
    }
    return (long)o;
}

/* =========================================================================== */
/* paths                                                                       */
/* =========================================================================== */
static int dev_eq(const char* a, int n, const char* b) {
    int m = (int)strlen(b);
    if (n != m) return 0;
    for (int i = 0; i < n; i++) {
        char x = a[i];
        if (x >= 'A' && x <= 'Z') x = (char)(x + 32);
        if (x != b[i]) return 0;
    }
    return 1;
}

bool path_normalize(const char* in, char* out, size_t out_sz) {
    if (!in || out_sz < 8) return false;
    const char* p = in;
    char dev[16] = "sdmc";

    const char* colon = strchr(p, ':');
    const char* slash = strchr(p, '/');
    if (colon && (!slash || colon < slash)) {
        int n = (int)(colon - p);
        if (n > 0 && n < (int)sizeof dev) {
            if (dev_eq(p, n, "sd") || dev_eq(p, n, "sdmc")) strcpy(dev, "sdmc");
            else if (dev_eq(p, n, "nand") || dev_eq(p, n, "nand-user") || dev_eq(p, n, "user")) strcpy(dev, "nand");
            else if (dev_eq(p, n, "sys") || dev_eq(p, n, "system") || dev_eq(p, n, "nand-system")) strcpy(dev, "sys");
            else {
                /* generic mount name (e.g. save0, save1): keep it, lowercased,
                   provided it is alphanumeric */
                bool ok = true;
                for (int i = 0; i < n; i++) {
                    char c = p[i];
                    if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9'))) { ok = false; break; }
                }
                if (ok) {
                    for (int i = 0; i < n; i++) {
                        char c = p[i];
                        dev[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
                    }
                    dev[n] = '\0';
                }
            }
            p = colon + 1;
        }
    }

    char norm[512];
    size_t o = 0;
    norm[o++] = '/';
    const char* s = p;
    while (*s) {
        while (*s == '/') s++;
        if (!*s) break;
        const char* e = s;
        while (*e && *e != '/') e++;
        size_t cl = (size_t)(e - s);

        if (cl == 1 && s[0] == '.') {
            /* skip */
        } else if (cl == 2 && s[0] == '.' && s[1] == '.') {
            if (o > 1) {
                if (norm[o - 1] == '/') o--;
                while (o > 0 && norm[o - 1] != '/') o--;
            }
        } else {
            if (o > 1) {
                if (o + 1 >= sizeof norm) return false;
                norm[o++] = '/';
            }
            if (o + cl >= sizeof norm) return false;
            memcpy(norm + o, s, cl);
            o += cl;
        }
        s = e;
    }
    if (o == 0) { norm[0] = '/'; o = 1; }
    norm[o] = '\0';

    int w = snprintf(out, out_sz, "%s:%s", dev, norm);
    return w > 0 && (size_t)w < out_sz;
}

void dev_path(const char* canon, char* out, size_t out_sz) {
    snprintf(out, out_sz, "%s", canon);
}

void path_join(const char* canon, const char* child, char* out, size_t out_sz) {
    const char* colon = strchr(canon, ':');
    if (colon) {
        const char* rest = colon + 1;
        if (!strcmp(rest, "/"))
            snprintf(out, out_sz, "%.*s/%s", (int)(colon - canon + 1), canon, child);
        else
            snprintf(out, out_sz, "%s/%s", canon, child);
    } else if (!strcmp(canon, "/")) {
        snprintf(out, out_sz, "/%s", child);
    } else {
        snprintf(out, out_sz, "%s/%s", canon, child);
    }
}

bool path_is_sys(const char* canon) { return canon && !strncmp(canon, "sys:", 4); }

/* =========================================================================== */
/* config                                                                      */
/* =========================================================================== */
#define CONFIG_DIR  "sdmc:/switch/ns2mcp"
#define CONFIG_FILE "sdmc:/switch/ns2mcp/config.ini"

static uint32_t g_rng = 0;

static uint32_t xrand(void) {
    if (g_rng == 0) {
        g_rng = (uint32_t)svcGetSystemTick();
        g_rng ^= (uint32_t)(uintptr_t)&g_rng;
        if (g_rng == 0) g_rng = 0x9E3779B9u;
    }
    g_rng ^= g_rng << 13;
    g_rng ^= g_rng >> 17;
    g_rng ^= g_rng << 5;
    return g_rng;
}

static void gen_token(char* out, size_t n) {
    /* 24 hex chars, deterministic-looking random */
    size_t o = 0;
    for (int i = 0; i < 6 && o + 4 < n; i++) {
        unsigned v = xrand() & 0xFFFF;
        o += (size_t)snprintf(out + o, n - o, "%04x", v);
    }
    out[o] = '\0';
}

static void mkdir_p(const char* path) {
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char* p = tmp + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
    mkdir(tmp, 0777);
}

void config_default(Config* c) {
    c->port = 9021;
    snprintf(c->root, sizeof c->root, "sdmc:/");
    c->allow_sys_write = false;
    c->keepalive = true;
    gen_token(c->token, sizeof c->token);
}

void config_load(Config* c) {
    config_default(c);

    FILE* f = fopen(CONFIG_FILE, "rb");
    if (!f) {
        mkdir_p(CONFIG_DIR);
        config_save(c);
        logmsg("[cfg] created default config");
        return;
    }

    char line[600];
    while (fgets(line, sizeof line, f)) {
        char* nl = strchr(line, '\n');
        if (nl) *nl = '\0';
        char* cr = strchr(line, '\r');
        if (cr) *cr = '\0';
        if (line[0] == '#' || line[0] == '\0') continue;

        char* eq = strchr(line, '=');
        if (!eq) continue;
        *eq = '\0';
        char* k = line;
        char* v = eq + 1;
        while (*v == ' ') v++;
        size_t vlen = strlen(v);
        while (vlen && (v[vlen - 1] == ' ')) v[--vlen] = '\0';

        if (!strcmp(k, "port")) {
            int p = atoi(v);
            if (p > 0 && p < 65536) c->port = p;
        } else if (!strcmp(k, "token")) {
            snprintf(c->token, sizeof c->token, "%s", v);
        } else if (!strcmp(k, "root")) {
            char canon[512];
            if (path_normalize(v, canon, sizeof canon))
                snprintf(c->root, sizeof c->root, "%s", canon);
        } else if (!strcmp(k, "allow_sys_write")) {
            c->allow_sys_write = atoi(v) != 0;
        } else if (!strcmp(k, "keepalive")) {
            c->keepalive = atoi(v) != 0;
        }
    }
    fclose(f);
}

void config_save(const Config* c) {
    mkdir_p(CONFIG_DIR);
    FILE* f = fopen(CONFIG_FILE, "wb");
    if (!f) { logmsg("[cfg] cannot write %s", CONFIG_FILE); return; }
    fprintf(f, "# NS2 MCP config\n");
    fprintf(f, "# token: leave empty to disable auth (NOT recommended)\n");
    fprintf(f, "port=%d\n", c->port);
    fprintf(f, "token=%s\n", c->token);
    fprintf(f, "root=%s\n", c->root);
    fprintf(f, "allow_sys_write=%d\n", c->allow_sys_write ? 1 : 0);
    fprintf(f, "# keepalive: keep the console awake (no auto-sleep) while the server runs\n");
    fprintf(f, "keepalive=%d\n", c->keepalive ? 1 : 0);
    fclose(f);
}

/* =========================================================================== */
/* logging                                                                     */
/* =========================================================================== */
#define LOG_LINES 128
#define LOG_LEN   200

static char  g_ring[LOG_LINES][LOG_LEN];
static char  g_hist[LOG_LINES][LOG_LEN];
static int   g_hidx = 0;
static int   g_hcount = 0;
static int   g_widx = 0;
static int   g_ridx = 0;
static Mutex g_log_mutex;

void log_init(void) {
    mutexInit(&g_log_mutex);
    g_widx = g_ridx = 0;
    g_hidx = g_hcount = 0;
}

void logmsg(const char* fmt, ...) {
    va_list ap;
    mutexLock(&g_log_mutex);
    int i = g_widx;
    va_start(ap, fmt);
    vsnprintf(g_ring[i], LOG_LEN, fmt, ap);
    va_end(ap);
    g_widx = (g_widx + 1) % LOG_LINES;
    if (g_widx == g_ridx)
        g_ridx = (g_ridx + 1) % LOG_LINES;

    memcpy(g_hist[g_hidx], g_ring[i], LOG_LEN);
    g_hidx = (g_hidx + 1) % LOG_LINES;
    if (g_hcount < LOG_LINES) g_hcount++;
    mutexUnlock(&g_log_mutex);
}

size_t log_tail(char* out, size_t lines) {
    size_t n = 0;
    mutexLock(&g_log_mutex);
    if (lines > (size_t)g_hcount) lines = (size_t)g_hcount;
    for (size_t k = 0; k < lines; k++) {
        const int at = (g_hidx - (int)lines + (int)k + LOG_LINES * 2) % LOG_LINES;
        memcpy(out + k * LOG_LEN, g_hist[at], LOG_LEN);
        out[k * LOG_LEN + LOG_LEN - 1] = '\0';
    }
    n = lines;
    mutexUnlock(&g_log_mutex);
    return n;
}

void log_drain(void) {
    for (;;) {
        char line[LOG_LEN];
        mutexLock(&g_log_mutex);
        if (g_ridx == g_widx) { mutexUnlock(&g_log_mutex); break; }
        int i = g_ridx;
        memcpy(line, g_ring[i], LOG_LEN);
        line[LOG_LEN - 1] = '\0';
        g_ridx = (g_ridx + 1) % LOG_LINES;
        mutexUnlock(&g_log_mutex);
        printf("%s\n", line);
    }
}

void sleep_ms(unsigned ms) { svcSleepThread((int64_t)ms * 1000000LL); }
