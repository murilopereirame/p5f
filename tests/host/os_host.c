/*
 * The app's system interface (src/os.h) on Linux, for the tests. A script
 * (file name in P5F_SCRIPT) presses the buttons, one command per line:
 *   press NAME     press and release a button (cross, up, r1, ...)
 *   wait MS        let the app run
 *   log TEXT       wait until the app's log has a line with TEXT (20 s max)
 *   shot FILE      save the screen as a .ppm
 *   quit           end the app
 * Notifications go to stdout.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "gfx.h"
#include "os.h"

static FILE *script;
static const uint32_t *screen;

static const struct { const char *name; unsigned bit; } names[] = {
    { "up", PAD_UP }, { "down", PAD_DOWN }, { "left", PAD_LEFT }, { "right", PAD_RIGHT },
    { "cross", PAD_CROSS }, { "circle", PAD_CIRCLE }, { "square", PAD_SQUARE },
    { "triangle", PAD_TRIANGLE }, { "l1", PAD_L1 }, { "r1", PAD_R1 }, { "l2", PAD_L2 },
    { "r2", PAD_R2 }, { "options", PAD_OPTIONS }, { "r3", PAD_R3 },
};

int os_init(void)
{
    const char *path = getenv("P5F_SCRIPT");
    script = path ? fopen(path, "r") : NULL;
    if (!script) {
        fprintf(stderr, "set P5F_SCRIPT to a script file\n");
        return -1;
    }
    return 0;
}

void os_background_init(void) {}

uint64_t os_now_us(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void os_sleep_us(unsigned us)
{
    struct timespec ts = { us / 1000000u, (long)(us % 1000000u) * 1000L };
    nanosleep(&ts, NULL);
}

void os_notify(const char *msg)
{
    printf("NOTIFY %s\n", msg);
    fflush(stdout);
}
void os_keep_awake(void) {}

void os_exit(void)
{
    exit(0);
}

static int log_has(const char *text)
{
    char line[4096];
    int found = 0;
    FILE *f = fopen(APP_DIR "/p5f.log", "r");
    while (f && !found && fgets(line, sizeof(line), f))
        found = strstr(line, text) != NULL;
    if (f)
        fclose(f);
    return found;
}

static void save_screen(const char *path)
{
    FILE *f = fopen(path, "wb");
    int i;
    if (!f)
        exit(4);
    fprintf(f, "P6\n%d %d\n255\n", GFX_W, GFX_H);
    for (i = 0; i < GFX_W * GFX_H; i++)
        fwrite(&screen[i], 1, 3, f);  /* R, G, B, A in memory */
    fclose(f);
}

/* Run the script: return the buttons for this frame. */
static unsigned step(void)
{
    static uint64_t wait_until;
    static char wait_text[256];
    char line[512], *arg;
    size_t i;

    if (wait_text[0]) {
        if (log_has(wait_text)) {
            wait_text[0] = '\0';
            wait_until = 0;
        } else if (os_now_us() > wait_until) {
            fprintf(stderr, "timeout: the log has no \"%s\"\n", wait_text);
            exit(3);
        } else {
            return 0;
        }
    }
    if (os_now_us() < wait_until)
        return 0;
    if (!fgets(line, sizeof(line), script))
        exit(0);
    line[strcspn(line, "\n")] = '\0';
    arg = strchr(line, ' ');
    if (arg)
        *arg++ = '\0';
    if (strcmp(line, "quit") == 0)
        exit(0);
    if (arg && strcmp(line, "wait") == 0) {
        wait_until = os_now_us() + strtoull(arg, NULL, 10) * 1000u;
        return 0;
    }
    if (arg && strcmp(line, "log") == 0) {
        snprintf(wait_text, sizeof(wait_text), "%s", arg);
        wait_until = os_now_us() + 20u * 1000000u;
        return 0;
    }
    if (arg && strcmp(line, "shot") == 0) {
        save_screen(arg);
        return 0;
    }
    for (i = 0; arg && strcmp(line, "press") == 0 && i < sizeof(names) / sizeof(names[0]); i++)
        if (strcmp(arg, names[i].name) == 0)
            return names[i].bit;
    fprintf(stderr, "bad script line: %s %s\n", line, arg ? arg : "");
    exit(2);
}

void os_present(const uint32_t *frame)
{
    screen = frame;
    os_sleep_us(4000);
    /* The setup and error screens read no buttons: only `shot` and `quit`
     * are useful there, and they must run from here. */
    if (getenv("P5F_NO_INPUT"))
        step();
}

unsigned os_pad(void)
{
    static int release;
    unsigned b;
    if (release) {      /* one frame up after each press */
        release = 0;
        return 0;
    }
    b = step();
    release = b != 0;
    return b;
}
