/*
 * install.h on the PS5: libSceAppInstUtil.
 *
 * The SDK has no header for it. The functions and the layout of what they
 * read and write are as other PS5 homebrew uses them (ps5upload,
 * ShadowMountPlus, Debrid Manager); not from any documentation.
 *
 * The library is loaded when it is first needed, not linked: an app that is
 * linked to it does not start on newer firmware.
 */
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/param.h>
#include <sys/mount.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "install.h"
#include "os.h"

int sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                             unsigned flags, void *opt, int *res);

/* What to install. All 0x70 bytes are read: the unused ones must be 0. */
typedef struct {
    const char *uri, *ex_uri, *scenario_id, *content_id, *name, *icon;
    uint64_t zero[8];
} install_request;
_Static_assert(sizeof(install_request) == 0x70, "install_request");

typedef struct {
    char content_id[48];
    int32_t type, platform;
    uint8_t spare[0x40];
} install_answer;

typedef struct {
    char state[16];        /* "none", "playable", "completed", "error", ... */
    char source[8];
    uint32_t seconds_left;
    uint64_t downloaded;
    uint64_t first_part;
    uint64_t total;
    uint8_t unknown[0x68];
    int32_t error;         /* 0xa0 */
    uint8_t unknown2[0x21c];
    int32_t copy_percent;  /* 0x2c0 */
    uint8_t copy_only;
    uint8_t spare[0x13b];
} install_state;
_Static_assert(__builtin_offsetof(install_state, downloaded) == 0x20, "downloaded");
_Static_assert(__builtin_offsetof(install_state, total) == 0x30, "total");
_Static_assert(__builtin_offsetof(install_state, error) == 0xa0, "error");
_Static_assert(__builtin_offsetof(install_state, copy_percent) == 0x2c0, "copy_percent");

static int (*util_install)(install_request *, install_answer *, void *playgo);
static int (*util_status)(const char *content_id, install_state *);
static int (*util_patch_status)(const char *content_id, install_state *);
static int (*util_cancel)(const char *content_id);

static int load_library(void)
{
    static int ready;
    int (*init)(void);
    int h, rc;

    if (ready)
        return 0;
    h = sceKernelLoadStartModule("/system/common/lib/libSceAppInstUtil.sprx", 0, NULL, 0, NULL, NULL);
    if (h < 0)
        return h;
#define SYM(name) (void *)kernel_dynlib_dlsym(getpid(), (uint32_t)h, "sceAppInstUtil" name)
    init = SYM("Initialize");
    util_install = SYM("InstallByPackage");
    util_status = SYM("GetInstallStatus");
    util_patch_status = SYM("GetPatchInstallStatus");  /* may be missing */
    util_cancel = SYM("CancelInstall");                /* may be missing */
#undef SYM
    if (!init || !util_install || !util_status)
        return -1;
    rc = init();
    ready = rc == 0;
    return rc;
}

/* The call to the installer. It can hang for good, so it has a thread of its
 * own, and this block is static: the thread may still use it later. */
static struct {
    pthread_mutex_t lock;
    int busy, done, rc;
    char url[256], name[128];
    install_request req;
    install_answer ans;
    uint8_t playgo[0x4000];  /* the console fills in about 0x2700 bytes */
} call = { .lock = PTHREAD_MUTEX_INITIALIZER };

static struct {
    char content_id[48];
    int patch;
    int started;   /* the console said that it works on it */
    int all_there;
    int errors;
    int resumed;   /* by install_resume, and the console has not read on yet */
} now;

static void *call_thread(void *arg)
{
    int rc = load_library();
    (void)arg;
    if (rc == 0)
        rc = util_install(&call.req, &call.ans, call.playgo);
    pthread_mutex_lock(&call.lock);
    call.rc = rc;
    call.done = 1;
    call.busy = 0;
    pthread_mutex_unlock(&call.lock);
    return NULL;
}

int install_start(const char *url, const pkg_info *pkg, const char *name,
                  int (*stop)(void), char *err, size_t errlen)
{
    uint64_t began = os_now_us();
    pthread_t th;
    int done = 0;

    memset(&now, 0, sizeof(now));
    pthread_mutex_lock(&call.lock);
    if (call.busy) {
        pthread_mutex_unlock(&call.lock);
        snprintf(err, errlen, "the PS5 installer still hangs in an earlier install: restart the PS5");
        return -1;
    }
    snprintf(call.url, sizeof(call.url), "%s", url);
    snprintf(call.name, sizeof(call.name), "%s", name);
    memset(&call.req, 0, sizeof(call.req));
    memset(&call.ans, 0, sizeof(call.ans));
    memset(call.playgo, 0, sizeof(call.playgo));
    call.req.uri = call.url;
    call.req.name = call.name;
    call.req.ex_uri = call.req.scenario_id = call.req.content_id = call.req.icon = "";
    call.done = 0;
    call.busy = 1;
    pthread_mutex_unlock(&call.lock);
    if (pthread_create(&th, NULL, call_thread, NULL) != 0) {
        call.busy = 0;
        snprintf(err, errlen, "a thread could not start");
        return -1;
    }
    pthread_detach(th);

    while (!done) {
        os_sleep_us(50000);
        pthread_mutex_lock(&call.lock);
        done = call.done;
        pthread_mutex_unlock(&call.lock);
        if (!done && (stop() || os_now_us() - began > 180u * 1000000u)) {
            snprintf(err, errlen, "the PS5 installer did not answer");
            return -1;
        }
    }
    if (call.rc != 0) {
        snprintf(err, errlen, "the PS5 refused the package (error %08x)", (unsigned)call.rc);
        return -1;
    }
    call.ans.content_id[sizeof(call.ans.content_id) - 1] = '\0';
    snprintf(now.content_id, sizeof(now.content_id), "%s",
             call.ans.content_id[0] ? call.ans.content_id : pkg->content_id);
    now.patch = pkg->kind == PKG_PATCH;
    return 0;
}

static int nothing(const install_state *st)
{
    return !st->state[0] || strcmp(st->state, "none") == 0;
}

static int get_state(install_state *st)
{
    int rc = -1;
    memset(st, 0, sizeof(*st));
    if (now.patch && util_patch_status)
        rc = util_patch_status(now.content_id, st);
    st->state[sizeof(st->state) - 1] = '\0';
    if (rc != 0 || nothing(st)) {
        memset(st, 0, sizeof(*st));
        rc = util_status(now.content_id, st);
        st->state[sizeof(st->state) - 1] = '\0';
    }
    return rc;
}

int install_resume(const pkg_info *pkg, char *state, size_t len)
{
    static install_state st;
    int rc;

    memset(&now, 0, sizeof(now));
    if ((rc = load_library()) != 0) {
        snprintf(state, len, "no installer (error %08x)", (unsigned)rc);
        return -1;
    }
    snprintf(now.content_id, sizeof(now.content_id), "%s", pkg->content_id);
    now.patch = pkg->kind == PKG_PATCH;
    rc = get_state(&st);
    snprintf(state, len, "rc %08x, \"%s\", %llu of %llu, error %08x", (unsigned)rc, st.state,
             (unsigned long long)st.downloaded, (unsigned long long)st.total, (unsigned)st.error);
    if (rc != 0 || nothing(&st) || st.total == 0 || st.downloaded >= st.total) {
        now.content_id[0] = '\0';
        return -1;
    }
    now.started = now.resumed = 1;
    return 0;
}

int install_poll(int all_read, char *err, size_t errlen)
{
    static install_state st;
    int rc = get_state(&st), there;

    if (rc != 0)
        return INSTALL_UNKNOWN;
    if (nothing(&st))  /* off the list again after it was complete */
        return now.all_there ? INSTALL_DONE : INSTALL_UNKNOWN;

    if (strcmp(st.state, "error") == 0) {
        /* The first answers can be about an earlier try. After our restart
         * the error is that it lost us: it goes away when the console, or
         * the user in its download list, tries again. */
        if (now.resumed || ++now.errors < 3)
            return INSTALL_UNKNOWN;
        snprintf(err, errlen, "the PS5 reports error %08x", (unsigned)st.error);
        return INSTALL_FAILED;
    }
    now.errors = now.resumed = 0;
    /* "playable" comes long before the end of a game that can start early. */
    there = st.total > 0 && st.downloaded >= st.total;
    if (!(st.copy_only && st.copy_percent < 100) &&
        (strcmp(st.state, "completed") == 0 || (strcmp(st.state, "playable") == 0 && there)))
        /* It can be about the copy that was installed before. */
        return now.started || all_read ? INSTALL_DONE : INSTALL_UNKNOWN;
    now.started = 1;
    now.all_there |= there;
    return INSTALL_RUNNING;
}

int64_t install_free_space(void)
{
    /* The folder the console installs to (/user/app). /data is on the same
     * disk. */
    struct statfs st;
    if (statfs("/user", &st) != 0 && statfs("/data", &st) != 0)
        return -1;
    return st.f_bavail > 0 ? st.f_bavail * (int64_t)st.f_bsize : 0;
}

void install_cancel(void)
{
    if (now.content_id[0] && util_cancel)
        util_cancel(now.content_id);
    now.content_id[0] = '\0';
}
