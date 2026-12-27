/*
 * Stress stream.c: several readers that jump about, like the console's
 * installer, and a server whose connections break. The server here is a
 * stand-in for p2f_file_*, whose data is always right, so a piece that does
 * not match was overwritten in its buffer by another thread.
 */
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>

#include "p2f_platform.h"
#include "stream.h"

#define PIECE   (64 * 1024)
#define PIECES  400
#define SIZE    ((int64_t)PIECE * PIECES - 1234)
#define READERS 5
#define SECONDS 6

struct p2f_client { char err[64]; };
struct p2f_file { int unused; };

static atomic_int broken_pieces, wrong_bytes, requests, drops;
static atomic_int quit;

static uint8_t byte_at(int64_t at)
{
    return (uint8_t)((at * 2654435761u) >> 13);
}

/* ---- The server ---------------------------------------------------------- */

static p2f_client *new_client(void) { return calloc(1, sizeof(p2f_client)); }
void p2f_client_free(p2f_client *c) { free(c); }
const char *p2f_last_error(const p2f_client *c) { return c->err; }
int p2f_is_retryable(int err) { return err == P2F_ERR_NET || err == P2F_ERR_CHECKSUM; }
int64_t p2f_file_size(const p2f_file *f) { (void)f; return SIZE; }
int64_t p2f_file_piece_size(const p2f_file *f) { (void)f; return PIECE; }
size_t p2f_file_piece_count(const p2f_file *f) { (void)f; return PIECES; }
void p2f_file_close(p2f_file *f) { free(f); }

int p2f_file_open(p2f_client *c, const char *remote, const p2f_download_opts *opts, p2f_file **out)
{
    (void)c; (void)remote; (void)opts;
    *out = calloc(1, sizeof(p2f_file));
    return P2F_OK;
}

int p2f_file_fetch(p2f_client *c, const p2f_file *f, size_t first, size_t count,
                   uint8_t *const *bufs, int idle, p2f_piece_fn on_piece, void *user)
{
    static _Thread_local unsigned seed;
    size_t i, j, k;
    (void)f; (void)idle;
    if (!seed)
        seed = (unsigned)(uintptr_t)&seed ^ (unsigned)time(NULL);
    for (i = 0; i < count; i++) {
        int64_t at = (int64_t)(first + i) * PIECE;
        size_t size = at + PIECE > SIZE ? (size_t)(SIZE - at) : PIECE;
        for (j = 0; j < size; j += k) {
            k = size - j < 16384 ? size - j : 16384;
            for (size_t b = 0; b < k; b++)
                bufs[i][j + b] = byte_at(at + (int64_t)(j + b));
            usleep((unsigned)rand_r(&seed) % 60);
            if (rand_r(&seed) % 200 == 0) {
                drops++;
                snprintf(c->err, sizeof(c->err), "connection lost");
                return P2F_ERR_NET;
            }
            if (on_piece(user, first + i, k, 0))
                return P2F_ERR_ABORT;
        }
        for (j = 0; j < size; j++)
            if (bufs[i][j] != byte_at(at + (int64_t)j)) {
                broken_pieces++;
                snprintf(c->err, sizeof(c->err), "piece %d failed its hash", (int)(first + i));
                return P2F_ERR_CHECKSUM;
            }
        if (on_piece(user, first + i, 0, 1))
            return P2F_ERR_ABORT;
    }
    return P2F_OK;
}

uint64_t p2f_platform_now_ms(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (uint64_t)t.tv_sec * 1000 + (uint64_t)t.tv_nsec / 1000000;
}
/* A lost connection is tried again after seconds: not here. */
void p2f_platform_sleep_ms(int ms) { usleep((unsigned)ms * 5); }
int p2f_platform_random(void *buf, size_t len) { memset(buf, 7, len); return 0; }

/* ---- The installer ------------------------------------------------------- */

static int port;
static const char *path;

static void *read_some(void *arg)
{
    unsigned seed = (unsigned)(uintptr_t)arg + 1;
    while (!quit) {
        struct sockaddr_in a = { .sin_family = AF_INET, .sin_port = htons((uint16_t)port) };
        char buf[32768];
        /* All near each other, so that they want pieces again. */
        int64_t at = (rand_r(&seed) % 40) * (int64_t)PIECE + rand_r(&seed) % 5000, body = 0;
        int64_t end = at + rand_r(&seed) % (20 * PIECE);
        int fd = socket(AF_INET, SOCK_STREAM, 0), n, i, head = 0;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
            n = snprintf(buf, sizeof(buf), "GET %s HTTP/1.1\r\nConnection: close\r\nRange: bytes=%lld-%lld\r\n\r\n",
                         path, (long long)at, (long long)end);
            if (send(fd, buf, (size_t)n, MSG_NOSIGNAL) == n) {
                requests++;
                while (head < 4 && recv(fd, buf, 1, 0) == 1)  /* the empty line */
                    head = buf[0] == (head & 1 ? '\n' : '\r') ? head + 1 : 0;
                while (!quit && (n = (int)recv(fd, buf, sizeof(buf), 0)) > 0) {
                    for (i = 0; i < n; i++)
                        wrong_bytes += (uint8_t)buf[i] != byte_at(at + body + i);
                    body += n;
                    if (rand_r(&seed) % 60 == 0)
                        break;  /* jump */
                }
            }
        }
        close(fd);
    }
    return NULL;
}

int main(void)
{
    pthread_t th[READERS];
    p2f_download_opts opts;
    stream *s;
    char err[200], *slash;
    int i, bad;

    memset(&opts, 0, sizeof(opts));
    if (stream_open(&s, new_client, "x.pkg", &opts, NULL, err, sizeof(err)) != P2F_OK) {
        printf("FAIL  open: %s\n", err);
        return 1;
    }
    port = atoi(strrchr(stream_url(s), ':') + 1);
    slash = strchr(strrchr(stream_url(s), ':'), '/');
    path = slash;
    for (i = 0; i < READERS; i++)
        pthread_create(&th[i], NULL, read_some, (void *)(intptr_t)i);
    sleep(SECONDS);
    quit = 1;
    for (i = 0; i < READERS; i++)
        pthread_join(th[i], NULL);
    stream_close(s);

    bad = broken_pieces || wrong_bytes || requests < 100 || drops < 10;
    printf("%s  %d requests, %d lost connections: %d pieces overwritten, %d wrong bytes given out\n",
           bad ? "FAIL" : "PASS", requests, drops, broken_pieces, wrong_bytes);
    return bad;
}
