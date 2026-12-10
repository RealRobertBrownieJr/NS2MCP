#include "server.h"
#include "mcp.h"
#include "fops.h"
#include "capture.h"
#include "progress.h"

#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <arpa/inet.h>

extern Config g_config;
extern volatile bool g_running;

char g_ip[32] = "0.0.0.0";

static int   g_listen = -1;
static Thread g_thread;
static bool  g_started = false;
static unsigned char g_stack[0x80000] __attribute__((aligned(0x1000)));

/* who is being served right now, and who was last (worker thread writes) */
static char g_peer[64] = "";
static volatile bool g_peer_on = false;
static volatile uint64_t g_peer_until = 0;   /* keep the banner for a while */

/* --------------------------------------------------------------------------- */
/* small helpers                                                               */
/* --------------------------------------------------------------------------- */
static int ieq(const char* a, const char* b) {
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return 0;
        a++; b++;
    }
    return *a == *b;
}

static int istarts(const char* a, const char* prefix) {
    while (*prefix) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*prefix)) return 0;
        a++; prefix++;
    }
    return 1;
}

static void url_decode(char* s) {
    char* o = s;
    for (char* p = s; *p; p++) {
        if (*p == '%' && p[1] && p[2]) {
            int hi = isdigit((unsigned char)p[1]) ? p[1] - '0' : (tolower((unsigned char)p[1]) - 'a' + 10);
            int lo = isdigit((unsigned char)p[2]) ? p[2] - '0' : (tolower((unsigned char)p[2]) - 'a' + 10);
            if (hi >= 0 && hi < 16 && lo >= 0 && lo < 16) {
                *o++ = (char)((hi << 4) | lo);
                p += 2;
                continue;
            }
        } else if (*p == '+') {
            *o++ = ' ';
            continue;
        }
        *o++ = *p;
    }
    *o = '\0';
}

static bool query_get(const char* q, const char* key, char* out, size_t sz) {
    if (!q || !*q) return false;
    size_t kl = strlen(key);
    const char* p = q;
    while (*p) {
        const char* amp = strchr(p, '&');
        size_t seglen = amp ? (size_t)(amp - p) : strlen(p);
        if (seglen > kl && !strncmp(p, key, kl) && p[kl] == '=') {
            size_t vlen = seglen - kl - 1;
            if (vlen >= sz) vlen = sz - 1;
            memcpy(out, p + kl + 1, vlen);
            out[vlen] = '\0';
            url_decode(out);
            return true;
        }
        if (!amp) break;
        p = amp + 1;
    }
    return false;
}

static void ensure_parents(const char* canon) {
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s", canon);
    char* base = strchr(tmp, ':');
    base = base ? base + 1 : tmp;
    for (char* p = base + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
}

/* --------------------------------------------------------------------------- */
/* HTTP plumbing                                                               */
/* --------------------------------------------------------------------------- */
static void send_all(int fd, const void* p, size_t n) {
    const char* b = (const char*)p;
    while (n) {
        ssize_t w = send(fd, b, n, 0);
        if (w <= 0) return;
        b += w;
        n -= (size_t)w;
    }
}

static void send_status(int fd, int code, const char* reason, const char* extra) {
    char h[512];
    int hl = snprintf(h, sizeof h,
        "HTTP/1.1 %d %s\r\nContent-Length: 0\r\nConnection: close\r\nAccess-Control-Allow-Origin: *\r\n",
        code, reason);
    if (extra && extra[0])
        hl += snprintf(h + hl, sizeof h - (size_t)hl, "%s\r\n", extra);
    hl += snprintf(h + hl, sizeof h - (size_t)hl, "\r\n");
    send_all(fd, h, (size_t)hl);
}

static void send_json(int fd, int code, const char* reason, const char* body,
                      size_t len, const char* session) {
    char h[640];
    int hl = snprintf(h, sizeof h,
        "HTTP/1.1 %d %s\r\n"
        "Content-Type: application/json\r\n"
        "Content-Length: %zu\r\n"
        "Connection: close\r\n"
        "Access-Control-Allow-Origin: *\r\n",
        code, reason, len);
    if (session && session[0])
        hl += snprintf(h + hl, sizeof h - (size_t)hl, "Mcp-Session-Id: %s\r\n", session);
    hl += snprintf(h + hl, sizeof h - (size_t)hl, "\r\n");
    send_all(fd, h, (size_t)hl);
    if (len) send_all(fd, body, len);
}

typedef struct {
    char method[16];
    char path[1024];
    char query[1024];
    long long content_length;
    char content_type[128];
    char token[160];
    char mcp_session[96];
    char transfer_encoding[64];
    char expect[48];
    char content_range[96];
} Req;

static bool parse_req(char* hdr, Req* r) {
    memset(r, 0, sizeof *r);
    r->content_length = 0;

    char* line = hdr;
    /* request line */
    char* nl = strchr(line, '\n');
    if (!nl) return false;
    *nl = '\0';
    char* sp1 = strchr(line, ' ');
    if (!sp1) return false;
    *sp1 = '\0';
    char* target = sp1 + 1;
    char* sp2 = strchr(target, ' ');
    if (sp2) *sp2 = '\0';
    snprintf(r->method, sizeof r->method, "%.15s", line);

    char* qq = strchr(target, '?');
    if (qq) {
        *qq = '\0';
        snprintf(r->query, sizeof r->query, "%s", qq + 1);
    }
    snprintf(r->path, sizeof r->path, "%.1023s", target);

    /* headers */
    char* p = nl + 1;
    while (*p) {
        char* e = strchr(p, '\n');
        if (e) *e = '\0';
        size_t len = strlen(p);
        while (len && (p[len - 1] == '\r')) p[--len] = '\0';
        if (len == 0) break;

        char* colon = strchr(p, ':');
        if (colon) {
            *colon = '\0';
            char* name = p;
            char* val = colon + 1;
            while (*val == ' ' || *val == '\t') val++;
            size_t vl = strlen(val);
            while (vl && (val[vl - 1] == ' ')) val[--vl] = '\0';

            if (ieq(name, "content-length")) {
                r->content_length = atoll(val);
            } else if (ieq(name, "content-type")) {
                snprintf(r->content_type, sizeof r->content_type, "%s", val);
            } else if (ieq(name, "x-api-token")) {
                snprintf(r->token, sizeof r->token, "%s", val);
            } else if (ieq(name, "authorization")) {
                if (istarts(val, "Bearer "))
                    snprintf(r->token, sizeof r->token, "%s", val + 7);
                else
                    snprintf(r->token, sizeof r->token, "%s", val);
            } else if (ieq(name, "mcp-session-id")) {
                snprintf(r->mcp_session, sizeof r->mcp_session, "%s", val);
            } else if (ieq(name, "transfer-encoding")) {
                snprintf(r->transfer_encoding, sizeof r->transfer_encoding, "%s", val);
            } else if (ieq(name, "expect")) {
                snprintf(r->expect, sizeof r->expect, "%s", val);
            } else if (ieq(name, "content-range")) {
                snprintf(r->content_range, sizeof r->content_range, "%s", val);
            }
        }
        if (!e) break;
        p = e + 1;
    }
    return true;
}

static int read_headers(int fd, char* buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t r = recv(fd, &c, 1, 0);
        if (r <= 0) return -1;
        buf[n++] = c;
        buf[n] = '\0';
        if (n >= 4 && buf[n - 4] == '\r' && buf[n - 3] == '\n' &&
            buf[n - 2] == '\r' && buf[n - 1] == '\n')
            return (int)n;
        if (n >= 2 && buf[n - 2] == '\n' && buf[n - 1] == '\n')
            return (int)n;
    }
    return -1;
}

static char* read_body_len(int fd, long long cl, size_t* out_len) {
    if (cl < 0) cl = 0;
    if (cl > (long long)(32 * 1024 * 1024)) return NULL;
    char* buf = (char*)malloc((size_t)cl + 1);
    if (!buf) return NULL;
    size_t got = 0;
    while (got < (size_t)cl) {
        ssize_t r = recv(fd, buf + got, (size_t)cl - got, 0);
        if (r <= 0) { free(buf); return NULL; }
        got += (size_t)r;
    }
    buf[got] = '\0';
    *out_len = got;
    return buf;
}

static int read_line(int fd, char* buf, size_t cap) {
    size_t n = 0;
    while (n + 1 < cap) {
        char c;
        ssize_t r = recv(fd, &c, 1, 0);
        if (r <= 0) return -1;
        if (c == '\n') { buf[n] = '\0'; return (int)n; }
        if (c != '\r') buf[n++] = c;
    }
    buf[n] = '\0';
    return (int)n;
}

static char* read_body_chunked(int fd, size_t* out_len) {
    SB sb;
    sb_init(&sb);
    char line[64];
    for (;;) {
        if (read_line(fd, line, sizeof line) < 0) { sb_free(&sb); return NULL; }
        unsigned long sz = strtoul(line, NULL, 16);
        if (sz == 0) { read_line(fd, line, sizeof line); break; }
        if (sb.len + sz > 32u * 1024u * 1024u) { sb_free(&sb); return NULL; }
        char* tmp = (char*)malloc(sz);
        if (!tmp) { sb_free(&sb); return NULL; }
        size_t got = 0;
        while (got < sz) {
            ssize_t r = recv(fd, tmp + got, sz - got, 0);
            if (r <= 0) { free(tmp); sb_free(&sb); return NULL; }
            got += (size_t)r;
        }
        sb_putmem(&sb, tmp, sz);
        free(tmp);
        read_line(fd, line, sizeof line); /* trailing CRLF */
    }
    *out_len = sb.len;
    return sb.buf; /* caller frees */
}

/* --------------------------------------------------------------------------- */
/* auth                                                                        */
/* --------------------------------------------------------------------------- */
static bool authorized(const Req* r) {
    if (!g_config.token[0]) return true;
    if (r->token[0] && !strcmp(r->token, g_config.token)) return true;
    char qt[160];
    if (query_get(r->query, "token", qt, sizeof qt) && !strcmp(qt, g_config.token))
        return true;
    return false;
}

/* --------------------------------------------------------------------------- */
/* routes                                                                      */
/* --------------------------------------------------------------------------- */
static const char* reason_of(int code) {
    switch (code) {
        case 200: return "OK";
        case 202: return "Accepted";
        case 400: return "Bad Request";
        case 401: return "Unauthorized";
        case 404: return "Not Found";
        case 405: return "Method Not Allowed";
        case 413: return "Payload Too Large";
        case 500: return "Internal Server Error";
        default:  return "OK";
    }
}

static void handle_mcp(int fd, Req* r) {
    if (!authorized(r)) {
        const char* b = "{\"error\":\"unauthorized\"}";
        send_json(fd, 401, reason_of(401), b, strlen(b), NULL);
        return;
    }
    if (strcmp(r->method, "POST") != 0) {
        send_status(fd, 405, reason_of(405), "Allow: POST");
        return;
    }

    size_t blen = 0;
    char* body = NULL;
    if (r->transfer_encoding[0] && strstr(r->transfer_encoding, "chunked"))
        body = read_body_chunked(fd, &blen);
    else
        body = read_body_len(fd, r->content_length, &blen);

    if (!body) {
        const char* b = "{\"error\":\"bad or oversized body\"}";
        send_json(fd, 413, reason_of(413), b, strlen(b), NULL);
        return;
    }

    SB resp;
    sb_init(&resp);
    char sess[96] = {0};
    int st = mcp_handle(body, blen, r->mcp_session, &resp, sess, sizeof sess);
    free(body);

    if (resp.len == 0) {
        send_status(fd, st, reason_of(st), NULL);
    } else if (resp.oom) {
        const char* b = "{\"error\":\"out of memory\"}";
        send_json(fd, 500, reason_of(500), b, strlen(b), sess);
    } else {
        send_json(fd, st, reason_of(st), resp.buf, resp.len, sess);
    }
    sb_free(&resp);
}

static void handle_status(int fd) {
    SB r;
    sb_init(&r);
    sb_puts(&r, "{\"ok\":true,\"name\":\"ns2mcp\",\"version\":\"0.3.0\",\"ip\":");
    sb_json_str(&r, g_ip);
    sb_printf(&r, ",\"port\":%d,\"auth\":%s,\"root\":", g_config.port,
              g_config.token[0] ? "true" : "false");
    sb_json_str(&r, g_config.root);
    sb_puts(&r, "}");
    send_json(fd, 200, "OK", r.buf, r.len, NULL);
    sb_free(&r);
}

static void handle_list(int fd, const Req* r) {
    if (!authorized(r)) {
        const char* b = "{\"error\":\"unauthorized\"}";
        send_json(fd, 401, reason_of(401), b, strlen(b), NULL);
        return;
    }
    char path[512] = "/";
    char tmp[512];
    if (query_get(r->query, "path", tmp, sizeof tmp)) snprintf(path, sizeof path, "%s", tmp);
    char canon[512];
    if (!path_normalize(path, canon, sizeof canon)) {
        const char* b = "{\"error\":\"bad path\"}";
        send_json(fd, 400, reason_of(400), b, strlen(b), NULL);
        return;
    }
    SB out;
    sb_init(&out);
    fops_list(canon, &out);
    send_json(fd, 200, "OK", out.buf, out.len, NULL);
    sb_free(&out);
}

static void handle_download(int fd, const Req* r) {
    if (!authorized(r)) { send_status(fd, 401, reason_of(401), NULL); return; }
    char tmp[512], canon[512], dev[620];
    if (!query_get(r->query, "path", tmp, sizeof tmp) ||
        !path_normalize(tmp, canon, sizeof canon)) {
        send_status(fd, 400, reason_of(400), NULL);
        return;
    }
    dev_path(canon, dev, sizeof dev);
    FILE* f = fopen(dev, "rb");
    if (!f) { send_status(fd, 404, reason_of(404), NULL); return; }
    fseek(f, 0, SEEK_END);
    long long size = ftell(f);
    if (size < 0) size = 0;

    long long offset = 0, length = size;
    char num[32];
    if (query_get(r->query, "offset", num, sizeof num)) offset = atoll(num);
    if (query_get(r->query, "length", num, sizeof num)) length = atoll(num);
    if (offset < 0) offset = 0;
    if (offset > size) offset = size;
    if (length < 0 || offset + length > size) length = size - offset;

    fseek(f, (long)offset, SEEK_SET);

    bool partial = (offset != 0 || length != size);
    char h[768];
    int hl;
    if (partial) {
        hl = snprintf(h, sizeof h,
            "HTTP/1.1 206 Partial Content\r\n"
            "Content-Type: application/octet-stream\r\n"
            "Content-Length: %lld\r\n"
            "Content-Range: bytes %lld-%lld/%lld\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Disposition: attachment; filename=\"%s\"\r\n"
            "Connection: close\r\n"
            "Access-Control-Allow-Origin: *\r\n\r\n",
            length, offset, offset + length - 1, size,
            strrchr(canon, '/') ? strrchr(canon, '/') + 1 : "file");
    } else {
        hl = snprintf(h, sizeof h,
            "HTTP/1.1 200 OK\r\n"
            "Content-Type: application/octet-stream\r\n"
            "Content-Length: %lld\r\n"
            "Accept-Ranges: bytes\r\n"
            "Content-Disposition: attachment; filename=\"%s\"\r\n"
            "Connection: close\r\n"
            "Access-Control-Allow-Origin: *\r\n\r\n",
            size, strrchr(canon, '/') ? strrchr(canon, '/') + 1 : "file");
    }
    send_all(fd, h, (size_t)hl);

    progress_begin(false, canon, (uint64_t)length);
    char* buf = (char*)malloc(65536);
    if (buf) {
        long long remain = length;
        while (remain > 0 && g_running) {
            size_t want = remain > 65536 ? 65536 : (size_t)remain;
            size_t rd = fread(buf, 1, want, f);
            if (rd == 0) break;
            send_all(fd, buf, rd);
            progress_add(rd);
            remain -= (long long)rd;
        }
        free(buf);
    }
    progress_end(true);
    fclose(f);
}

static void handle_head(int fd, const Req* r) {
    if (!authorized(r)) { send_status(fd, 401, reason_of(401), NULL); return; }
    char tmp[512], canon[512], dev[620];
    if (!query_get(r->query, "path", tmp, sizeof tmp) ||
        !path_normalize(tmp, canon, sizeof canon)) {
        send_status(fd, 400, reason_of(400), NULL);
        return;
    }
    dev_path(canon, dev, sizeof dev);
    FILE* f = fopen(dev, "rb");
    if (!f) { send_status(fd, 404, reason_of(404), NULL); return; }
    fseek(f, 0, SEEK_END);
    long long size = ftell(f);
    fclose(f);
    if (size < 0) size = 0;
    char h[384];
    int hl = snprintf(h, sizeof h,
        "HTTP/1.1 200 OK\r\nContent-Length: %lld\r\nAccept-Ranges: bytes\r\n"
        "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n", size);
    send_all(fd, h, (size_t)hl);
}

static void handle_screenshot(int fd, const Req* r) {
    if (!authorized(r)) {
        const char* b = "{\"error\":\"unauthorized\"}";
        send_json(fd, 401, reason_of(401), b, strlen(b), NULL);
        return;
    }
    static unsigned char img[4 * 1024 * 1024];
    long n = capture_bmp(img, sizeof img, NULL, NULL);
    const char* mime = "image/bmp";
    if (n < 0) {
        const char* b = "{\"error\":\"screenshot unavailable\"}";
        send_json(fd, 503, "Service Unavailable", b, strlen(b), NULL);
        return;
    }
    char h[256];
    int hl = snprintf(h, sizeof h,
        "HTTP/1.1 200 OK\r\nContent-Type: %s\r\nContent-Length: %ld\r\n"
        "Connection: close\r\nAccess-Control-Allow-Origin: *\r\n\r\n", mime, n);
    send_all(fd, h, (size_t)hl);
    send_all(fd, img, (size_t)n);
}

static void handle_upload(int fd, const Req* r) {
    if (!authorized(r)) { send_status(fd, 401, reason_of(401), NULL); return; }
    char tmp[512], canon[512], dev[620];
    if (!query_get(r->query, "path", tmp, sizeof tmp) ||
        !path_normalize(tmp, canon, sizeof canon)) {
        const char* b = "{\"ok\":false,\"error\":\"bad path\"}";
        send_json(fd, 400, reason_of(400), b, strlen(b), NULL);
        return;
    }

    /* resume offset: ?offset=N or Content-Range: bytes N-M/total */
    long long offset = 0;
    char num[32];
    if (query_get(r->query, "offset", num, sizeof num)) {
        offset = atoll(num);
    } else if (r->content_range[0]) {
        const char* sp = strchr(r->content_range, ' ');
        if (sp) offset = atoll(sp + 1);
    }
    if (offset < 0) offset = 0;

    ensure_parents(canon);
    dev_path(canon, dev, sizeof dev);
    FILE* f = offset > 0 ? fopen(dev, "r+b") : fopen(dev, "wb");
    if (!f && offset > 0) f = fopen(dev, "wb");
    if (!f) {
        const char* b = "{\"ok\":false,\"error\":\"cannot open for write\"}";
        send_json(fd, 500, reason_of(500), b, strlen(b), NULL);
        return;
    }
    if (offset > 0) fseek(f, (long)offset, SEEK_SET);

    bool ok = true;
    long long total = 0;

    progress_begin(true, canon, (uint64_t)(r->content_length > 0 ? r->content_length : 0) + (uint64_t)offset);
    if (offset) progress_add((uint64_t)offset);

    if (r->transfer_encoding[0] && strstr(r->transfer_encoding, "chunked")) {
        size_t blen = 0;
        char* body = read_body_chunked(fd, &blen);
        if (!body) {
            ok = false;
        } else {
            if (blen && fwrite(body, 1, blen, f) != blen) ok = false;
            total = (long long)blen;
            progress_add((uint64_t)blen);
            free(body);
        }
    } else {
        char* buf = (char*)malloc(65536);
        if (!buf) {
            fclose(f);
            send_status(fd, 500, reason_of(500), NULL);
            return;
        }
        long long remain = r->content_length;
        while (remain > 0 && g_running) {
            size_t want = remain > 65536 ? 65536 : (size_t)remain;
            ssize_t g = recv(fd, buf, want, 0);
            if (g <= 0) { ok = false; break; }
            if (fwrite(buf, 1, (size_t)g, f) != (size_t)g) { ok = false; break; }
            total += g;
            progress_add((uint64_t)g);
            remain -= g;
        }
        free(buf);
    }

    progress_end(ok);

    fflush(f);
    fseek(f, 0, SEEK_END);
    long long final_size = ftell(f);
    fclose(f);

    SB out;
    sb_init(&out);
    if (ok) {
        sb_puts(&out, "{\"ok\":true,\"path\":");
        sb_json_str(&out, canon);
        sb_printf(&out, ",\"offset\":%lld,\"written\":%lld,\"size\":%lld}",
                  offset, total, final_size < 0 ? 0 : final_size);
    } else {
        sb_puts(&out, "{\"ok\":false,\"error\":\"transfer interrupted\"}");
    }
    send_json(fd, ok ? 200 : 500, ok ? "OK" : "Internal Server Error",
              out.buf, out.len, NULL);
    sb_free(&out);
}

static void handle_root(int fd) {
    char page[2048];
    int n = snprintf(page, sizeof page,
        "<!doctype html><html><head><meta charset=utf-8><title>NS2 MCP</title>"
        "<style>body{font-family:system-ui;background:#111;color:#ddd;padding:2em}"
        "code{background:#222;padding:2px 6px;border-radius:4px}</style></head><body>"
        "<h1>NS2 MCP</h1><p>Switch 2 file server / MCP agent host.</p>"
        "<ul><li>IP: <code>%s</code></li><li>Port: <code>%d</code></li>"
        "<li>Auth: <code>%s</code></li><li>Root: <code>%s</code></li></ul>"
        "<p>MCP endpoint: <code>POST /mcp</code></p>"
        "<p>API: <code>/api/status</code>, <code>/api/list?path=/</code>, "
        "<code>/api/file?path=/...</code></p></body></html>",
        g_ip, g_config.port, g_config.token[0] ? "token" : "OPEN", g_config.root);
    char h[256];
    int hl = snprintf(h, sizeof h,
        "HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\n"
        "Content-Length: %d\r\nConnection: close\r\n\r\n", n);
    send_all(fd, h, (size_t)hl);
    send_all(fd, page, (size_t)n);
}

static void handle_conn(int fd) {
    struct timeval tv = { 5, 0 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof tv);
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof tv);

    static char hdr[16384];
    int hn = read_headers(fd, hdr, sizeof hdr);
    if (hn <= 0) { close(fd); return; }

    Req r;
    if (!parse_req(hdr, &r)) {
        send_status(fd, 400, reason_of(400), NULL);
        close(fd);
        return;
    }

    logmsg("[http] %s %s%s%s", r.method, r.path,
         r.query[0] ? "?" : "", r.query);

    if (r.expect[0] && istarts(r.expect, "100-continue"))
        send_all(fd, "HTTP/1.1 100 Continue\r\n\r\n", 25);

    if (!strcmp(r.path, "/mcp")) {
        handle_mcp(fd, &r);
    } else if (!strcmp(r.path, "/api/status")) {
        handle_status(fd);
    } else if (!strcmp(r.path, "/api/list")) {
        handle_list(fd, &r);
    } else if (!strcmp(r.path, "/api/screenshot")) {
        handle_screenshot(fd, &r);
    } else if (!strcmp(r.path, "/api/file")) {
        if (!strcmp(r.method, "GET")) handle_download(fd, &r);
        else if (!strcmp(r.method, "HEAD")) handle_head(fd, &r);
        else handle_upload(fd, &r);
    } else if (!strcmp(r.path, "/") || !strcmp(r.path, "/index.html")) {
        handle_root(fd);
    } else {
        const char* b = "{\"error\":\"not found\"}";
        send_json(fd, 404, reason_of(404), b, strlen(b), NULL);
    }

    close(fd);
}

/* --------------------------------------------------------------------------- */
/* lifecycle                                                                   */
/* --------------------------------------------------------------------------- */
bool server_init(int port) {
    g_listen = socket(AF_INET, SOCK_STREAM, 0);
    if (g_listen < 0) { logmsg("[net] socket() failed"); return false; }

    int yes = 1;
    setsockopt(g_listen, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes);

    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((unsigned short)port);
    a.sin_addr.s_addr = htonl(INADDR_ANY);

    if (bind(g_listen, (struct sockaddr*)&a, sizeof a) < 0) {
        logmsg("[net] bind() failed on port %d", port);
        close(g_listen); g_listen = -1; return false;
    }
    if (listen(g_listen, 4) < 0) {
        logmsg("[net] listen() failed");
        close(g_listen); g_listen = -1; return false;
    }
    logmsg("[net] listening on %d", port);
    return true;
}

static void server_thread(void* arg) {
    (void)arg;
    while (g_running) {
        fd_set rf;
        FD_ZERO(&rf);
        FD_SET(g_listen, &rf);
        struct timeval tv = { 0, 200000 };
        int s = select(g_listen + 1, &rf, NULL, NULL, &tv);
        if (s > 0 && FD_ISSET(g_listen, &rf)) {
            struct sockaddr_in ca;
            socklen_t cl = sizeof ca;
            int c = accept(g_listen, (struct sockaddr*)&ca, &cl);
            if (c >= 0) {
                char ip[64] = "";
                struct in_addr ia;
                ia.s_addr = ca.sin_addr.s_addr;
                snprintf(ip, sizeof ip, "%s", inet_ntoa(ia));
                server_note_client(ip, (int)ntohs(ca.sin_port));
                handle_conn(c);
                server_clear_client();
            }
        }
    }
}

void server_start(void) {
    if (g_started) return;
    Result rc = threadCreate(&g_thread, server_thread, NULL, g_stack,
                             sizeof g_stack, 44, -2);
    if (R_FAILED(rc)) { logmsg("[net] threadCreate failed: %x", rc); return; }
    rc = threadStart(&g_thread);
    if (R_FAILED(rc)) { logmsg("[net] threadStart failed: %x", rc); return; }
    g_started = true;
    logmsg("[net] server thread started");
}

void server_stop(void) {
    if (g_started) {
        threadWaitForExit(&g_thread);
        g_started = false;
    }
    if (g_listen >= 0) { close(g_listen); g_listen = -1; }
}

void server_note_client(const char* ip, int port) {
    snprintf(g_peer, sizeof g_peer, "%s:%d", ip, port);
    g_peer_until = svcGetSystemTick() + 19200000ULL * 30;  /* shown 30 s after the last request */
    g_peer_on = true;
}

void server_clear_client(void) { g_peer_on = false; }

bool server_client(char* out, size_t cap) {
    if (!g_peer_on && svcGetSystemTick() > g_peer_until) return false;
    snprintf(out, cap, "%s", g_peer);
    return true;
}

void server_refresh_ip(void) {
    u32 ip = 0;
    if (R_SUCCEEDED(nifmGetCurrentIpAddress(&ip)) && ip != 0) {
        struct in_addr a;
        a.s_addr = ip;
        snprintf(g_ip, sizeof g_ip, "%s", inet_ntoa(a));
    } else {
        snprintf(g_ip, sizeof g_ip, "0.0.0.0");
    }
}
