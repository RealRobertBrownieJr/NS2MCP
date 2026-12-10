#include "capture.h"

#include <switch.h>

#include <stdint.h>
#include <string.h>

/* Mirror of libnx's private `struct ConsoleSwRenderer` (see console_sw.c).
 * Framebuffer lives directly after the ConsoleRenderer vtable. Verified in
 * libounce: fb at renderer+0x28, buf_linear at fb+48, stride at fb+56,
 * initialized at renderer+0x84. */
typedef struct {
    ConsoleRenderer base;
    Framebuffer fb;
    void* frameBuffer;
    u32 frameBufferStride;
    bool initialized;
} ConsoleSwMirror;

extern Mutex g_draw_mutex;
extern PrintConsole* g_console;

static int g_diag = 0;

/* Screen capture reads the console's own RGB565 framebuffer, so it is always
 * available (no caps:sc service needed, which requires debug mode). */
bool capture_init(void) {
    g_diag = 0;
    return true;
}

void capture_exit(void) {}

int capture_diag(void) { return g_diag; }

/* ---- BMP encoder (24-bit BGR, bottom-up) --------------------------------- */
static void put_u32(unsigned char* p, uint32_t v) {
    p[0] = (unsigned char)(v);
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}
static void put_u16(unsigned char* p, uint16_t v) {
    p[0] = (unsigned char)(v);
    p[1] = (unsigned char)(v >> 8);
}

/* Writes a 24-bit BMP. src is RGB565, stride bytes/row, row 0 = top. */
static size_t bmp_from_rgb565(const unsigned char* src, u32 w, u32 h, u32 stride,
                              unsigned char* out, size_t cap) {
    size_t row = (size_t)w * 3;
    size_t pad = (4 - (row & 3)) & 3;
    size_t out_stride = row + pad;
    size_t need = 54 + out_stride * (size_t)h;
    if (need > cap) return 0;

    memset(out, 0, 54);
    out[0] = 'B'; out[1] = 'M';
    put_u32(out + 2, (uint32_t)need);
    put_u32(out + 10, 54);
    put_u32(out + 14, 40);
    put_u32(out + 18, w);
    put_u32(out + 22, h);
    put_u16(out + 26, 1);
    put_u16(out + 28, 24);
    put_u32(out + 34, (uint32_t)(out_stride * (size_t)h));

    unsigned char* px = out + 54;
    for (u32 y = 0; y < h; y++) {
        const unsigned char* srow = src + (size_t)(h - 1 - y) * stride;
        unsigned char* drow = px + (size_t)y * out_stride;
        for (u32 x = 0; x < w; x++) {
            uint16_t v = (uint16_t)(srow[x * 2] | (srow[x * 2 + 1] << 8));
            unsigned r = (v >> 11) & 0x1f;
            unsigned g = (v >> 5) & 0x3f;
            unsigned b = v & 0x1f;
            drow[x * 3 + 0] = (unsigned char)((b * 255 + 15) / 31);
            drow[x * 3 + 1] = (unsigned char)((g * 255 + 31) / 63);
            drow[x * 3 + 2] = (unsigned char)((r * 255 + 15) / 31);
        }
    }
    return need;
}

/* Capture straight from the console's own framebuffer.
 * Diagnostic codes in g_diag: 0 ok, 10 no console, 11 no renderer,
 * 12 fb not initialized, 13 no linear buffer, 16 bmp too small. */
long capture_bmp(void* out, size_t cap, u32* ow, u32* oh) {
    g_diag = 0;
    PrintConsole* con = g_console ? g_console : consoleGetDefault();
    if (!con) { g_diag = 10; return -1; }
    if (!con->renderer) { g_diag = 11; return -1; }
    ConsoleSwMirror* sw = (ConsoleSwMirror*)con->renderer;
    if (!sw->initialized) { g_diag = 12; return -1; }
    if (!sw->fb.buf_linear) { g_diag = 13; return -1; }

    u32 w = (u32)con->consoleWidth * 16;
    u32 h = (u32)con->consoleHeight * 16;
    if (!w || !h) { w = 1280; h = 720; }
    if (w > 4096) w = 4096;
    if (h > 4096) h = 4096;

    u32 stride = sw->fb.stride;
    if (stride < w * 2) stride = w * 2;   /* assume packed RGB565 rows */

    mutexLock(&g_draw_mutex);
    size_t n = bmp_from_rgb565((const unsigned char*)sw->fb.buf_linear, w, h, stride,
                               (unsigned char*)out, cap);
    mutexUnlock(&g_draw_mutex);
    if (!n) { g_diag = 16; return -1; }
    if (ow) *ow = w;
    if (oh) *oh = h;
    return (long)n;
}
