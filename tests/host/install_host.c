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
static int resumed;      /* pid is not our child */
static char out[1024];   /* the installed package */

int install_start(const char *url, const pkg_info *pkg, const char *name,
                  int (*stop)(void), char *err, size_t errlen)
{
    char job[1100];
    FILE *f;
    (void)stop;
    resumed = 0;
    if (getenv("INSTALL_REFUSE")) {
        snprintf(err, errlen, "the console refused the package (error 80990015)");
        return -1;
    }
    snprintf(out, sizeof(out), "%s/%s.pkg", getenv("INSTALL_DIR"), pkg->content_id);
    printf("INSTALL %s %s kind %d ps5 %d\n", name, pkg->content_id, pkg->kind, pkg->ps5);
    fflush(stdout);
    pid = fork();
    if (pid == 0) {
        int fd;
        for (fd = 3; fd < 256; fd++)
            close(fd);   /* the console's installer has none of our sockets */
        execlp("node", "node", "tests/host/installer.mjs", url, out, (char *)NULL);
        _exit(127);
    }
    snprintf(job, sizeof(job), "%s.job", out);
    if (getenv("INSTALL_KEEPS") && (f = fopen(job, "w"))) {
        fprintf(f, "%d", (int)pid);
        fclose(f);
    }
    return 0;
}

/* With INSTALL_KEEPS the installer waits for its server to come back. */
int install_resume(const pkg_info *pkg, char *state, size_t len)
{
    char job[1100];
    FILE *f;
    int p = 0;
    snprintf(out, sizeof(out), "%s/%s.pkg", getenv("INSTALL_DIR"), pkg->content_id);
    snprintf(job, sizeof(job), "%s.job", out);
    if ((f = fopen(job, "r"))) {
        if (fscanf(f, "%d", &p) != 1)
            p = 0;
        fclose(f);
    }
    pid = p;
    resumed = p > 0 && kill(pid, 0) == 0;
    snprintf(state, len, "job %d", p);
    return resumed ? 0 : -1;
}

int install_poll(int all_read, char *err, size_t errlen)
{
    int status;
    if (resumed) {
        if (access(out, F_OK) == 0)
            return INSTALL_DONE;
        return kill(pid, 0) == 0 ? INSTALL_RUNNING : INSTALL_FAILED;
    }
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
    if (!resumed)
        waitpid(pid, NULL, 0);
    printf("INSTALL CANCELLED\n");
    fflush(stdout);
}
