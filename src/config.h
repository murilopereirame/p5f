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
extern int cfg_connections;       /* for one download; 0: the default of p2f-lib */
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

/* The log, p5f.log. log_level in config.ini says what goes in. */
enum { LOG_OFF, LOG_ERROR, LOG_INFO, LOG_DEBUG };
int log_on(int level);
void log_at(int level, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
#define log_error(...) log_at(LOG_ERROR, __VA_ARGS__)
#define log_line(...)  log_at(LOG_INFO, __VA_ARGS__)
#define log_debug(...) log_at(LOG_DEBUG, __VA_ARGS__)
/* The time and level that a line begins with. */
void log_prefix(int level, char *out, size_t len);

/* A client for the configured server (and CA file, if set). net can be NULL.
 * NULL if the url is not valid. */
p2f_client *new_client(int timeout_ms, const p2f_net *net);

#endif
