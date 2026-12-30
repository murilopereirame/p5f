/*
 * The queue and its worker: downloads and installs, one at a time. It runs
 * in the background part of P5F, or in the app when there is none.
 */
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config.h"
#include "engine.h"
#include "install.h"
#include "mounts.h"
#include "os.h"
#include "p2f_platform.h"
#include "pkg.h"
#include "power.h"
#include "retry.h"
#include "stream.h"
#include "wg_tunnel.h"

#define QUEUE_PATH  APP_DIR "/queue.txt"
#define AFTER_PATH  APP_DIR "/after.txt"
#define INSTALL_PATH APP_DIR "/install.txt"

/* Seconds since the start (for retry expiry). */
static uint64_t now_s(void)
{
    return os_now_us() / 1000000;
}

/* ---- Download queue ---------------------------------------------------- */

static void set_status(int kind, const char *fmt, ...);

/*
 * The queue is an ordered list of items. The worker always takes the first
 * waiting item. Pause stops a download and keeps its bytes on disk (resume
 * continues it); cancel takes the item out of the queue. Unfinished items
 * are saved to QUEUE_PATH, so a paused item is still there after a restart.
 */
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t wake = PTHREAD_COND_INITIALIZER;

static q_item queue[MAX_QUEUE];
static int q_count, q_next_id = 1;

static struct {
    int active;
    int id;              /* the queue item in progress */
    int install;         /* it is an install */
    char name[512];
    p2f_progress prog;
    retry_log fails;     /* recent failed tries; they expire over time */
    volatile int cancel;
    char status[512];
    int status_kind;
} dl;

/* What to do when the queue is finished. */
static struct {
    after_choice what;
    int worked;          /* an item came to its end since that was chosen */
    uint64_t at;         /* when it happens; 0: the queue is not finished */
    int exits;
    int in_app;
} after;

/* All q_* helpers below run with `lock` held. */

static int q_find(int id)
{
    int i;
    for (i = 0; i < q_count; i++)
        if (queue[i].id == id)
            return i;
    return -1;
}

static int q_first_waiting(void)
{
    int i;
    for (i = 0; i < q_count; i++)
        if (queue[i].state == Q_WAITING)
            return i;
    return -1;
}

static void q_remove_at(int i)
{
    memmove(&queue[i], &queue[i + 1], (size_t)(q_count - i - 1) * sizeof(queue[0]));
    q_count--;
}

/* Move item `from` to position `to`, shifting the items in between. */
static void q_move(int from, int to)
{
    q_item t;
    if (from == to || from < 0 || to < 0 || from >= q_count || to >= q_count)
        return;
    t = queue[from];
    if (from < to)
        memmove(&queue[from], &queue[from + 1], (size_t)(to - from) * sizeof(t));
    else
        memmove(&queue[to + 1], &queue[to], (size_t)(from - to) * sizeof(t));
    queue[to] = t;
}

/* Does it come back paused? A failed install does: it would start again from
 * zero each time the app starts. */
static int saved_paused(const q_item *q)
{
    return q->state == Q_PAUSED || (q->state == Q_FAILED && q->install);
}

static void q_save(void)
{
    FILE *f = fopen(QUEUE_PATH ".tmp", "w");
    int i;
    if (!f)
        return;
    for (i = 0; i < q_count; i++) {
        const q_item *q = &queue[i];
        if (q->state == Q_DONE)
            continue;
        /* An interrupted download comes back as waiting. */
        fprintf(f, "%c%s\t%lld\t%s\n", saved_paused(q) ? 'P' : 'W',
                q->install ? "I" : "", (long long)q->size, q->remote);
    }
    fclose(f);
    rename(QUEUE_PATH ".tmp", QUEUE_PATH);
}

static int q_add(const char *remote, int64_t size, int state, int install)
{
    q_item *q;
    int i;
    for (i = 0; i < q_count; i++) {
        /* Already queued: queueing it again resumes it. */
        if (strcmp(queue[i].remote, remote) == 0 && queue[i].state != Q_DONE) {
            if (queue[i].state == Q_PAUSED || queue[i].state == Q_FAILED)
                queue[i].state = Q_WAITING;
            if (queue[i].state == Q_WAITING)
                queue[i].install = install;
            return 1;
        }
    }
    if (q_count == MAX_QUEUE) {
        /* Full: drop the oldest finished item, if there is one. */
        for (i = 0; i < q_count && queue[i].state != Q_DONE; i++)
            ;
        if (i == q_count)
            return 0;
        q_remove_at(i);
    }
    q = &queue[q_count++];
    memset(q, 0, sizeof(*q));
    q->id = q_next_id++;
    q->state = state;
    q->install = install;
    q->size = size;
    snprintf(q->remote, sizeof(q->remote), "%s", remote);
    return 1;
}

static void q_load(void)
{
    char line[1200];
    FILE *f = fopen(QUEUE_PATH, "r");
    if (!f)
        return;
    while (fgets(line, sizeof(line), f)) {
        char *t1, *t2;
        trim(line);
        t1 = strchr(line, '\t');
        t2 = t1 ? strchr(t1 + 1, '\t') : NULL;
        if (!t2 || !t2[1])
            continue;
        *t2 = '\0';
        q_add(t2 + 1, strtoll(t1 + 1, NULL, 10), line[0] == 'P' ? Q_PAUSED : Q_WAITING,
              line[1] == 'I');
    }
    fclose(f);
}

/* Set, save and start to wait for it. NULL: nothing. */
static void after_set(const after_choice *c)
{
    static const after_choice nothing;
    after.what = c ? *c : nothing;
    after.worked = 0;
    after.at = 0;
    after_save(AFTER_PATH, &after.what);
}

/* ---- Queue actions ---------------------------------------- */

int engine_push(const char *remote, int64_t size, int install)
{
    int ok;
    pthread_mutex_lock(&lock);
    ok = q_add(remote, size, Q_WAITING, install);
    if (ok) {
        q_save();
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&lock);
    return ok;
}

/* Pause a waiting or downloading item; resume a paused or failed one. */
void engine_toggle(int id)
{
    int i, refused = 0;
    pthread_mutex_lock(&lock);
    i = q_find(id);
    if (i >= 0) {
        q_item *q = &queue[i];
        if (q->state == Q_ACTIVE && q->install) {
            refused = 1;  /* it would have to start again from zero */
        } else if (q->state == Q_ACTIVE || q->state == Q_WAITING) {
            if (q->state == Q_ACTIVE && dl.active && dl.id == id) {
                q->done = dl.prog.bytes_done;
                q->total = dl.prog.bytes_total;
                dl.cancel = 1;
            }
            q->state = Q_PAUSED;
        } else if (q->state == Q_PAUSED || q->state == Q_FAILED) {
            q->state = Q_WAITING;
            q->note[0] = '\0';
        }
        q_save();
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&lock);
    if (refused)
        set_status(ST_WARN, "An install cannot be paused (Square in the queue cancels it)");
}

/* Take an item out of the queue (stops it first if it is downloading). */
void engine_cancel(int id)
{
    int i;
    pthread_mutex_lock(&lock);
    i = q_find(id);
    if (i >= 0) {
        if (dl.active && dl.id == id)
            dl.cancel = 1;
        q_remove_at(i);
        q_save();
        /* It was to be started at the end, and is not installed. */
        if (after.what.action == AFTER_ITEM && after.what.item == id && !after.what.title_id[0])
            after_set(NULL);
    }
    pthread_mutex_unlock(&lock);
}

/* Make this item the next one to download. */
void engine_make_next(int id)
{
    int i, w;
    pthread_mutex_lock(&lock);
    i = q_find(id);
    if (i >= 0 && queue[i].state != Q_ACTIVE && queue[i].state != Q_DONE) {
        queue[i].state = Q_WAITING;
        queue[i].note[0] = '\0';
        w = q_first_waiting();
        if (w >= 0 && w < i)
            q_move(i, w);
        q_save();
        pthread_cond_signal(&wake);
    }
    pthread_mutex_unlock(&lock);
}

/* Move an item one place up (-1) or down (+1). Returns its new index. */
int engine_shift(int id, int dir)
{
    int i, j = -1;
    pthread_mutex_lock(&lock);
    i = q_find(id);
    if (i >= 0) {
        j = i + dir;
        if (j < 0 || j >= q_count)
            j = i;
        q_move(i, j);
        q_save();
    }
    pthread_mutex_unlock(&lock);
    return j;
}

/* Remove the finished items from the list. */
void engine_clear_done(void)
{
    int i;
    pthread_mutex_lock(&lock);
    for (i = q_count - 1; i >= 0; i--)
        if (queue[i].state == Q_DONE)
            q_remove_at(i);
    pthread_mutex_unlock(&lock);
}

/* Pause the download in progress (Square in the file list). */
void engine_pause_active(void)
{
    int id;
    pthread_mutex_lock(&lock);
    id = dl.active ? dl.id : 0;
    pthread_mutex_unlock(&lock);
    if (id)
        engine_toggle(id);
}

int engine_after(int action, int item, const char *title_id, const char *name)
{
    after_choice c;
    int i, ok = action >= AFTER_NOTHING && action < AFTER_COUNT;

    memset(&c, 0, sizeof(c));
    c.action = action;
    if (action == AFTER_APP) {
        ok = after_good_title(title_id);
        snprintf(c.title_id, sizeof(c.title_id), "%.9s", title_id);
        after_set_name(&c, name[0] ? name : title_id);
    }
    pthread_mutex_lock(&lock);
    if (action == AFTER_ITEM) {
        i = q_find(item);
        ok = i >= 0 && queue[i].install && queue[i].state != Q_FAILED;
        if (ok) {
            const char *slash = strrchr(queue[i].remote, '/');
            c.item = item;
            snprintf(c.remote, sizeof(c.remote), "%s", queue[i].remote);
            after_set_name(&c, name[0] ? name : slash ? slash + 1 : c.remote);
            if (queue[i].state == Q_DONE)
                snprintf(c.title_id, sizeof(c.title_id), "%s", queue[i].title_id);
        }
    }
    if (ok)
        after_set(&c);
    pthread_mutex_unlock(&lock);
    return ok;
}

/* ---- Download worker -------------------------------------------------- */

static void set_status(int kind, const char *fmt, ...)
{
    va_list ap;
    pthread_mutex_lock(&lock);
    va_start(ap, fmt);
    vsnprintf(dl.status, sizeof(dl.status), fmt, ap);
    va_end(ap);
    dl.status_kind = kind;
    pthread_mutex_unlock(&lock);
}

static int on_progress(const p2f_progress *p, void *user)
{
    (void)user;
    pthread_mutex_lock(&lock);
    dl.prog = *p;
    dl.prog.current = NULL;  /* do not keep a pointer into the library */
    pthread_mutex_unlock(&lock);
    return dl.cancel;
}

/* Back off 2, 4, 8 ... 30 s after failed try n; pause or cancel stops it. */
static void back_off(int n)
{
    int s = 2 << (n - 1), k;
    if (s > 30)
        s = 30;
    for (k = 0; k < s * 10 && !dl.cancel; k++)
        os_sleep_us(100000);
}

/* Note a failed try. Returns how many count now. */
static int count_failure(const char *remote, const char *why)
{
    int n;
    pthread_mutex_lock(&lock);
    n = retry_fail(&dl.fails, now_s(), cfg_retry_expire);
    pthread_mutex_unlock(&lock);
    if (n <= MAX_TRIES)
        log_error("retry %d/%d for %s: %s", n, MAX_TRIES, remote, why);
    if (n < MAX_TRIES)
        set_status(ST_INFO, "Retry %d/%d: %s", n, MAX_TRIES, why);
    return n;
}

/*
 * Each failed try counts for cfg_retry_expire seconds and then expires, so
 * a long download that fails now and then keeps going, while one that fails
 * MAX_TRIES times within that time gives up.
 */
static int download_item(p2f_client *c, const char *remote, char *why, size_t whylen)
{
    /* prepare_timeout_ms 0: wait for the server as long as it takes. */
    p2f_download_opts opts = { on_progress, NULL, 1, 30000, 0 };
    int rc, n;

    opts.connections = cfg_connections;

    for (;;) {
        rc = p2f_download_path(c, remote, cfg_dest, &opts, NULL, 0);
        snprintf(why, whylen, "%s", p2f_last_error(c));
        if (rc == P2F_OK || rc == P2F_ERR_ABORT || !p2f_is_retryable(rc))
            return rc;
        n = count_failure(remote, why);
        if (n >= MAX_TRIES)
            return rc;
        back_off(n);
        if (dl.cancel)
            return P2F_ERR_ABORT;
    }
}

/* ---- Streamed install --------------------------------------------------- */

/*
 * Install a .pkg while it downloads: stream.c serves the file on this
 * console and the console's installer (install.h) reads it from there. The
 * package itself is never saved, so only the installed game takes space.
 */
#define INSTALL_SILENT_MS 180000   /* the console says nothing and reads nothing */
#define INSTALL_STUCK_MS  1800000  /* it says it works on it, but nothing moves */
#define INSTALL_LATER 1            /* let the packages behind it go first */
#define INSTALL_NOT_RESUMED 2      /* the console did not go on with it */
#define RESUME_HINT_MS    20000    /* tell the user how to make it go on */
#define RESUME_MS         600000   /* then start it again */
#define OUTAGE_MS         3600000  /* without a byte from the server */

/*
 * The install in progress, in INSTALL_PATH. The console keeps what it has
 * when this program ends (a crash, a restart of the PS5), and reads on when
 * the package is at the same address again.
 */
typedef struct {
    char content_id[48];
    uint64_t size, sent;     /* about how far it was */
    stream_address address;
    char remote[1024];
} saved_install;

static void install_save(const saved_install *v)
{
    FILE *f = fopen(INSTALL_PATH ".new", "w");
    int ok;
    if (!f)
        return;
    ok = fprintf(f, "%s\t%llu\t%llu\t%d\t%s\t%s\n", v->content_id, (unsigned long long)v->size,
                 (unsigned long long)v->sent, v->address.port, v->address.path, v->remote) > 0;
    if (fclose(f) == 0 && ok)
        rename(INSTALL_PATH ".new", INSTALL_PATH);
}

/* Is there one for this file? */
static int install_saved(const char *remote, saved_install *v)
{
    unsigned long long size, sent;
    FILE *f = fopen(INSTALL_PATH, "r");
    int n;
    memset(v, 0, sizeof(*v));
    if (!f)
        return 0;
    n = fscanf(f, "%47[^\t]\t%llu\t%llu\t%d\t%63[^\t]\t%1023[^\n]", v->content_id, &size, &sent,
               &v->address.port, v->address.path, v->remote);
    fclose(f);
    if (n != 6 || strcmp(v->remote, remote) != 0 || v->address.port < 1 ||
        v->address.port > 65535 || v->address.path[0] != '/' || sent > size)
        return 0;
    v->size = size;
    v->sent = sent;
    return 1;
}

static p2f_client *stream_client(void)
{
    return new_client(15000, wg_tunnel_net());
}

static int cancelled(void)
{
    return dl.cancel;
}

static stream *pkg_stream;  /* what read_pkg reads from */

static int read_pkg(void *user, uint64_t off, void *buf, size_t len)
{
    (void)user;
    return stream_read(pkg_stream, off, buf, len, cancelled);
}

/* Is another package waiting behind this one? */
static int installs_waiting(void)
{
    int i, n = 0;
    pthread_mutex_lock(&lock);
    for (i = 0; i < q_count; i++)
        n += queue[i].state == Q_WAITING && queue[i].install;
    pthread_mutex_unlock(&lock);
    return n;
}

/* before: what the console had when this program started. */
static void show_stream(const stream_stats *st, uint64_t before)
{
    uint64_t done = before + st->sent;
    pthread_mutex_lock(&lock);
    memset(&dl.prog, 0, sizeof(dl.prog));
    dl.prog.files_total = 1;
    dl.prog.bytes_total = st->size;
    /* The installer reads a few parts twice. */
    dl.prog.bytes_done = done < st->size ? done : st->size;
    pthread_mutex_unlock(&lock);
}

/* Feed the installer until it is done. resumed: it was started before, and
 * has to go on by itself. */
static int follow_install(stream *s, saved_install *v, int resumed, char *why, size_t whylen)
{
    stream_stats st;
    const char *remote = v->remote;
    uint64_t before = resumed ? v->sent : 0, first, fetched = 0;
    uint64_t began = p2f_platform_now_ms(), moved = began, answered = began, saved = began;
    uint64_t sent = 0, polled = 0, still, ms;
    unsigned failures = 0;
    int state = INSTALL_UNKNOWN, finishing = 0, hinted = 0, all;

    stream_get_stats(s, &st);
    first = st.sent;

    for (;;) {
        os_sleep_us(200000);
        if (dl.cancel)
            return P2F_ERR_ABORT;
        stream_get_stats(s, &st);
        show_stream(&st, before);
        ms = p2f_platform_now_ms();
        if (st.fetched != fetched || !st.waiting)
            answered = ms;
        fetched = st.fetched;
        if (st.sent != sent && ms - saved >= 5000) {
            saved = ms;
            v->sent = before + st.sent < st.size ? before + st.sent : st.size;
            install_save(v);
        }
        if (st.fatal) {
            snprintf(why, whylen, "%s", st.error);
            return P2F_ERR_HTTP;
        }
        if (st.failures != failures) {
            failures = st.failures;
            snprintf(why, whylen, "%s", st.error);
            if (count_failure(remote, st.error) >= MAX_TRIES) {
                /* Giving up would throw away what is installed so far. */
                if (before + st.sent == 0 || ms - answered > OUTAGE_MS)
                    return P2F_ERR_NET;
                set_status(ST_INFO, "The install waits for the server: %s", st.error);
            }
        }
        /* Waiting for our server is not the installer's fault. */
        if (st.sent != sent || st.waiting)
            moved = ms;
        sent = st.sent;
        all = before + sent >= st.size;
        if (all && !finishing) {
            finishing = 1;
            set_status(ST_INFO, "The PS5 finishes the install...");
        }

        if (ms - polled < 1000)
            continue;
        polled = ms;
        state = install_poll(all, why, whylen);
        if (state == INSTALL_DONE)
            return P2F_OK;
        if (state == INSTALL_FAILED)
            return resumed && sent == first ? INSTALL_NOT_RESUMED : P2F_ERR_IO;
        if (resumed && sent == first && !st.waiting) {
            if (!hinted && ms - began > RESUME_HINT_MS) {
                hinted = 1;
                set_status(ST_INFO, "Resume the game in the PS5's own list of downloads");
                os_notify("P5F: to go on with the install, resume the game in the PS5's list of downloads");
            }
            if (ms - began > RESUME_MS)
                return INSTALL_NOT_RESUMED;
            continue;
        }
        still = polled > moved ? polled - moved : 0;
        if (still < (state == INSTALL_RUNNING ? INSTALL_STUCK_MS : INSTALL_SILENT_MS))
            continue;
        if (all)
            snprintf(why, whylen, "the PS5 took it all but did not confirm the install; "
                                  "look for it on the home screen");
        else
            snprintf(why, whylen, "the PS5 installer stopped reading");
        return P2F_ERR_IO;
    }
}

/* Remember what the item in progress installs. */
static void note_title(const pkg_info *pkg)
{
    char id[10];
    int i;
    pkg_title_id(pkg, id);
    pthread_mutex_lock(&lock);
    i = q_find(dl.id);
    if (i >= 0 && after_good_title(id))
        snprintf(queue[i].title_id, sizeof(queue[i].title_id), "%s", id);
    pthread_mutex_unlock(&lock);
}

static int install_item(const char *remote, int deferred, char *why, size_t whylen)
{
    p2f_download_opts opts = { on_progress, NULL, 1, 30000, 0 };
    const char *name = strrchr(remote, '/') ? strrchr(remote, '/') + 1 : remote;
    stream_stats st;
    saved_install v;
    stream_address address;
    pkg_info pkg;
    stream *s = NULL;
    int rc, n, resumed = install_saved(remote, &v);

    for (;;) {
        rc = stream_open(&s, stream_client, remote, &opts, resumed ? &v.address : NULL, why, whylen);
        if (rc == P2F_OK)
            break;
        if (rc == P2F_ERR_ABORT || !p2f_is_retryable(rc))
            return rc;
        n = count_failure(remote, why);
        if (n >= MAX_TRIES)
            return rc;
        back_off(n);
        if (dl.cancel)
            return P2F_ERR_ABORT;
    }
    stream_get_stats(s, &st);
    stream_get_address(s, &address);
    show_stream(&st, resumed ? v.sent : 0);

    pkg_stream = s;
    if (pkg_read_info(read_pkg, NULL, st.size, &pkg, why, whylen) != 0) {
        stream_get_stats(s, &st);
        if (!why[0])
            snprintf(why, whylen, "%s", st.error);
        rc = dl.cancel ? P2F_ERR_ABORT : P2F_ERR_PROTO;
    } else if (pkg.kind != PKG_GAME && !deferred && installs_waiting()) {
        /* An update or DLC needs its game, which may be behind it. */
        rc = INSTALL_LATER;
    } else {
        log_line("install %s: %s, %s %s", remote, pkg.content_id, pkg.ps5 ? "PS5" : "PS4",
                 pkg.kind == PKG_GAME ? "game" : pkg.kind == PKG_PATCH ? "update" : "DLC");
        set_status(ST_INFO, "Installing: %s", name);
        note_title(&pkg);
        rc = INSTALL_NOT_RESUMED;
        if (resumed) {
            char state[200] = "the package or its address changed";
            resumed = v.size == st.size && strcmp(v.content_id, pkg.content_id) == 0 &&
                      v.address.port == address.port && strcmp(v.address.path, address.path) == 0 &&
                      install_resume(&pkg, state, sizeof(state)) == 0;
            log_line("%s %s from %d%% (%s)", resumed ? "go on with" : "cannot go on with", remote,
                     v.size ? (int)(v.sent * 100 / v.size) : 0, state);
            if (resumed) {
                rc = follow_install(s, &v, 1, why, whylen);
                if (rc != P2F_OK)
                    install_cancel();
                if (rc == INSTALL_NOT_RESUMED) {
                    log_error("the PS5 did not go on, starting again: %s", remote);
                    why[0] = '\0';
                }
            }
        }
        if (rc == INSTALL_NOT_RESUMED) {
            memset(&v, 0, sizeof(v));
            snprintf(v.content_id, sizeof(v.content_id), "%s", pkg.content_id);
            snprintf(v.remote, sizeof(v.remote), "%s", remote);
            v.size = st.size;
            v.address = address;
            if (install_start(stream_url(s), &pkg, name, cancelled, why, whylen) != 0) {
                rc = dl.cancel ? P2F_ERR_ABORT : P2F_ERR_IO;
            } else {
                install_save(&v);
                rc = follow_install(s, &v, 0, why, whylen);
                if (rc != P2F_OK)
                    install_cancel();
            }
        }
        remove(INSTALL_PATH);
    }
    stream_close(s);
    return rc;
}

/* ---- Worker ------------------------------------------------------------- */

static void *worker(void *arg)
{
    p2f_client *c;
    (void)arg;

    c = new_client(15000, wg_tunnel_net());
    if (!c) {
        set_status(ST_ERROR, "Bad url in config.ini (use http:// or https://)");
        return NULL;
    }

    for (;;) {
        char remote[1024];
        char why[512];
        int rc, id, i, state = -1, install, deferred;

        pthread_mutex_lock(&lock);
        while ((i = q_first_waiting()) < 0)
            pthread_cond_wait(&wake, &lock);
        queue[i].state = Q_ACTIVE;
        id = queue[i].id;
        snprintf(remote, sizeof(remote), "%s", queue[i].remote);
        install = queue[i].install;
        deferred = queue[i].deferred;
        dl.active = 1;
        dl.install = install;
        dl.id = id;
        dl.cancel = 0;
        retry_reset(&dl.fails);
        memset(&dl.prog, 0, sizeof(dl.prog));
        snprintf(dl.name, sizeof(dl.name), "%s", remote);
        pthread_mutex_unlock(&lock);

        log_line("start %s", remote);
        why[0] = '\0';
        if (install)
            rc = install_item(remote, deferred, why, sizeof(why));
        else
            rc = download_item(c, remote, why, sizeof(why));

        /* Record the result on the item, if it is still in the queue. */
        pthread_mutex_lock(&lock);
        i = q_find(id);
        if (i >= 0) {
            q_item *q = &queue[i];
            if (rc == INSTALL_LATER) {
                q->state = Q_WAITING;
                q->deferred = 1;
                q_move(i, q_count - 1);
            } else if (rc == P2F_OK) {
                q->state = Q_DONE;
                q->done = q->total = dl.prog.bytes_total;
                after.worked = 1;
                if (after.what.action == AFTER_ITEM && after.what.item == id) {
                    snprintf(after.what.title_id, sizeof(after.what.title_id), "%s", q->title_id);
                    after_save(AFTER_PATH, &after.what);
                }
            } else if (rc == P2F_ERR_ABORT) {
                /* Paused from the UI (or resumed again already). */
                if (q->state == Q_ACTIVE)
                    q->state = Q_PAUSED;
                q->done = dl.prog.bytes_done;
                q->total = dl.prog.bytes_total;
            } else {
                q->state = Q_FAILED;
                after.worked = 1;
                q->done = dl.prog.bytes_done;
                q->total = dl.prog.bytes_total;
                snprintf(q->note, sizeof(q->note), "%s", why);
            }
            state = queue[q_find(id)].state;
            q_save();
        }
        dl.active = 0;
        dl.id = 0;
        pthread_mutex_unlock(&lock);

        if (rc == P2F_OK) {
            char msg[1100];
            snprintf(msg, sizeof(msg), "%s: %s", install ? "Installed" : "Downloaded", path_text(remote));
            set_status(ST_OK, "%s", msg);
            os_notify(msg);
            log_line("done %s", remote);
        } else if (rc == INSTALL_LATER) {
            set_status(ST_INFO, "Later, after the games: %s", path_text(remote));
            log_line("later %s", remote);
        } else if (rc == P2F_ERR_ABORT) {
            if (i < 0) {
                set_status(ST_INFO, "Cancelled: %s", path_text(remote));
                log_line("cancelled %s", remote);
            } else {
                set_status(ST_INFO, "%s: %s", state == Q_PAUSED ? "Paused" : "Resuming", path_text(remote));
                log_line("paused %s", remote);
            }
        } else {
            char msg[1300];
            snprintf(msg, sizeof(msg), "Failed: %s - %s", path_text(remote), why);
            set_status(ST_ERROR, "%s", msg);
            os_notify(msg);
            log_error("%s", msg);
        }
    }
    return NULL;
}

/* ---- When the queue is finished ------------------------------------------ */

/* Nothing is left to do. A paused item is; a failed one is not. */
static int queue_finished(void)
{
    int i;
    for (i = 0; i < q_count; i++)
        if (queue[i].state != Q_DONE && queue[i].state != Q_FAILED)
            return 0;
    return !dl.active;
}

static void tell(int kind, const char *text)
{
    set_status(kind, "%s", text);
    os_notify(text);
    log_line("finished: %s", text);
}

/* Ask the app to close. */
static void close_app(void)
{
    pthread_mutex_lock(&lock);
    after.exits++;
    pthread_mutex_unlock(&lock);
}

static void launch(const after_choice *c)
{
    char why[200], msg[500];
    int i;

    if (!after.in_app) {
        /* P5F makes place. What is open then is a game, with progress that
         * may not be saved: leave it. */
        close_app();
        for (i = 0; i < 50 && power_app_open(); i++)
            os_sleep_us(200000);
        if (i == 50) {
            snprintf(msg, sizeof(msg), "%s was not started: another game or app is open", c->name);
            tell(ST_WARN, msg);
            return;
        }
    }
    if (power_launch(c->title_id, why, sizeof(why)) != 0) {
        snprintf(msg, sizeof(msg), "%s was not started: %s", c->name, why);
        tell(ST_ERROR, msg);
        return;
    }
    snprintf(msg, sizeof(msg), "Started %s", c->name);
    set_status(ST_OK, "%s", msg);
    log_line("finished: %s", msg);
    if (after.in_app)
        close_app();
}

static void do_after(const after_choice *c)
{
    char why[200], msg[300];
    int what = c->action == AFTER_REST ? POWER_REST : c->action == AFTER_OFF ? POWER_OFF : POWER_RESTART;

    log_line("finished: do %d %s", c->action, c->title_id);
    if (c->action == AFTER_EXIT) {
        close_app();
    } else if (c->action == AFTER_APP || c->action == AFTER_ITEM) {
        launch(c);
    } else if (power_set(what, why, sizeof(why)) != 0) {
        snprintf(msg, sizeof(msg), "The PS5 did not %s: %s", what == POWER_REST ? "enter rest mode" :
                 what == POWER_OFF ? "turn off" : "restart", why);
        tell(ST_ERROR, msg);
    }
}

/* Waits for the end of the queue. What was chosen happens once. */
static void *finisher(void *arg)
{
    (void)arg;
    for (;;) {
        after_choice c;
        char msg[300], text[200];
        int go = 0, begin = 0, counting;

        os_sleep_us(200000);
        pthread_mutex_lock(&lock);
        c = after.what;
        if (c.action == AFTER_NOTHING || !after.worked || !queue_finished()) {
            after.at = 0;   /* also when something was added in time */
        } else if (c.action == AFTER_ITEM && !c.title_id[0]) {
            after_set(NULL);
            pthread_mutex_unlock(&lock);
            snprintf(msg, sizeof(msg), "%s was not installed, so nothing is started", c.name);
            tell(ST_WARN, msg);
            continue;
        } else if (!after.at) {
            after.at = os_now_us() + AFTER_DELAY * (uint64_t)1000000;
            begin = 1;
        } else if (os_now_us() >= after.at) {
            after_set(NULL);   /* first: it must not happen again at the next start */
            go = 1;
        }
        counting = after.at != 0;
        pthread_mutex_unlock(&lock);

        if (counting)
            os_keep_awake();
        if (begin) {
            after_sentence(&c, "P5F", "PS5", text, sizeof(text));
            snprintf(msg, sizeof(msg), "The queue is finished. %s in %d seconds.", text, AFTER_DELAY);
            tell(ST_INFO, msg);
        }
        if (go)
            do_after(&c);
    }
    return NULL;
}

static void after_restore(void)
{
    int i;
    after_load(AFTER_PATH, &after.what);
    if (after.what.action != AFTER_ITEM || after.what.title_id[0])
        return;
    for (i = 0; i < q_count; i++)
        if (queue[i].install && strcmp(queue[i].remote, after.what.remote) == 0)
            after.what.item = queue[i].id;
    if (!after.what.item)
        after_set(NULL);
}

/* ---- For the app -------------------------------------------------------- */

const char *engine_start(int in_app)
{
    static char why[512];
    pthread_attr_t attr;
    pthread_t th;
    int rc;

    if (cfg_dns[0] && p2f_set_dns_server(cfg_dns) != P2F_OK)
        return "The dns value in config.ini is not valid. "
               "Use an IPv4 address, for example dns = 1.1.1.1";
    if (cfg_wg[0]) {
        char err[400];
        if (wg_tunnel_start(cfg_wg, err, sizeof(err)) != 0) {
            log_error("wireguard: %s", err);
            snprintf(why, sizeof(why), "WireGuard could not start: %s", err);
            return why;
        }
        log_line("wireguard: started (%s)", cfg_wg);
    }
    pthread_mutex_lock(&lock);
    q_load();
    after_restore();
    after.in_app = in_app;
    pthread_mutex_unlock(&lock);
    /* TLS and path buffers need more than a small default stack. */
    pthread_attr_init(&attr);
    pthread_attr_setstacksize(&attr, 1024 * 1024);
    rc = pthread_create(&th, &attr, worker, NULL);
    if (rc == 0)
        rc = pthread_create(&th, &attr, finisher, NULL);
    pthread_attr_destroy(&attr);
    return rc == 0 ? NULL : "The download thread could not start. Restart the PS5.";
}

void engine_get(q_state *out)
{
    pthread_mutex_lock(&lock);
    out->active = dl.active;
    out->install = dl.install;
    out->id = dl.id;
    out->retries = retry_count(&dl.fails, now_s(), cfg_retry_expire);
    out->expires_in = retry_next_expiry(&dl.fails, now_s(), cfg_retry_expire);
    out->prog = dl.prog;
    snprintf(out->name, sizeof(out->name), "%s", dl.name);
    snprintf(out->status, sizeof(out->status), "%s", dl.status);
    out->status_kind = dl.status_kind;
    out->after = after.what;
    out->after_in = after.at > os_now_us() ? (int)((after.at - os_now_us() + 999999) / 1000000) : after.at != 0;
    out->exits = after.exits;
    out->n = q_count;
    memcpy(out->items, queue, (size_t)q_count * sizeof(queue[0]));
    pthread_mutex_unlock(&lock);
}

void engine_status(int kind, const char *text)
{
    set_status(kind, "%s", text);
}

int engine_freeze(void)
{
    pthread_mutex_lock(&lock);
    if (dl.active && dl.install) {
        pthread_mutex_unlock(&lock);
        return -1;
    }
    q_save();
    return 0;  /* and keep the lock */
}
