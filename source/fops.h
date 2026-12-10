#ifndef NS2MCP_FOPS_H
#define NS2MCP_FOPS_H

#include "util.h"

/* Every function fills out_json with a JSON object that has "ok" true/false. */

void fops_list(const char* canon, SB* out_json);
void fops_stat(const char* canon, SB* out_json);
void fops_read(const char* canon, long long offset, size_t len, SB* out_json);
void fops_write(const char* canon, const char* b64, bool append, long long offset,
                SB* out_json);
void fops_mkdir(const char* canon, SB* out_json);
void fops_remove(const char* canon, bool recursive, SB* out_json);
void fops_move(const char* from, const char* to, SB* out_json);

#endif
