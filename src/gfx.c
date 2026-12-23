/* A minimal 2D framebuffer and bitmap-font text renderer. */
#include <stddef.h>

#include "gfx.h"
#include "os.h"
#include "font8x8_basic.h"
#include "font8x8_ext_latin.h"

/* Draw here, in normal memory; os_present copies it to the screen. */
static uint32_t frame[GFX_W * GFX_H];

/* 0xRRGGBB -> bytes R, G, B, A in memory. */
static inline uint32_t px(uint32_t rgb)
{
    return 0xff000000u | (rgb & 0xff) << 16 | (rgb & 0xff00) | (rgb >> 16 & 0xff);
}

void gfx_clear(uint32_t rgb)
{
    uint32_t c = px(rgb), *p = frame;
    size_t i;
    for (i = 0; i < (size_t)GFX_W * GFX_H; i++)
        p[i] = c;
}

void gfx_rect(int x, int y, int w, int h, uint32_t rgb)
{
    uint32_t c = px(rgb);
    int i, j;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > GFX_W) w = GFX_W - x;
    if (y + h > GFX_H) h = GFX_H - y;
    for (j = 0; j < h; j++) {
        uint32_t *row = frame + (size_t)(y + j) * GFX_W + x;
        for (i = 0; i < w; i++)
            row[i] = c;
    }
}

static const char *glyph_for(uint32_t cp)
{
    if (cp < 128)
        return font8x8_basic[cp];
    if (cp >= 0xA0 && cp <= 0xFF)
        return font8x8_ext_latin[cp - 0xA0];
    return font8x8_basic['?'];
}

static void draw_glyph(int x, int y, int scale, uint32_t c, const char *g)
{
    int row, col, sx, sy;
    for (row = 0; row < 8; row++) {
        for (col = 0; col < 8; col++) {
            if (!(g[row] & (1 << col)))
                continue;
            for (sy = 0; sy < scale; sy++) {
                int yy = y + row * scale + sy;
                uint32_t *line;
                if (yy < 0 || yy >= GFX_H)
                    continue;
                line = frame + (size_t)yy * GFX_W;
                for (sx = 0; sx < scale; sx++) {
                    int xx = x + col * scale + sx;
                    if (xx >= 0 && xx < GFX_W)
                        line[xx] = c;
                }
            }
        }
    }
}

/* Decode one UTF-8 code point. Invalid bytes become '?'. */
static uint32_t next_cp(const unsigned char **s)
{
    const unsigned char *p = *s;
    uint32_t cp;
    int extra, i;
    if (p[0] < 0x80) { *s = p + 1; return p[0]; }
    if ((p[0] & 0xE0) == 0xC0) { cp = p[0] & 0x1F; extra = 1; }
    else if ((p[0] & 0xF0) == 0xE0) { cp = p[0] & 0x0F; extra = 2; }
    else if ((p[0] & 0xF8) == 0xF0) { cp = p[0] & 0x07; extra = 3; }
    else { *s = p + 1; return '?'; }
    for (i = 1; i <= extra; i++) {
        if ((p[i] & 0xC0) != 0x80) { *s = p + i; return '?'; }
        cp = (cp << 6) | (p[i] & 0x3F);
    }
    *s = p + extra + 1;
    return cp;
}

void gfx_text(int x, int y, int scale, uint32_t rgb, const char *utf8,
              int max_chars)
{
    const unsigned char *s = (const unsigned char *)utf8;
    uint32_t c = px(rgb);
    int n = 0, total = 0, adv = 8 * scale;
    const unsigned char *t = s;

    while (*t) { next_cp(&t); total++; }

    while (*s) {
        uint32_t cp = next_cp(&s);
        if (max_chars > 0 && total > max_chars && n == max_chars - 3) {
            draw_glyph(x, y, scale, c, font8x8_basic['.']);
            draw_glyph(x + adv, y, scale, c, font8x8_basic['.']);
            draw_glyph(x + 2 * adv, y, scale, c, font8x8_basic['.']);
            return;
        }
        draw_glyph(x, y, scale, c, glyph_for(cp));
        x += adv;
        n++;
    }
}

void gfx_present(void)
{
    os_present(frame);
}
