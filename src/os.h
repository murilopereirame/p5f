/*
 * What the app needs from the system: a screen, a controller, a clock and a
 * notification. The app (src/) has no console code.
 *   ps5/os_ps5.c        the PS5: screen and controllers
 *   ps5/system_ps5.c    the PS5: the rest, also for the background part
 *   tests/host/os_host.c  Linux, for the tests: scripted buttons, screenshots
 */
#ifndef P5F_OS_H
#define P5F_OS_H

#include <stdint.h>

/* Controller buttons (the bits of the PS5 pad API). */
#define PAD_R3       0x0004
#define PAD_OPTIONS  0x0008
#define PAD_UP       0x0010
#define PAD_RIGHT    0x0020
#define PAD_DOWN     0x0040
#define PAD_LEFT     0x0080
#define PAD_L2       0x0100
#define PAD_R2       0x0200
#define PAD_L1       0x0400
#define PAD_R1       0x0800
#define PAD_TRIANGLE 0x1000
#define PAD_CIRCLE   0x2000
#define PAD_CROSS    0x4000
#define PAD_SQUARE   0x8000

/* Open the screen and the controllers. Return 0, or -1 (it has told the
 * user why, as far as it can). */
int os_init(void);

/* End the app and go back to the home screen. Does not return. */
void os_exit(void);

/* For the background part instead, which has neither. */
void os_background_init(void);

/* Show a GFX_W x GFX_H frame and wait for vsync. Pixels are bytes R, G, B,
 * A in memory, row by row. */
void os_present(const uint32_t *frame);

/* The PAD_* buttons held now, on any controller. */
unsigned os_pad(void);

/* Microseconds since some fixed start; never goes back. */
uint64_t os_now_us(void);
void os_sleep_us(unsigned us);

/* A system notification (toast). */
void os_notify(const char *msg);

/* Call now and then during a download: do not go to rest mode. */
void os_keep_awake(void);

#endif
