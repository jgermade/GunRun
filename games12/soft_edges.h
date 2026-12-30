/* Presentation-only bridge for the legacy C scanline renderers. */
#pragma once
#include <stdint.h>
#ifdef __cplusplus
extern "C" {
#endif
extern int soft12_active;
void soft12_begin(int line, uint32_t *row, int width, int height, uint32_t backdrop, int raw_wide);
void soft12_group(int group);
void soft12_pixel(uint32_t *row, int x, uint32_t color);
void soft12_fix(uint32_t *pixel);
void soft12_before_fix(uint32_t *row);
void soft12_line_done(int line, uint32_t *row, int shadow);
void soft12_finish(uint32_t *row);
/* Motion detection must continue to inspect the untouched picture. */
const uint32_t *soft12_source(const uint32_t *frame);
#ifdef __cplusplus
}
#endif

/* Capture and draw in exactly the original order; off is the original store. */
static inline void soft12_ink(uint32_t *row, int x, uint32_t color) {
    if (soft12_active) soft12_pixel(row, x, color);
    row[x] = color;
}
static inline void soft12_hud(uint32_t *pixel, uint32_t color) {
    if (soft12_active) soft12_fix(pixel);
    *pixel = color;
}
