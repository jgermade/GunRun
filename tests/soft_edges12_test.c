/* ROM-free legacy video entry-point test: tiny generated sprite/FIX tiles. */
#include "ng_internal.h"
#include <neogeorecomp/cpu.h>
#include "../games12/60/fps60.h"
#include "../games12/soft_edges.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

int on60, in60, wait60;
uint16_t lspc_vram[0x10000], *vram60 = lspc_vram;
static uint8_t work[0x10000];
uint8_t *ram60 = work;
write60 *log60;
uint32_t n60, head60[0xb00];
keep60 k60;
ng_cpu_t ng_cpu;
int64_t ng_frame_start, ng_cycles;
uint8_t ng_watchdog_restarted, lspc_anim_counter;
int ng_cpu_factor = 1, ng_raw_wide = 1;
__attribute__((section("slugv6"), used)) static char dummy;
static int enabled;
int qol_soft_edges(void) { return enabled; }
double clock60(void) { return 0; }
unsigned leave_a6(void) { return 0; }
uint8_t *bus_wram(void) { return work; }
uint16_t bus_peek16(uint32_t addr) { (void)addr; return 0; }
int lspc_animation_enabled(void) { return 0; }
uint16_t lspc_sprite_at(unsigned i, int64_t t) { (void)t; return lspc_vram[0x8000 + i]; }
uint16_t lspc_fix_at(unsigned i, int64_t t) { (void)t; return lspc_vram[0x7000 + i]; }

static void put(uint8_t *rom, int tile, int x, int y) {
    rom[tile * 128 + (x < 8 ? 64 : 0) + y * 4] |= 1u << (x & 7);
}
static void column(int n, int x, int code, int palette, int sticky) {
    lspc_vram[0x8000 + n] = 0xfff;
    lspc_vram[0x8200 + n] = sticky ? 0x40 : ((512 - NG_FIRST_VISIBLE) << 7) | 1;
    lspc_vram[0x8400 + n] = x << 7;
    lspc_vram[n * 64] = code;
    lspc_vram[n * 64 + 1] = palette << 8;
}
static void draw(uint32_t *frame) {
    for (int y = 0; y < NG_SCREEN_H; ++y) {
        video_render_line(y, frame + y * ng_screen_w);
        video_finish_line(y, frame + y * ng_screen_w);
    }
}
int main(void) {
    static uint8_t rom[4 * 128], fix[64], bios[0x20000], zoom[0x10000];
    for (int y = 0; y < 16; ++y) for (int x = 0; x < 16; ++x) {
        put(rom, 0, x, y);
        if (x + y >= 8) put(rom, 1, x, y);
        put(rom, 2, x, y);
    }
    for (unsigned i = 0; i < sizeof zoom; ++i) zoom[i] = i & 255;
    // One opaque FIX pixel, deliberately matching the background colour.
    fix[32 + 0x10] = 1;
    video_load(rom, sizeof rom, fix, sizeof fix, bios, zoom);
    video_set_fix_bios(0);
    pal_write(2, 0x000f);
    pal_write(2 * 17, 0x00f0);
    pal_write(2 * 33, 0x0f00);
    pal_write(2 * 0xfff, 0x0f00);
    column(1, 16, 0, 0, 0);
    column(2, 32, 0, 0, 1);
    column(379, 16, 1, 1, 0);
    column(380, 32, 2, 1, 1); // highest hardware index
    lspc_vram[0x7000 + 2 * 32 + NG_FIRST_VISIBLE / 8] = 0x2001;
    column(7, 496, 1, 1, 0);
    for (ng_raw_wide = 0; ng_raw_wide <= 1; ++ng_raw_wide)
    for (int w = 320; w <= 400; w += 40) {
        ng_screen_w = w;
        size_t bytes = w * NG_SCREEN_H * sizeof(uint32_t);
        uint32_t *sharp = malloc(bytes), *soft = malloc(bytes), *again = malloc(bytes);
        assert(sharp && soft && again);
        enabled = 0;
        draw(sharp);
        enabled = 1;
        draw(soft);
        assert(memcmp(sharp, soft, bytes));
        assert(!memcmp(sharp, soft12_source(soft), bytes)); // original untouched for cadence decisions
        int pad = (w - 320) / 2;
        assert(soft[16 + pad] == sharp[16 + pad]); // explicit FIX, same RGB as backdrop
        assert(soft[8 * w + 31 + pad] == sharp[8 * w + 31 + pad]);
        assert(soft[8 * w + 32 + pad] == sharp[8 * w + 32 + pad]); // sticky seam
        int changedMargin = 0;
        for (int y = 0; y < NG_SCREEN_H; ++y) {
            for (int x = 0; x < pad; ++x) changedMargin |= soft[y*w+x] != sharp[y*w+x];
            for (int x = w-pad; x < w; ++x) changedMargin |= soft[y*w+x] != sharp[y*w+x];
        }
        if (pad) assert(changedMargin == !!ng_raw_wide);
        // The halfway renderer uses these same entry points with its own buffer.
        in60 = 1;
        draw(again);
        in60 = 0;
        assert(!memcmp(soft, again, bytes));
        enabled = 0;
        draw(again);
        assert(!memcmp(sharp, again, bytes));
        assert(soft12_source(again) == again);
        free(sharp); free(soft); free(again);
    }
    video_shutdown();
    puts("Legacy C video: 320/360/400, raw cadence, sticky seam, FIX, halfway and off passed");
}
