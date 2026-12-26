/*
 * The system interface (src/os.h) on the PS5 that needs no screen: the app
 * and the background part both have it.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/syscall.h>
#include <unistd.h>

#include "os.h"

int sceKernelUsleep(unsigned microseconds);
uint64_t sceKernelGetProcessTime(void);  /* microseconds since start */
int sceUserServiceInitialize(void *param);
int sceSystemServicePowerTick(void);

typedef struct {
    char unknown[45];
    char message[3075];
} notify_request;
int sceKernelSendNotificationRequest(int device, notify_request *req, size_t size, int blocking);

/* The payload loader starts us as its child, with its connection as our
 * output. */
void os_background_init(void)
{
    syscall(SYS_setsid);
    syscall(SYS_thr_set_name, -1, "p5f-background.elf");
    sceUserServiceInitialize(NULL);  /* the installer needs it */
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
