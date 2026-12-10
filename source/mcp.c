#include "mcp.h"
#include "fops.h"
#include "saves.h"
#include "titles.h"
#include "capture.h"

#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/statvfs.h>

#define JSMN_STATIC
#include "jsmn.h"

#define MAX_TOKENS 512

extern Config g_config;
extern char   g_ip[32];
extern bool   g_has_nand;
extern bool   g_has_sys;
extern bool   g_has_psm;
extern bool   g_has_setsys;
extern bool   g_has_ns;

/* --------------------------------------------------------------------------- */
/* jsmn helpers                                                                */
/* --------------------------------------------------------------------------- */
static int tok_len(const jsmntok_t* t) { return t->end - t->start; }

static bool tok_eq(const char* js, const jsmntok_t* t, const char* s) {
    int n = tok_len(t);
    return (int)strlen(s) == n && strncmp(js + t->start, s, (size_t)n) == 0;
}

static int tok_after(const jsmntok_t* toks, int n, int i) {
    if (i < 0 || i >= n) return i;
    int e = toks[i].end;
    int j = i + 1;
    while (j < n && toks[j].start < e) j++;
    return j;
}

static int obj_get(const char* js, const jsmntok_t* toks, int n, int objidx,
                   const char* key) {
    if (objidx < 0 || objidx >= n || toks[objidx].type != JSMN_OBJECT) return -1;
    int obj_end = toks[objidx].end;
    int i = objidx + 1;
    while (i < n && toks[i].start < obj_end) {
        if (toks[i].type != JSMN_STRING) break;
        int v = i + 1;
        if (v >= n) break;
        if (tok_eq(js, &toks[i], key)) return v;
        i = tok_after(toks, n, v);
    }
    return -1;
}

static void tok_str(const char* js, const jsmntok_t* t, char* out, size_t sz) {
    size_t o = 0;
    if (sz == 0) return;
    const char* p = js + t->start;
    const char* e = js + t->end;
    while (p < e && o + 1 < sz) {
        char c = *p++;
        if (c == '\\' && p < e) {
            char x = *p++;
            switch (x) {
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case '"': c = '"';  break;
                case '\\': c = '\\'; break;
                case '/': c = '/';  break;
                case 'u': {
                    unsigned v = 0;
                    for (int i = 0; i < 4 && p < e; i++) {
                        char h = *p++;
                        v <<= 4;
                        if (h >= '0' && h <= '9') v |= (unsigned)(h - '0');
                        else if (h >= 'a' && h <= 'f') v |= (unsigned)(h - 'a' + 10);
                        else if (h >= 'A' && h <= 'F') v |= (unsigned)(h - 'A' + 10);
                    }
                    c = (v < 0x80) ? (char)v : '?';
                } break;
                default: c = '?';
            }
        }
        out[o++] = c;
    }
    out[o] = '\0';
}

static void tok_id(const char* js, const jsmntok_t* t, char* out, size_t sz) {
    if (!t) { snprintf(out, sz, "null"); return; }
    if (t->type == JSMN_STRING) {
        size_t o = 0;
        if (sz < 2) { out[0] = '\0'; return; }
        out[o++] = '"';
        for (int i = t->start; i < t->end && o + 2 < sz; i++) {
            char c = js[i];
            if (c == '"' || c == '\\') out[o++] = '\\';
            out[o++] = c;
        }
        out[o++] = '"';
        out[o] = '\0';
    } else {
        int n = tok_len(t);
        if (n < 0) n = 0;
        if ((size_t)n >= sz) n = (int)sz - 1;
        memcpy(out, js + t->start, (size_t)n);
        out[n] = '\0';
    }
}

static bool arg_str(const char* js, const jsmntok_t* toks, int n, int obj,
                    const char* key, char* out, size_t sz) {
    int t = obj_get(js, toks, n, obj, key);
    if (t < 0 || toks[t].type != JSMN_STRING) return false;
    tok_str(js, &toks[t], out, sz);
    return true;
}

static long long arg_int(const char* js, const jsmntok_t* toks, int n, int obj,
                         const char* key, long long def) {
    int t = obj_get(js, toks, n, obj, key);
    if (t < 0 || toks[t].type != JSMN_PRIMITIVE) return def;
    char buf[32];
    int len = tok_len(&toks[t]);
    if (len <= 0 || len >= (int)sizeof buf) return def;
    memcpy(buf, js + toks[t].start, (size_t)len);
    buf[len] = '\0';
    return strtoll(buf, NULL, 10);
}

static bool arg_bool(const char* js, const jsmntok_t* toks, int n, int obj,
                     const char* key, bool def) {
    int t = obj_get(js, toks, n, obj, key);
    if (t < 0 || toks[t].type != JSMN_PRIMITIVE) return def;
    return tok_eq(js, &toks[t], "true");
}

/* Reads a u64 id, accepting a JSON string ("0x..." or bare hex) or a number. */
static unsigned long long arg_hex(const char* js, const jsmntok_t* toks, int n,
                                  int obj, const char* key,
                                  unsigned long long def) {
    int t = obj_get(js, toks, n, obj, key);
    if (t < 0) return def;
    char buf[40];
    if (toks[t].type == JSMN_STRING) {
        tok_str(js, &toks[t], buf, sizeof buf);
    } else if (toks[t].type == JSMN_PRIMITIVE) {
        int len = tok_len(&toks[t]);
        if (len <= 0 || len >= (int)sizeof buf) return def;
        memcpy(buf, js + toks[t].start, (size_t)len);
        buf[len] = '\0';
    } else {
        return def;
    }
    return strtoull(buf, NULL, 16);
}

/* Reads an unsigned decimal id (string or number) without int64 overflow. */
static unsigned long long arg_dec(const char* js, const jsmntok_t* toks, int n,
                                  int obj, const char* key,
                                  unsigned long long def) {
    int t = obj_get(js, toks, n, obj, key);
    if (t < 0) return def;
    char buf[40];
    if (toks[t].type == JSMN_STRING) {
        tok_str(js, &toks[t], buf, sizeof buf);
    } else if (toks[t].type == JSMN_PRIMITIVE) {
        int len = tok_len(&toks[t]);
        if (len <= 0 || len >= (int)sizeof buf) return def;
        memcpy(buf, js + toks[t].start, (size_t)len);
        buf[len] = '\0';
    } else {
        return def;
    }
    return strtoull(buf, NULL, 10);
}

/* --------------------------------------------------------------------------- */
/* response helpers                                                            */
/* --------------------------------------------------------------------------- */
static void rpc_result(SB* resp, const char* id, SB* result) {
    sb_puts(resp, "{\"jsonrpc\":\"2.0\",\"id\":");
    sb_puts(resp, id);
    sb_puts(resp, ",\"result\":");
    sb_puts(resp, result->buf ? result->buf : "{}");
    sb_puts(resp, "}");
}

static void rpc_error(SB* resp, const char* id, int code, const char* msg) {
    sb_puts(resp, "{\"jsonrpc\":\"2.0\",\"id\":");
    sb_puts(resp, id);
    sb_printf(resp, ",\"error\":{\"code\":%d,\"message\":", code);
    sb_json_str(resp, msg);
    sb_puts(resp, "}}");
}

static void tool_result(SB* resp, const char* id, bool is_error, const char* text) {
    sb_puts(resp, "{\"jsonrpc\":\"2.0\",\"id\":");
    sb_puts(resp, id);
    sb_puts(resp, ",\"result\":{\"content\":[{\"type\":\"text\",\"text\":");
    sb_json_str(resp, text ? text : "");
    sb_puts(resp, "}],\"isError\":");
    sb_puts(resp, is_error ? "true" : "false");
    sb_puts(resp, "}}");
}

static bool inner_failed(const SB* inner) {
    return inner->buf && strncmp(inner->buf, "{\"ok\":false", 11) == 0;
}

/* --------------------------------------------------------------------------- */
/* session id                                                                  */
/* --------------------------------------------------------------------------- */
static void gen_session(char* out, size_t sz) {
    static uint32_t s = 0;
    if (!s) s = (uint32_t)svcGetSystemTick() ^ 0xA5C39E1Bu;
    size_t o = 0;
    for (int i = 0; i < 4 && o + 8 < sz; i++) {
        s ^= s << 13; s ^= s >> 17; s ^= s << 5;
        o += (size_t)snprintf(out + o, sz - o, "%08x", s);
    }
    out[o] = '\0';
}

/* --------------------------------------------------------------------------- */
/* tools/list                                                                  */
/* --------------------------------------------------------------------------- */
static void tools_list(SB* r) {
    sb_puts(r,
        "{\"tools\":["
        "{\"name\":\"fs_list\",\"description\":\"List a directory on the console SD card.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}},"
        "{\"name\":\"fs_stat\",\"description\":\"Stat a file or directory.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}},"
        "{\"name\":\"fs_read\",\"description\":\"Read a byte range of a file, returned as base64.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"offset\":{\"type\":\"integer\"},\"length\":{\"type\":\"integer\"}},\"required\":[\"path\"]}},"
        "{\"name\":\"fs_write\",\"description\":\"Write base64 bytes to a file. append=true appends; otherwise overwrite (or at offset if given).\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"data\":{\"type\":\"string\"},\"append\":{\"type\":\"boolean\"},\"offset\":{\"type\":\"integer\"}},\"required\":[\"path\",\"data\"]}},"
        "{\"name\":\"fs_mkdir\",\"description\":\"Create a directory (parents created as needed).\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"}},\"required\":[\"path\"]}},"
        "{\"name\":\"fs_remove\",\"description\":\"Remove a file or directory. recursive=true removes non-empty dirs.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"path\":{\"type\":\"string\"},\"recursive\":{\"type\":\"boolean\"}},\"required\":[\"path\"]}},"
        "{\"name\":\"fs_move\",\"description\":\"Move or rename a file or directory.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"from\":{\"type\":\"string\"},\"to\":{\"type\":\"string\"}},\"required\":[\"from\",\"to\"]}},"
        "{\"name\":\"sys_info\",\"description\":\"Console and server information.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
        "{\"name\":\"screenshot\",\"description\":\"Capture the current screen as a JPEG (returned base64).\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
        "{\"name\":\"save_list\",\"description\":\"List all save-data entries across every space (id, title id, type, size, user).\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
        "{\"name\":\"save_mount\",\"description\":\"Mount one save data as save0:/save1:... then use the fs_* tools on it. Give save_id from save_list, or program_id.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"save_id\":{\"type\":\"integer\"},\"program_id\":{\"type\":\"string\"}}}},"
        "{\"name\":\"save_unmount\",\"description\":\"Unmount a save device returned by save_mount.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"device\":{\"type\":\"string\"}},\"required\":[\"device\"]}},"
        "{\"name\":\"title_list\",\"description\":\"List installed application titles with names and versions.\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{}}},"
        "{\"name\":\"app_launch\",\"description\":\"Launch an installed application by title id (hex).\","
        "\"inputSchema\":{\"type\":\"object\",\"properties\":{\"id\":{\"type\":\"string\"}},\"required\":[\"id\"]}}"
        "]}");
}

/* --------------------------------------------------------------------------- */
/* tools/call                                                                  */
/* --------------------------------------------------------------------------- */
static void do_tool_call(const char* js, const jsmntok_t* toks, int n,
                         const char* id, SB* resp) {
    int params = obj_get(js, toks, n, 0, "params");
    if (params < 0) { rpc_error(resp, id, -32602, "missing params"); return; }

    char name[64] = {0};
    if (!arg_str(js, toks, n, params, "name", name, sizeof name)) {
        rpc_error(resp, id, -32602, "missing tool name");
        return;
    }
    int args = obj_get(js, toks, n, params, "arguments");
    if (args < 0) args = params; /* tolerate empty args */

    char canon[512];
    SB inner;
    sb_init(&inner);

    if (!strcmp(name, "fs_list")) {
        char path[512];
        if (!arg_str(js, toks, n, args, "path", path, sizeof path) ||
            !path_normalize(path, canon, sizeof canon)) { rpc_error(resp, id, -32602, "bad path"); return; }
        fops_list(canon, &inner);
    } else if (!strcmp(name, "fs_stat")) {
        char path[512];
        if (!arg_str(js, toks, n, args, "path", path, sizeof path) ||
            !path_normalize(path, canon, sizeof canon)) { rpc_error(resp, id, -32602, "bad path"); return; }
        fops_stat(canon, &inner);
    } else if (!strcmp(name, "fs_read")) {
        char path[512];
        if (!arg_str(js, toks, n, args, "path", path, sizeof path) ||
            !path_normalize(path, canon, sizeof canon)) { rpc_error(resp, id, -32602, "bad path"); return; }
        long long off = arg_int(js, toks, n, args, "offset", 0);
        long long len = arg_int(js, toks, n, args, "length", 0);
        fops_read(canon, off, (size_t)(len < 0 ? 0 : len), &inner);
    } else if (!strcmp(name, "fs_write")) {
        char path[512];
        static char data[16 * 1024 * 1024];
        if (!arg_str(js, toks, n, args, "path", path, sizeof path) ||
            !path_normalize(path, canon, sizeof canon)) { rpc_error(resp, id, -32602, "bad path"); return; }
        if (!arg_str(js, toks, n, args, "data", data, sizeof data)) { rpc_error(resp, id, -32602, "missing data"); return; }
        bool append = arg_bool(js, toks, n, args, "append", false);
        long long offset = arg_int(js, toks, n, args, "offset", -1);
        fops_write(canon, data, append, offset, &inner);
    } else if (!strcmp(name, "fs_mkdir")) {
        char path[512];
        if (!arg_str(js, toks, n, args, "path", path, sizeof path) ||
            !path_normalize(path, canon, sizeof canon)) { rpc_error(resp, id, -32602, "bad path"); return; }
        fops_mkdir(canon, &inner);
    } else if (!strcmp(name, "fs_remove")) {
        char path[512];
        if (!arg_str(js, toks, n, args, "path", path, sizeof path) ||
            !path_normalize(path, canon, sizeof canon)) { rpc_error(resp, id, -32602, "bad path"); return; }
        fops_remove(canon, arg_bool(js, toks, n, args, "recursive", false), &inner);
    } else if (!strcmp(name, "fs_move")) {
        char from[512], to[512], cfrom[512], cto[512];
        if (!arg_str(js, toks, n, args, "from", from, sizeof from) ||
            !arg_str(js, toks, n, args, "to", to, sizeof to) ||
            !path_normalize(from, cfrom, sizeof cfrom) ||
            !path_normalize(to, cto, sizeof cto)) { rpc_error(resp, id, -32602, "bad path"); return; }
        fops_move(cfrom, cto, &inner);
    } else if (!strcmp(name, "sys_info")) {
        sb_puts(&inner, "{\"ok\":true,\"name\":\"ns2mcp\",\"version\":\"0.4.0\",\"ip\":");
        sb_json_str(&inner, g_ip);
        sb_printf(&inner, ",\"port\":%d,\"root\":", g_config.port);
        sb_json_str(&inner, g_config.root);
        sb_printf(&inner, ",\"auth\":%s", g_config.token[0] ? "true" : "false");

        SetSysFirmwareVersion fw;
        if (g_has_setsys && R_SUCCEEDED(setsysGetFirmwareVersion(&fw))) {
            size_t fl = strnlen(fw.display_version, sizeof fw.display_version);
            sb_puts(&inner, ",\"firmware\":");
            sb_json_cstr(&inner, fw.display_version, fl);
        }
        u32 pct = 0;
        if (g_has_psm && R_SUCCEEDED(psmGetBatteryChargePercentage(&pct)))
            sb_printf(&inner, ",\"battery\":%u", pct);
        PsmChargerType ct = PsmChargerType_Unconnected;
        if (g_has_psm && R_SUCCEEDED(psmGetChargerType(&ct)))
            sb_printf(&inner, ",\"charging\":%s",
                      ct != PsmChargerType_Unconnected ? "true" : "false");

        sb_puts(&inner, ",\"devices\":[");
        bool firstdev = true;
        const char* devs[3] = { "sdmc", "nand", "sys" };
        bool present[3] = { true, g_has_nand, g_has_sys };
        for (int k = 0; k < 3; k++) {
            if (!present[k]) continue;
            char dp[16];
            snprintf(dp, sizeof dp, "%s:/", devs[k]);
            struct statvfs vfs;
            if (statvfs(dp, &vfs) != 0) continue;
            unsigned long long total = (unsigned long long)vfs.f_frsize * vfs.f_blocks;
            unsigned long long freeb = (unsigned long long)vfs.f_frsize * vfs.f_bavail;
            if (!firstdev) sb_putc(&inner, ',');
            firstdev = false;
            sb_puts(&inner, "{\"dev\":");
            sb_json_str(&inner, devs[k]);
            sb_printf(&inner, ",\"free\":%llu,\"total\":%llu}", freeb, total);
        }
        sb_puts(&inner, "],\"allow_sys_write\":");
        sb_puts(&inner, g_config.allow_sys_write ? "true" : "false");
        sb_putc(&inner, '}');
    } else if (!strcmp(name, "screenshot")) {
        static unsigned char img[4 * 1024 * 1024];
        u32 w = 0, h = 0;
        long n = capture_bmp(img, sizeof img, &w, &h);
        const char* mime = "image/bmp";
        const char* fmt = "bmp";
        if (n < 0) {
            sb_puts(&inner, "{\"ok\":false,\"error\":\"screenshot unavailable\",\"diag\":");
            sb_printf(&inner, "%d}", capture_diag());
        } else {
            char* b64 = (char*)malloc(b64_encoded_size((size_t)n));
            if (!b64) {
                sb_puts(&inner, "{\"ok\":false,\"error\":\"out of memory\"}");
            } else {
                b64_encode(img, (size_t)n, b64);
                sb_puts(&inner, "{\"ok\":true,\"mime\":\"");
                sb_puts(&inner, mime);
                sb_puts(&inner, "\",\"format\":\"");
                sb_puts(&inner, fmt);
                sb_printf(&inner, "\",\"size\":%ld", n);
                if (w) sb_printf(&inner, ",\"width\":%u,\"height\":%u", w, h);
                sb_puts(&inner, ",\"base64\":");
                sb_json_str(&inner, b64);
                sb_putc(&inner, '}');
                free(b64);
            }
        }
    } else if (!strcmp(name, "save_list")) {
        saves_list(&inner);
    } else if (!strcmp(name, "save_mount")) {
        unsigned long long sid = arg_dec(js, toks, n, args, "save_id", 0);
        unsigned long long pid = arg_hex(js, toks, n, args, "program_id", 0);
        char dev[16] = {0};
        if (!saves_mount(pid, sid, dev, sizeof dev, &inner)) { /* inner set */ }
    } else if (!strcmp(name, "save_unmount")) {
        char dev[32] = {0};
        if (!arg_str(js, toks, n, args, "device", dev, sizeof dev)) {
            sb_puts(&inner, "{\"ok\":false,\"error\":\"missing device\"}");
        } else {
            saves_unmount(dev, &inner);
        }
    } else if (!strcmp(name, "title_list")) {
        if (!g_has_ns) sb_puts(&inner, "{\"ok\":false,\"error\":\"ns service unavailable\"}");
        else titles_list(&inner);
    } else if (!strcmp(name, "app_launch")) {
        unsigned long long id = arg_hex(js, toks, n, args, "id", 0);
        if (!id) sb_puts(&inner, "{\"ok\":false,\"error\":\"missing id\"}");
        else titles_launch(id, &inner);
    } else {
        sb_free(&inner);
        rpc_error(resp, id, -32602, "unknown tool");
        return;
    }

    bool is_err = inner.oom || inner_failed(&inner);
    tool_result(resp, id, is_err, inner.buf ? inner.buf : "{}");
    logmsg("[mcp] %s -> %s", name, is_err ? "error" : "ok");
    sb_free(&inner);
}

/* --------------------------------------------------------------------------- */
/* initialize                                                                  */
/* --------------------------------------------------------------------------- */
static void do_initialize(const char* js, const jsmntok_t* toks, int n,
                          const char* id, SB* resp) {
    char pv[64] = "2026-07-28";
    int params = obj_get(js, toks, n, 0, "params");
    if (params >= 0) {
        char tmp[64];
        if (arg_str(js, toks, n, params, "protocolVersion", tmp, sizeof tmp))
            snprintf(pv, sizeof pv, "%s", tmp);
    }
    SB r;
    sb_init(&r);
    sb_puts(&r, "{\"protocolVersion\":");
    sb_json_str(&r, pv);
    sb_puts(&r,
        ",\"capabilities\":{\"tools\":{\"listChanged\":false}},"
        "\"serverInfo\":{\"name\":\"ns2mcp\",\"version\":\"0.4.0\"},"
        "\"instructions\":\"Switch 2 file tools over MCP. Paths are absolute on the SD card (e.g. /switch).\"}");
    rpc_result(resp, id, &r);
    sb_free(&r);
}

/* --------------------------------------------------------------------------- */
/* entry                                                                       */
/* --------------------------------------------------------------------------- */
int mcp_handle(const char* body, size_t len, const char* in_session,
               SB* resp, char* out_session, size_t out_session_sz) {
    /* session */
    if (in_session && in_session[0])
        snprintf(out_session, out_session_sz, "%s", in_session);
    else
        gen_session(out_session, out_session_sz);

    jsmn_parser p;
    jsmn_init(&p);
    static jsmntok_t toks[MAX_TOKENS];
    int n = jsmn_parse(&p, body, len, toks, MAX_TOKENS);
    if (n <= 0 || toks[0].type != JSMN_OBJECT) {
        if (n == JSMN_ERROR_NOMEM) { rpc_error(resp, "null", -32603, "request too large"); }
        else { rpc_error(resp, "null", -32700, "parse error"); }
        return 200;
    }

    char method[96] = {0};
    int mt = obj_get(body, toks, n, 0, "method");
    if (mt < 0 || toks[mt].type != JSMN_STRING) {
        /* could be a response from client; ignore */
        return 202;
    }
    tok_str(body, &toks[mt], method, sizeof method);

    int idt = obj_get(body, toks, n, 0, "id");
    char id[128];
    tok_id(body, idt >= 0 ? &toks[idt] : NULL, id, sizeof id);
    bool notification = (idt < 0);

    logmsg("[mcp] %s", method);

    if (!strcmp(method, "initialize")) {
        do_initialize(body, toks, n, id, resp);
        return 200;
    }
    if (!strcmp(method, "notifications/initialized") ||
        !strcmp(method, "initialized") ||
        !strcmp(method, "notifications/cancelled")) {
        return 202;
    }
    if (!strcmp(method, "ping")) {
        SB r; sb_init(&r); sb_puts(&r, "{}"); rpc_result(resp, id, &r); sb_free(&r);
        return 200;
    }
    if (!strcmp(method, "tools/list")) {
        SB r; sb_init(&r); tools_list(&r); rpc_result(resp, id, &r); sb_free(&r);
        return 200;
    }
    if (!strcmp(method, "tools/call")) {
        do_tool_call(body, toks, n, id, resp);
        return 200;
    }
    if (!strcmp(method, "resources/list")) {
        SB r; sb_init(&r); sb_puts(&r, "{\"resources\":[]}"); rpc_result(resp, id, &r); sb_free(&r);
        return 200;
    }
    if (!strcmp(method, "prompts/list")) {
        SB r; sb_init(&r); sb_puts(&r, "{\"prompts\":[]}"); rpc_result(resp, id, &r); sb_free(&r);
        return 200;
    }

    if (notification) return 202;
    rpc_error(resp, id, -32601, "method not found");
    return 200;
}
