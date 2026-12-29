/* See web.h. */
#include <errno.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/types.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <netinet/in.h>
#include <unistd.h>

#include "commands.h"
#include "config.h"
#include "install.h"
#include "ipc.h"
#include "listener.h"
#include "mounts.h"
#include "os.h"
#include "p2f_platform.h"
#include "titles.h"
#include "web.h"
#include "wg_tunnel.h"

#define LOGIN_PATH      APP_DIR "/web.login"
#define MAX_CONNECTIONS 16
#define MAX_REQUEST     16384
#define REQUEST_US      10000000   /* a request must be here within this */
#define FREE_TRIES      5          /* wrong codes before the page makes you wait */

#define FILE_IN(name, file)                                          \
    __asm__(".section .rodata\n.balign 16\n.globl " #name "\n" #name ":\n" \
            ".incbin \"" file "\"\n.globl " #name "_end\n" #name "_end:\n" \
            ".byte 0\n.previous\n");                                 \
    extern const char name[] __attribute__((visibility("hidden")));  \
    extern const char name##_end[] __attribute__((visibility("hidden")))

FILE_IN(web_page, "assets/web/index.html");
FILE_IN(web_icon, "assets/icon0.png");
FILE_IN(web_font_500, "assets/fonts/Figtree-500.ttf");
FILE_IN(web_font_700, "assets/fonts/Figtree-700.ttf");

static const struct { const char *path, *type, *data, *end; } files[] = {
    { "/", "text/html; charset=utf-8", web_page, web_page_end },
    { "/icon.png", "image/png", web_icon, web_icon_end },
    { "/500.ttf", "font/ttf", web_font_500, web_font_500_end },
    { "/700.ttf", "font/ttf", web_font_700, web_font_700_end },
};

static char code[64];        /* what to log in with */
static char session[33];     /* what a browser has after that */
static char problem[128];
static int running;

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int wrong;            /* wrong codes in a row */
static uint64_t wait_until;

/* ---- Address, code ------------------------------------------------------- */

int web_url(char *out, size_t n)
{
    struct ifaddrs *all, *i;
    int rc = -1;
    if (!running || getifaddrs(&all) != 0)
        return -1;
    for (i = all; i && rc != 0; i = i->ifa_next) {
        char ip[INET_ADDRSTRLEN];
        if (!i->ifa_addr || i->ifa_addr->sa_family != AF_INET)
            continue;
        inet_ntop(AF_INET, &((struct sockaddr_in *)i->ifa_addr)->sin_addr, ip, sizeof(ip));
        if (strncmp(ip, "127.", 4) == 0 || strncmp(ip, "0.", 2) == 0 || strncmp(ip, "169.254.", 8) == 0)
            continue;
        snprintf(out, n, "http://%s:%d", ip, cfg_web_port);
        rc = 0;
    }
    freeifaddrs(all);
    return rc;
}

void web_state(cJSON *out)
{
    char url[64];
    if (web_url(url, sizeof(url)) == 0) {
        cJSON_AddStringToObject(out, "web_url", url);
        if (!cfg_web_password[0]) {
            char spaced[16];
            snprintf(spaced, sizeof(spaced), "%.4s %.4s", code, code + 4);
            cJSON_AddStringToObject(out, "web_code", spaced);
        }
    } else {
        cJSON_AddStringToObject(out, "web_error", problem);
    }
}

static void read_line(FILE *f, char *out, int n)
{
    if (!f || !fgets(out, n, f))
        out[0] = '\0';
    out[strcspn(out, "\r\n")] = '\0';
}

/* The code and the session stay the same after a restart. Another
 * web_password ends the logins made with the old one. */
static int load_login(void)
{
    char old_password[sizeof(cfg_web_password)];
    FILE *f = fopen(LOGIN_PATH, "r");
    uint8_t rnd[24];
    uint64_t v = 0;
    mode_t mask;
    int i;

    read_line(f, code, sizeof(code));
    read_line(f, session, sizeof(session));
    if (f && strlen(session) == 32)
        fgetc(f);   /* its line end */
    read_line(f, old_password, sizeof(old_password));
    if (f)
        fclose(f);
    if (strlen(code) != 8 || strlen(session) != 32 || strcmp(old_password, cfg_web_password) != 0) {
        if (p2f_platform_random(rnd, sizeof(rnd)) != 0)
            return -1;
        for (i = 0; i < 8; i++)
            v = v << 8 | rnd[i];
        snprintf(code, sizeof(code), "%08u", (unsigned)(v % 100000000u));
        for (i = 0; i < 16; i++)
            snprintf(session + i * 2, 3, "%02x", rnd[8 + i]);
        unlink(LOGIN_PATH);
        mask = umask(0077);
        f = fopen(LOGIN_PATH, "w");
        umask(mask);
        if (f) {
            fprintf(f, "%s\n%s\n%s\n", code, session, cfg_web_password);
            fclose(f);
        }
    }
    if (cfg_web_password[0])
        snprintf(code, sizeof(code), "%s", cfg_web_password);
    return 0;
}

/* Compare without telling by the time how much was right. */
static int same(const char *a, const char *b)
{
    size_t n = strlen(b), len = strlen(a), i;
    int diff = len != n;
    for (i = 0; i < n; i++)
        diff |= len == n ? a[i] ^ b[i] : 1;
    return !diff;
}

/* ---- HTTP ---------------------------------------------------------------- */

typedef struct {
    int fd;
    char *text;              /* the head; the body is behind it */
    char *method, *path, *query, *body;
} request;

static void respond(int fd, const char *status, const char *type, const char *extra,
                    const void *body, size_t len)
{
    char head[768];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Connection: close\r\nX-Content-Type-Options: nosniff\r\n"
                     "X-Frame-Options: DENY\r\nReferrer-Policy: no-referrer\r\n"
                     "Content-Security-Policy: default-src 'self'; script-src 'self' 'unsafe-inline'; "
                     "style-src 'self' 'unsafe-inline'; frame-ancestors 'none'\r\n"
                     "%s\r\n", status, type, len, extra);
    if (send_bytes(fd, head, (size_t)n) == 0)
        send_bytes(fd, body, len);
    shutdown(fd, SHUT_WR);
}

static void respond_json(int fd, const char *status, const char *extra, cJSON *json)
{
    char *text = cJSON_PrintUnformatted(json), head[256];
    snprintf(head, sizeof(head), "Cache-Control: no-store\r\n%s", extra);
    if (text)
        respond(fd, status, "application/json", head, text, strlen(text));
    cJSON_free(text);
    cJSON_Delete(json);
}

static void respond_error(int fd, const char *status, const char *why)
{
    cJSON *o = cJSON_CreateObject();
    cJSON_AddStringToObject(o, "error", why);
    respond_json(fd, status, "", o);
}

/* The value of a header, up to its line end, or NULL. */
static const char *header(const request *r, const char *name)
{
    const char *p = r->text + strlen(r->text) + 1;   /* behind the first line */
    size_t n = strlen(name);
    while (*p) {
        if (strncasecmp(p, name, n) == 0 && p[n] == ':') {
            p += n + 1;
            return p + strspn(p, " \t");
        }
        p += strlen(p) + 1;
    }
    return NULL;
}

/* Read a request into r->text. The lines of the head become strings, with an
 * empty one at the end. Returns 0, or -1. */
static int read_request(request *r)
{
    uint64_t end = os_now_us() + REQUEST_US;
    size_t len = 0, want = 0;
    char *head_end = NULL;

    while (!head_end || len < want) {
        ssize_t n;
        if (len >= MAX_REQUEST || os_now_us() > end)
            return -1;
        n = recv(r->fd, r->text + len, MAX_REQUEST - len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        len += (size_t)n;
        r->text[len] = '\0';
        if (!head_end && (head_end = strstr(r->text, "\r\n\r\n"))) {
            const char *v;
            long body = 0;
            r->body = head_end + 4;
            {   /* Each line becomes a string; then an empty one. */
                char *out = r->text, *in = r->text;
                while (in < head_end + 2) {
                    size_t k = strcspn(in, "\r");
                    memmove(out, in, k);
                    out[k] = '\0';
                    out += k + 1;
                    in += k + 2;
                }
                *out = '\0';
            }
            if ((v = header(r, "Content-Length")))
                body = strtol(v, NULL, 10);
            if (body < 0 || body > MAX_REQUEST)
                return -1;
            want = (size_t)(r->body - r->text) + (size_t)body;
        }
    }
    return strchr(r->text, ' ') ? 0 : -1;
}

/* Undo %xx and + in place. */
static void url_decode(char *s)
{
    char *out = s;
    for (; *s; s++) {
        if (*s == '%' && strspn(s + 1, "0123456789abcdefABCDEF") >= 2) {
            char two[3] = { s[1], s[2], '\0' };
            *out++ = (char)strtoul(two, NULL, 16);
            s += 2;
        } else {
            *out++ = *s == '+' ? ' ' : *s;
        }
    }
    *out = '\0';
}

/* ---- The API ------------------------------------------------------------- */

static int logged_in(const request *r)
{
    const char *c = header(r, "Cookie");
    char have[33];
    while (c && *c) {
        if (strncmp(c, "p5f=", 4) == 0) {
            snprintf(have, sizeof(have), "%s", c + 4);
            return same(have, session);
        }
        c = strchr(c, ';');
        if (c)
            c += 1 + strspn(c + 1, " ");
    }
    return 0;
}

static void login(const request *r, const cJSON *msg)
{
    const char *given = ipc_str(msg, "code");
    char typed[sizeof(code)], extra[160];
    uint64_t now = os_now_us();
    size_t n = 0;
    int ok, wait_s;

    /* The code is shown with a space in it. */
    for (; *given && n + 1 < sizeof(typed); given++)
        if (cfg_web_password[0] || *given != ' ')
            typed[n++] = *given;
    typed[n] = '\0';

    pthread_mutex_lock(&lock);
    wait_s = now < wait_until ? (int)((wait_until - now) / 1000000) + 1 : 0;
    ok = !wait_s && same(typed, code);
    if (ok) {
        wrong = 0;
    } else if (!wait_s && ++wrong >= FREE_TRIES) {
        int k = wrong - FREE_TRIES;
        wait_until = now + (k > 4 ? 600u : 30u << k) * (uint64_t)1000000;
    }
    pthread_mutex_unlock(&lock);
    if (wait_s) {
        char why[80];
        snprintf(why, sizeof(why), "Too many wrong tries. Wait %d seconds.", wait_s);
        respond_error(r->fd, "429 Too Many Requests", why);
        return;
    }
    if (!ok) {
        respond_error(r->fd, "403 Forbidden", cfg_web_password[0] ? "That password is not right." :
                                                                    "That code is not right.");
        return;
    }
    snprintf(extra, sizeof(extra),
             "Set-Cookie: p5f=%s; Path=/; Max-Age=31536000; HttpOnly; SameSite=Strict\r\n", session);
    respond_json(r->fd, "200 OK", extra, cJSON_CreateObject());
}

static void state(const request *r)
{
    const char *host = strstr(cfg_url, "://") ? strstr(cfg_url, "://") + 3 : cfg_url;
    char server[256];
    cJSON *o = cJSON_CreateObject();
    commands_state(o);
    cJSON_DeleteItemFromObject(o, "web_code");
    snprintf(server, sizeof(server), "%.*s", (int)strcspn(host, "/"), host);
    cJSON_AddStringToObject(o, "version", P5F_VERSION);
    cJSON_AddStringToObject(o, "server", server);
    cJSON_AddStringToObject(o, "dest", cfg_dest);
    cJSON_AddNumberToObject(o, "space", (double)install_free_space());
    respond_json(r->fd, "200 OK", "", o);
}

/* A path on the server, as its listings give them, perhaps in a mount: not
 * empty, no "..", and nothing that would break a line of the queue file. */
static int good_path(const char *p)
{
    const char *part;
    if (strlen(p) >= 1024)
        return 0;
    p = part = path_text(p);
    if (!*p)
        return 0;
    for (; ; p++) {
        if (*p == '/' || *p == '\0') {
            size_t n = (size_t)(p - part);
            if (n == 0 || (n == 1 && part[0] == '.') || (n == 2 && strncmp(part, "..", 2) == 0))
                return 0;
            if (!*p)
                return 1;
            part = p + 1;
        } else if ((unsigned char)*p < 0x20 || *p == '\\') {
            return 0;
        }
    }
}

static void list(const request *r)
{
    char *path = r->query && strncmp(r->query, "path=", 5) == 0 ? r->query + 5 : NULL;
    p2f_entry *e = NULL;
    size_t n = 0, i;
    p2f_client *c;
    cJSON *o, *all;

    if (path)
        url_decode(path);
    if (path && *path && !good_path(path)) {
        respond_error(r->fd, "400 Bad Request", "Not a folder on the server.");
        return;
    }
    c = new_client(15000, wg_tunnel_net());
    if (!c || p2f_list(c, path ? path : "", &e, &n) != P2F_OK) {
        respond_error(r->fd, "502 Bad Gateway", c ? p2f_last_error(c) : "The url in config.ini is not valid.");
        p2f_client_free(c);
        return;
    }
    o = cJSON_CreateObject();
    all = cJSON_AddArrayToObject(o, "entries");
    for (i = 0; i < n; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "name", e[i].name);
        cJSON_AddBoolToObject(x, "dir", e[i].is_dir);
        cJSON_AddNumberToObject(x, "size", e[i].is_dir ? -1 : (double)e[i].size);
        cJSON_AddItemToArray(all, x);
    }
    p2f_entries_free(e, n);
    p2f_client_free(c);
    respond_json(r->fd, "200 OK", "", o);
}

/* The mounts of the server that the page can open. */
static void mounts(const request *r)
{
    p2f_mount *m = NULL;
    size_t n = 0, i;
    p2f_client *c = new_client(15000, wg_tunnel_net());
    int rc = c ? p2f_mounts(c, &m, &n) : P2F_ERR_ARG;
    cJSON *o, *all;

    /* A server from before mounts has none to choose from. */
    if (rc != P2F_OK && p2f_last_status(c) != 404) {
        respond_error(r->fd, "502 Bad Gateway", c ? p2f_last_error(c) : "The url in config.ini is not valid.");
        p2f_client_free(c);
        return;
    }
    o = cJSON_CreateObject();
    all = cJSON_AddArrayToObject(o, "mounts");
    for (i = 0; i < n; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "name", m[i].name);
        cJSON_AddStringToObject(x, "path", m[i].path);
        cJSON_AddBoolToObject(x, "start", m[i].is_start);
        cJSON_AddItemToArray(all, x);
    }
    p2f_mounts_free(m, n);
    p2f_client_free(c);
    respond_json(r->fd, "200 OK", "", o);
}

/* What is installed on the console. */
static void apps(const request *r)
{
    title *t;
    int i, n = titles_read(&t, NULL);
    cJSON *o, *all;
    if (n < 0) {
        respond_error(r->fd, "502 Bad Gateway", "The PS5 does not show its apps.");
        return;
    }
    o = cJSON_CreateObject();
    all = cJSON_AddArrayToObject(o, "apps");
    for (i = 0; i < n; i++) {
        cJSON *x = cJSON_CreateObject();
        cJSON_AddStringToObject(x, "id", t[i].id);
        cJSON_AddStringToObject(x, "name", t[i].name);
        cJSON_AddItemToArray(all, x);
    }
    free(t);
    respond_json(r->fd, "200 OK", "", o);
}

static void change(const request *r, const cJSON *msg)
{
    const char *cmd = ipc_str(msg, "cmd"), *remote = ipc_str(msg, "remote");
    size_t n = strlen(remote);
    cJSON *out;
    if (strcmp(cmd, "push") == 0 &&
        (!good_path(remote) || !remote[p2f_mount_len(remote)] ||
         (ipc_num(msg, "install") && (n < 5 || strcasecmp(remote + n - 4, ".pkg") != 0)))) {
        respond_error(r->fd, "400 Bad Request", "That cannot be added to the queue.");
        return;
    }
    out = cJSON_CreateObject();
    if (strcmp(cmd, "status") == 0 || commands_run(cmd, msg, out) != 0) {
        cJSON_Delete(out);
        respond_error(r->fd, "400 Bad Request", "No such command.");
        return;
    }
    respond_json(r->fd, "200 OK", "", out);
}

static void api(const request *r, const char *what)
{
    int post = strcmp(r->method, "POST") == 0;
    const char *own = header(r, "X-P5F");
    cJSON *msg = post ? cJSON_Parse(r->body) : NULL;

    if (post && (!own || strcmp(own, "1") != 0 || !msg))
        respond_error(r->fd, "400 Bad Request", "Not a request of the P5F page.");
    else if (post && strcmp(what, "login") == 0)
        login(r, msg);
    else if (!logged_in(r))
        respond_error(r->fd, "401 Unauthorized", "Log in first.");
    else if (post && strcmp(what, "logout") == 0)
        respond_json(r->fd, "200 OK", "Set-Cookie: p5f=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict\r\n",
                     cJSON_CreateObject());
    else if (post && strcmp(what, "do") == 0)
        change(r, msg);
    else if (!post && strcmp(what, "state") == 0)
        state(r);
    else if (!post && strcmp(what, "list") == 0)
        list(r);
    else if (!post && strcmp(what, "mounts") == 0)
        mounts(r);
    else if (!post && strcmp(what, "apps") == 0)
        apps(r);
    else
        respond_error(r->fd, "404 Not Found", "Nothing here.");
    cJSON_Delete(msg);
}

static void handle(request *r)
{
    char *p;
    size_t i;
    if (read_request(r) != 0)
        return;
    /* "GET /path?query HTTP/1.1": header() still needs the first line whole. */
    r->method = strdup(r->text);
    if (!r->method)
        return;
    p = strchr(r->method, ' ');
    *p++ = '\0';
    r->path = p;
    p[strcspn(p, " ")] = '\0';
    if ((p = strchr(r->path, '?'))) {
        *p++ = '\0';
        r->query = p;
    }
    if (strcmp(r->method, "GET") != 0 && strcmp(r->method, "POST") != 0) {
        respond_error(r->fd, "405 Method Not Allowed", "GET and POST only.");
        return;
    }
    if (strncmp(r->path, "/api/", 5) == 0) {
        api(r, r->path + 5);
        return;
    }
    for (i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        if (strcmp(r->path, files[i].path) == 0) {
            respond(r->fd, "200 OK", files[i].type,
                    i ? "Cache-Control: max-age=86400\r\n" : "Cache-Control: no-cache\r\n",
                    files[i].data, (size_t)(files[i].end - files[i].data));
            return;
        }
    }
    respond_error(r->fd, "404 Not Found", "Nothing here.");
}

static void serve(int fd)
{
    request r = { fd, malloc(MAX_REQUEST + 1), NULL, NULL, NULL, NULL };
    socket_timeout(fd, 10000);
    if (r.text) {
        handle(&r);
        free(r.method);
    }
    free(r.text);
}

void web_start(void)
{
    if (cfg_web_port <= 0 || cfg_web_port > 65535)
        return;
    if (load_login() != 0) {
        snprintf(problem, sizeof(problem), "The web page could not start.");
        return;
    }
    if (listener_start(cfg_web_port, 1, MAX_CONNECTIONS, serve) != 0) {
        snprintf(problem, sizeof(problem), "The web page could not start: port %d is %s.", cfg_web_port,
                 errno == EADDRINUSE ? "in use" : "not available");
        log_error("web: %s", problem);
        return;
    }
    running = 1;
}
