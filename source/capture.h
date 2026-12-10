#ifndef NS2MCP_CAPTURE_H
#define NS2MCP_CAPTURE_H

#include <stddef.h>
#include <stdbool.h>
#include <stdint.h>

bool capture_init(void);
void capture_exit(void);

/* Diagnostic code from the last capture attempt (0 = ok). */
int capture_diag(void);

/* Captures the console framebuffer as a 24-bit BMP.
 * Returns byte count or -1 (see capture_diag()). */
long capture_bmp(void* out, size_t cap, uint32_t* ow, uint32_t* oh);

#endif
