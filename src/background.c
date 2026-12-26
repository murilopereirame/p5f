/*
 * The background part of P5F: a payload without a screen that downloads and
 * installs what is in the queue, also while a game runs or the app is
 * closed. The app starts it (launch.c) and shows what it does (backend.c).
 */
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

#include "engine.h"
#include "ipc.h"
#include "os.h"
#include "p2f_platform.h"
#include "wg_tunnel.h"

#define MAX_CONNECTIONS 32
#define THREAD_STACK    (256 * 1024)
#define PROBE_S         5   /* see check_listener */

static char key[33];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int connections;
static int starting = 1;
static char problem[512];        /* why it cannot work */
static volatile int reopen;      /* the listening socket is dead */

static int start_thread(void *(*fn)(void *), void *arg, pthread_t *th)
{
    pthread_attr_t attr;
    pthread_t t;
    int rc;
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, THREAD_STACK);
    rc = pthread_create(th ? th : &t, &attr, fn, arg);
    pthread_attr_destroy(&attr);
    if (rc == 0 && !th)
        pthread_detach(t);
    return rc;
}

/* ---- Answers ------------------------------------------------------------ */

static void hello(cJSON *out)
{
    cJSON_AddStringToObject(out, "build", ipc_build);
    cJSON_AddStringToObject(out, "stamp", cfg_stamp);
    pthread_mutex_lock(&lock);
    cJSON_AddNumberToObject(out, "starting", starting);
    cJSON_AddStringToObject(out, "error", problem);
    pthread_mutex_unlock(&lock);
}

static void state(cJSON *out)
{
    q_state *s = malloc(sizeof(*s));
    char wg[256];
    cJSON *list;
    int i;

    if (!s)
        return;
    engine_get(s);
    cJSON_AddNumberToObject(out, "active", s->active);
    cJSON_AddNumberToObject(out, "id", s->id);
    cJSON_AddNumberToObject(out, "install", s->install);
    cJSON_AddNumberToObject(out, "retries", s->retries);
    cJSON_AddNumberToObject(out, "expires_in", (double)s->expires_in);
    cJSON_AddNumberToObject(out, "files_done", s->prog.files_done);
    cJSON_AddNumberToObject(out, "files_total", s->prog.files_total);
    cJSON_AddNumberToObject(out, "bytes_done", (double)s->prog.bytes_done);
    cJSON_AddNumberToObject(out, "bytes_total", (double)s->prog.bytes_total);
    cJSON_AddNumberToObject(out, "preparing", s->prog.preparing);
    cJSON_AddNumberToObject(out, "prepare_done", (double)s->prog.prepare_done);
    cJSON_AddNumberToObject(out, "prepare_total", (double)s->prog.prepare_total);
    cJSON_AddStringToObject(out, "name", s->name);
    cJSON_AddStringToObject(out, "status", s->status);
    cJSON_AddNumberToObject(out, "status_kind", s->status_kind);
    list = cJSON_AddArrayToObject(out, "items");
    for (i = 0; i < s->n; i++) {
        const q_item *q = &s->items[i];
        cJSON *o = cJSON_CreateObject();
        cJSON_AddNumberToObject(o, "id", q->id);
        cJSON_AddNumberToObject(o, "state", q->state);
        cJSON_AddNumberToObject(o, "install", q->install);
        cJSON_AddNumberToObject(o, "size", (double)q->size);
        cJSON_AddNumberToObject(o, "done", (double)q->done);
        cJSON_AddNumberToObject(o, "total", (double)q->total);
        cJSON_AddStringToObject(o, "remote", q->remote);
        cJSON_AddStringToObject(o, "note", q->note);
        cJSON_AddItemToArray(list, o);
    }
    free(s);
    if (cfg_wg[0]) {
        cJSON_AddNumberToObject(out, "wg_up", wg_tunnel_status(wg, sizeof(wg)));
        cJSON_AddStringToObject(out, "wg", wg);
    }
}

static void add_addr(cJSON *out, const p2f_addr *a)
{
    char hex[33];
    cJSON *o = cJSON_CreateObject();
    int i;
    for (i = 0; i < 16; i++)
        snprintf(hex + i * 2, 3, "%02x", a->ip[i]);
    cJSON_AddNumberToObject(o, "family", a->family);
    cJSON_AddNumberToObject(o, "scope", a->scope_id);
    cJSON_AddStringToObject(o, "ip", hex);
    cJSON_AddItemToArray(out, o);
}

static void resolve(const cJSON *msg, cJSON *out)
{
    const p2f_net *net = wg_tunnel_net();
    p2f_addr a[8];
    char err[256] = "";
    int i, n = net ? net->resolve(net->ctx, ipc_str(msg, "host"), a, 8, err, sizeof(err)) : P2F_NET_PASS;
    if (n >= 0) {
        cJSON *list = cJSON_AddArrayToObject(out, "addrs");
        for (i = 0; i < n; i++)
            add_addr(list, &a[i]);
    } else {
        cJSON_AddNumberToObject(out, "pass", n == P2F_NET_PASS);
        cJSON_AddStringToObject(out, "error", err);
    }
}

/* ---- Connections through the tunnel -------------------------------------- */

typedef struct {
    int fd, handle;
    volatile int up_done;   /* the app sends nothing more */
} pipe_ends;

static void *pipe_up(void *arg)
{
    pipe_ends *p = arg;
    const p2f_net *net = wg_tunnel_net();
    char buf[16384];
    ssize_t n;
    while ((n = recv(p->fd, buf, sizeof(buf), 0)) > 0 || (n < 0 && errno == EINTR)) {
        ssize_t at = 0;
        while (at < n) {
            long sent = net->send(net->ctx, p->handle, buf + at, (size_t)(n - at));
            if (sent <= 0)
                goto out;
            at += sent;
        }
    }
out:
    p->up_done = 1;
    wg_tunnel_finish(p->handle);  /* the other end closes; that ends pipe_down */
    return NULL;
}

static void pipe_down(pipe_ends *p)
{
    const p2f_net *net = wg_tunnel_net();
    static const size_t size = 65536;
    char *buf = malloc(size);
    while (buf) {
        long n;
        errno = 0;
        n = net->recv(net->ctx, p->handle, buf, size);
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK) && !p->up_done)
            continue;  /* nothing to read for a while: the app has its own limit */
        if (n <= 0 || send_bytes(p->fd, buf, (size_t)n) != 0)
            break;
    }
    free(buf);
}

/* Make the connection that the app asks for, and stay in the middle. */
static void tunnel(int fd, const cJSON *msg)
{
    const p2f_net *net = wg_tunnel_net();
    const cJSON *o = cJSON_GetObjectItemCaseSensitive(msg, "addr");
    const char *hex = ipc_str(o, "ip");
    pipe_ends p = { fd, -1, 0 };
    char err[256] = "";
    cJSON *out = cJSON_CreateObject();
    pthread_t up;
    p2f_addr a;
    int i;

    memset(&a, 0, sizeof(a));
    a.family = (uint8_t)ipc_num(o, "family");
    a.scope_id = (uint32_t)ipc_num(o, "scope");
    for (i = 0; i < 16 && strlen(hex) == 32; i++) {
        char two[3] = { hex[i * 2], hex[i * 2 + 1], '\0' };
        a.ip[i] = (uint8_t)strtoul(two, NULL, 16);
    }
    p.handle = net ? net->connect(net->ctx, &a, (uint16_t)ipc_num(msg, "port"),
                                  (int)ipc_num(msg, "timeout"), err, sizeof(err)) : P2F_NET_PASS;
    cJSON_AddNumberToObject(out, "ok", p.handle >= 0);
    cJSON_AddNumberToObject(out, "pass", p.handle == P2F_NET_PASS);
    cJSON_AddStringToObject(out, "error", err);
    i = ipc_send(fd, out);
    cJSON_Delete(out);
    if (p.handle < 0)
        return;
    if (i == 0 && start_thread(pipe_up, &p, &up) == 0) {
        pipe_down(&p);
        shutdown(fd, SHUT_RDWR);
        pthread_join(up, NULL);
    }
    net->close(net->ctx, p.handle);
}

/* ---- The server ---------------------------------------------------------- */

static void answer(const char *cmd, const cJSON *msg, cJSON *out)
{
    int id = (int)ipc_num(msg, "id");
    if (strcmp(cmd, "hello") == 0)
        hello(out);
    else if (strcmp(cmd, "state") == 0)
        state(out);
    else if (strcmp(cmd, "push") == 0)
        cJSON_AddNumberToObject(out, "ok", engine_push(ipc_str(msg, "remote"),
                                (int64_t)ipc_num(msg, "size"), ipc_num(msg, "install") != 0));
    else if (strcmp(cmd, "toggle") == 0)
        engine_toggle(id);
    else if (strcmp(cmd, "cancel") == 0)
        engine_cancel(id);
    else if (strcmp(cmd, "next") == 0)
        engine_make_next(id);
    else if (strcmp(cmd, "shift") == 0)
        cJSON_AddNumberToObject(out, "index", engine_shift(id, ipc_num(msg, "dir") < 0 ? -1 : 1));
    else if (strcmp(cmd, "clear") == 0)
        engine_clear_done();
    else if (strcmp(cmd, "pause") == 0)
        engine_pause_active();
    else if (strcmp(cmd, "status") == 0)
        engine_status((int)ipc_num(msg, "kind"), ipc_str(msg, "text"));
    else if (strcmp(cmd, "resolve") == 0)
        resolve(msg, out);
}

static void quit(int fd)
{
    cJSON *out = cJSON_CreateObject();
    int ok = engine_freeze() == 0;
    cJSON_AddNumberToObject(out, "ok", ok);
    ipc_send(fd, out);
    cJSON_Delete(out);
    if (ok) {
        log_line("background: ended by the app");
        _exit(0);
    }
}

static void *serve(void *arg)
{
    int fd = (int)(intptr_t)arg, known = 0;
    cJSON *msg;

    socket_timeout(fd, 5000);
    while ((msg = ipc_recv(fd))) {
        const char *cmd = ipc_str(msg, "cmd");
        cJSON *out;
        int rc;
        if (!known) {
            if (strcmp(cmd, "hello") != 0 || strcmp(ipc_str(msg, "key"), key) != 0) {
                cJSON_Delete(msg);
                break;
            }
            known = 1;
            socket_timeout(fd, 0);
        }
        if (strcmp(cmd, "connect") == 0) {
            tunnel(fd, msg);
            cJSON_Delete(msg);
            break;
        }
        if (strcmp(cmd, "quit") == 0) {
            quit(fd);
            cJSON_Delete(msg);
            continue;
        }
        out = cJSON_CreateObject();
        answer(cmd, msg, out);
        rc = ipc_send(fd, out);
        cJSON_Delete(out);
        cJSON_Delete(msg);
        if (rc != 0)
            break;
    }
    close(fd);
    pthread_mutex_lock(&lock);
    connections--;
    pthread_mutex_unlock(&lock);
    return NULL;
}

static int open_listener(void)
{
    struct sockaddr_in a;
    int one = 1, fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons(IPC_PORT);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 16) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void *listener(void *arg)
{
    int fd = (int)(intptr_t)arg, one = 1, ok;
    for (;;) {
        struct pollfd p = { fd, POLLIN, 0 };
        int c, n = fd >= 0 ? poll(&p, 1, 1000) : 0;
        if (fd < 0 || reopen || (n > 0 && !(p.revents & POLLIN))) {
            if (fd >= 0) {
                log_line("background: opening its socket again");
                close(fd);
            }
            os_sleep_us(500000);
            fd = open_listener();
            reopen = 0;
            continue;
        }
        if (n <= 0)
            continue;
        if ((c = accept(fd, NULL, NULL)) < 0) {
            if (errno != EINTR && errno != ECONNABORTED)
                reopen = 1;
            continue;
        }
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
        pthread_mutex_lock(&lock);
        ok = connections < MAX_CONNECTIONS;
        connections += ok;
        pthread_mutex_unlock(&lock);
        if (ok && start_thread(serve, (void *)(intptr_t)c, NULL) != 0) {
            pthread_mutex_lock(&lock);
            connections--;
            pthread_mutex_unlock(&lock);
            ok = 0;
        }
        if (!ok)
            close(c);
    }
    return NULL;
}

/* Rest mode closes listening sockets, and the process does not hear of it:
 * see if a connection still works. */
static void check_listener(void)
{
    int fd = ipc_connect();
    if (fd < 0)
        reopen = 1;
    else
        close(fd);
}

/* ---- Start --------------------------------------------------------------- */

static int make_key(void)
{
    uint8_t rnd[16];
    FILE *f;
    mode_t mask;
    int i;
    if (p2f_platform_random(rnd, sizeof(rnd)) != 0)
        return -1;
    for (i = 0; i < 16; i++)
        snprintf(key + i * 2, 3, "%02x", rnd[i]);
    unlink(KEY_PATH);
    mask = umask(0077);
    f = fopen(KEY_PATH, "w");
    umask(mask);
    if (!f)
        return -1;
    fputs(key, f);
    return fclose(f);
}

/* One copy at a time. A copy of another build, or with older settings,
 * makes place. Returns 0 when this one may go on. */
static int replace_other(void)
{
    cJSON *h;
    int fd, rc = -1;
    if (queue_owner(0) == 0)
        return 0;
    fd = ipc_open(&h);
    if (fd >= 0) {
        if (!ipc_same(h))
            rc = ipc_quit(fd);
        close(fd);
        cJSON_Delete(h);
    }
    return rc == 0 ? queue_owner(5000) : -1;
}

int main(void)
{
    const char *why;
    q_state *s;
    unsigned tick;
    int fd, i, waiting = 0;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    os_background_init();
    if (load_config() != 0) {
        os_notify("P5F: set up the server in " APP_DIR "/config.ini first");
        return 1;
    }
    if (replace_other() != 0) {
        os_notify("P5F already runs");
        return 0;
    }
    mkdir(cfg_dest, 0777);
    fd = make_key() == 0 ? open_listener() : -1;
    if (fd < 0 || start_thread(listener, (void *)(intptr_t)fd, NULL) != 0) {
        os_notify("P5F could not start in the background");
        log_line("background: no local server (errno %d)", errno);
        return 1;
    }
    log_line("P5F " P5F_VERSION " in the background, server %s", cfg_url);

    /* Right after the console started there may be no network yet. */
    while ((why = engine_start())) {
        pthread_mutex_lock(&lock);
        snprintf(problem, sizeof(problem), "%s", why);
        starting = 0;
        pthread_mutex_unlock(&lock);
        while (!strstr(why, "cannot resolve"))
            os_sleep_us(1000000);   /* until the app replaces this copy */
        os_sleep_us(5000000);
    }
    /* Let the tunnel come up, or the app's first look at the server fails. */
    for (i = 0; cfg_wg[0] && i < 50 && wg_tunnel_status(NULL, 0) != 1; i++)
        os_sleep_us(100000);
    pthread_mutex_lock(&lock);
    problem[0] = '\0';
    starting = 0;
    pthread_mutex_unlock(&lock);

    s = malloc(sizeof(*s));
    if (s) {
        char msg[128];
        engine_get(s);
        for (i = 0; i < s->n; i++)
            waiting += s->items[i].state == Q_WAITING || s->items[i].state == Q_ACTIVE;
        if (waiting)
            snprintf(msg, sizeof(msg), "P5F runs in the background, %d in the queue", waiting);
        else
            snprintf(msg, sizeof(msg), "P5F runs in the background");
        os_notify(msg);
    }
    for (tick = 1; ; tick++) {
        os_sleep_us(1000000);
        if (s) {
            engine_get(s);
            if (s->active)
                os_keep_awake();
        }
        if (tick % PROBE_S == 0)
            check_listener();
    }
}
