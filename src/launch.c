/* See launch.h. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

#include "ipc.h"
#include "launch.h"

#ifndef LOADER_PORT
#define LOADER_PORT 9021   /* elfldr: takes the program itself */
#endif
#ifndef WEBSRV_PORT
#define WEBSRV_PORT 8080   /* the Homebrew Launcher: takes a path */
#endif
#define BACKGROUND_PATH APP_DIR "/p5f-background.elf"

__asm__(".section .rodata\n.balign 16\n.globl background_elf\nbackground_elf:\n"
        ".incbin \"" BACKGROUND_ELF "\"\n.globl background_elf_end\nbackground_elf_end:\n.byte 0\n.previous\n");
extern const unsigned char background_elf[] __attribute__((visibility("hidden")));
extern const unsigned char background_elf_end[] __attribute__((visibility("hidden")));

static size_t elf_size(void)
{
    return (size_t)(background_elf_end - background_elf);
}

static int copy_is_current(void)
{
    FILE *f = fopen(BACKGROUND_PATH, "rb");
    size_t size = elf_size(), n = 0;
    char *buf = malloc(size + 1);
    if (f && buf)
        n = fread(buf, 1, size + 1, f);
    if (f)
        fclose(f);
    n = n == size && memcmp(buf, background_elf, size) == 0;
    free(buf);
    return (int)n;
}

void launch_save_copy(void)
{
    FILE *f;
    int ok;
    if (copy_is_current() || !(f = fopen(BACKGROUND_PATH ".tmp", "wb")))
        return;
    ok = fwrite(background_elf, 1, elf_size(), f) == elf_size();
    if (fclose(f) == 0 && ok) {
        chmod(BACKGROUND_PATH ".tmp", 0755);
        rename(BACKGROUND_PATH ".tmp", BACKGROUND_PATH);
    } else {
        unlink(BACKGROUND_PATH ".tmp");
    }
}

int launch_background(int way)
{
    static const char request[] =
        "GET /hbldr?daemon=1&path=" BACKGROUND_PATH " HTTP/1.1\r\n"
        "Host: 127.0.0.1\r\nConnection: close\r\n\r\n";
    int fd = local_connect(way == LAUNCH_LOADER ? LOADER_PORT : WEBSRV_PORT, 15000), rc = -1;
    if (fd < 0)
        return -1;
    if (way == LAUNCH_LOADER) {
        rc = send_bytes(fd, background_elf, elf_size());
        shutdown(fd, SHUT_WR);
    } else if (send_bytes(fd, request, sizeof(request) - 1) == 0) {
        char head[16] = "";
        ssize_t n = recv(fd, head, sizeof(head) - 1, MSG_WAITALL);
        rc = n > 12 && strncmp(head + 8, " 200", 4) == 0 ? 0 : -1;
    }
    close(fd);
    return rc;
}
