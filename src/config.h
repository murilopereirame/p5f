/*
 * The config file, the log, and a client for the configured server. Used by
 * the app and by the background part.
 */
#ifndef CONFIG_H
#define CONFIG_H

#include <stdint.h>

#include "p2f.h"

#ifndef APP_DIR
#define APP_DIR "/data/p5f"   /* the tests use another folder */
#endif
#ifndef WEB_PORT
#define WEB_PORT 8790
#endif
#ifndef P5F_VERSION
#define P5F_VERSION "dev"
#endif

extern char cfg_url[512], cfg_token[256], cfg_dest[512];
extern char cfg_ca[512], cfg_dns[64], cfg_wg[512];
extern int cfg_auto_install;
extern int cfg_web_port;          /* 0: no web page */
extern char cfg_web_password[64]; /* "": a code of our own */
extern uint64_t cfg_retry_expire;

/* Changes when config.ini or a file that it names changes. */
extern char cfg_stamp[17];

/* Read config.ini; write an example if there is none. Returns 0, or -1 when
 * the server is not set up yet. */
int load_config(void);

/* Cut the white space around s. */
void trim(char *s);

void log_line(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/* A client for the configured server (and CA file, if set). net can be NULL.
 * NULL if the url is not valid. */
p2f_client *new_client(int timeout_ms, const p2f_net *net);

#endif
