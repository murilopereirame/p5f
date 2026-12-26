/* See ipc.h. */
#include <errno.h>
#include <fcntl.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <unistd.h>

#include "ipc.h"
#include "os.h"

#ifdef BUILD_ID_H
#include BUILD_ID_H   /* made by the Makefile */
#else
#define BUILD_ID "test"
#endif
const char ipc_build[] = BUILD_ID;

#define MAX_MESSAGE (4 * 1024 * 1024)

void socket_timeout(int fd, int timeout_ms)
{
    struct timeval tv = { timeout_ms / 1000, timeout_ms % 1000 * 1000 };
    setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
    setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
}

int local_connect(int port, int timeout_ms)
{
    struct sockaddr_in a;
    int one = 1, fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socket_timeout(fd, timeout_ms);
    if (connect(fd, (struct sockaddr *)&a, sizeof(a)) != 0) {
        close(fd);
        return -1;
    }
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return fd;
}

int ipc_connect(void)
{
    return local_connect(IPC_PORT, 5000);
}

int send_bytes(int fd, const void *buf, size_t len)
{
    const char *p = buf;
    while (len > 0) {
        ssize_t n = send(fd, p, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

static int recv_bytes(int fd, void *buf, size_t len)
{
    char *p = buf;
    while (len > 0) {
        ssize_t n = recv(fd, p, len, 0);
        if (n < 0 && errno == EINTR)
            continue;
        if (n <= 0)
            return -1;
        p += n;
        len -= (size_t)n;
    }
    return 0;
}

int ipc_send(int fd, const cJSON *msg)
{
    char *text = cJSON_PrintUnformatted(msg);
    uint32_t len;
    uint8_t head[4];
    int rc, i;
    if (!text)
        return -1;
    len = (uint32_t)strlen(text);
    for (i = 0; i < 4; i++)
        head[i] = (uint8_t)(len >> (8 * i));
    rc = send_bytes(fd, head, 4) == 0 && send_bytes(fd, text, len) == 0 ? 0 : -1;
    cJSON_free(text);
    return rc;
}

cJSON *ipc_recv(int fd)
{
    uint8_t head[4];
    uint32_t len;
    cJSON *msg = NULL;
    char *text;
    if (recv_bytes(fd, head, 4) != 0)
        return NULL;
    len = head[0] | (uint32_t)head[1] << 8 | (uint32_t)head[2] << 16 | (uint32_t)head[3] << 24;
    if (len > MAX_MESSAGE || !(text = malloc(len + 1)))
        return NULL;
    if (recv_bytes(fd, text, len) == 0) {
        text[len] = '\0';
        msg = cJSON_Parse(text);
    }
    free(text);
    return msg;
}

cJSON *ipc_call(int fd, cJSON *msg)
{
    cJSON *answer = ipc_send(fd, msg) == 0 ? ipc_recv(fd) : NULL;
    cJSON_Delete(msg);
    return answer;
}

cJSON *ipc_msg(const char *cmd)
{
    cJSON *msg = cJSON_CreateObject();
    cJSON_AddStringToObject(msg, "cmd", cmd);
    return msg;
}

double ipc_num(const cJSON *msg, const char *name)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(msg, name);
    return cJSON_IsNumber(v) ? v->valuedouble : 0;
}

const char *ipc_str(const cJSON *msg, const char *name)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(msg, name);
    return cJSON_IsString(v) ? v->valuestring : "";
}

int ipc_open(cJSON **hello)
{
    char key[64] = "";
    FILE *f = fopen(KEY_PATH, "r");
    cJSON *msg;
    int fd;

    *hello = NULL;
    if (!f)
        return -1;
    if (!fgets(key, sizeof(key), f))
        key[0] = '\0';
    fclose(f);
    if ((fd = ipc_connect()) < 0)
        return -1;
    msg = ipc_msg("hello");
    cJSON_AddStringToObject(msg, "key", key);
    if (!(*hello = ipc_call(fd, msg))) {
        close(fd);
        return -1;
    }
    return fd;
}

int ipc_same(const cJSON *hello)
{
    return strcmp(ipc_str(hello, "build"), ipc_build) == 0 &&
           strcmp(ipc_str(hello, "stamp"), cfg_stamp) == 0;
}

int ipc_quit(int fd)
{
    cJSON *answer = ipc_call(fd, ipc_msg("quit"));
    int i, ok = answer && ipc_num(answer, "ok");
    cJSON_Delete(answer);
    for (i = 0; ok && i < 50; i++) {
        int c = ipc_connect();
        if (c < 0)
            return 0;
        close(c);
        os_sleep_us(100000);
    }
    return -1;
}

int queue_owner(int wait_ms)
{
    static int fd = -1;
    if (fd < 0)
        fd = open(LOCK_PATH, O_RDWR | O_CREAT, 0600);
    if (fd < 0)
        return 0;  /* the folder is not writable: there is no queue file either */
    fcntl(fd, F_SETFD, FD_CLOEXEC);
    while (flock(fd, LOCK_EX | LOCK_NB) != 0) {
        if (errno != EWOULDBLOCK && errno != EINTR)
            return 0;  /* no locks here */
        if (wait_ms <= 0)
            return -1;
        os_sleep_us(100000);
        wait_ms -= 100;
    }
    return 0;
}
