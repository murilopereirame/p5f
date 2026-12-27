/*
 * power.h on the PS5: libSceSystemService.
 *
 * The SDK has no header for it. The calls are the ones that other PS5
 * homebrew reports to work (websrv, PS5-SystemStateManager,
 * ps5-homeassistant), not from any documentation. Reports differ on the ones
 * for a restart: they do nothing on some firmware. So each is tried in turn,
 * and the caller hears it when the PS5 is still on after the last. The
 * kernel's own reboot() is left out: it does not close the disks first.
 *
 * The functions are looked up when they are first needed, not linked: a
 * program that is linked to one the firmware does not have does not start.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <unistd.h>

#include <ps5/kernel.h>

#include "os.h"
#include "power.h"

#define TAKES_US 30000000   /* a PS5 that turns off is off by then */

int sceKernelLoadStartModule(const char *path, size_t args, const void *argp,
                             unsigned flags, void *opt, int *res);
int sceUserServiceGetForegroundUser(int *user);

/* How to start an app. The rest stays 0. */
typedef struct {
    uint32_t size, user, option;
    uint64_t crash_report;
    uint32_t check;
} launch_param;

static void *find(const char *name)
{
    static int h = -1;
    if (h < 0)
        h = sceKernelLoadStartModule("/system/common/lib/libSceSystemService.sprx", 0, NULL, 0, NULL, NULL);
    return h < 0 ? NULL : (void *)kernel_dynlib_dlsym(getpid(), (uint32_t)h, name);
}

int power_set(int what, char *err, size_t errlen)
{
    static const struct { int what; const char *name; int arg; } ways[] = {
        { POWER_REST, "sceSystemStateMgrEnterStandby", 0 },
        { POWER_REST, "sceShellCoreUtilRequestShutdown", 2 },
        { POWER_OFF, "sceSystemStateMgrTurnOff", 0 },
        { POWER_OFF, "sceSystemServiceRequestPowerOff", 0 },
        { POWER_RESTART, "sceSystemServiceRequestReboot", 0 },
        { POWER_RESTART, "sceSystemStateMgrReboot", 0 },
    };
    size_t i;

    snprintf(err, errlen, "this firmware does not have the function");
    for (i = 0; i < sizeof(ways) / sizeof(ways[0]); i++) {
        int (*fn)(int), rc;
        if (ways[i].what != what || !(fn = (int (*)(int))find(ways[i].name)))
            continue;
        rc = fn(ways[i].arg);
        if (rc != 0) {
            snprintf(err, errlen, "error %08x", (unsigned)rc);
            continue;
        }
        if (what == POWER_REST)
            return 0;
        os_sleep_us(TAKES_US);
        snprintf(err, errlen, "it took the request but did nothing");
    }
    return -1;
}

int power_app_open(void)
{
    int (*fn)(void) = (int (*)(void))find("sceSystemServiceGetAppIdOfRunningBigApp");
    return fn && fn() > 0;
}

int power_launch(const char *title_id, char *err, size_t errlen)
{
    int (*fn)(const char *, char **, launch_param *) =
        (int (*)(const char *, char **, launch_param *))find("sceSystemServiceLaunchApp");
    char *argv[] = { NULL };
    launch_param p;
    int rc, user = -1;

    if (!fn) {
        snprintf(err, errlen, "this firmware does not have the function");
        return -1;
    }
    if (sceUserServiceGetForegroundUser(&user) != 0) {
        snprintf(err, errlen, "nobody is logged in");
        return -1;
    }
    memset(&p, 0, sizeof(p));
    p.size = sizeof(p);
    p.user = (uint32_t)user;
    rc = fn(title_id, argv, &p);
    if (rc < 0) {   /* else the number of the app */
        snprintf(err, errlen, "error %08x", (unsigned)rc);
        return -1;
    }
    return 0;
}
