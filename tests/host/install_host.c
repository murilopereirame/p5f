/*
 * install.h for the tests: tests/host/installer.mjs plays the console's
 * installer. It writes what it reads to INSTALL_DIR/<content id>.pkg.
 */
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>

#include "install.h"

static pid_t pid;

int install_start(const char *url, const pkg_info *pkg, const char *name,
                  int (*stop)(void), char *err, size_t errlen)
{
    char out[1024];
    (void)stop;
    if (getenv("INSTALL_REFUSE")) {
        snprintf(err, errlen, "the console refused the package (error 80990015)");
        return -1;
    }
    snprintf(out, sizeof(out), "%s/%s.pkg", getenv("INSTALL_DIR"), pkg->content_id);
    printf("INSTALL %s %s kind %d ps5 %d\n", name, pkg->content_id, pkg->kind, pkg->ps5);
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        execlp("node", "node", "tests/host/installer.mjs", url, out, (char *)NULL);
        _exit(127);
    }
    return 0;
}

int install_poll(int all_read, char *err, size_t errlen)
{
    int status;
    if (waitpid(pid, &status, WNOHANG) == 0)
        return INSTALL_RUNNING;
    if (WIFEXITED(status) && WEXITSTATUS(status) == 0 && all_read)
        return INSTALL_DONE;
    snprintf(err, errlen, "the installer ended with status %d, all read: %d", status, all_read);
    return INSTALL_FAILED;
}

int64_t install_free_space(void)
{
    return 118ll << 30;
}

void install_cancel(void)
{
    kill(pid, SIGTERM);
    waitpid(pid, NULL, 0);
    printf("INSTALL CANCELLED\n");
    fflush(stdout);
}
