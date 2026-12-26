/* See listener.h. */
#include <errno.h>
#include <poll.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

#include "config.h"
#include "ipc.h"
#include "listener.h"
#include "os.h"

#define THREAD_STACK (512 * 1024)
#define MAX_LISTENERS 2

typedef struct {
    int port, any, max, fd;
    void (*serve)(int fd);
    pthread_mutex_t lock;
    int connections;
    volatile int reopen;   /* the socket is dead */
} listener;

typedef struct {
    listener *l;
    int fd;
} connection;

static listener listeners[MAX_LISTENERS];
static int count;

int start_thread(void *(*fn)(void *), void *arg, pthread_t *th)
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

static int open_socket(const listener *l)
{
    struct sockaddr_in a;
    int one = 1, fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)l->port);
    a.sin_addr.s_addr = htonl(l->any ? INADDR_ANY : INADDR_LOOPBACK);
    setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    if (bind(fd, (struct sockaddr *)&a, sizeof(a)) != 0 || listen(fd, 16) != 0) {
        int why = errno;
        close(fd);
        errno = why;
        return -1;
    }
    return fd;
}

static void leave(listener *l)
{
    pthread_mutex_lock(&l->lock);
    l->connections--;
    pthread_mutex_unlock(&l->lock);
}

static void *run_connection(void *arg)
{
    connection c = *(connection *)arg;
    free(arg);
    c.l->serve(c.fd);
    close(c.fd);
    leave(c.l);
    return NULL;
}

static void take(listener *l, int fd)
{
    connection *c = malloc(sizeof(*c));
    int one = 1, ok;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    pthread_mutex_lock(&l->lock);
    ok = c && l->connections < l->max;
    l->connections += ok;
    pthread_mutex_unlock(&l->lock);
    if (ok) {
        c->l = l;
        c->fd = fd;
        if (start_thread(run_connection, c, NULL) == 0)
            return;
        leave(l);
    }
    free(c);
    close(fd);
}

static void *accept_loop(void *arg)
{
    listener *l = arg;
    for (;;) {
        struct pollfd p = { l->fd, POLLIN, 0 };
        int c, n = l->fd >= 0 ? poll(&p, 1, 1000) : 0;
        if (l->fd < 0 || l->reopen || (n > 0 && !(p.revents & POLLIN))) {
            if (l->fd >= 0) {
                log_line("background: opening port %d again", l->port);
                close(l->fd);
            }
            os_sleep_us(500000);
            l->fd = open_socket(l);
            l->reopen = 0;
            continue;
        }
        if (n <= 0)
            continue;
        if ((c = accept(l->fd, NULL, NULL)) >= 0)
            take(l, c);
        else if (errno != EINTR && errno != ECONNABORTED)
            l->reopen = 1;
    }
    return NULL;
}

int listener_start(int port, int any, int max_connections, void (*serve)(int fd))
{
    listener *l = &listeners[count];
    if (count == MAX_LISTENERS)
        return -1;
    l->port = port;
    l->any = any;
    l->max = max_connections;
    l->serve = serve;
    pthread_mutex_init(&l->lock, NULL);
    if ((l->fd = open_socket(l)) < 0)
        return -1;
    if (start_thread(accept_loop, l, NULL) != 0) {
        close(l->fd);
        return -1;
    }
    count++;
    return 0;
}

void listener_check(void)
{
    int i;
    for (i = 0; i < count; i++) {
        int fd = local_connect(listeners[i].port, 5000);
        if (fd < 0)
            listeners[i].reopen = 1;
        else
            close(fd);
    }
}
