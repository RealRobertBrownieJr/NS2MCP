#ifndef NS2MCP_UTIL_H
#define NS2MCP_UTIL_H

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

/* ---- growable string builder ---------------------------------------------- */
typedef struct {
    char*  buf;
    size_t len;
    size_t cap;
    bool   oom;
} SB;

void sb_init(SB* s);
void sb_free(SB* s);
void sb_putc(SB* s, char c);
void sb_puts(SB* s, const char* str);
void sb_putmem(SB* s, const void* p, size_t n);
void sb_printf(SB* s, const char* fmt, ...);
void sb_json_str(SB* s, const char* str); /* writes a quoted, escaped JSON string */
void sb_json_cstr(SB* s, const char* str, size_t n); /* quoted, escaped, n bytes */

/* ---- base64 ---------------------------------------------------------------- */
size_t b64_encoded_size(size_t n);
size_t b64_encode(const unsigned char* in, size_t n, char* out);
/* Decodes in-place-ish into out; returns bytes written, or -1 on bad input. */
long   b64_decode(const char* in, unsigned char* out, size_t out_max);

/* ---- paths ----------------------------------------------------------------- */
/* Normalises "sdmc:/a/b", "nand:/x", "sys:/y", "a/../b" to "<dev>:/a/b".
   Devices: sdmc (default), nand (user NAND), sys (system NAND). Clamped at root. */
bool path_normalize(const char* in, char* out, size_t out_sz);
/* Copies the already device-qualified path ("sdmc:/a/b") for stdio use. */
void dev_path(const char* canon, char* out, size_t out_sz);
/* Joins canon + child into out, keeping the device prefix. */
void path_join(const char* canon, const char* child, char* out, size_t out_sz);
/* True if the canonical path is on the system NAND mount. */
bool path_is_sys(const char* canon);

/* ---- config ---------------------------------------------------------------- */
typedef struct {
    int  port;
    char token[80];
    char root[512];
    bool allow_sys_write;
    bool keepalive;
} Config;

void config_default(Config* c);
void config_load(Config* c);
void config_save(const Config* c);

/* ---- logging (ring buffer drained by the main thread) --------------------- */
void log_init(void);
void logmsg(const char* fmt, ...);
void log_drain(void);
/* Copies up to `lines` most recent log lines into `out` (lines * 200 bytes,
   each a NUL-terminated line, oldest first) and returns how many. */
size_t log_tail(char* out, size_t lines);

void sleep_ms(unsigned ms);

#endif
