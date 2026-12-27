/*
 * The queue and its worker: downloads and installs, one at a time. It runs
 * in the background part of P5F, or in the app when there is none. The app
 * uses it through backend.h.
 */
#ifndef ENGINE_H
#define ENGINE_H

#include <stdint.h>

#include "after.h"
#include "p2f.h"

#define MAX_QUEUE   64
#define MAX_TRIES   8      /* failures counted at once before giving up */

enum { Q_WAITING, Q_ACTIVE, Q_PAUSED, Q_DONE, Q_FAILED };

typedef struct {
    int id;
    int state;
    int install;         /* install the .pkg as it comes; do not save it */
    int deferred;        /* it let other packages go first, once */
    int64_t size;        /* from the listing; -1 for a folder or unknown */
    uint64_t done;       /* bytes at the last pause / finish */
    uint64_t total;
    char remote[1024];
    char title_id[10];   /* of the package, once its install began */
    char note[160];      /* why it failed */
} q_item;

/* What the status line is about. */
enum { ST_INFO, ST_OK, ST_WARN, ST_ERROR };

/* Everything there is to show. */
typedef struct {
    int active;            /* a transfer runs: */
    int id;                /* the queue item */
    int install;           /* it is an install */
    int retries;           /* failed tries that count now */
    uint64_t expires_in;   /* seconds until the oldest of them expires */
    p2f_progress prog;
    char name[512];        /* the remote path */
    char status[512];      /* the last message */
    int status_kind;
    after_choice after;    /* what to do when the queue is finished */
    int after_in;          /* seconds until that happens; 0: not yet */
    int exits;             /* goes up when the app has to close */
    int n;
    q_item items[MAX_QUEUE];
} q_state;

/* Start the tunnel (if set), load the saved queue and start working. The
 * config must be loaded. in_app: this is the app, not the background part.
 * Returns NULL, or what is wrong. */
const char *engine_start(int in_app);

void engine_get(q_state *out);

/* Queue a file, a folder (size -1), or a .pkg to install. Returns 0 when the
 * queue is full. */
int engine_push(const char *remote, int64_t size, int install);
/* Pause a waiting or downloading item; resume a paused or failed one. */
void engine_toggle(int id);
/* Take an item out of the queue (stops it first if it is downloading). */
void engine_cancel(int id);
/* Make this item the next one to download. */
void engine_make_next(int id);
/* Move an item one place up (-1) or down (+1). Returns its new index. */
int engine_shift(int id, int dir);
/* Remove the finished items from the list. */
void engine_clear_done(void);
/* Pause the download in progress. */
void engine_pause_active(void);
/* Choose what to do, once, when the queue is finished (AFTER_*). item: for
 * AFTER_ITEM, an install in the queue. title_id: for AFTER_APP. name: of what
 * starts. Returns 0 if that cannot be chosen. */
int engine_after(int action, int item, const char *title_id, const char *name);
void engine_status(int kind, const char *text);

/* Stop for good, before the process ends: nothing changes the queue or its
 * file after this. Returns -1, and goes on, during an install: that could
 * not continue. */
int engine_freeze(void);

#endif
