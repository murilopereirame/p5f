/* See backend.h. */
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

#include "backend.h"
#include "ipc.h"
#include "launch.h"
#include "os.h"
#include "wg_tunnel.h"

#define POLL_US       200000     /* how often the state is read */
#define ANSWER_US     10000000   /* a started payload answers within this */
#define RELAUNCH_US   20000000   /* between tries to start it again */
#define LOCAL_HANDLES 1000000    /* added to handles of the app's own tunnel */

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;  /* for these: */
static int local;                /* the app works on the queue itself */
static int outdated;             /* replace the background part when it can end */
static q_state now;
static int wg_up;
static char wg_text[256];
static int silent;               /* the background part does not answer now */
static char web_text[200];

static pthread_mutex_t call_lock = PTHREAD_MUTEX_INITIALIZER;
static int call_fd = -1;

int backend_in_background(void)
{
    int v;
    pthread_mutex_lock(&lock);
    v = !local;
    pthread_mutex_unlock(&lock);
    return v;
}

int backend_health(char *web, size_t n)
{
    int v;
    pthread_mutex_lock(&lock);
    v = local ? BACKEND_NONE : silent ? BACKEND_SILENT : BACKEND_RUNS;
    snprintf(web, n, "%s", v == BACKEND_RUNS ? web_text : "");
    pthread_mutex_unlock(&lock);
    return v;
}

/* ---- Messages ------------------------------------------------------------ */

static cJSON *call(cJSON *msg)
{
    cJSON *answer = NULL;
    pthread_mutex_lock(&call_lock);
    if (call_fd >= 0) {
        answer = ipc_call(call_fd, msg);
        if (!answer) {
            close(call_fd);
            call_fd = -1;
        }
    } else {
        cJSON_Delete(msg);
    }
    pthread_mutex_unlock(&call_lock);
    return answer;
}

static void copy(char *out, size_t n, const cJSON *msg, const char *name)
{
    snprintf(out, n, "%s", ipc_str(msg, name));
}

/* Read the state. Returns -1 when there is no answer. */
static int refresh(void)
{
    static q_state s;   /* under `lock` */
    cJSON *a = call(ipc_msg("state"));
    const cJSON *o;

    if (!a)
        return -1;
    pthread_mutex_lock(&lock);
    memset(&s, 0, sizeof(s));
    s.active = (int)ipc_num(a, "active");
    s.id = (int)ipc_num(a, "id");
    s.install = (int)ipc_num(a, "install");
    s.retries = (int)ipc_num(a, "retries");
    s.expires_in = (uint64_t)ipc_num(a, "expires_in");
    s.prog.files_done = (int)ipc_num(a, "files_done");
    s.prog.files_total = (int)ipc_num(a, "files_total");
    s.prog.bytes_done = (uint64_t)ipc_num(a, "bytes_done");
    s.prog.bytes_total = (uint64_t)ipc_num(a, "bytes_total");
    s.prog.preparing = (int)ipc_num(a, "preparing");
    s.prog.prepare_done = (uint64_t)ipc_num(a, "prepare_done");
    s.prog.prepare_total = (uint64_t)ipc_num(a, "prepare_total");
    copy(s.name, sizeof(s.name), a, "name");
    copy(s.status, sizeof(s.status), a, "status");
    s.status_kind = (int)ipc_num(a, "status_kind");
    o = cJSON_GetObjectItemCaseSensitive(a, "after");
    s.after.action = (int)ipc_num(o, "action");
    s.after.item = (int)ipc_num(o, "item");
    copy(s.after.title_id, sizeof(s.after.title_id), o, "title");
    copy(s.after.name, sizeof(s.after.name), o, "name");
    s.after_in = (int)ipc_num(a, "after_in");
    s.exits = (int)ipc_num(a, "exits");
    cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(a, "items")) {
        q_item *q = &s.items[s.n];
        if (s.n == MAX_QUEUE)
            break;
        q->id = (int)ipc_num(o, "id");
        q->state = (int)ipc_num(o, "state");
        q->install = (int)ipc_num(o, "install");
        q->size = (int64_t)ipc_num(o, "size");
        q->done = (uint64_t)ipc_num(o, "done");
        q->total = (uint64_t)ipc_num(o, "total");
        copy(q->remote, sizeof(q->remote), o, "remote");
        copy(q->note, sizeof(q->note), o, "note");
        s.n++;
    }
    now = s;
    wg_up = (int)ipc_num(a, "wg_up");
    copy(wg_text, sizeof(wg_text), a, "wg");
    silent = 0;
    if (ipc_str(a, "web_url")[0] && ipc_str(a, "web_code")[0])
        snprintf(web_text, sizeof(web_text), "Manage it from a browser: %s   Code: %s",
                 ipc_str(a, "web_url"), ipc_str(a, "web_code"));
    else if (ipc_str(a, "web_url")[0])
        snprintf(web_text, sizeof(web_text), "Manage it from a browser: %s", ipc_str(a, "web_url"));
    else
        copy(web_text, sizeof(web_text), a, "web_error");
    pthread_mutex_unlock(&lock);
    cJSON_Delete(a);
    return 0;
}

static void say(int kind, const char *text)
{
    pthread_mutex_lock(&lock);
    now.status_kind = kind;
    snprintf(now.status, sizeof(now.status), "%s", text);
    pthread_mutex_unlock(&lock);
}

/* Ask for a change, and read what came of it. */
static cJSON *change(cJSON *msg)
{
    cJSON *a = call(msg);
    if (a)
        refresh();
    else
        say(ST_ERROR, "The background part of P5F does not answer. Try again.");
    return a;
}

static cJSON *with_id(const char *cmd, int id)
{
    cJSON *msg = ipc_msg(cmd);
    cJSON_AddNumberToObject(msg, "id", id);
    return msg;
}

/* ---- Find it, start it --------------------------------------------------- */

/* Wait until a started background part answers. */
static int await_background(cJSON **hello)
{
    uint64_t end = os_now_us() + ANSWER_US;
    int fd;
    while ((fd = ipc_open(hello)) < 0 && os_now_us() < end)
        os_sleep_us(100000);
    return fd;
}

/* Connect to the background part, which is started if it is not there.
 * Returns 0, or -1. */
static int attach(void)
{
    cJSON *hello;
    int way, busy = 0, fd = ipc_open(&hello);

    if (fd >= 0 && !ipc_same(hello)) {
        /* Another build, or older settings. An install goes on first. */
        if (ipc_quit(fd) == 0) {
            close(fd);
            cJSON_Delete(hello);
            fd = -1;
        } else {
            busy = 1;
        }
    }
    for (way = 0; fd < 0 && way < LAUNCH_WAYS; way++) {
        if (launch_background(way) != 0)
            continue;
        fd = await_background(&hello);
        log_line("app: started the background part (way %d): %s", way, fd < 0 ? "no answer" : "it answers");
    }
    if (fd < 0)
        return -1;
    cJSON_Delete(hello);
    pthread_mutex_lock(&call_lock);
    if (call_fd >= 0)
        close(call_fd);
    call_fd = fd;
    pthread_mutex_unlock(&call_lock);
    pthread_mutex_lock(&lock);
    outdated = busy;
    pthread_mutex_unlock(&lock);
    return 0;
}

/* Do the work in the app. */
static const char *go_local(void)
{
    static int owner;
    const char *why;
    if (!owner && queue_owner(0) != 0)
        return "P5F runs in the background but does not answer. Restart the PS5.";
    owner = 1;
    if ((why = engine_start(1)))
        return why;
    pthread_mutex_lock(&lock);
    local = 1;
    pthread_mutex_unlock(&lock);
    log_error("app: no background part, the app does the work");
    engine_status(ST_WARN, "No payload loader answers, so keep P5F open while it works.");
    return NULL;
}

/* Keeps `now` up to date, and the background part running. */
static void *keeper(void *arg)
{
    uint64_t lost = 0, tried = 0, awake = 0;
    (void)arg;
    for (;;) {
        int replace;
        os_sleep_us(POLL_US);
        if (!backend_in_background()) {
            static q_state s;
            engine_get(&s);
            if (s.active && os_now_us() - awake > 1000000) {
                awake = os_now_us();
                os_keep_awake();
            }
            continue;
        }
        if (refresh() == 0) {
            lost = 0;
            pthread_mutex_lock(&lock);
            replace = outdated && !(now.active && now.install);
            pthread_mutex_unlock(&lock);
            if (replace)
                attach();
            continue;
        }
        if (!lost) {
            lost = os_now_us();
            pthread_mutex_lock(&lock);
            silent = 1;
            pthread_mutex_unlock(&lock);
            say(ST_WARN, "Connecting to the background part of P5F...");
        }
        {   /* It may only have to open its socket again. */
            cJSON *hello;
            int fd = ipc_open(&hello);
            if (fd >= 0) {
                cJSON_Delete(hello);
                pthread_mutex_lock(&call_lock);
                call_fd = fd;
                pthread_mutex_unlock(&call_lock);
                continue;
            }
        }
        if (os_now_us() - lost > 8000000 && os_now_us() - tried > RELAUNCH_US) {
            tried = os_now_us();
            if (attach() != 0)
                go_local();
        }
    }
    return NULL;
}

const char *backend_start(void)
{
    static char why[512];
    static int attached, running;
    pthread_t th;
    cJSON *hello;
    int fd, starting;

    if (!attached && !local) {
        launch_save_copy();
        if (attach() != 0) {
            const char *problem = go_local();
            if (problem)
                return problem;
        }
        attached = 1;
    }
    why[0] = '\0';
    for (starting = !local; starting; ) {
        /* The tunnel's server may have to be looked up. */
        if ((fd = ipc_open(&hello)) < 0)
            return "The background part of P5F stopped. Start P5F again.";
        close(fd);
        starting = ipc_num(hello, "starting") != 0;
        snprintf(why, sizeof(why), "%s", ipc_str(hello, "error"));
        cJSON_Delete(hello);
        if (starting)
            os_sleep_us(100000);
    }
    if (why[0])
        return why;
    if (!local)
        refresh();
    if (!running && pthread_create(&th, NULL, keeper, NULL) != 0)
        return "A thread could not start. Start P5F again.";
    running = 1;
    return NULL;
}

/* ---- The queue ----------------------------------------------------------- */

void backend_get(q_state *out)
{
    if (!backend_in_background()) {
        engine_get(out);
        return;
    }
    pthread_mutex_lock(&lock);
    *out = now;
    pthread_mutex_unlock(&lock);
}

int backend_push(const char *remote, int64_t size, int install)
{
    cJSON *msg, *a;
    int ok;
    if (!backend_in_background())
        return engine_push(remote, size, install);
    msg = ipc_msg("push");
    cJSON_AddStringToObject(msg, "remote", remote);
    cJSON_AddNumberToObject(msg, "size", (double)size);
    cJSON_AddNumberToObject(msg, "install", install);
    a = change(msg);
    ok = a ? ipc_num(a, "ok") != 0 : -1;
    cJSON_Delete(a);
    return ok;
}

void backend_toggle(int id)
{
    if (backend_in_background())
        cJSON_Delete(change(with_id("toggle", id)));
    else
        engine_toggle(id);
}

void backend_cancel(int id)
{
    if (backend_in_background())
        cJSON_Delete(change(with_id("cancel", id)));
    else
        engine_cancel(id);
}

void backend_make_next(int id)
{
    if (backend_in_background())
        cJSON_Delete(change(with_id("next", id)));
    else
        engine_make_next(id);
}

int backend_shift(int id, int dir)
{
    cJSON *msg, *a;
    int index;
    if (!backend_in_background())
        return engine_shift(id, dir);
    msg = with_id("shift", id);
    cJSON_AddNumberToObject(msg, "dir", dir);
    a = change(msg);
    index = a ? (int)ipc_num(a, "index") : -1;
    cJSON_Delete(a);
    return index;
}

void backend_clear_done(void)
{
    if (backend_in_background())
        cJSON_Delete(change(ipc_msg("clear")));
    else
        engine_clear_done();
}

void backend_pause_active(void)
{
    if (backend_in_background())
        cJSON_Delete(change(ipc_msg("pause")));
    else
        engine_pause_active();
}

int backend_after(int action, int item, const char *title_id, const char *name)
{
    cJSON *msg, *a;
    int ok;
    if (!backend_in_background())
        return engine_after(action, item, title_id, name);
    msg = ipc_msg("after");
    cJSON_AddNumberToObject(msg, "action", action);
    cJSON_AddNumberToObject(msg, "item", item);
    cJSON_AddStringToObject(msg, "title", title_id);
    cJSON_AddStringToObject(msg, "name", name);
    a = change(msg);
    ok = a ? ipc_num(a, "ok") != 0 : -1;
    cJSON_Delete(a);
    return ok;
}

void backend_status(int kind, const char *fmt, ...)
{
    char text[512];
    va_list ap;
    cJSON *msg;
    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    if (!backend_in_background()) {
        engine_status(kind, text);
        return;
    }
    msg = ipc_msg("status");
    cJSON_AddNumberToObject(msg, "kind", kind);
    cJSON_AddStringToObject(msg, "text", text);
    cJSON_Delete(call(msg));
    say(kind, text);
}

/* ---- The tunnel ---------------------------------------------------------- */

/* One question on a connection of its own. */
static int ask(cJSON *msg, cJSON **answer)
{
    cJSON *hello;
    int fd = ipc_open(&hello);
    cJSON_Delete(hello);
    *answer = NULL;
    if (fd >= 0) {
        socket_timeout(fd, 40000);   /* it may wait for the handshake */
        *answer = ipc_call(fd, msg);
        if (!*answer) {
            close(fd);
            fd = -1;
        }
    } else {
        cJSON_Delete(msg);
    }
    return fd;
}

static void hex_ip(const char *hex, uint8_t ip[16])
{
    int i;
    for (i = 0; i < 16 && strlen(hex) == 32; i++) {
        char two[3] = { hex[i * 2], hex[i * 2 + 1], '\0' };
        ip[i] = (uint8_t)strtoul(two, NULL, 16);
    }
}

static int net_resolve(void *ctx, const char *host, p2f_addr *out, int max, char *err, size_t errlen)
{
    const p2f_net *own = wg_tunnel_net();
    const cJSON *o;
    cJSON *msg, *a;
    int fd, n = 0;
    (void)ctx;
    if (!backend_in_background())
        return own ? own->resolve(own->ctx, host, out, max, err, errlen) : P2F_NET_PASS;
    msg = ipc_msg("resolve");
    cJSON_AddStringToObject(msg, "host", host);
    fd = ask(msg, &a);
    if (fd < 0) {
        snprintf(err, errlen, "the background part of P5F does not answer");
        return -1;
    }
    close(fd);
    cJSON_ArrayForEach(o, cJSON_GetObjectItemCaseSensitive(a, "addrs")) {
        if (n == max)
            break;
        memset(&out[n], 0, sizeof(out[n]));
        out[n].family = (uint8_t)ipc_num(o, "family");
        out[n].scope_id = (uint32_t)ipc_num(o, "scope");
        hex_ip(ipc_str(o, "ip"), out[n++].ip);
    }
    if (n == 0) {
        n = ipc_num(a, "pass") ? P2F_NET_PASS : -1;
        snprintf(err, errlen, "%s", ipc_str(a, "error"));
    }
    cJSON_Delete(a);
    return n;
}

static int net_connect(void *ctx, const p2f_addr *addr, uint16_t port, int timeout_ms,
                       char *err, size_t errlen)
{
    const p2f_net *own = wg_tunnel_net();
    cJSON *msg, *o, *a;
    char hex[33];
    int i, fd, rc;
    (void)ctx;
    if (!backend_in_background()) {
        rc = own ? own->connect(own->ctx, addr, port, timeout_ms, err, errlen) : P2F_NET_PASS;
        return rc >= 0 ? rc + LOCAL_HANDLES : rc;
    }
    for (i = 0; i < 16; i++)
        snprintf(hex + i * 2, 3, "%02x", addr->ip[i]);
    msg = ipc_msg("connect");
    o = cJSON_AddObjectToObject(msg, "addr");
    cJSON_AddNumberToObject(o, "family", addr->family);
    cJSON_AddNumberToObject(o, "scope", addr->scope_id);
    cJSON_AddStringToObject(o, "ip", hex);
    cJSON_AddNumberToObject(msg, "port", port);
    cJSON_AddNumberToObject(msg, "timeout", timeout_ms);
    fd = ask(msg, &a);
    if (fd < 0) {
        snprintf(err, errlen, "the background part of P5F does not answer");
        return -1;
    }
    rc = ipc_num(a, "ok") ? fd : ipc_num(a, "pass") ? P2F_NET_PASS : -1;
    snprintf(err, errlen, "%s", ipc_str(a, "error"));
    cJSON_Delete(a);
    if (rc < 0)
        close(fd);
    else
        socket_timeout(fd, timeout_ms);
    return rc;
}

static long net_send(void *ctx, int h, const void *buf, size_t len)
{
    const p2f_net *own = wg_tunnel_net();
    (void)ctx;
    if (h >= LOCAL_HANDLES)
        return own->send(own->ctx, h - LOCAL_HANDLES, buf, len);
    return (long)send(h, buf, len, 0);
}

static long net_recv(void *ctx, int h, void *buf, size_t len)
{
    const p2f_net *own = wg_tunnel_net();
    (void)ctx;
    if (h >= LOCAL_HANDLES)
        return own->recv(own->ctx, h - LOCAL_HANDLES, buf, len);
    return (long)recv(h, buf, len, 0);
}

static void net_close(void *ctx, int h)
{
    const p2f_net *own = wg_tunnel_net();
    (void)ctx;
    if (h >= LOCAL_HANDLES)
        own->close(own->ctx, h - LOCAL_HANDLES);
    else
        close(h);
}

const p2f_net *backend_net(void)
{
    static const p2f_net net = { NULL, net_resolve, net_connect, net_send, net_recv, net_close };
    return cfg_wg[0] ? &net : NULL;
}

int backend_wg_status(char *out, size_t n)
{
    int up;
    if (!backend_in_background())
        return wg_tunnel_status(out, n);
    pthread_mutex_lock(&lock);
    up = wg_up;
    snprintf(out, n, "%s", wg_text);
    pthread_mutex_unlock(&lock);
    return up;
}
