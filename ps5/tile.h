/* The tiled pixel order of the PS5 video-out buffers. */
#ifndef P5F_TILE_H
#define P5F_TILE_H

#include <stddef.h>
#include <stdint.h>

/* Where pixel (x, y) of a `width` pixels wide screen is in the buffer. */
size_t tile_index(uint32_t x, uint32_t y, uint32_t width);

/* Bytes that a width x height buffer needs. */
size_t tile_buffer_size(uint32_t width, uint32_t height);

/* Copy a frame (row by row) to a video-out buffer (tiled). width must be a
 * multiple of 4 and at most TILE_MAX_WIDTH; height a multiple of 2; dst
 * 32-byte aligned. */
#define TILE_MAX_WIDTH 3840
void tile_copy(uint32_t *dst, const uint32_t *src, uint32_t width, uint32_t height);

#endif
