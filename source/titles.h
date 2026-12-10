#ifndef NS2MCP_TITLES_H
#define NS2MCP_TITLES_H

#include "util.h"

void titles_init(void);
void titles_exit(void);

/* Lists installed application titles into a JSON object. */
void titles_list(SB* out);

/* Requests the system launch the application with this program id. */
bool titles_launch(unsigned long long id, SB* out);

#endif
