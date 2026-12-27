/*
 * power.h for the tests: says on stdout what it was asked for.
 *   POWER_FAILS=1   the console does not do it
 *   GAME_OPEN=1     a game is open
 */
#include <stdio.h>
#include <stdlib.h>

#include "power.h"

int power_set(int what, char *err, size_t errlen)
{
    static const char *const names[] = { "rest", "off", "restart" };
    printf("POWER %s\n", names[what]);
    fflush(stdout);
    snprintf(err, errlen, "error 80b60004");
    return getenv("POWER_FAILS") ? -1 : 0;
}

int power_app_open(void)
{
    return getenv("GAME_OPEN") != NULL;
}

int power_launch(const char *title_id, char *err, size_t errlen)
{
    printf("LAUNCH %s\n", title_id);
    fflush(stdout);
    snprintf(err, errlen, "error 80940005");
    return getenv("POWER_FAILS") ? -1 : 0;
}
