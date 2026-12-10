#ifndef NS2MCP_SAVES_H
#define NS2MCP_SAVES_H

#include "util.h"

/* Lists every save data entry (all spaces) into a JSON object. */
void saves_list(SB* out);

/* Mounts one save data filesystem as "save<N>:".
 * Looks up by save_id when save_id != 0, else by program_id (account saves).
 * On success writes the device name (e.g. "save0") to dev_out. */
bool saves_mount(unsigned long long program_id, unsigned long long save_id,
                 char* dev_out, size_t dev_sz, SB* out);

/* Unmounts a device previously returned by saves_mount (e.g. "save0"). */
bool saves_unmount(const char* dev, SB* out);

/* True if the name is one of our save mount slots. */
bool saves_is_device(const char* dev);

#endif
