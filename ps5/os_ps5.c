/*
 * The app's system interface (src/os.h) on the PS5.
 *
 * The SDK has no headers for the Sony libraries, so the functions used here
 * are declared by hand. The signatures and structs follow the PS5 port of
 * SDL (https://github.com/ps5-payload-dev/SDL, src/video/ps5 and
 * src/joystick/ps5).
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/types.h>
#include <sys/event.h>

#include "gfx.h"
#include "os.h"
#include "tile.h"

/* ---- libkernel ---------------------------------------------------------- */

int sceKernelAllocateMainDirectMemory(size_t len, size_t align, int type, intptr_t *paddr);
int sceKernelMapDirectMemory(void **vaddr, size_t len, int prot, int flags,
                             intptr_t paddr, size_t align);
int sceKernelCreateEqueue(struct kevent **eq, const char *name);
int sceKernelWaitEqueue(struct kevent *eq, struct kevent *ev, int num, int *out,
                        unsigned *timeout_us);
int sceKernelUsleep(unsigned microseconds);
uint64_t sceKernelGetProcessTime(void);  /* microseconds since start */

typedef struct {
    char unknown[45];
    char message[3075];
} notify_request;
int sceKernelSendNotificationRequest(int device, notify_request *req, size_t size, int blocking);

/* ---- libSceVideoOut ------------------------------------------------------ */

typedef struct {
    void *data;
    uint64_t unknown[3];
} video_buffer;
typedef struct {
    uint8_t unknown[80];
} video_attr;

#define VIDEO_USER_MAIN 0xff
#define VIDEO_FLIP_VSYNC 1
#define VIDEO_FORMAT_R8G8B8A8_SRGB 0x8000000022000000UL

int sceVideoOutOpen(int user, int bus, int index, const void *param);
int sceVideoOutAddFlipEvent(struct kevent *eq, int handle, void *udata);
int sceVideoOutSetFlipRate(int handle, int rate);
void sceVideoOutSetBufferAttribute2(video_attr *attr, uint64_t format, uint32_t tiling,
                                    uint32_t width, uint32_t height, uint64_t option,
                                    uint32_t dcc_control, uint64_t dcc_clear);
int sceVideoOutRegisterBuffers2(int handle, int set, int first, video_buffer *buffers,
                                int num, video_attr *attr, int category, void *option);
int sceVideoOutSubmitFlip(int handle, int buffer, uint32_t mode, int64_t arg);

/* ---- libScePad, libSceUserService, libSceSystemService ------------------- */

typedef struct {
    uint32_t buttons;
    uint8_t sticks[4];
    uint8_t triggers[2];
    uint16_t pad0;
    float motion[10];
    uint8_t touch[24];
    uint8_t connected;
    uint64_t timestamp;
    uint8_t ext[16];
    uint8_t count;
    uint8_t unknown[15];
    uint8_t spare[64];  /* in case a firmware writes more */
} pad_data;

#define PAD_ALREADY_OPENED 0x80920004u
#define USER_SERVICE_ALREADY_INITIALIZED 0x80960003u
#define MAX_USERS 4

int scePadInit(void);
int scePadOpen(int user, int type, int index, void *param);
int scePadGetHandle(int user, int type, int index);
int scePadReadState(int handle, pad_data *data);
int scePadClose(int handle);
int sceUserServiceInitialize(void *param);
int sceUserServiceGetLoginUserIdList(int users[MAX_USERS]);
int sceSystemServiceHideSplashScreen(void);
int sceSystemServicePowerTick(void);

/* ---- Screen -------------------------------------------------------------- */

#define NUM_BUFFERS 2
#define VIDEO_MEM  0x4000000   /* 64 MB: room for both buffers */
#define VIDEO_ALIGN 0x20000

static int video = -1;
static struct kevent *flip_queue;
static video_buffer buffers[NUM_BUFFERS];
static int64_t frame_id;

static int video_init(const char **what)
{
    video_attr attr;
    intptr_t paddr = 0;
    void *mem = NULL;
    int rc;

    *what = "sceVideoOutOpen";
    if ((video = sceVideoOutOpen(VIDEO_USER_MAIN, 0, 0, NULL)) < 0)
        return video;
    *what = "sceKernelAllocateMainDirectMemory";
    if ((rc = sceKernelAllocateMainDirectMemory(VIDEO_MEM, VIDEO_ALIGN, 3, &paddr)) != 0)
        return rc;
    *what = "sceKernelMapDirectMemory";
    if ((rc = sceKernelMapDirectMemory(&mem, VIDEO_MEM, 0x33, 0, paddr, VIDEO_ALIGN)) != 0)
        return rc;
    buffers[0].data = mem;
    buffers[1].data = (char *)mem + VIDEO_MEM / 2;

    *what = "sceKernelCreateEqueue";
    if ((rc = sceKernelCreateEqueue(&flip_queue, "p5f flip")) != 0)
        return rc;
    *what = "sceVideoOutAddFlipEvent";
    if ((rc = sceVideoOutAddFlipEvent(flip_queue, video, NULL)) != 0)
        return rc;
    *what = "sceVideoOutSetFlipRate";
    if ((rc = sceVideoOutSetFlipRate(video, 0)) != 0)
        return rc;

    memset(&attr, 0, sizeof(attr));
    sceVideoOutSetBufferAttribute2(&attr, VIDEO_FORMAT_R8G8B8A8_SRGB, 0, GFX_W, GFX_H, 0, 0, 0);
    *what = "sceVideoOutRegisterBuffers2";
    return sceVideoOutRegisterBuffers2(video, 0, 0, buffers, NUM_BUFFERS, &attr, 0, NULL);
}

void os_present(const uint32_t *frame)
{
    struct kevent ev;
    int n, i = (int)(frame_id % NUM_BUFFERS);

    tile_copy(buffers[i].data, frame, GFX_W, GFX_H);
    if (sceVideoOutSubmitFlip(video, i, VIDEO_FLIP_VSYNC, frame_id) != 0 ||
        sceKernelWaitEqueue(flip_queue, &ev, 1, &n, NULL) != 0) {
        sceKernelUsleep(16000);  /* do not spin if the screen is gone */
        return;
    }
    frame_id++;
}

/* ---- Controllers --------------------------------------------------------- */

/* One controller for each logged-in user. Users come and go while the app
 * runs, so the list is read again every second. */
static struct {
    int user;    /* -1: none */
    int handle;  /* < 0: not open */
} pads[MAX_USERS] = { { -1, -1 }, { -1, -1 }, { -1, -1 }, { -1, -1 } };

static void pads_update(void)
{
    static uint64_t next;
    uint64_t now = sceKernelGetProcessTime();
    int users[MAX_USERS] = { -1, -1, -1, -1 };
    int i;

    if (now < next)
        return;
    next = now + 1000000;
    if (sceUserServiceGetLoginUserIdList(users) != 0)
        return;
    for (i = 0; i < MAX_USERS; i++) {
        if (users[i] != pads[i].user) {
            if (pads[i].handle >= 0)
                scePadClose(pads[i].handle);
            pads[i].user = users[i];
            pads[i].handle = -1;
        }
        if (pads[i].user != -1 && pads[i].handle < 0) {
            int h = scePadOpen(pads[i].user, 0, 0, NULL);
            if ((unsigned)h == PAD_ALREADY_OPENED)
                h = scePadGetHandle(pads[i].user, 0, 0);
            pads[i].handle = h;
        }
    }
}

unsigned os_pad(void)
{
    unsigned buttons = 0;
    pad_data d;
    int i;

    pads_update();
    for (i = 0; i < MAX_USERS; i++) {
        if (pads[i].handle < 0)
            continue;
        memset(&d, 0, sizeof(d));
        if (scePadReadState(pads[i].handle, &d) == 0 && d.connected)
            buttons |= d.buttons;
    }
    return buttons;
}

/* ---- The rest ------------------------------------------------------------ */

int os_init(void)
{
    const char *what = "";
    char msg[128];
    int rc;

    sceSystemServiceHideSplashScreen();
    if ((rc = video_init(&what)) != 0) {
        snprintf(msg, sizeof(msg), "P5F could not open the screen: %s 0x%08x", what, (unsigned)rc);
        os_notify(msg);
        puts(msg);
        return -1;
    }
    rc = sceUserServiceInitialize(NULL);
    if (rc != 0 && (unsigned)rc != USER_SERVICE_ALREADY_INITIALIZED)
        printf("sceUserServiceInitialize: 0x%08x\n", (unsigned)rc);
    if ((rc = scePadInit()) != 0)
        printf("scePadInit: 0x%08x\n", (unsigned)rc);
    return 0;
}

uint64_t os_now_us(void)
{
    return sceKernelGetProcessTime();
}

void os_sleep_us(unsigned us)
{
    sceKernelUsleep(us);
}

void os_notify(const char *msg)
{
    notify_request req;
    memset(&req, 0, sizeof(req));
    snprintf(req.message, sizeof(req.message), "%s", msg);
    sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
}

void os_keep_awake(void)
{
    sceSystemServicePowerTick();
}
