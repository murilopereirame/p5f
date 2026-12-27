/*
 * The web page of the backend, to manage P5F from a phone or a PC in the same
 * network. A browser has to log in once with the code on the P5F screen, or
 * with web_password from config.ini.
 *
 *   GET  /                    the page (assets/web/index.html)
 *   POST /api/login  {code}   -> a cookie
 *   POST /api/logout
 *   GET  /api/state           -> as "state" in ipc.h, and version, server,
 *                                dest, space
 *   GET  /api/list?path=...   -> {entries: [{name, dir, size}]}
 *   GET  /api/apps            -> {apps: [{id, name}]}, or {error}
 *   POST /api/do {cmd, ...}   -> the queue commands of commands.h
 *
 * A POST needs the header "X-P5F: 1", which other web sites cannot send.
 */
#ifndef WEB_H
#define WEB_H

#include <stddef.h>

#include "cJSON.h"

/* Start it, if config.ini does not turn it off. web_state tells of errors. */
void web_start(void);

/* Its address. Returns 0, or -1 when there is none now. */
int web_url(char *out, size_t n);

/* Add web_url and web_code, or web_error, to out: for the P5F screen. */
void web_state(cJSON *out);

#endif
