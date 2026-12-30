/* The config file, the log, and a client for the configured server. */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <strings.h>
#include <sys/stat.h>

#include "config.h"

#define CONFIG_PATH APP_DIR "/config.ini"
#define LOG_PATH    APP_DIR "/p5f.log"
#define LOG_MAX     (4 * 1024 * 1024)  /* then it becomes p5f.log.old */
#define RETRY_EXPIRE_DEFAULT 600 /* seconds a failure keeps counting */

char cfg_url[512], cfg_token[256], cfg_dest[512] = APP_DIR "/downloads";
char cfg_ca[512], cfg_dns[64], cfg_wg[512];
char cfg_stamp[17];
int cfg_connections;
int cfg_auto_install, cfg_web_port = WEB_PORT;
char cfg_web_password[64];
uint64_t cfg_retry_expire = RETRY_EXPIRE_DEFAULT;

void trim(char *s)
{
    char *p = s, *e;
    while (*p == ' ' || *p == '\t')
        p++;
    memmove(s, p, strlen(p) + 1);
    e = s + strlen(s);
    while (e > s && (e[-1] == ' ' || e[-1] == '\t' || e[-1] == '\r' || e[-1] == '\n'))
        *--e = '\0';
}

/* A hash (FNV-1a) of the settings and the files they name. */
static void make_stamp(void)
{
    const char *files[] = { CONFIG_PATH, cfg_wg, cfg_ca };
    uint64_t h = 0xcbf29ce484222325u;
    size_t i;
    int ch;
    for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        FILE *f = files[i][0] ? fopen(files[i], "r") : NULL;
        while (f && (ch = fgetc(f)) != EOF)
            h = (h ^ (uint64_t)ch) * 0x100000001b3u;
        if (f)
            fclose(f);
        h = (h ^ 0x100u) * 0x100000001b3u;
    }
    snprintf(cfg_stamp, sizeof(cfg_stamp), "%016llx", (unsigned long long)h);
}

static void set_log_level(const char *name);

int load_config(void)
{
    char line[1024];
    FILE *f;

    mkdir(APP_DIR, 0777);
    f = fopen(CONFIG_PATH, "r");
    if (!f) {
        f = fopen(CONFIG_PATH, "w");
        if (f) {
            fputs("# P5F (peer-to-file for PS5)\n"
                  "# http://host:port or https://host[:port]\n"
                  "url   = https://files.example.com\n"
                  "token = p2f_REPLACE_ME\n"
                  "dest  = " APP_DIR "/downloads\n"
                  "# HTTPS with a private CA or a self-signed certificate:\n"
                  "# ca  = " APP_DIR "/ca.pem\n"
                  "# Optional DNS server for host names (default: PS5 settings):\n"
                  "# dns = 1.1.1.1\n"
                  "# Optional WireGuard tunnel to the server (a wg-quick .conf\n"
                  "# file with one [Peer], as exported by most WireGuard servers):\n"
                  "# wireguard = " APP_DIR "/wg.conf\n"
                  "# Seconds a failed try counts toward the 8-try limit before\n"
                  "# it expires (0 = never expire):\n"
                  "# retry_expire = 600\n"
                  "# How many connections fetch one file at the same time, 1 to\n"
                  "# 16. More can be faster on a slow or long path:\n"
                  "# connections = 4\n"
                  "# X on a .pkg file installs it while it downloads (no .pkg is\n"
                  "# saved). Without this, use R2 for that:\n"
                  "# auto_install = 1\n"
                  "# The web page to manage P5F from a phone or PC. Its address and\n"
                  "# code are on the P5F screen (web_port = 0 turns it off):\n"
                  "# web_port = 8790\n"
                  "# web_password = your own instead of the code\n"
                  "# What goes in " LOG_PATH ": off, error, info, or debug (every\n"
                  "# request to the server, to find a problem):\n"
                  "# log_level = info\n", f);
            fclose(f);
        }
        return -1;
    }
    while (fgets(line, sizeof(line), f)) {
        char *eq;
        trim(line);
        if (line[0] == '#' || line[0] == ';' || !(eq = strchr(line, '=')))
            continue;
        *eq = '\0';
        trim(line);
        trim(eq + 1);
        if (strcasecmp(line, "url") == 0)
            snprintf(cfg_url, sizeof(cfg_url), "%s", eq + 1);
        else if (strcasecmp(line, "token") == 0)
            snprintf(cfg_token, sizeof(cfg_token), "%s", eq + 1);
        else if (strcasecmp(line, "dest") == 0 && eq[1])
            snprintf(cfg_dest, sizeof(cfg_dest), "%s", eq + 1);
        else if (strcasecmp(line, "ca") == 0)
            snprintf(cfg_ca, sizeof(cfg_ca), "%s", eq + 1);
        else if (strcasecmp(line, "dns") == 0)
            snprintf(cfg_dns, sizeof(cfg_dns), "%s", eq + 1);
        else if (strcasecmp(line, "wireguard") == 0)
            snprintf(cfg_wg, sizeof(cfg_wg), "%s", eq + 1);
        else if (strcasecmp(line, "auto_install") == 0)
            cfg_auto_install = atoi(eq + 1) != 0;
        else if (strcasecmp(line, "web_port") == 0 && eq[1])
            cfg_web_port = atoi(eq + 1);
        else if (strcasecmp(line, "web_password") == 0)
            snprintf(cfg_web_password, sizeof(cfg_web_password), "%s", eq + 1);
        else if (strcasecmp(line, "log_level") == 0)
            set_log_level(eq + 1);
        else if (strcasecmp(line, "connections") == 0 && atoi(eq + 1) > 0)
            cfg_connections = atoi(eq + 1);
        else if (strcasecmp(line, "retry_expire") == 0 && eq[1]) {
            char *end;
            long v = strtol(eq + 1, &end, 10);
            if (end != eq + 1 && v >= 0)
                cfg_retry_expire = (uint64_t)v;
        }
    }
    fclose(f);
    {   /* No trailing slash on dest. */
        size_t n = strlen(cfg_dest);
        while (n > 1 && cfg_dest[n - 1] == '/')
            cfg_dest[--n] = '\0';
    }
    make_stamp();
    return (cfg_url[0] && cfg_token[0] && strstr(cfg_token, "REPLACE") == NULL) ? 0 : -1;
}

/* ---- The log ------------------------------------------------------------- */

static const char *const levels[] = { "off", "error", "info", "debug" };
static int log_level = -1;

static void set_log_level(const char *name)
{
    int i;
    for (i = LOG_OFF; i <= LOG_DEBUG; i++)
        if (strcasecmp(name, levels[i]) == 0)
            log_level = i;
}

/* Some lines come before load_config. */
int log_on(int level)
{
    char line[1024], name[16];
    FILE *f;
    if (log_level < 0) {
        log_level = LOG_INFO;
        f = fopen(CONFIG_PATH, "r");
        while (f && fgets(line, sizeof(line), f))
            if (sscanf(line, " log_level = %15[a-zA-Z]", name) == 1)
                set_log_level(name);
        if (f)
            fclose(f);
    }
    return level <= log_level;
}

void log_prefix(int level, char *out, size_t len)
{
    time_t now = time(NULL);
    struct tm tm;
    size_t n;
    gmtime_r(&now, &tm);
    n = strftime(out, len, "%Y-%m-%d %H:%M:%SZ", &tm);
    snprintf(out + n, len - n, " %-5s ", levels[level]);
}

void log_at(int level, const char *fmt, ...)
{
    static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
    char prefix[48];
    va_list ap;
    long size = 0;
    FILE *f;
    if (!log_on(level))
        return;
    log_prefix(level, prefix, sizeof(prefix));
    pthread_mutex_lock(&lock);
    f = fopen(LOG_PATH, "a");
    if (f) {
        fputs(prefix, f);
        va_start(ap, fmt);
        vfprintf(f, fmt, ap);
        va_end(ap);
        fputc('\n', f);
        size = ftell(f);
        fclose(f);
        if (size > LOG_MAX)
            rename(LOG_PATH, LOG_PATH ".old");
    }
    pthread_mutex_unlock(&lock);
}

static void log_request(void *user, const char *line)
{
    (void)user;
    log_debug("%s", line);
}

/* ---- The server ---------------------------------------------------------- */

p2f_client *new_client(int timeout_ms, const p2f_net *net)
{
    p2f_client *c = NULL;
    if (p2f_client_new(&c, cfg_url, cfg_token, timeout_ms) != P2F_OK)
        return NULL;
    if (cfg_ca[0])
        p2f_client_set_ca_file(c, cfg_ca);
    if (net)
        p2f_client_set_net(c, net);
    if (log_on(LOG_DEBUG))
        p2f_client_set_log(c, log_request, NULL);
    return c;
}
