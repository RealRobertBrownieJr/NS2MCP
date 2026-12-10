#ifndef NS2MCP_MCP_H
#define NS2MCP_MCP_H

#include "util.h"

/* Handles one JSON-RPC 2.0 / MCP request body.
 * Fills resp with the response JSON (empty for notifications).
 * Returns the HTTP status to use.
 * out_session receives the MCP session id (never empty on return). */
int mcp_handle(const char* body, size_t len, const char* in_session,
               SB* resp, char* out_session, size_t out_session_sz);

#endif
