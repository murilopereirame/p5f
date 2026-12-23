/*
 * The tiled pixel order of the PS5 video-out buffers.
 *
 * The PS5 does not scan out a plain row-by-row (linear) buffer the way the
 * PS4 does: the picture is cut into 512x128 tiles, and the pixels in a tile
 * follow a bit pattern of x and y.
 *
 * The pattern and the "copy 4x2 pixels at a time" method are from the PS5
 * port of SDL (src/video/ps5/SDL_ps5tilemap.c,
 * https://github.com/ps5-payload-dev/SDL); this is a changed, smaller
 * version. The original's license:
 *
 *   Copyright (C) 2026 John Törnblom <john.tornblom@gmail.com>
 *
 *   This software is provided 'as-is', without any express or implied
 *   warranty.  In no event will the authors be held liable for any damages
 *   arising from the use of this software.
 *
 *   Permission is granted to anyone to use this software for any purpose,
 *   including commercial applications, and to alter it and redistribute it
 *   freely, subject to the following restrictions:
 *
 *   1. The origin of this software must not be misrepresented; you must not
 *      claim that you wrote the original software. If you use this software
 *      in a product, an acknowledgment in the product documentation would be
 *      appreciated but is not required.
 *   2. Altered source versions must be plainly marked as such, and must not
 *      be misrepresented as being the original software.
 *   3. This notice may not be removed or altered from any source distribution.
 */
#include <immintrin.h>

#include "tile.h"

#define TILE_W 512u
#define TILE_H 128u
#define TILE_PIXELS (TILE_W * TILE_H)

#define BIT(v, n) (((v) >> (n)) & 1u)

/* The place of (x, y) in its tile. offset(x, y) == offset(x, 0) ^ offset(0, y). */
static uint32_t offset_in_tile(uint32_t x, uint32_t y)
{
    return BIT(x, 0) << 0 | BIT(x, 1) << 1 |
           BIT(y, 0) << 2 | BIT(y, 1) << 3 | BIT(y, 2) << 4 |
           BIT(x, 2) << 5 |
           (BIT(x, 3) ^ BIT(y, 3)) << 6 |
           (BIT(x, 4) ^ BIT(y, 4)) << 7 |
           (BIT(x, 6) ^ BIT(y, 5)) << 8 |
           (BIT(x, 5) ^ BIT(y, 6)) << 9 |
           BIT(y, 3) << 10 | BIT(x, 4) << 11 | BIT(y, 6) << 12 |
           BIT(x, 6) << 13 | BIT(x, 7) << 14 | BIT(x, 8) << 15;
}

size_t tile_index(uint32_t x, uint32_t y, uint32_t width)
{
    return (size_t)(x / TILE_W) * TILE_PIXELS + (size_t)(y / TILE_H) * TILE_H * width +
           offset_in_tile(x % TILE_W, y % TILE_H);
}

size_t tile_buffer_size(uint32_t width, uint32_t height)
{
    size_t last_band = (size_t)((height - 1) / TILE_H) * TILE_H * width;
    size_t last_tile = (size_t)((width - 1) / TILE_W) * TILE_PIXELS;
    return (last_band + last_tile + TILE_PIXELS) * sizeof(uint32_t);
}

/* A block of 4x2 pixels is contiguous in the buffer. The buffer is
 * write-combined memory, so write each block once, with streaming stores. */
__attribute__((target("avx2")))
void tile_copy(uint32_t *dst, const uint32_t *src, uint32_t width, uint32_t height)
{
    static uint32_t col[TILE_MAX_WIDTH / 4], col_width;
    uint32_t x, y;

    if (col_width != width) {
        for (x = 0; x < width; x += 4)
            col[x / 4] = (x / TILE_W) * TILE_PIXELS + offset_in_tile(x % TILE_W, 0);
        col_width = width;
    }
    for (y = 0; y < height; y += 2) {
        const uint32_t *a = src + (size_t)y * width, *b = a + width;
        uint32_t *band = dst + (size_t)(y / TILE_H) * TILE_H * width;
        uint32_t row = offset_in_tile(0, y % TILE_H);
        for (x = 0; x < width; x += 4) {
            __m256i v = _mm256_inserti128_si256(
                _mm256_castsi128_si256(_mm_loadu_si128((const __m128i *)(a + x))),
                _mm_loadu_si128((const __m128i *)(b + x)), 1);
            _mm256_stream_si256((__m256i *)(band + (col[x / 4] ^ row)), v);
        }
    }
    _mm_sfence();
}
