/* Test for ps5/tile.c: every pixel has its own place in the buffer, and
 * the fast copy puts it there. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "tile.h"

static int test(uint32_t w, uint32_t h)
{
    size_t bytes = tile_buffer_size(w, h), n = bytes / 4;
    uint32_t *src = malloc((size_t)w * h * 4);
    uint32_t *dst = aligned_alloc(64, (bytes + 63) & ~(size_t)63);
    unsigned char *used = calloc(n, 1);
    uint32_t x, y;

    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++)
            src[(size_t)y * w + x] = y << 16 | x;
    memset(dst, 0xff, bytes);
    tile_copy(dst, src, w, h);
    for (y = 0; y < h; y++) {
        for (x = 0; x < w; x++) {
            size_t i = tile_index(x, y, w);
            if (i >= n || used[i] || dst[i] != (y << 16 | x)) {
                printf("FAIL  %ux%u at %u,%u\n", w, h, x, y);
                return 1;
            }
            used[i] = 1;
        }
    }
    printf("PASS  %ux%u\n", w, h);
    free(src);
    free(dst);
    free(used);
    return 0;
}

int main(void)
{
    return test(1920, 1080) | test(3840, 2160) | test(1920, 1080);
}
