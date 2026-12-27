/*
 * The background part of P5F: a payload without a screen that downloads and
 * installs what is in the queue, also while a game runs or the app is
 * closed. The app starts it (launch.c) and shows what it does (backend.c).
 */
#include <errno.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <ucontext.h>
#include <unistd.h>

#include "commands.h"
#include "engine.h"
#include "ipc.h"
#include "listener.h"
#include "os.h"
#include "p2f_platform.h"
#include "web.h"
#include "wg_tunnel.h"

#define MAX_CONNECTIONS 32
#define PROBE_S         5   /* see listener_check */

int main(void);

static char key[33];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static int starting = 1;
static char problem[512];        /* why it cannot work */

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
    if (strcmp(cmd, "hello") == 0)
        hello(out);
    else if (strcmp(cmd, "state") == 0)
        commands_state(out);
    else if (strcmp(cmd, "resolve") == 0)
        resolve(msg, out);
    else
        commands_run(cmd, msg, out);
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

static void serve(int fd)
{
    int known = 0;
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
}

/* ---- Crashes ------------------------------------------------------------- */

/* Leave a line in the log: nobody sees a payload crash. The offset is from
 * main, for `nm` and `addr2line` on the ELF of the same build. */
static void crashed(int sig, siginfo_t *info, void *context)
{
    const ucontext_t *uc = context;
    char line[220];
    size_t used;
    int fd = !log_on(LOG_ERROR) ? -1 : open(APP_DIR "/p5f.log", O_WRONLY | O_APPEND), n;
#if defined(__linux__)
    uintptr_t at = (uintptr_t)uc->uc_mcontext.gregs[REG_RIP];
#else
    uintptr_t at = (uintptr_t)uc->uc_mcontext.mc_rip;
#endif
    log_prefix(LOG_ERROR, line, sizeof(line));
    used = strlen(line);
    n = (int)used + snprintf(line + used, sizeof(line) - used, "background: crashed, signal %d at main%+lld, address %p\n", sig,
                 (long long)at - (long long)(uintptr_t)main, info->si_addr);
    if (fd >= 0 && write(fd, line, (size_t)n) == n)
        close(fd);
    signal(sig, SIG_DFL);
    raise(sig);
}

static void log_crashes(void)
{
    static const int signals[] = { SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT };
    struct sigaction sa;
    size_t i;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = crashed;
    sa.sa_flags = SA_SIGINFO;
    for (i = 0; i < sizeof(signals) / sizeof(*signals); i++)
        sigaction(signals[i], &sa, NULL);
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
    int i, waiting = 0;

    signal(SIGPIPE, SIG_IGN);
    signal(SIGHUP, SIG_IGN);
    log_crashes();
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
    if (make_key() != 0 || listener_start(IPC_PORT, 0, MAX_CONNECTIONS, serve) != 0) {
        os_notify("P5F could not start in the background");
        log_error("background: no local server (errno %d)", errno);
        return 1;
    }
    web_start();
    log_line("P5F " P5F_VERSION " in the background, server %s", cfg_url);

    /* Right after the console started there may be no network yet. */
    while ((why = engine_start(0))) {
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
        char msg[300], url[64];
        engine_get(s);
        for (i = 0; i < s->n; i++)
            waiting += s->items[i].state == Q_WAITING || s->items[i].state == Q_ACTIVE;
        if (waiting)
            snprintf(msg, sizeof(msg), "P5F runs in the background, %d in the queue", waiting);
        else
            snprintf(msg, sizeof(msg), "P5F runs in the background");
        if (web_url(url, sizeof(url)) == 0)
            snprintf(msg + strlen(msg), sizeof(msg) - strlen(msg), "\nManage it at %s", url);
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
            listener_check();
    }
}
