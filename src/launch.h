/* Starts the background part of P5F (background.c). */
#ifndef LAUNCH_H
#define LAUNCH_H

/* The ways to start it, best first. */
enum { LAUNCH_LOADER, LAUNCH_WEBSRV, LAUNCH_WAYS };

/* The background part is inside the app; keep a copy at BACKGROUND_PATH for
 * the user's autoloader and for LAUNCH_WEBSRV. */
void launch_save_copy(void);

/* Hand it to a payload loader. Returns 0 when that took it, which does not
 * mean that it runs. */
int launch_background(int way);

#endif
