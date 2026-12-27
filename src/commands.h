/* What the app (ipc.h) and the web page (web.c) can ask of the backend. */
#ifndef COMMANDS_H
#define COMMANDS_H

#include "cJSON.h"

/* Add everything there is to show to out. */
void commands_state(cJSON *out);

/* Change the queue: push, toggle, cancel, next, shift, clear, pause, after,
 * status.
 * msg has the fields, out gets the answer. Returns -1 if there is no such
 * command. */
int commands_run(const char *cmd, const cJSON *msg, cJSON *out);

#endif
