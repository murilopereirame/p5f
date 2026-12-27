/*
 * The app's side of the queue. The queue is worked on by the background part
 * of P5F (background.c), which goes on when the app is closed. Where that
 * cannot be started, the app does the work itself (engine.c) and has to stay
 * open.
 */
#ifndef BACKEND_H
#define BACKEND_H

#include "engine.h"

/* Find or start the background part. The config must be loaded. Returns
 * NULL, or what is wrong; after a problem it can be called again. */
const char *backend_start(void);

/* 1: the background part works; 0: the app itself. */
int backend_in_background(void);

/* For the sign on the screen. web gets a line on how to reach the web page. */
enum { BACKEND_RUNS, BACKEND_SILENT, BACKEND_NONE };
int backend_health(char *web, size_t n);

/* What there is to show; at most a fraction of a second old. */
void backend_get(q_state *out);

/* The same as engine_* (engine.h). Without an answer from the background part
 * the status line says so, and backend_push returns -1. */
int backend_push(const char *remote, int64_t size, int install);
void backend_toggle(int id);
void backend_cancel(int id);
void backend_make_next(int id);
int backend_shift(int id, int dir);
void backend_clear_done(void);
void backend_pause_active(void);
int backend_after(int action, int item, const char *title_id, const char *name);
void backend_status(int kind, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

/* For the app's own connections to the server: through the WireGuard tunnel,
 * which only one of the two can have. NULL without a tunnel. */
const p2f_net *backend_net(void);
/* As wg_tunnel_status. */
int backend_wg_status(char *out, size_t n);

#endif
