/* From neogeorecomp by sp00nznet and Danilo P. da Silva's version of it (MIT). Modified by deaconblue5 for GunRun, December 2026. */
/*
 * video.c — palette RAM and the per-scanline renderer.
 *
 * The frame loop calls video_render_line() as each visible line (vpos
 * 16..239) is reached, so mid-frame VRAM or palette changes made from the
 * timer IRQ land on the right lines.
 *
 * Sprites follow the LSPC: 381 sprites per frame and at most 96 per line,
 * with later sprites drawn over earlier ones. A sprite with the sticky bit
 * set in SCB3 continues the previous one (same Y, height and vertical
 * shrink; X advanced by the previous width). Vertical shrink goes through
 * the L0 ROM (000-lo.lo): indexed by shrink value and line, it gives the
 * tile and row to fetch. Horizontal shrink drops pixels in a fixed order.
 *
 * C ROM tiles are 16x16, 128 bytes once the odd/even ROMs are interleaved,
 * right half first; they are decoded to one byte per pixel at load time.
 */
#include "ng_internal.h"
#include "../soft_edges.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#define X60
#include "../60/pre60.inc"

static uint16_t s_palram[2][0x1000];
static uint32_t s_pens[2][0x1000];
static int      s_pal_bank, s_shadow;
void pal_shadow(int on){s_shadow=!!on;}

static uint8_t *s_spr;          /* decoded sprites: 256 bytes per tile */
static uint32_t s_spr_tiles_mask;
static uint8_t *s_fix_cart, *s_fix_bios;
static size_t   s_fix_cart_tiles;
static int      s_fix_use_bios = 1;
static uint8_t  s_zoom_rom[0x10000];

/* Which of a tile's 16 pixels survive horizontal shrink value n (n+1 of them). */
static const uint8_t s_zoom_x[16][16] = {
    {0,0,0,0,0,0,0,0,1,0,0,0,0,0,0,0},
    {0,0,0,0,1,0,0,0,1,0,0,0,0,0,0,0},
    {0,0,0,0,1,0,0,0,1,0,0,0,1,0,0,0},
    {0,0,1,0,1,0,0,0,1,0,0,0,1,0,0,0},
    {0,0,1,0,1,0,0,0,1,0,0,0,1,0,1,0},
    {0,0,1,0,1,0,1,0,1,0,0,0,1,0,1,0},
    {0,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0},
    {1,0,1,0,1,0,1,0,1,0,1,0,1,0,1,0},
    {1,0,1,0,1,0,1,0,1,1,1,0,1,0,1,0},
    {1,0,1,1,1,0,1,0,1,1,1,0,1,0,1,0},
    {1,0,1,1,1,0,1,0,1,1,1,0,1,0,1,1},
    {1,0,1,1,1,0,1,1,1,1,1,0,1,0,1,1},
    {1,0,1,1,1,0,1,1,1,1,1,0,1,1,1,1},
    {1,1,1,1,1,0,1,1,1,1,1,0,1,1,1,1},
    {1,1,1,1,1,0,1,1,1,1,1,1,1,1,1,1},
    {1,1,1,1,1,1,1,1,1,1,1,1,1,1,1,1},
};

/* ---- palette ---- */

/* MiSTer neogeo.sv R6/G6/B6 to R8/G8/B8, before scaler and shadow. */
static unsigned expand_channel(int channel,int dark){
    int v=2*channel+(channel>>4)-dark;
    return v<0 ? 0u : (unsigned)((v<<2)|((v>>3)&3));
}
static uint32_t color_to_argb(uint16_t w) {

    int dark = (w >> 15) & 1;
    int r = ((w >> 7) & 0x1E) | ((w >> 14) & 1);
    int g = ((w >> 3) & 0x1E) | ((w >> 13) & 1);
    int b = ((w << 1) & 0x1E) | ((w >> 12) & 1);
    r = expand_channel(r,dark);
    g = expand_channel(g,dark);
    b = expand_channel(b,dark);
    return 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
}

uint16_t pal_read(uint32_t addr) { return s_palram[s_pal_bank][(addr >> 1) & 0xFFF]; }

void pal_write(uint32_t addr, uint16_t v) {
    uint32_t i = (addr >> 1) & 0xFFF;
    s_palram[s_pal_bank][i] = v;
    s_pens[s_pal_bank][i] = color_to_argb(v);
    pal60(s_pal_bank << 12 | i, s_pens[s_pal_bank][i]);
}

void pal_select_bank(int bank) { s_pal_bank = bank & 1; }

int pal_state_save(FILE *f) {
    int32_t misc[2];
    misc[0] = s_pal_bank | (s_shadow<<1);
    misc[1] = s_fix_use_bios;
    if (fwrite(s_palram, sizeof(s_palram), 1, f) != 1) return -1;
    return fwrite(misc, sizeof(misc), 1, f) == 1 ? 0 : -1;
}

int pal_state_load(FILE *f) {
    int32_t misc[2];
    if (fread(s_palram, sizeof(s_palram), 1, f) != 1) return -1;
    if (fread(misc, sizeof(misc), 1, f) != 1) return -1;
    for (int bank = 0; bank < 2; bank++)
        for (int i = 0; i < 0x1000; i++)
            s_pens[bank][i] = color_to_argb(s_palram[bank][i]);
    s_pal_bank = misc[0] & 1; s_shadow=(misc[0]>>1)&1;
    s_fix_use_bios = misc[1];
    return 0;
}

/* ---- loading ---- */

static void decode_sprites(const uint8_t *crom, size_t size) {
    size_t tiles = size / 128;
    // 48 MiB of populated graphics occupy a 64 MiB address space.
    size_t addressable = 1;
    while (addressable < tiles) addressable <<= 1;
    s_spr = (uint8_t *)calloc(addressable, 256);
    if (!s_spr) abort();
    for (size_t t = 0; t < tiles; t++) {
        const uint8_t *src = crom + t * 128;
        uint8_t *dst = s_spr + t * 256;
        for (int y = 0; y < 16; y++) {
            const uint8_t *l = src + 0x40 + y * 4, *r = src + y * 4;
            for (int x = 0; x < 8; x++) {
                dst[y * 16 + x] = (uint8_t)((((l[3] >> x) & 1) << 3) | (((l[1] >> x) & 1) << 2) |
                                            (((l[2] >> x) & 1) << 1) | ((l[0] >> x) & 1));
                dst[y * 16 + 8 + x] = (uint8_t)((((r[3] >> x) & 1) << 3) | (((r[1] >> x) & 1) << 2) |
                                                (((r[2] >> x) & 1) << 1) | ((r[0] >> x) & 1));
            }
        }
    }
    /* Tile numbers are masked to the next power of two, as the address
     * lines above the fitted ROMs are simply not connected. */
    uint32_t pow2 = 1;
    while (pow2 < tiles) pow2 <<= 1;
    s_spr_tiles_mask = pow2 - 1;
}

static uint8_t *decode_fix(const uint8_t *rom, size_t size) {
    /* 8x8, 32 bytes per tile; bytes $10/$18/$00/$08 hold column pairs
     * 0-1/2-3/4-5/6-7 for each row, left pixel in the low nibble. */
    static const int col_off[4] = {0x10, 0x18, 0x00, 0x08};
    size_t tiles = size / 32;
    uint8_t *out = (uint8_t *)malloc(tiles * 64);
    for (size_t t = 0; t < tiles; t++)
        for (int y = 0; y < 8; y++)
            for (int p = 0; p < 4; p++) {
                uint8_t b = rom[t * 32 + col_off[p] + y];
                out[t * 64 + y * 8 + p * 2] = b & 0x0F;
                out[t * 64 + y * 8 + p * 2 + 1] = b >> 4;
            }
    return out;
}

int video_load(const uint8_t *crom, size_t crom_size, const uint8_t *srom, size_t srom_size,
               const uint8_t *sfix, const uint8_t *zoom_rom) {
    decode_sprites(crom, crom_size);
    s_fix_cart = decode_fix(srom, srom_size);
    s_fix_cart_tiles = srom_size / 32;
    s_fix_bios = decode_fix(sfix, 0x20000);
    memcpy(s_zoom_rom, zoom_rom, sizeof(s_zoom_rom));
    for (int b = 0; b < 2; b++)
        for (int i = 0; i < 0x1000; i++) s_pens[b][i] = color_to_argb(0);
    return 0;
}

void video_set_fix_bios(int bios) { s_fix_use_bios = bios; }

void video_shutdown(void) {
    free(s_spr); free(s_fix_cart); free(s_fix_bios);
    s_spr = s_fix_cart = s_fix_bios = NULL;
}

/* ---- rendering ---- */

static int on_line(int scanline, int y, int rows) {
    if (rows > 0x20) rows = 0x20;
    int max_y = (y + rows * 16 - 1) & 0x1FF;
    if (max_y >= y) return scanline >= y && scanline <= max_y;
    return scanline >= y || scanline <= max_y;
}

int ng_screen_w = NG_SCREEN_W;

/* Screen column of hardware X `x`: the left margin shows the X values
 * just below 512 (sprite X wraps at 512). */
static int screen_x(int x) { return (x + (ng_screen_w - NG_SCREEN_W) / 2) & 0x1FF; }

/* Sprite copies the game asked for this frame (ng_game_t.extend), grouped
 * by the slot they copy: slot n's are s_extra[s_extra_at[n]..s_extra_at[n+1]). */
#define MAX_EXTRA 256
static int (*s_extend)(const uint16_t *, int, ng_extra_sprite_t *, int);
static ng_extra_sprite_t s_extra[MAX_EXTRA];
static int s_extra_at[382];

void video_set_extend(int (*fn)(const uint16_t *, int, ng_extra_sprite_t *, int)) { s_extend = fn; }

static void collect_extra(void) {
    ng_extra_sprite_t got[MAX_EXTRA];
    int n = s_extend ? s_extend(lspc_vram, ng_screen_w, got, MAX_EXTRA) : 0;
    if (n > MAX_EXTRA) n = MAX_EXTRA;
    int count[382] = {0};
    for (int i = 0; i < n; i++) if (got[i].slot < 381) count[got[i].slot + 1]++;
    s_extra_at[0] = 0;
    for (int k = 1; k < 382; k++) s_extra_at[k] = s_extra_at[k - 1] + count[k];
    int fill[381];
    memcpy(fill, s_extra_at, sizeof fill);
    for (int i = 0; i < n; i++) if (got[i].slot < 381) s_extra[fill[got[i].slot]++] = got[i];
}

#include "../../shared/extended/extended.h"
#include "../../shared/extended/layers.h"
#include "xfloor.h"

void x_frame(uint8_t *r) { x_bounds_frame(r); }

// Drawing for Metal Slug X. Never changes program bytes.
static int ms2_cart = 1;
static const uint8_t *ms2_p;

static int ms2_x(int n) { return (((lspc_vram[0x8400 + n] >> 7) + 128) & 511) - 128; }

static unsigned ms2_word(int pos) { return ((unsigned)ms2_p[pos] << 8) | ms2_p[pos + 1]; }

void ms2_video_profile(uint8_t *p, size_t size, int width) {
    ms2_p = 0;
    x_bounds_init(p, size, width);
    if (width <= 320 || size != 0x500000) return;
    ms2_p = p;
    if (ms2_word(0xb533a) != 0x30 || ms2_word(0xb533c) != 0x0500 || ms2_word(0xb5366) != 0x30 ||
        ms2_word(0xb5368) != 0x4880 || ms2_word(0xb537c) != 0x30 || ms2_word(0xb537e) != 0x4e80)
        ms2_p = NULL;
}

#include "xdir.h"
extern uint8_t *bus_wram(void);

typedef struct {
    MS2MapInfo m;
    int live_ring, x, y, hold;
    short ringsx[32], ringsy[32];
    int ringok, leftdone;
    int64_t fit_at;
    int pmin, pmax, k; // X's street collapse in Mission 4: patched world span, chosen offset
    unsigned sig, synsig;

    struct {
        int key, patched;
        uint32_t rom;
        uint16_t tile[32], attr[32];
    } rub[64];

    // Generated left columns.
    struct {
        int key;
        uint16_t tile[32], attr[32];
    } syn[6];

    int64_t frame;
    ExtLayer layer;
} EdgeMap;

#include "../paving.inc"
#include "xpyramid.inc"

static EdgeMap planes[4];
static int slot_for[381];

static int map_column(const MS2MapInfo *m, int world) {
    int col = world - m->base_column;
    if (m->width == 32) return col & 31;
    if (m->map == 0x358220 && m->width == 160 && world >= 128) return 128 + (world & 31);
    return ext_column(world, m->base_column, m->width, 0);
}

#include "train34.inc"
#include "latch.inc"
#include "x4debris.h"
static int x4_spawned[sizeof x4_debris / sizeof x4_debris[0]];

// X's street collapse in Mission 4. Takes a snapshot of every on-screen column of the held plane and marks the ones
// the game has re-tiled (they differ from the ROM map).
static void x_rubble_scan(EdgeMap *p) {
    p->sig = 0;
    for (int j = 0; j < 32; j++) {
        int n = p->m.ring + j, t = lspc_vram[0x8200 + n], sx = ms2_x(n);
        // Columns just past the right edge are loaded early by the game, with their height cleared until they scroll
        // in. They are read too.
        int preload = !(t & 63) && sx >= 160;
        if ((!(t & 63) && !preload) || (t & 64) || sx < 0 || sx > 319 + 64 || ((sx - p->x) & 15)) continue;
        int world = (sx - p->x) >> 4, col = map_column(&p->m, world);
        if (world < 0 || col < 0) continue;
        int h = preload ? 32 : (t & 63) > 32 ? 32 : t & 63, start = ((512 - (t >> 7) - p->y + 8) & 511) / 16, diff = 0;
        __typeof__(p->rub[0]) *e = &p->rub[world & 63];
        e->key = world + 1;
        e->rom = 0;
        for (int r = 0; r < 32; r++) {
            int a = (r - start) & 31;
            unsigned tile = a < h ? lspc_vram[n * 64 + 2 * a] : 0, attr = a < h ? lspc_vram[n * 64 + 2 * a + 1] : 0;
            e->tile[r] = tile;
            e->attr[r] = attr;
            if (r < (int)p->m.height && a < h) {
                int same = ms2_word(p->m.map + 4 * (col * p->m.height + r)) == tile;
                diff += !same;
                if (same && tile) e->rom |= 1u << r;
            }
        }
        e->patched = diff > 2;
        if (e->patched) {
            if (world < p->pmin) p->pmin = world;
            if (world > p->pmax) p->pmax = world;
        }
    }
    for (int i = 0; i < 64; i++)
        if (p->rub[i].key && p->rub[i].patched)
            for (int r = 0; r < 32; r++)
                p->sig = p->sig * 31u + p->rub[i].tile[r] * 7u + p->rub[i].attr[r] + (unsigned)p->rub[i].key;
}

// Tiles used by the game's collapse patch maps (table at 0xe6e00, 22-byte entries: map, companion, width, height). A
// visible column holding several of them, where the street map has something else, has been stamped.
static int x_patch_tile(unsigned tile) {
    static uint8_t set[65536 / 8];
    static int ready;
    if (!ready) {
        ready = 1;
        for (unsigned a = 0xe6e00;; a += 22) {
            unsigned m = (ms2_word(a) << 16) | ms2_word(a + 2), w = ms2_word(a + 8), h = ms2_word(a + 10);
            if (m < 0x340000 || m >= 0x350000 || !w || w > 64 || !h || h > 32) break;
            for (unsigned i = 0; i < w * h; i++) {
                unsigned tt = ms2_word(m + 4 * i);
                if (tt) set[tt >> 3] |= 1 << (tt & 7);
            }
        }
    }
    return tile && (set[tile >> 3] >> (tile & 7) & 1);
}

static int x_collapse_columns(EdgeMap *p, const MS2MapInfo *m) {
    int n = 0;
    for (int j = 0; j < 32; j++) {
        int c = m->ring + j, t = lspc_vram[0x8200 + c], sx = ms2_x(c);
        if (!(t & 63) || (t & 64) || sx < -16 || sx > 319 || ((sx - p->x) & 15)) continue;
        int world = (sx - p->x) >> 4, col = map_column(m, world);
        // Only the street collapse (worlds 56-90). When stalls are destroyed elsewhere on this map, the ordinary fit
        // stays.
        if (world < 56 || world > 90 || col < 0) continue;
        int h = (t & 63) > 32 ? 32 : t & 63, start = ((512 - (t >> 7) - p->y + 8) & 511) / 16, hits = 0;
        for (int r = 0; r < 32 && r < (int)m->height; r++) {
            int a = (r - start) & 31;
            if (a >= h) continue;
            unsigned tile = lspc_vram[c * 64 + 2 * a];
            hits += x_patch_tile(tile) && ms2_word(m->map + 4 * (col * m->height + r)) != tile;
        }
        n += hits >= 3;
    }
    return n;
}

// Has the game stamped its final left rubble (map 0x343c08, column 6 at world 62) into the ring yet? That column is
// off screen and often switched off, so look at every column of the ring.
static int x_left_stamped(const MS2MapInfo *m) {
    for (int j = 0; j < 32; j++) {
        int c = m->ring + j, hits = 0;
        for (int r = 0; r < 8; r++) {
            unsigned want = ms2_word(0x343c08 + 4 * (6 * 8 + r));
            if (!want) continue;
            for (int a = 0; a < 32; a++)
                if (lspc_vram[c * 64 + 2 * a] == want) {
                    hits++;
                    break;
                }
        }
        if (hits >= 4) return 1;
    }
    return 0;
}

static void x_rubble_synth(EdgeMap *p) {
    // Mirror the game's rubble about the left edge of its first column: synthesized column c is column pmin+c flipped
    // horizontally, so the pixels either side of the seam are identical. Rare palettes (shop signs, posters) would show
    // mirrored lettering, so those cells repeat the cell beside them instead.
    int freq[256] = {0}, total = 0;
    for (int w = p->pmin; w <= p->pmax; w++) {
        __typeof__(p->rub[0]) *e = &p->rub[w & 63];
        if (e->key != w + 1 || !e->patched) continue;
        for (int r = 0; r < 32; r++)
            if (e->tile[r]) {
                freq[e->attr[r] >> 8]++;
                total++;
            }
    }
    memset(p->syn, 0, sizeof p->syn);
    // Top band of the edge column (building front above the rubble, same palette as its first row): leave it empty so
    // the wall behind shows, rather than reflecting cut-off pieces of the banner.
    int top = 0;
    {
        __typeof__(p->rub[0]) *e0 = &p->rub[p->pmin & 63];
        unsigned tp = e0->attr[0] >> 8;
        while (top < 32 && (!e0->tile[top] || e0->attr[top] >> 8 == tp)) top++;
    }
    for (int c = 0; c < 6; c++) {
        int w = p->pmin + c;
        __typeof__(p->rub[0]) *e = &p->rub[w & 63];
        p->syn[c].key = p->pmin - c;
        if (e->key != w + 1) {
            if (c) {
                memcpy(p->syn[c].tile, p->syn[c - 1].tile, 64);
                memcpy(p->syn[c].attr, p->syn[c - 1].attr, 64);
            }
            continue;
        }
        for (int r = 0; r < 32; r++) {
            unsigned t = e->tile[r], a = e->attr[r];
            // A cell bringing in a new palette (a sign, the banner, the tower above the rubble) would be cut off at
            // the screen edge: mirror the neighbouring cell again instead (seamless both ways).
            unsigned pt = p->syn[c ? c - 1 : 0].tile[r], pa = p->syn[c ? c - 1 : 0].attr[r];
            // Rows where the game's edge column is still the intact map (the wall above the rubble) keep the map:
            // 0xffff = draw from ROM.
            if (r < top) {
                p->syn[c].tile[r] = 0;
                p->syn[c].attr[r] = 0;
                continue;
            }
            if (p->rub[p->pmin & 63].rom >> r & 1) {
                p->syn[c].tile[r] = 0xffff;
                p->syn[c].attr[r] = 0;
                continue;
            }
            if (c && (t && freq[a >> 8] * 12 < total || (t ? a >> 8 : 256) != (pt ? pa >> 8 : 256))) {
                t = pt;
                a = pa ^ 1;
            } else
                a ^= 1;
            p->syn[c].tile[r] = t;
            p->syn[c].attr[r] = a;
        }
    }
}

// When a layer changes its map the game writes the new columns one picture before it moves the sprites: that picture
// shows the new map at the old map's place. Match it there, any whole number of tiles up or down.
static int swapped_columns(EdgeMap *p, const MS2MapInfo *m, int *dx, int *dy) {
    int cols = 0;
    if (m->height > 32) return 0;
    for (int j = 0; j < 32; j++) {
        int n = m->ring + j, t = lspc_vram[0x8200 + n], sx = ms2_x(n);
        if (!(t & 63) || (t & 64) || (lspc_vram[0x8000 + n] & 4095) != 4095 || sx < -16 || sx > 319) continue;
        int world = ext_world_column(j, sx, p->x), origin = sx - 16 * world;
        if (map_column(m, world) < 0 || abs(origin - p->x) > 24) continue;
        int v = (512 - (t >> 7) - p->y + 8) & 511, start = v / 16, adjust = (v & 15) - 8,
            h = (t & 63) > 32 ? 32 : t & 63;
        for (int i = 0; i < 31; i++) {
            int step = (i & 1) ? (i + 1) / 2 : -(i / 2), ok = 0, test = 0;
            for (int a = 0; a < h; a++) {
                int row = (start + a) & 31;
                row += 32 * ((128 - p->y - row * 16 + 256) >> 9);
                if (p->y + row * 16 < 0 || p->y + row * 16 > 240) continue;
                row += step;
                if (row < 0 || row >= (int)m->height) continue;
                unsigned pos = city_cell(m, world, row);
                if (!pos) continue;
                test++;
                ok += ms2_word(pos) == lspc_vram[64 * n + a * 2] && ms2_word(pos + 2) == lspc_vram[64 * n + a * 2 + 1];
            }
            if (test >= 4 && ok * 4 >= test * 3) {
                dx[cols] = origin;
                dy[cols++] = p->y + adjust - 16 * step;
                break;
            }
        }
    }
    return cols;
}

// Or only part of the columns is written yet: does a good part of the picture still show the old map where it was?
static int unswapped_columns(EdgeMap *p) {
    int cols = 0, all = 0;
    for (int j = 0; j < 32; j++) {
        int n = p->m.ring + j, t = lspc_vram[0x8200 + n], sx = ms2_x(n);
        if (!(t & 63) || (t & 64) || (lspc_vram[0x8000 + n] & 4095) != 4095 || sx < -16 || sx > 319) continue;
        all++;
        int world = ext_world_column(j, sx, p->x), v = (512 - (t >> 7) - p->y + 8) & 511,
            h = (t & 63) > 32 ? 32 : t & 63, ok = 0, test = 0;
        if (sx - 16 * world != p->x || (v & 15) != 8 || map_column(&p->m, world) < 0) continue;
        for (int a = 0; a < h; a++) {
            int row = (v / 16 + a) & 31;
            row += 32 * ((128 - p->y - row * 16 + 256) >> 9);
            if (row < 0 || row >= (int)p->m.height || p->y + row * 16 < 0 || p->y + row * 16 > 240) continue;
            unsigned pos = city_cell(&p->m, world, row);
            if (!pos) continue;
            test++;
            ok += ms2_word(pos) == lspc_vram[64 * n + a * 2] && ms2_word(pos + 2) == lspc_vram[64 * n + a * 2 + 1];
        }
        cols += test >= 4 && ok * 3 >= test;
    }
    return cols >= 6 && cols * 4 >= all * 3;
}

static void edge_prepare(void) {
    memset(slot_for, 0, sizeof slot_for);
    for (unsigned i = 0; i < sizeof x4_debris / sizeof x4_debris[0]; i++) {
        x4_spawned[i] = 0;
        for (int n = 193; n < 381 && !x4_spawned[i]; n++) {
            int t = lspc_vram[0x8200 + n];
            if ((t & 63) && lspc_vram[n * 64] == x4_debris[i].tile[0] && lspc_vram[n * 64 + 1] == x4_debris[i].attr[0])
                x4_spawned[i] = 1;
        }
    }
    if (!ms2_p || ng_raw_wide || ng_screen_w <= 320) return;
    const uint8_t *ram = bus_wram();
    // At the handoff WRAM publishes both new map pointers before VRAM retires the palm ring. Keep the outgoing pair
    // only while live SCB slots agree with their last visible positions.
    int hold = 0;
    if (planes[0].m.map == 0x300500 && planes[0].m.ring == 105 && planes[1].m.map == 0x304880 &&
        planes[1].m.ring == 33 &&
        (ng_frame_start == planes[1].frame || ng_frame_start - planes[1].frame == NG_CLOCKS_PER_FRAME)) {
        MS2MapInfo next;
        if (ms2_map_info(ms2_p, ram, 0, &next) && next.map == 0x306d20) {
            int count = 0;
            for (int j = 0; j < 32; j++) {
                int n = 33 + j;
                if ((lspc_vram[0x8200 + n] & 63) && ((ms2_x(n) - planes[1].x - 16 * j) & 511) == 0) count++;
            }
            hold = count >= 10;
        }
    }

    struct {
        int ok, top;
        MS2MapInfo m;
    } late[4] = {0};

    int tops[4] = {0};
    static int swapped[4];
    for (int k = 0; k < 4; k++) {
        if (x_train_phase(ram, k)) continue;
        MS2MapInfo m;
        EdgeMap *p = &planes[k];
        if (!ms2_map_info(ms2_p, ram, k, &m) || m.height > 256) continue;
        if (k < 2 && hold) m = p->m;
        if (m.ring > 349 || m.bottom_row < -256 || m.bottom_row > 512) continue;
        if (x_city_phase(p, m, k)) continue;
        int predicted = m.previous_x;
        int top = 512 - m.previous_y - 16 * (m.bottom_row + 1);
        // The X boss scroll runs above the map origin. All 33 columns have identical 16-row banks at rows 0..15 and
        // 16..31. Wrap their vertical phase before matching the current sprite latch.
        if (m.descriptor == 0xb7420 && m.map == 0x31b080 && top > 16) top = 16 - ((16 - top) & 255);
        int hits = 0, checks = 0, cols = 0, seen = 0, dx[32], dy[32];
        int swap = p->m.map && !p->hold && p->m.ring == m.ring && (m.map != p->m.map || swapped[k]) &&
            ext_contiguous(ng_frame_start, p->frame, NG_CLOCKS_PER_FRAME);
        swapped[k] = 0;
        for (int j = 0; j < 32; j++) {
            // The X market leaves its first 91 terrain columns in ring 105 while the descriptor moves to ring 33.
            int n = m.ring + j;
            if (m.map == 0x300500 && m.ring == 33) {
                int estimated = j + 32 * ((160 - predicted - 16 * j + 256) >> 9);
                if (estimated < 91) n = 105 + j;
            }
            int t = lspc_vram[0x8200 + n];
            if (!(t & 63) || (t & 64) || (lspc_vram[0x8000 + n] & 4095) != 4095) continue;
            int sx = ms2_x(n);
            if (sx < -16 || sx > 319) continue;
            int world = ext_world_column(j, sx, predicted);
            int col = map_column(&m, world), origin = sx - 16 * world;
            seen += sx > -8 && sx < 312;
            if ((col < 0 && m.descriptor != 0xe6da8) || abs(origin - predicted) > 24) continue;
            int start = ((512 - (t >> 7) - top + 8) & 511) / 16;
            int adjust = ((512 - (t >> 7) - top + 8) & 15) - 8;
            int h = (t & 63) > 32 ? 32 : t & 63;
            // The board's vertical kick can reach or cross the eight pixel rounding point. Compare the adjacent tile
            // as well, using the active slot tile and palette, before rejecting.
            int ok = 0, test = 0;
            int sign = adjust < 0 ? -1 : 1;
            for (int pass = 0; pass < (m.descriptor == 0xb740a ? 3 : 2); pass++) {
                int step = (pass == 2 ? -sign : pass * sign);
                int matched = 0, trials = 0;
                for (int a = 0; a < h; a++) {
                    int row = (start + a + step) & 31;
                    row += 32 * ((128 - top - row * 16 + 256) >> 9);
                    if (row < 0 || row >= (int)m.height || top + row * 16 < 0 || top + row * 16 > 240) continue;
                    unsigned pos = city_cell(&m, world, row);
                    if (!pos) continue;
                    int addr = 64 * n + a * 2;
                    trials++;
                    matched += ms2_word(pos) == lspc_vram[addr] && ms2_word(pos + 2) == lspc_vram[addr + 1];
                }
                if (!pass || matched > ok) {
                    test = trials;
                    ok = matched;
                    if (pass) adjust = (((512 - (t >> 7) - top + 8) & 15) - 8) - step * 16;
                }
                if (ok * 4 >= test * 3 && m.descriptor != 0xb740a) break;
            }
            checks += test;
            hits += ok;
            if (test && ok * 3 >= test) {
                dx[cols] = origin;
                dy[cols++] = top + adjust;
            }
        }
        // X's street collapse in Mission 4. The camera locks while the game stamps rubble patches over the visible
        // columns of map 0x335d48 only, so the ROM fit fails. The last fit is held while the map, ring and scroll are
        // unchanged and the frames are contiguous.
        // Scroll of this plane's columns since the last frame, read from the sprites themselves: the camera word in
        // RAM moves a frame after the columns do, which would put a held margin one frame behind.
        int vstep = 0, votes = 0, ystep = 0, yvotes = 0;
        {
            int cnt[33] = {0}, cny[97] = {0};
            for (int j = 0; j < 32; j++) {
                int n = m.ring + j, tt = lspc_vram[0x8200 + n], sx = ms2_x(n);
                if (p->ringok && p->m.ring == m.ring && (tt & 63) && !(tt & 64)) {
                    int d = sx - p->ringsx[j];
                    if (d >= -16 && d <= 16) cnt[d + 16]++;
                    int e = (p->ringsy[j] - (tt >> 7)); // Screen rows down
                    if (e >= -48 && e <= 48) cny[e + 48]++;
                }
                p->ringsx[j] = (short)sx;
                p->ringsy[j] = (short)(tt >> 7);
            }
            p->ringok = 1;
            for (int i = 0; i < 33; i++)
                if (cnt[i] > votes) {
                    votes = cnt[i];
                    vstep = i - 16;
                }
            for (int i = 0; i < 97; i++)
                if (cny[i] > yvotes) {
                    yvotes = cny[i];
                    ystep = i - 48;
                }
        }
        int best = 0, keepx = p->x, keepy = p->y, was = p->hold;
        if (!(cols < 3 || hits * 2 < checks || hits < 6)) best = ext_consensus(dx, dy, cols, &p->x, &p->y);
        if (best < 3 && swap) {
            p->x = keepx;
            p->y = keepy;
            if (unswapped_columns(p)) {
                m = p->m;
                best = 6;
            } else {
                int c = swapped_columns(p, &m, dx, dy);
                best = c >= 6 ? ext_consensus(dx, dy, c, &p->x, &p->y) : 0;
                if (best < 6) best = 0;
            }
            swapped[k] = best >= 3;
        }
        p->hold = 0;
        // The fit still succeeds on the first frames the game stamps its rubble. Enter the collapse state on the
        // stamping frame, at the fitted position, so the margins change with the picture.
        if (best >= 3 && m.map == 0x335d48 && p->m.map == m.map && p->m.ring == m.ring &&
            ext_contiguous(ng_frame_start, p->frame, NG_CLOCKS_PER_FRAME) && x_collapse_columns(p, &m) >= 3) {
            if (!was) {
                memset(p->rub, 0, sizeof p->rub);
                p->pmin = 1 << 20;
                p->pmax = -1;
                p->k = -1;
                p->leftdone = 0;
            }
            x_rubble_scan(p);
            if (!p->leftdone) p->leftdone = x_left_stamped(&m);
            p->hold = 2; // Stays while stamped columns are in view
        }
        // X's mothership in Mission 6 (map 0x35d094): in its death shake the game moves the hull sprites 16 pixels on
        // alternate frames, and the map word in RAM follows a frame later, so the ROM fit misses. The last fit is moved
        // by the step the sprites themselves took.
        int real_fit = best >= 3;
        tops[k] = top;
        if (best < 3 && seen <= cols && cols < 3 && m.map != 0x335d48 && m.map != 0x35d094) {
            late[k].ok = 1;
            late[k].top = top;
            late[k].m = m;
        }
        if (best < 3 && m.map == 0x35d094 && p->m.map == m.map && p->m.ring == m.ring &&
            ext_contiguous(ng_frame_start, p->frame, NG_CLOCKS_PER_FRAME) && votes >= 8 && yvotes >= 8 &&
            ng_frame_start - p->fit_at <= NG_CLOCKS_PER_FRAME) {
            p->x = keepx + vstep;
            p->y = keepy + ystep;
            best = 3;
        }
        // Held frames only follow a real fit in this frame or the last one.
        if (real_fit) p->fit_at = ng_frame_start;
        if (best < 3) {
            p->x = keepx;
            p->y = keepy;
            int step = votes >= 4 ? vstep : m.previous_x - p->m.previous_x;
            if (m.map != 0x335d48 || p->m.map != m.map || p->m.ring != m.ring || step < -16 || step > 16 ||
                !ext_contiguous(ng_frame_start, p->frame, NG_CLOCKS_PER_FRAME))
                continue;
            // Follow the scroll once the camera unlocks, until the rubble has left the screen and the ROM fit succeeds
            // again.
            p->x += step;
            p->hold = 2;
            if (!was) {
                memset(p->rub, 0, sizeof p->rub);
                p->pmin = 1 << 20;
                p->pmax = -1;
                p->k = -1;
                p->leftdone = 0;
            }
            x_rubble_scan(p);
            if (!p->leftdone) p->leftdone = x_left_stamped(&m);
        }
        // Use the fitted display position, not the potentially newer RAM camera.
        ext_begin(&p->layer, m.map, m.ring, m.base_column, p->x, p->y, 128, ng_frame_start, NG_CLOCKS_PER_FRAME);
        p->m = m;
        p->frame = ng_frame_start;
        slot_for[m.ring] = k + 1;
        // Cache the actual game tiles while visible, including damage states.
        for (int j = 0; j < 32; j++) {
            int n = m.ring + j;
            if (m.map == 0x300500 && m.ring == 33 && j + 32 * ((160 - p->x - 16 * j + 256) >> 9) < 91) n = 105 + j;
            int t = lspc_vram[0x8200 + n], sx = ms2_x(n);
            if (!(t & 63) || (t & 64) || sx < -8 || sx > 311 || (sx - p->x) % 16) continue;
            int world = (sx - p->x) / 16;
            if ((world & 31) != j || map_column(&m, world) < 0) continue;
            ExtStrip *strip = ext_strip(&p->layer, world, 0, 0);
            int h = (t & 63) > 32 ? 32 : t & 63;
            int start = ((512 - (t >> 7) - p->y + 8) & 511) / 16;
            for (int a = 0; a < h; a++) {
                int row = (start + a) & 31;
                row += 32 * ((128 - p->y - row * 16 + 256) >> 9);
                if (row < 0 || row >= (int)m.height || p->y + 16 * row < 0 || p->y + 16 * row > 240) continue;
                ext_store(strip, row, lspc_vram[n * 64 + a * 2], lspc_vram[n * 64 + a * 2 + 1]);
            }
        }
    }
    for (int k = 0; k < 4; k++)
        if (late[k].ok && !slot_for[late[k].m.ring])
            for (int o = 0; o < 4; o++) {
                EdgeMap *q = &planes[o], *p = &planes[k];
                MS2MapInfo *m = &late[k].m;
                if (o == k || slot_for[q->m.ring] != o + 1 || q->live_ring || q->hold || q->frame != ng_frame_start ||
                    q->m.previous_x != m->previous_x || q->m.previous_y != m->previous_y)
                    continue;
                p->x = q->x;
                p->y = late[k].top + q->y - tops[o];
                p->hold = 0;
                p->live_ring = 0;
                ext_begin(
                    &p->layer, m->map, m->ring, m->base_column, p->x, p->y, 128, ng_frame_start, NG_CLOCKS_PER_FRAME);
                p->m = *m;
                p->frame = ng_frame_start;
                slot_for[m->ring] = k + 1;
                break;
            }
    for (int k = 0; k < 4; k++) {
        int ring = planes[k].m.ring;
        if (!ring || slot_for[ring] != k + 1) continue;
        for (int j = 0; j < 32; j++) {
            edge_controls[k][j][0] = lspc_vram[0x8200 + ring + j];
            edge_controls[k][j][1] = lspc_vram[0x8400 + ring + j];
        }
    }
}

// The east facade shares geometry with NGH-241. Read only NGH-250 tile and attribute data, including its night palette
// and animation.
static unsigned x_market_tex(unsigned base, int height, int x, int y) {
    if (x < 0 || y < 0 || y >= height * 16) return 0;
    unsigned a = base + 4 * ((x >> 4) * height + (y >> 4));
    unsigned tile = ms2_word(a), attr = ms2_word(a + 2);
    tile |= (attr & 0xf0) << 12;
    if (lspc_animation_enabled()) {
        if (attr & 8)
            tile = (tile & ~7u) | (lspc_anim_counter & 7);
        else if (attr & 4)
            tile = (tile & ~3u) | (lspc_anim_counter & 3);
    }
    int tx = (x & 15) ^ ((attr & 1) ? 15 : 0), ty = (y & 15) ^ ((attr & 2) ? 15 : 0);
    int ink = s_spr[((tile & s_spr_tiles_mask) << 8) + 16 * ty + tx];
    return ink ? 16 * (attr >> 8) + ink : 0;
}

#include "airfield.inc"

#define LAYER_TEX x_temple_tex
#define LAYER_TEMPLE 0x31b080
#define LAYER_ENDS \
    {0x3415c8, -1, 194 * 16}, {0x313320, -1, 0}, {0x358220, -1, 0}, \
        {0x345174, 1, 122 * 16}, {0x3485a8, -1, 0, 384}, {0x3485a8, 1, 120 * 16}
#include "../ends.inc"

#include "xstreet.inc"

static int x_turned(const EdgeMap *p, int u, int y, uint32_t *px) {
    // The arch's own jamb goes on. Turned round, a second lit arch would follow.
    if (p->m.map == 0x3485a8 && u >= 1920) {
        unsigned c = x_temple_tex(p->m.map, p->m.height, 1904 + (u & 15), y);
        if (c) *px = s_pens[s_pal_bank][c];
        return 1;
    }
    // Mission 4's street begins halfway through a shop sign. The rest is drawn (xstreet.inc), and the road goes on as
    // its own next 48 pixels.
    if (p->m.map == 0x335d48 && u < 0 && u >= -48) {
        if (y < 0) return 1;
        unsigned c = y < 144 ? x_street_pens[x_street_art[48 * y + 48 + u] - '0']
            : y < 176        ? 0
                             : x_temple_tex(p->m.map, p->m.height, u + 48 - 16 * p->m.base_column, y);
        if (c) *px = s_pens[s_pal_bank][c];
        return 1;
    }
    return end_turned(p, u, y, px);
}

static int portal_wall(const EdgeMap *p, int u, int y, uint32_t *pixel),
    door_seal(const EdgeMap *p, int u, int y, uint32_t *pixel);
static int edge_from = -1000; // Only from this column on: an exit's wall, painted again

static void edge_draw(EdgeMap *p, int line, uint32_t *pixels) {
    // The game stamps the final left rubble while the frame is being drawn. Every line is checked, so the margin
    // switches on the same line as the game's own columns. It does nothing once found.
    if (p->hold && !p->leftdone && p->m.map == 0x335d48 && x_left_stamped(&p->m)) p->leftdone = 1;
    int y = line - p->y;
    if (p->live_ring == 2) y &= 511;
    if (y < 0 && p->m.descriptor == 0xe6dea) {
        int pad = (ng_screen_w - 320) / 2;
        for (int x = -pad; x < 320 + pad; x++) {
            if (x >= 8 && x < 312) continue;
            unsigned c = x_temple_tex(0x33b4c8, 16, (x - p->x) & 511, y + 96);
            if (c) pixels[pad + x] = s_pens[s_pal_bank][c];
        }
    }
    if (y < 0 || y >= (int)p->m.height * 16) return;

    int r = y >> 4, pad = (ng_screen_w - 320) / 2;
    const unsigned m60 = p->m.map; // All the maps these know
    const int turned60 = m60 == 0x313320 || m60 == 0x31b080 || m60 == 0x335d48 || m60 == 0x3415c8 || m60 == 0x345174 ||
        m60 == 0x3485a8 || m60 == 0x34a3e8 || m60 == 0x358220,
              six60 = m60 == 0x34dcb0 || m60 == 0x354770 || m60 == 0x358220 || m60 == 0x35b420 || m60 == 0x35c0e0,
              temple60 = p->m.descriptor == 0xb740a || m60 == 0x30853c || m60 == 0x309100 || m60 == 0x3097b0 ||
        m60 == 0x3120c0 || m60 == 0x313320 || m60 == 0x31b080,
              start60_ = m60 == 0x3210a0 || m60 == 0x32a3a0 || m60 == 0x335d48 || m60 == 0x33b4c8;
    for (int side = 0; side < 2; side++) {
        int end = side ? 320 + pad : 8;
        for (int x = side ? 312 : -pad; x < end; x++) {
            if (x < edge_from) continue;
            y = line - p->y;
            if (p->live_ring == 2) y &= 511;
            r = y >> 4;
            int u = x - p->x, world = u >> 4, col = map_column(&p->m, world);
            if (turned60 &&
                (temple_wall(p, u, y, &pixels[x + pad]) || portal_wall(p, u, y, &pixels[x + pad]) ||
                    door_seal(p, u, y, &pixels[x + pad]) || x_turned(p, u, y, &pixels[x + pad])))
                continue;
            // City, tunnel and sewer. The layout of the corresponding map is used again, but all artwork comes from
            // the current X cartridge.
            if (p->m.map == 0x345174 && u < 0 && u >= -48) {
                int v = u + (y >= 224 ? 256 : 768);
                unsigned c = x_temple_tex(p->m.map, p->m.height, v, y);
                if (c) pixels[x + pad] = s_pens[s_pal_bank][c];
                continue;
            }
            if (p->m.map == 0x347da8 && world < 0) col = world + 24;
            if (p->m.map == 0x3485a8) {
                if (world < 0) col = world + 15;
                if (world >= 120 && world < 124) col = world - 4;
            }
            if (p->m.map == 0x34a3e8) {
                if (world < 0) col = world + (r < 10 ? 12 : r < 16 ? 32 : 8);
                if (world >= 180 && world < 183) col = world - (r < 8 ? 12 : r == 15 ? 32 : r == 16 ? 16 : 20);
            }
            if (six60 && x_six_edge(p, u, y, &pixels[x + pad])) continue;
            if ((temple60 && x_temple_edge(p, u, y, &pixels[x + pad])) ||
                (start60_ && x_start34(p, u, y, &pixels[x + pad])))
                continue;
            if (p->m.map == 0x304e80 && col < 0 && world >= 128) col = 124 + (world & 3);
            if (p->m.map == 0x300500 && world >= 240) {
                int q = u - 3840;
                {
                    // Extend the two rails with separate perspective slopes. The crosspieces run diagonally between
                    // them.
                    if (y < 63) {
                        int top = 28 + (q + 2) / 5, bottom = 42 + q / 9;
                        int v = y - top, lower = y - bottom;
                        int phase = (q + y + 10) % 22;
                        int sx = 0, sy = 0;
                        if (v >= 0 && v < 6) {
                            sx = 315 + q % 5;
                            sy = 28 + v;
                        } else if (lower >= 0 && lower < 5) {
                            sx = 311 + q % 9;
                            sy = 42 + lower;
                        } else if (v >= 6 && lower < 0 && phase >= 10) {
                            sx = phase == 10 ? 303 : phase == 11 ? 304 : 308 + phase % 7;
                            sy = 37;
                        } else
                            continue;
                        unsigned c = x_market_tex(p->m.map, p->m.height, 3520 + sx, sy);
                        if (c) pixels[x + pad] = s_pens[s_pal_bank][c];
                        continue;
                    }
                    // The shadow, plaster and curb have different vanishing lines. Use only this wall, with no second
                    // shop front.
                    int v = 3822 + q % 18, z = y;
                    if (y < 88) {
                        z -= (q + 1) / 4 + (3839 - v) / 7;
                        if (y > 76) z += ((y - 76) * (y - z)) / 12;
                        if (z < 63) continue;
                    } else if (y < 151) {
                        v = 3822 + (q + (y / 7) * 4) % 18;
                    } else if (y < 197) {
                        // Continue the small window jamb, then unbroken plaster.
                        int noise = ((q * 37 + y * 53 + q * y * 13) ^ (y >> 1)) & 15;
                        v = q < 2 ? 3838 + q : 3800 + ((q + 2 * (y / 5)) % 16);
                        if (y >= 157 && y <= 178 && q > 1) v = 3803 + (q + 2 * (y / 7)) % 12;
                        if (y > 177 && y < 192) v = 3802 + (q + noise / 6) % 16;
                    } else if (y < 217) {
                        v = 3824 + ((q + (y >> 2) * 2) & 15);
                        if (y >= 210 && q >= 13) z += (q + 3) / 16;
                        if (z > 216) z = 216;
                    } else if (y < 256 && q < 40) {
                        // The curb falls one pixel per 13 across the road. Pen indices retain palette fades and camera
                        // shake.
                        // The curb uses 45, but the asphalt changes to 42 on row 15. Keep the cartridge's own palette.
                        int attr = ms2_word(p->m.map + 4 * (239 * p->m.height + (y >> 4)) + 2);
                        int base = (attr >> 8) * 16;
                        int ink = paving_get(p->m.map)[y - 217][q] - '0';
                        if (ink < 0) continue;
                        // Pen 4 is a road grey in 42, but the kerb's orange in 45.
                        if (ink == 4 && y < 240) ink = 3;
                        pixels[x + pad] = s_pens[s_pal_bank][base + ink];
                        continue;
                    } else {
                        v = 3816 + (q + 2 * (y / 4)) % 24;
                    }
                    unsigned ink = x_market_tex(p->m.map, p->m.height, v, z);
                    if (ink) pixels[x + pad] = s_pens[s_pal_bank][ink];
                    continue;
                }
            }
            if (u < 0 && p->m.map == 0x300500) {
                int d = -u;
                int src = d % 20;
                if (src > 10) src = 20 - src;
                int depth = d + src;
                int sy = y < 168 ? y + depth / 6 : y < 198 ? y - depth / 4 : y - depth / 7;
                if (sy < 0 || sy >= 288) continue;
                unsigned a = p->m.map + 4 * (sy >> 4);
                unsigned tile = ms2_word(a), attr = ms2_word(a + 2);
                tile |= (attr & 0xf0) << 12;
                int tx = src ^ ((attr & 1) ? 15 : 0), ty = (sy & 15) ^ ((attr & 2) ? 15 : 0);
                int ink = s_spr[((tile & s_spr_tiles_mask) << 8) + 16 * ty + tx];
                if (ink) pixels[x + pad] = s_pens[s_pal_bank][(attr >> 8) * 16 + ink];
                continue;
            }
            if (u < 0 && p->m.map == 0x304880) col = world + 64;
            if (u < 0 && p->m.map == 0x304e80) col = world + 32;
            unsigned tile, attr;
            int j = world & 31;
            if (p->hold) {
                // Rubble the game drew (now or while on screen) is used as is. Behind the rubble (left, never shown by
                // the original) continue with a contiguous run of rubble columns. Right of the rubble, fall through to
                // the ROM map: that is the real street ahead.
                int use = 0;
                if (r < 0 || r >= 32) {
                } else if (p->rub[world & 63].key == world + 1 && p->rub[world & 63].patched) {
                    tile = p->rub[world & 63].tile[r];
                    attr = p->rub[world & 63].attr[r];
                    use = 1;
                } else if (p->m.map == 0x335d48 && p->leftdone && world >= 56 && world <= 62) {
                    // The game's own finished rubble for the left part of the collapse (patch map 0x343c08, 7x8,
                    // stamped at world 56, row 4) is off camera; draw it. Other rows keep the map, as the game leaves
                    // them.
                    if (r >= 4 && r < 12) {
                        unsigned cell = 0x343c08 + 4 * ((world - 56) * 8 + (r - 4));
                        tile = ms2_word(cell);
                        attr = ms2_word(cell + 2);
                        use = 1;
                    }
                } else if (p->leftdone && world < p->pmin && p->pmin < p->pmax && p->pmin - world <= 6) {
                    if (p->k < 0 || p->synsig != p->sig) {
                        x_rubble_synth(p);
                        p->k = 1;
                        p->synsig = p->sig;
                    }
                    tile = p->syn[p->pmin - 1 - world].tile[r];
                    attr = p->syn[p->pmin - 1 - world].attr[r];
                    use = tile != 0xffff;
                }
                if (use) {
                    if (!tile) continue;
                    unsigned pen = ext_tile_pen(
                        s_spr, s_spr_tiles_mask, tile, attr, u, y, lspc_animation_enabled(), lspc_anim_counter);
                    if (pen && ext_margin(ext_view(ng_screen_w, 304), x + pad))
                        pixels[x + pad] = s_pens[s_pal_bank][pen];
                    continue;
                }
            }
            if (p->live_ring == 4) {
                if (world < 0 || world >= 20 || r < x_hull_skip[j]) continue;
                int index = (p->m.ring + j) * 64 + 2 * (r - x_hull_skip[j]);
                tile = lspc_vram[index];
                attr = lspc_vram[index + 1];
            } else if (p->live_ring == 3) {
                if (world < 240 || world >= 260) {
                    int c = 0;
                    if (world >= 0 && world < 240) c = x_temple_tex(0x32a3a0, 16, u, y);
                    if (world >= 267 && world < 430) c = x_temple_tex(0x32dfa0, 10, u - 4160, y - 96);
                    if (c) pixels[x + pad] = s_pens[s_pal_bank][c];
                    continue;
                }
                int index = (p->m.ring + j) * 64 + 2 * r;
                tile = lspc_vram[index];
                attr = lspc_vram[index + 1];
            } else if (p->live_ring) {
                int rr = p->live_ring == 2 ? r : (((line - p->y) & 511) >> 4);
                if (p->live_ring == 2 && p->m.ring == 33 && track_col[j] >= 0) {
                    if (r >= 24) continue;
                    unsigned a = 0x3210a0 + 4 * (track_col[j] * 24 + r);
                    tile = ms2_word(a);
                    attr = ms2_word(a + 2);
                    unsigned pen = tile ? ext_tile_pen(s_spr, s_spr_tiles_mask, tile, attr, u, y,
                                              lspc_animation_enabled(), lspc_anim_counter)
                                        : 0;
                    if (pen && ext_margin(ext_view(ng_screen_w, 304), x + pad))
                        pixels[x + pad] = s_pens[s_pal_bank][pen];
                    continue;
                }
                if (p->live_ring == 2 && p->m.ring == 33) {
                    rr -= track_start[j];
                    if (rr < 0 || rr >= track_rows[j]) continue;
                }
                int index = (p->m.ring + j) * 64 + 2 * rr;
                tile = lspc_vram[index];
                attr = lspc_vram[index + 1];
            } else {
                unsigned a = col < 0 ? city_cell(&p->m, world, r) : p->m.map + 4 * (col * p->m.height + r);
                if (!a) continue;
                tile = ms2_word(a);
                attr = ms2_word(a + 2);
                // X deliberately consults history only on the left.
                const ExtCell *saved = side ? NULL : ext_read(&p->layer, world, r);
                if (saved) {
                    tile = saved->tile;
                    attr = saved->attr;
                }
            }
            unsigned pen =
                ext_tile_pen(s_spr, s_spr_tiles_mask, tile, attr, u, y, lspc_animation_enabled(), lspc_anim_counter);
            if (pen && ext_margin(ext_view(ng_screen_w, 304), x + pad)) pixels[x + pad] = s_pens[s_pal_bank][pen];
        }
    }
    // X's street collapse in Mission 4: the debris strip right of the rubble is a chain of game sprites that are only
    // made as they near the screen. Until each column is made, the game's own column (x4debris.h) is drawn in the right
    // margin.
    if (p->hold && p->leftdone && p->m.map == 0x335d48) {
        int pad = (ng_screen_w - 320) / 2;
        for (unsigned i = 0; i < sizeof x4_debris / sizeof x4_debris[0]; i++) {
            if (x4_spawned[i]) continue;
            int sl = (line - (0x200 - x4_debris[i].yreg)) & 0x1ff;
            if (sl >= 16 * x4_debris[i].h) continue;
            unsigned tile = x4_debris[i].tile[sl >> 4], attr = x4_debris[i].attr[sl >> 4];
            if (!tile) continue;
            for (int px = 0; px < 16; px++) {
                int nx = p->x + x4_debris[i].px + px;
                if (nx < 312 || nx >= 320 + pad) continue;
                unsigned pen = ext_tile_pen(
                    s_spr, s_spr_tiles_mask, tile, attr, px, sl, lspc_animation_enabled(), lspc_anim_counter);
                if (pen && ext_margin(ext_view(ng_screen_w, 304), nx + pad)) pixels[nx + pad] = s_pens[s_pal_bank][pen];
            }
        }
    }
}

// The first pass uploads tiles into unused slots. Only the second pass, which enables them with SCB3, is captured. The
// two buffers allocate from opposite ends. The controller can still be writing at line 16.
extern int64_t ng_cycles;
extern uint16_t bus_peek16(uint32_t);

typedef struct {
    int x, y, height, rows, slot;
    uint16_t attr, zoom, tile[32];
} SideColumn;

typedef struct {
    int slot;
    uint16_t ctl, x, tile, attr;
} Witness;

typedef struct {
    int count, nw;
    Witness w[16];
    SideColumn c[192];
} SideList;

static struct {
    SideList bank[2];
    int current;
    int64_t last;
} xs;

// What has just left the wide picture. It is only needed to know when its last column on screen is done with, so it
// isn't saved.
static struct {
    int n;

    struct {
        int x, y;
        uint16_t tile, attr;
    } c[32];
} xs_past[2];

// The slots each list has taken so far. Not saved, because it is there again with the next list.
static short xs_from[2], xs_to[2];
// Mission 6's dock door. The game only draws its left 64 pixels, a little past the middle of the crossed beams,
// because the 4:3 picture ends there. There is no artwork for the rest. The right side is the left one turned round
// about the middle of the cross (pixel 52.5), and the lintel in front of it goes on with its own columns (side_copy).
// There are three pictures of the door, four columns of eight tiles each.
static SideColumn *past60(int b, int before, int extra);
static void gone60(int b);

// tile: its first one. eye: the row its perspective leaves level.
static const struct {
    int list, tile, eye;
} dock_door[3] = {{0x2d3564, 0xfc0b, 0}, {0x2d35ac, 0xfc2b, 30}, {0x2d35f4, 0xfc4b, 120}};

static void side_add(SideList *q, int x, int y, int rows, unsigned list, uint16_t attr, int slot) {
    int pad = (ng_screen_w - 320) / 2;
    if (on60 && ((x < -pad - 15 && x >= -pad - 39) || (x >= 320 + pad && x < 344 + pad))) {
        SideColumn *c = past60((int)(q - xs.bank), q->count, 1);
        if (c) {
            *c = (SideColumn){x, y, rows, rows, slot, attr, 0xffff, {0}};
            for (int j = 0; j < rows; j++) c->tile[j] = bus_peek16(list + 2 * j);
        }
    }
    if (x < -pad - 15 || x >= 320 + pad || q->count >= 192) return;
    side60((int)(q - xs.bank), q->count + 4096);
    SideColumn *c = &q->c[q->count++];
    *c = (SideColumn){x, y, rows, rows, slot, attr, 0xffff, {0}};
    for (int j = 0; j < rows; j++) c->tile[j] = bus_peek16(list + 2 * j);
}

// Fixed scenery sprites that end where their map does. In the margin the map repeats (x_six_edge, edge_draw) and the
// sprite's own columns repeat with it, dx pixels away. These are the dock lintel and the bright pipe at Mission 5's
// sewer start.
static const struct {
    int list, tile, dx, rows;
} side_copy[] = {
    {0x2d364a, 0xfc60, 48, 7},
    {0x2d3658, 0xfc59, 48, 7},
    {0x2d3666, 0xfc52, 48, 7},
    {0x2d2686, 0xf79e, -192, 4},
    {0x2d268e, 0xf7a2, -192, 4},
    {0x2d2696, 0xf7a6, -192, 4},
};

// The awning over Mission 1's last shop front. The game only draws its left part, up to the edge of the 4:3 picture.
// The whole awning is in the cartridge for the street before it, with the same pattern and the same four pictures of
// the wind. These are its next three columns. up: how much higher that list starts.
static const struct {
    int list, tile, next, rows, up;
} awning[4] = {
    {0x2cd98c, 0xe3ed, 0x2cd83e, 4, 12},
    {0x2cd9be, 0xe39d, 0x2cd898, 3, 0},
    {0x2cd9f0, 0xe3fb, 0x2cd8ea, 3, 1},
    {0x2cda22, 0xe409, 0x2cd93c, 3, 3},
};

static void side_submit(SideList *q, int x, int y, unsigned list, uint16_t attr, int slot) {
    if (list < 0x2cd98c || list > 0x2d3666) return;
    int tile = bus_peek16(list); // The ROM bank may be another one
    for (int f = 0; f < 3; f++)
        for (int i = 0; i < 3; i++)
            if (list == (unsigned)dock_door[f].list + 16 * i && tile == dock_door[f].tile - 8 * i)
                side_add(q, x + 90 - 32 * i, y, 8, list, attr ^ 1, slot);
    for (int f = 0; f < 4; f++)
        if (list == (unsigned)awning[f].list && tile == awning[f].tile)
            for (int i = 0; i < 3; i++)
                side_add(q, x + 16 + 16 * i, (y - awning[f].up) & 511, awning[f].rows,
                    awning[f].next + 2 * i * awning[f].rows, attr, slot);
    for (unsigned i = 0; i < sizeof side_copy / sizeof side_copy[0]; i++)
        if (list == (unsigned)side_copy[i].list && tile == side_copy[i].tile)
            side_add(q, x + side_copy[i].dx, y, side_copy[i].rows, list, attr, slot);
}

// One line of a turned door column. The wall comes nearer to the right, so its lines go on spreading from the eye's
// row.
static int dock_door_line(const SideColumn *c, int line, uint32_t *row) {
    if (c->attr != 0x3c21) return 0;
    for (int f = 0; f < 3; f++)
        for (int i = 0; i < 3; i++) {
            if (c->tile[0] != dock_door[f].tile - 8 * i) continue;
            int dy = ((line - c->y + 128) & 511) - 128, pad = (ng_screen_w - 320) / 2;
            for (int j = 0; j < 16; j++) {
                int m = 16 * i + 15 - j, p = 105 - m,
                    e = dock_door[f].eye; // m: the pixel of the door shown. p: where it stands.
                int s = dy < -64 || p < 64 ? -1 : e + ((dy - e) * (4560 + 9 * (m - 12))) / (4560 + 9 * (p - 12));
                if (s < 0 || s >= 128) continue;
                unsigned tile = c->tile[s >> 4] | 0x20000;
                ext_put(ext_view(ng_screen_w, 304), row, c->x + pad + j,
                    s_spr[((tile & s_spr_tiles_mask) << 8) + 16 * (s & 15) + 15 - j], s_pens[s_pal_bank] + 16 * 0x3c);
            }
            return 1;
        }
    return 0;
}

static int show;
static void leave_frame(void);

static void actor_frame(void) {
    if (ng_cycles < xs.last || ng_frame_start - xs.last > 8 * NG_CLOCKS_PER_FRAME) {
        memset(&xs, 0, sizeof xs);
        memset(xs_from, 0, sizeof xs_from);
        memset(xs_to, 0, sizeof xs_to);
    }
    leave_frame();
}

// What the game deletes past the edges of the 4:3 picture goes on in the strip.
#define LEAVE_X

enum {
    LEAVE_BASE = 0x1624,
    LEAVE_SIZE = 0xb0,
    LEAVE_OBJECTS = 113,
    LEAVE_DELETE = 0x4126,
    LEAVE_ATTACK = 0x49e8,
    LEAVE_MISSION = 0xc2f4,
    LEAVE_PART = 0xc2fa,
    LEAVE_ANY = 0x19504,
    LEAVE_LISTS = 2
};

#define LEAVE_GAME ms2_p
static int fringe_wall;
#include "../leave.inc"

// What can be hit: the game's own two lists.
static void leave_targets(void) {
    static const unsigned T[2] = {0x1063e4, 0x106596};
    for (int k = 0; k < 2; k++) {
        int c = bus_peek16(T[k] + 0x100);
        for (int n = 0; n < c && n < 64; n++) {
            int i = leave_index(bus_peek16(T[k] + 4 * n + 2));
            if (i >= 0 && bus_peek16(T[k] + 4 * n) == 0x10) lv.o[i].tag |= 1;
        }
    }
}

void xsubmit(unsigned pc, const unsigned *d, const unsigned *a) {
    // 4:3 has no lists of the sides. There this only notes which object each column belongs to.
    const int seen60 = on60 && ms2_p && !(ng_raw_wide || ng_screen_w <= 320);
    if ((!ms2_p || ng_raw_wide || ng_screen_w <= 320) && !on60) return;
    if (pc < 0xb982 || (pc >= 0xd2f0 && pc < 0xead6) || pc > 0x100dc) return;
    int b = pc >= 0xead6;
    if (a[0] != (b ? 0x10a94e : 0x109948) || a[6] != 0x3c0000 || (a[4] != 0x10b954 && a[4] != 0x10b95c) || (a[3] & 1))
        return;
    if (on60) {
        drawn60x(b, (int)(d[6] & 65535) + !b, d, a);
        if (!seen60) return;
    }
    SideList *q = xs.bank + b;
    if (xs.current != b || ng_cycles - xs.last > NG_CLOCKS_PER_FRAME / 2) {
        xs.current = b;
        q->count = q->nw = 0;
        xs_from[b] = xs_to[b] = 0;
        xs_past[b].n = 0;
        if (on60) gone60(b);
        leave_batch(b);
    }
    xs.last = ng_cycles;
    int slot = (d[6] & 65535) + !b;
    unsigned ctl = d[6] >> 16;
    int rows = ctl & 63, h = ((d[7] & 255) >> 1) + 1;
    if (!rows || rows > 32 || h > 32 || (ctl & 64)) return;
    int flip =
        (pc >= 0xbefa && pc < 0xc4c4) || (pc >= 0xcbf8 && pc < 0xd2f0) || (pc >= 0xf046 && pc < 0xf608) || pc >= 0xfd34;
    // As the game's own check takes it. D5 can be 2048 too low, as for Mission 3's streams.
    const int x = ((int16_t)d[2] >> 6) - 8;
    LeaveTaken *t =
        leave_column(b, (int)(a[2] - a[0]) - 0x404, slot, x, (512 - (ctl >> 7)) & 511, rows, h);
    if (t) {
        t->c.attr = (uint16_t)d[1];
        t->c.zoom =
            (!b && pc >= 0xc4c4) || (b && pc >= 0xf608) ? (d[4] & 0xff00) | (bus_peek16(a[2] + 4) & 255) : 0xffff;
        for (int j = 0; j < h; j++) t->c.tile[j] = bus_peek16(a[3] + 2 * (flip ? h - 1 - j : j));
    }
    if (!flip) side_submit(q, x, (512 - (ctl >> 7)) & 511, a[3], (uint16_t)d[1], slot);
    if ((uint16_t)d[2] < 0x5000) {
        if (slot >= 1 && slot <= 380) {
            if (!xs_from[b]) xs_from[b] = slot;
            xs_to[b] = slot;
        }
        if (q->nw < 16 && slot >= 1 && slot <= 380) {
            q->w[q->nw++] =
                (Witness){slot, ctl, (uint16_t)d[5], bus_peek16(a[3] + (flip ? 2 * (h - 1) : 0)), (uint16_t)d[1]};
        }
        return;
    }
    int pad = (ng_screen_w - 320) / 2;
    int y = (512 - (ctl >> 7)) & 511;
    if (on60 && ((x < -pad - 15 && x >= -pad - 39) || (x >= 320 + pad && x < 344 + pad)) &&
        !(y >= 240 && y + rows * 16 < 528)) {
        int scale = (!b && pc >= 0xc4c4) || (b && pc >= 0xf608);
        SideColumn *c = past60(b, q->count, 0);
        if (c) {
            c->x = x;
            c->y = y;
            c->height = h;
            c->rows = rows;
            c->slot = slot;
            c->attr = (uint16_t)d[1];
            c->zoom = scale ? ((d[4] & 0xff00) | (bus_peek16(a[2] + 4) & 255)) : 0xffff;
            for (int j = 0; j < h; j++) c->tile[j] = bus_peek16(a[3] + 2 * (flip ? h - 1 - j : j));
        }
    }
    if ((x < -pad - 15 && x >= -pad - 31) || (x >= 320 + pad && x < 336 + pad)) {
        if (xs_past[b].n < 32) {
            int k = xs_past[b].n++;
            xs_past[b].c[k].x = x;
            xs_past[b].c[k].y = y;
            xs_past[b].c[k].attr = (uint16_t)d[1];
            xs_past[b].c[k].tile = bus_peek16(a[3] + (flip ? 2 * (h - 1) : 0));
        }
        return;
    }
    if (x < -pad - 15 || x >= 320 + pad || q->count >= 192) return;
    if (y >= 240 && y + rows * 16 < 528) return;
    int scale = (!b && pc >= 0xc4c4) || (b && pc >= 0xf608);
    side60((int)(q - xs.bank), q->count);
    SideColumn *c = &q->c[q->count++];
    c->x = x;
    c->y = y;
    c->height = h;
    c->rows = rows;
    c->slot = slot;
    c->attr = (uint16_t)d[1];
    c->zoom = scale ? ((d[4] & 0xff00) | (bus_peek16(a[2] + 4) & 255)) : 0xffff;
    for (int j = 0; j < h; j++) c->tile[j] = bus_peek16(a[3] + 2 * (flip ? h - 1 - j : j));
}

static int xlive(const SideList *q) {
    for (int i = 0; i < q->nw; i++) {
        const Witness *w = q->w + i;
        int n = w->slot;
        if (lspc_vram[0x8200 + n] == w->ctl && lspc_vram[0x8400 + n] == w->x && lspc_vram[n * 64] == w->tile &&
            lspc_vram[n * 64 + 1] == w->attr)
            return 1;
    }
    return 0;
}

// Sprites past the edge, each at the slot the game had reached when it left it out, so whatever the game draws later
// covers it. at: a slot, or 381 for those past the last one. fringe_open() sorts them once per line. The game switches
// the new list on column by column, often well into the picture, and only then the old one off, all at once. A column
// of the old one stays until the new one has it.
static short fringe_first[382], fringe_next[LEAVE_FIRST + LEAVE_ROOM];
// From 192 on: columns of the other list.
static int fringe_line = -1, fringe_both;
// What the new one has already: columns of the other list, and its slots across the edge of the 4:3 picture, whose
// part in the margin goes too.
static uint8_t fringe_gone[192], fringe_kept[382];

static const SideColumn *fringe_column(int k) { return k < 192 ? &xs.bank[show].c[k] : &xs.bank[show ^ 1].c[k - 192]; }

static int slot_at(int n) { return (((lspc_vram[0x8400 + n] >> 7) + 128) & 511) - 128; }

// side: its number among the columns left out, or -1.
typedef struct {
    int x, y, slot, side;
    uint16_t tile, attr;
} FringeItem;

// A sprite written now shows two lines further down. Slots the new list has taken over are no longer the old one's.
static int fringe_items(const SideList *q, int b, int line, FringeItem *v) {
    int64_t then = ng_frame_start + (line - 3) * NG_CLOCKS_PER_LINE + NG_RASTER_SHIFT;
    int n = 0, step = b ? -1 : 1;
    for (int i = 0; i < q->count; i++)
        v[n++] = (FringeItem){q->c[i].x, q->c[i].y & 511, q->c[i].slot, i, q->c[i].tile[0], q->c[i].attr};
    for (int s = xs_from[b]; s && step * (xs_to[b] - s) >= 0; s += step)
        if (!(b != show && xs_from[show] && (s - xs_from[show]) * step <= 0 && (s - xs_to[show]) * step >= 0) &&
            (lspc_vram[0x8200 + s] & 63) && (lspc_sprite_at(0x200 + s, then) & 63))
            v[n++] = (FringeItem){slot_at(s), (512 - (lspc_vram[0x8200 + s] >> 7)) & 511, s, -1, lspc_vram[64 * s],
                lspc_vram[64 * s + 1]};
    return n;
}

static int fringe_near(const FringeItem *a, const FringeItem *b) {
    return !((a->attr ^ b->attr) & 0xff00) && abs(a->x - b->x) <= 8 && ((a->y - b->y + 16) & 511) <= 32;
}

// The new list has a column of the old one when the same picture is there in about the same place, one for one,
// because an object can have several columns there. What is left is the next picture of a movement. For that the same
// colours are enough, but not to cut a column that stands across the edge of the 4:3 picture: half of that is the
// game's own.
static void fringe_replaced(int line) {
    static FringeItem a[640], o[640];
    static uint8_t used[640], gone[640];
    int n = fringe_items(&xs.bank[show], show, line, a), m = fringe_items(&xs.bank[show ^ 1], show ^ 1, line, o);
    for (int i = 0; i < xs_past[show].n; i++)
        a[n++] = (FringeItem){
            xs_past[show].c[i].x, xs_past[show].c[i].y & 511, 0, -1, xs_past[show].c[i].tile, xs_past[show].c[i].attr};
    for (int s = 0; s < lv.l[show].n; s++) {
        const LeaveShown *v = lv.l[show].s + s;
        const LeaveKept *q = lv.k + v->kept;
        for (int i = 0; i < q->n && n < 640; i++)
            a[n++] = (FringeItem){q->c[i].x + v->dx, (q->c[i].y - v->dy) & 511, 0, -1, q->c[i].tile[0], q->c[i].attr};
    }
    memset(fringe_gone, 0, sizeof fringe_gone);
    memset(fringe_kept, 0, sizeof fringe_kept);
    memset(used, 0, sizeof used);
    memset(gone, 0, sizeof gone);
    for (int i = 0; i < m; i++)
        for (int k = 0; k < n; k++)
            if (a[k].tile == o[i].tile && !used[k] && fringe_near(a + k, o + i)) {
                used[k] = gone[i] = 1;
                break;
            }
    for (int i = 0; i < m; i++) {
        for (int k = 0; k < n && !gone[i] && o[i].side >= 0; k++) gone[i] = !used[k] && fringe_near(a + k, o + i);
        if (!gone[i]) continue;
        if (o[i].side >= 0)
            fringe_gone[o[i].side] = 1;
        else
            fringe_kept[o[i].slot] = 1;
    }
}

static void fringe_open(int line) {
    for (int i = 0; i < 382; i++) fringe_first[i] = -1;
    fringe_line = line;
    fringe_both = 0;
    if (!ms2_p || ng_raw_wide || ng_screen_w <= 320) return;
    // There is no scrolling layer in this scene (the credits): no sprite strips are handed out to any of the four, and
    // the last three have no map (the first keeps a stray value). What waits beside the 4:3 picture there was never
    // part of it.
    const uint8_t *ram = bus_wram();
    if ((ms2_dir16(ram + 0xc72e + 44) & ms2_dir16(ram + 0xd7b6 + 44) & ms2_dir16(ram + 0xe83e + 44) &
            ms2_dir16(ram + 0xe8c6 + 44)) == 0xffff &&
        !(ms2_dir32(ram + 0xd7b6 + 46) | ms2_dir32(ram + 0xe83e + 46) | ms2_dir32(ram + 0xe8c6 + 46)))
        return;
    show = xs.current;
    if (!xlive(xs.bank + show)) {
        show ^= 1;
        if (!xlive(xs.bank + show)) return;
    }
    fringe_both = xlive(xs.bank + (show ^ 1));
    if (fringe_both) fringe_replaced(line);
    for (int o = 0; o <= fringe_both; o++) {
        const SideList *q = &xs.bank[show ^ o];
        for (int i = q->count - 1; i >= 0; i--) {
            int k = show ^ o ? q->count - 1 - i : i, n = q->c[k].slot;
            if (n < 0 || n > 381) n = 381;
            if (o && fringe_gone[k]) continue;
            k += 192 * o;
            fringe_next[k] = fringe_first[n];
            fringe_first[n] = k;
        }
    }
    // What is kept goes among the others at its slot, behind them.
    for (int s = 0, m = 0; s < lv.l[show].n; s++) {
        const LeaveKept *q = lv.k + lv.l[show].s[s].kept;
        int n = leave_slot(show, q);
        if (n < 1 || n > 381) n = 381;
        for (int i = 0; i < q->n && m < LEAVE_ROOM; i++) {
            leave_of[m] = (short)(show << 12 | s << 6 | i);
            fringe_next[LEAVE_FIRST + m] = fringe_first[n];
            fringe_first[n] = LEAVE_FIRST + m++;
        }
    }
}

// Doorways whose wall stands in front of whatever has gone through (Mission 2's temple entrance and the mine's end
// door). The 4:3 picture ends at the door frame, the wide one shows the wall beyond it. at: the wall's first map pixel.
static int fringe_wall = 1 << 20;
static int fringe_ring;

static void fringe_walls(int line) {
    // top: open sky above it.
    static const struct {
        unsigned map;
        int at, top;
    } walls[] = {{0x30853c, 632, 48}, {0x3097b0, 2720, 0}};

    fringe_wall = 1 << 20;
    fringe_ring = 0;
    for (int k = 0; k < 4; k++)
        for (unsigned i = 0; i < sizeof walls / sizeof walls[0]; i++) {
            int ring = planes[k].m.ring, x = walls[i].at + planes[k].x;
            if (ring && slot_for[ring] == k + 1 && planes[k].m.map == walls[i].map && x >= 304 &&
                line - NG_FIRST_VISIBLE - planes[k].y >= walls[i].top) {
                fringe_wall = x;
                fringe_ring = ring;
            }
        }
}

static int slot_of_plane(int n) {
    for (int k = 0; k < 4; k++) {
        int ring = planes[k].m.ring;
        if (ring && slot_for[ring] == k + 1 && n >= ring && n < ring + 32) return 1;
    }
    return 0;
}

// at: a slot. 381: all that is left after the last slot. -1: the market's domes. -2: what is behind the wall.
static void draw_fringe(int line, uint32_t *row, int at) {
    if (!ms2_p || ng_raw_wide || ng_screen_w <= 320) return;
    const SideList *q = &xs.bank[show], *old = &xs.bank[show ^ 1];
    // The domes and what is behind the wall: list by list, the old one first.
    int pad = (ng_screen_w - 320) / 2, ahead = at < 0 && fringe_both ? old->count : 0;
    if (at == -3) {
        for (int n = 0; n < 382; n++)
            if (fringe_first[n] >= 0) {
                draw_fringe(line, row, n);
                fringe_first[n] = -1;
            }
        return;
    }
    for (int k = at < 0 ? 0 : fringe_first[at]; at < 0 ? k < ahead + q->count : k >= 0;
        k = at < 0 ? k + 1 : fringe_next[k]) {
        if (at < 0 && k < ahead && fringe_gone[show ? k : ahead - 1 - k]) continue;
        if (at >= 0 && k >= LEAVE_FIRST) {
            int o = leave_of[k - LEAVE_FIRST];
            leave_put(&lv.l[o >> 12].s[o >> 6 & 63], o & 63, line, row);
            continue;
        }
        const SideColumn *c = at >= 0 ? fringe_column(k)
            : k < ahead               ? &old->c[show ? k : ahead - 1 - k]
                                      : &q->c[show ? q->count - 1 - (k - ahead) : k - ahead];
        // Dome strips are behind the market roof even after the game skips their SCB write.
        const ExtPriority roof = {0x8a10, 0x531a, 0x537a, 105};
        int active = slot_for[105] == 1 && planes[0].m.ring == 105;
        int dome = ext_priority(roof, active, c->attr, c->tile[0]) != 0;
        if (dome != (at == -1)) continue;
        if (dock_door_line(c, line, row)) continue;
        int dy = (line - c->y) & 511;
        if (dy >= c->rows * 16) continue;
        int hi = dy & 256;
        int z = s_zoom_rom[((c->zoom & 255) << 8) | ((dy & 255) ^ (hi ? 255 : 0))];
        if (hi) z ^= 511;
        if ((z >> 4) >= c->height) continue;
        int a = c->attr;
        unsigned tile = c->tile[z >> 4] | ((a & 240) << 12);
        if (lspc_animation_enabled()) {
            if (a & 8)
                tile = (tile & ~7u) | (lspc_anim_counter & 7);
            else if (a & 4)
                tile = (tile & ~3u) | (lspc_anim_counter & 3);
        }
        const uint8_t *g = s_spr + ((tile & s_spr_tiles_mask) << 8) + 16 * ((z & 15) ^ ((a & 2) ? 15 : 0));
        int x = c->x + pad, seam = seam60(c);
        for (int j = 0; j < 16; j++) {
            if (!s_zoom_x[(c->zoom >> 8) & 15][j]) continue;
            int ink = g[(a & 1) ? 15 - j : j];
            if ((x - pad >= fringe_wall) == (at == -2))
                ext_put(ext_view(ng_screen_w, seam), row, x, ink, s_pens[s_pal_bank] + 16 * (a >> 8));
            x++;
        }
    }
}

#include "xexits.inc"

/* One line of sprite n, at screen column sx: its tiles, or a copy's art. */
static void draw_column(uint32_t *row, int n, int sx, int sprite_line, int rows, int zoom_y,
                        int zoom_x, const ng_extra_sprite_t *copy) {
    const uint32_t *pens = s_pens[s_pal_bank];
    const uint8_t *zx = s_zoom_x[zoom_x];
    int flip = copy ? copy->flip : 0, colour = copy ? copy->colour : 0;
    const uint8_t *gfx;
    const uint32_t *pal;
    uint16_t attr = 0;
    if (copy && copy->art) {
        gfx = copy->art + (sprite_line & 0x1FF) * 16;
        pal = pens + ((copy->pal & 0xFF) << 4);
    } else {
        int zoom_line = sprite_line & 0xFF;
        int invert = sprite_line & 0x100;
        if (invert) zoom_line ^= 0xFF;
        if (rows > 0x20) {
            /* Height 33+: the shrunk sprite repeats down the screen. */
            zoom_line %= (zoom_y + 1) << 1;
            if (zoom_line > zoom_y) {
                zoom_line = ((zoom_y + 1) << 1) - 1 - zoom_line;
                invert = !invert;
            }
        }
        int yt = s_zoom_rom[(zoom_y << 8) | zoom_line];
        int tile = yt >> 4, tile_row = yt & 0x0F;
        if (invert) { tile_row ^= 0x0F; tile ^= 0x1F; }

        uint32_t tm = (uint32_t)(n << 6) | (uint32_t)(tile << 1);
        attr = lspc_vram[tm + 1];
        uint32_t code = lspc_vram[tm] | (((uint32_t)attr << 12) & 0xF0000u);
        if (lspc_animation_enabled()) {
            if (attr & 8) code = (code & ~7u) | (lspc_anim_counter & 7);
            else if (attr & 4) code = (code & ~3u) | (lspc_anim_counter & 3);
        }
        if (attr & 0x0002) tile_row ^= 0x0F;
        gfx = s_spr + ((size_t)(code & s_spr_tiles_mask) << 8) + (tile_row << 4);
        pal = pens + ((attr >> 8) << 4);
    }
    if (!ms2_cart) {
    /* Extend the cloud edges from their current sprite row. Keep the
     * source phase tied to the sprite as it scrolls past the camera. */
    if (!ng_raw_wide && !copy && ng_screen_w>320 && zoom_x==15 && zoom_y==255 &&
        ((n==33 && lspc_vram[n*64]==0xcef2) || (n==52 && lspc_vram[n*64]==0xcf3c)) &&
        (attr>>8)==0x24 && sx==(ng_screen_w-320)/2+(n==33?0:304)) {
        int left=n==33;
        int limit=(ng_screen_w-320)/2;
        /* Follow a shallow diagonal into the adjacent cloud columns.
         * The displacement grows from zero at the edge and is anchored
         * to sprite space, so motion cannot reset at tile boundaries. */
        for (int d=0;d<limit;d++) {
            int depth=d*3/4;
            int sy=sprite_line+(left?1:-1)*(d*d/112);
            if (sy<0 || sy>=rows*16) sy=sprite_line;
            int source=n+(left?1:-1)*(depth>>4);
            int index=64*source+2*(sy>>4);
            int flags=lspc_vram[index+1];
            int u=left?(depth&15):15-(depth&15);
            int v=sy&15;
            if(flags&1) u^=15;
            if(flags&2) v^=15;
            unsigned tile=lspc_vram[index]|((flags&0xf0)<<12);
            int ink=s_spr[((tile&s_spr_tiles_mask)<<8)+16*v+u];
            if(ink)soft12_ink(row, left?sx-1-d:sx+16+d, pens[(flags>>8)*16+ink]);
        }
    }
    /* The last village house stops at native X=320. Continue each
     * intact storey at its own sprite priority and palette. The lower
     * strip is replaced independently as the hut breaks apart. */
    if (!ng_raw_wide && !copy && ng_screen_w>320 && sx>=(ng_screen_w+320)/2-16 &&
        sx+16<ng_screen_w && zoom_x==15 && zoom_y==255 && !(attr&255)) {
        unsigned tile=lspc_vram[n*64];
        int upper=tile==0xbbc8 && rows==4 && lspc_vram[n*64+6]==0xbbcb;
        int lower=tile==0xbbcd && rows==8 && lspc_vram[n*64+14]==0xbbd4;
        if (upper || lower) {
            for (int x=sx+16;x<ng_screen_w;x++) {
                int u=(x-sx-16)&31;
                unsigned base=u<16 ? (upper?0xbbab:0xbbd5) : tile;
                /* Continue the horizontal ridge without duplicating
                 * the diagonal support above the eaves. */
                if (upper && sprite_line<18) { base=tile; u=8+(u&7); }
                unsigned code=(base+(sprite_line>>4))&s_spr_tiles_mask;
                int ink=s_spr[(code<<8)+(sprite_line&15)*16+(u&15)];
                if (ink) soft12_ink(row, x, pal[ink]);
            }
        }
    }
    /* The launch rocks at the left edge, then moves another 40 pixels
     * inboard at the landing. Anchor the extension to the last hull
     * column and preserve its transparent rail, palette and priority. */
    if(!copy && ng_screen_w>=360 && sx>0 && sx<=(ng_screen_w-320)/2+8 &&
       rows==6 && zoom_x==15 && zoom_y==255 && sprite_line<96 &&
       lspc_vram[n*64]==0xb908 && lspc_vram[n*64+10]==0xb90d &&
       !(attr & 0xff)){
        for(int d=1;d<=sx;d++){
            int u=(48-d)&15;
            unsigned code=(d<=16?0xb902:0xb908)+(sprite_line>>4);
            int ink=s_spr[((code & s_spr_tiles_mask)<<8)+(sprite_line&15)*16+u];
            if(ink)soft12_ink(row, sx-d, pal[ink]);
        }
    }
    /* The launch wake starts ten pixels behind the stern. Continue
     * each phase from a matching crest in its own strip, preserving
     * transparent water, sprite priority and the live palette. */
    if (!ng_raw_wide && !copy && ng_screen_w > 320 && sx > 0 && sx <= (ng_screen_w-320)/2-2 &&
        rows == 1 && zoom_x == 15 && zoom_y == 255 && sprite_line < 16 &&
        (attr == 0x9500 || attr == 0xb500)) {
        unsigned base = lspc_vram[n*64];
        int span = 0;
        switch (base) {
            case 0xb915: span = 102; break;
            case 0xb91f: span = 122; break;
            case 0xb92a: span = 22; break;
            case 0xb935: span = 85; break;
        }
        if (span) {
            for (int x = 0; x < sx; x++) {
                int u = span - 1 - ((sx - 1 - x) % span);
                unsigned code = (base + (u >> 4)) & s_spr_tiles_mask;
                int ink = s_spr[(code << 8) + sprite_line*16 + (u & 15)];
                if (ink) soft12_ink(row, x, pal[ink]);
            }
        }
    }

    }
    /* The first explosion cel can arrive in the extension with
     * the unused green palette. Do not cover the scene with its
     * uninitialized silhouette while the effect is off screen. */
    int flash = !ms2_cart && !copy && ng_screen_w > 320 && sx >= (ng_screen_w + 320) / 2 &&
        sx<ng_screen_w && (lspc_vram[n*64]==0x2487 ||
        lspc_vram[n*64]==0x248a || lspc_vram[n*64]==0x2492);
    int px = sx;
    for (int i = 0; i < 16; i++) {
        if (!zx[i]) continue;
        int c = ((attr ^ flip) & 1) ? gfx[15 - i] : gfx[i];
        if (c && colour) c = colour;
        if (c && px < ng_screen_w && !(flash && pal[c]==0xff00bd00u)) soft12_ink(row, px, pal[c]);
        px = (px + 1) & 0x1FF;
    }
}

/* NGH-201's scroll manager maintains four layer records. Each describes a
 * column-major map, its own camera and a 32-column hardware sprite ring.
 * Read the map directly for tiles beyond the submitted hardware window.
 * The host-only columns never consume sprite slots or write to game RAM. */
#include <neogeorecomp/bus.h>
typedef struct {
    int sx, top, clip_left, finish, origin, metal, scene;
    uint16_t cells[16][2], next[16][2];
    uint8_t skip[16];
    int8_t join_dir[16];
    uint16_t anchor[16][2];
} margin_column;
typedef struct {
    int count, pass_y, custom, zone, origin, direction, truss_x, truss_y, hub_pal[3];
    margin_column col[10];
} margin_layer;
/* Inline map identity and world origin are supplied by the scroll manager.
 * The external strip contains palette indices, never a captured screen. */
static uint16_t wreck[48][136];
static int have_wreck;

// The scenery is made from the ROM, so there is nothing to read.
static FILE *slug_open(const char *f) {
    (void)f;
    return NULL;
}
static uint16_t pass[2][48][1360];
static uint16_t woods[2][48][264];
static int load_pass(void) {
    static int status;
    if (!status) {
        status=-1;
        FILE *f=fopen("../scenery/pass.bin","rb");
        if (!f) f = slug_open("pass.bin");
        if(f){
            if(fread(pass,1,sizeof pass,f)==sizeof pass && fread(woods,1,sizeof woods,f)==sizeof woods && fgetc(f)==EOF) status=1;
            fclose(f);
            f=fopen("../scenery/wreck.bin","rb");
            if (!f) f = slug_open("wreck.bin");
            if(f){
                have_wreck=fread(wreck,1,sizeof wreck,f)==sizeof wreck && fgetc(f)==EOF;
                fclose(f);
            }
        }
    }
    return status>0;
}
/* Five hand-composed edge strips, in map coordinates. Zero is
 * transparent, remaining entries use the current layer palette. */
static uint16_t zones[5][48][320];
static int zones_available(void){
    static int status;
    if (!status){
        status=-1;
        FILE *f=fopen("../scenery/zones.bin","rb");
        if (!f) f = slug_open("zones.bin");
        if(f){
            if(fread(zones,1,sizeof zones,f)==sizeof zones && fgetc(f)==EOF) status=1;
            fclose(f);
        }
    }
    return status>0;
}
static margin_layer margins[4];
static margin_layer *at_slot[381];
static unsigned char stale_slot[381];

static uint32_t map_long(uint32_t p) {
    return ((uint32_t)bus_peek16(p)<<16) | bus_peek16(p+2);
}
static int map_address(uint32_t p) {
    return !(p&1) && ((p>=0x100 && p<0x100000) || (p>=0x200000 && p<0x300000));
}

/* Column layout runs store the first world column, then height and
 * vertical offset. The game's pointer can be in the middle of a run. */
static int map_top(uint32_t p, int col) {
    if (!map_address(p)) return 0;
    for (int i=0;i<64;i++) {
        int start=bus_peek16(p), next=bus_peek16(p+4);
        if (start>col && start && p>=4) p-=4;
        else if (next<=col && next>start) p+=4;
        else return bus_peek16(p+2)&255;
    }
    return 0;
}

// Some animated foreground strips are split from the map after streaming. Infer their animation flags from the
// on-screen columns.
static int animation_flags[512];

static void sample_animation(void) {
    static uint8_t hits[512];
    memset(hits, 0, sizeof hits);
    memset(animation_flags, 0, sizeof animation_flags);
    for (int n = 1; n < 381; n++) {
        int ctl = lspc_vram[0x8200 + n], rows = ctl & 63;
        if (!rows || (ctl & 64) || (lspc_vram[0x8000 + n] & 0xfff) != 0xfff) continue;
        for (int j = 0; j < rows && j < 32; j++) {
            int attr = lspc_vram[n * 64 + 2 * j + 1];
            if (!(attr & 12)) continue;
            int y = (512 - (ctl >> 7) + 16 * j) & 511;
            if (++hits[y] >= 8) animation_flags[y] = attr & 12;
        }
    }
}

/* A layer can be retargeted while the previous map still occupies
 * the whole screen. Negative columns then belong to the old ring.
 * Use the scroll manager's retained height and row offset. Never
 * reflect the incoming map into that part of the display. */
static int ring_byte(uint32_t p) {
    uint16_t word=bus_peek16(p&~1u);
    return (p&1) ? word&255 : word>>8;
}
static void retained_column(margin_layer *out, uint32_t r, int slot,
                            int index, int x, int cy) {
    int height=ring_byte(r+0x32+index)&63;
    if (!height || out->count>=10) return;
    int offset=bus_peek16(r+0x24)+ring_byte(r+0x52+index);
    margin_column *c=&out->col[out->count++];
    c->sx=x; c->top=cy;
    int first=(cy+NG_FIRST_VISIBLE)>>4;
    for (int t=0;t<16;t++) {
        int tile=(first+t+offset)&31;
        int addr=64*slot+2*tile;
        c->cells[t][0]=tile<height ? lspc_vram[addr] : 0;
        c->cells[t][1]=tile<height ? lspc_vram[addr+1] : 0;
    }
}

/* Snapshot the live scroll ring by world coordinate. A blank cell is
 * data, not permission to restore the undamaged ROM tile. Retain the
 * last submitted values for the narrow area that just left the ring. */
typedef struct {
    uint16_t tile, attr;
} terrain;

typedef struct {
    int world, first, count, valid;
    terrain line[32];
} terrain_strip;
typedef struct {
    uint32_t map;
    int64_t clock;
    terrain_strip strip[64];
    /* Keep the donor selection stable through palette flashes. */
    struct {
        int edge,first,valid,choice[16];
        terrain key[18][16];
    } seam[2];
} terrain_view;
static terrain_view history[4];

static terrain lookup(const terrain_view *v,int x,int y) {
    const terrain_strip *s = &v->strip[x & 63];
    if (!s->valid || s->world != x || y < s->first || y >= s->first + s->count) return (terrain){0, 0};
    return s->line[y & 31];
}
static int captured(const terrain_view *v,int x,int y) {
    const terrain_strip *s = &v->strip[x & 63];
    return s->valid && s->world == x && y >= s->first && y < s->first + s->count;
}
static void capture_ring(terrain_view *v,uint32_t r,uint32_t map,int base,int shift) {
    int start=(int16_t)bus_peek16(r+30), top=(int16_t)bus_peek16(r+32);
    int cols=bus_peek16(r+26), rows=bus_peek16(r+28);
    if (v->map != map || ng_frame_start <= v->clock || ng_frame_start - v->clock > 2 * NG_CLOCKS_PER_FRAME)
        memset(v, 0, sizeof *v);
    v->map = map;
    v->clock = ng_frame_start;
    if (cols>32 || rows>32) return;
    int delta=bus_peek16(r+36);
    for (int j=0;j<cols;j++) {
        int x=start+j, k=(x+shift)&31;
        terrain_strip *s = &v->strip[x & 63];
        s->valid = 1;
        s->world = x;
        s->first = top;
        s->count = rows;
        int height=ring_byte(r+50+k)&63, offset=delta+ring_byte(r+82+k);
        for(int y=top;y<top+rows;y++) {
            int n=(y+offset)&31, a=(base+k)*64+2*n;
            s->line[y & 31] = n < height ? (terrain){lspc_vram[a], lspc_vram[a + 1]} : (terrain){0, 0};
        }
    }
}

/* Match a strip in the same scrolling layer. Compare actual palette
 * colours and transparency at the join. Keep the source in its original
 * orientation and favour one continuous run across neighbouring rows. */
static uint32_t sample_tile(terrain a,int x,int y) {
    if (!(a.tile|a.attr)) return 0;
    unsigned code=a.tile|((a.attr<<12)&0xf0000u);
    int col=x^((a.attr&1)?15:0), row=y^((a.attr&2)?15:0);
    int pen=s_spr[((size_t)(code&s_spr_tiles_mask)<<8)+row*16+col];
    return pen?s_pens[s_pal_bank][(a.attr>>8)*16+pen]:0;
}
static int difference(uint32_t a,uint32_t b) {
    if (a==b) return 0;
    if (!a || !b) return 640;
    return abs((int)(a&255)-(int)(b&255))+
        abs((int)((a>>8)&255)-(int)((b>>8)&255))+
        abs((int)((a>>16)&255)-(int)((b>>16)&255));
}
static void match_strips(terrain_view *v,int edge,int dir,int first,int *choice) {
    enum { MIN_SHIFT=48, N=177 };
    int side=dir>0;
    int same=v->seam[side].valid && edge==v->seam[side].edge && first==v->seam[side].first;
    for (int k=0;k<18;k++) for(int t=0;t<16;t++) {
        terrain a=lookup(v,edge-k*dir,first+t);
        terrain *prev=&v->seam[side].key[k][t];
        if (a.tile!=prev->tile || a.attr!=prev->attr) same=0;
        *prev=a;
    }
    if(same) {
        memcpy(choice,v->seam[side].choice,sizeof v->seam[side].choice);
        return;
    }
    v->seam[side].edge=edge;
    v->seam[side].first=first;
    v->seam[side].valid=1;
    int score[N]={0}, path[16][N], best=0;
    for(int t=0;t<16;t++) {
        int y=first+t, next[N], last=best;
        terrain a=lookup(v,edge,y);
        uint32_t samples[8][MIN_SHIFT+N+3];
        int x=dir>0?15:0;
        for(int j=0;j<8;j++) for(int z=0;z<MIN_SHIFT+N+3;z++) {
            terrain b=lookup(v,edge-dir*(z>>4),y);
            samples[j][z]=sample_tile(b,x^(z&15),j*2);
        }
        for(int k=0;k<N;k++) {
            int distance=k+MIN_SHIFT, cost=k*3;
            for(int j=0;j<16;j+=2) {
                uint32_t p=sample_tile(a,x,j);
                for(int q=-3;q<40;q+=(q<1?1:7)) {
                    int z=distance-1-q;
                    uint32_t other=samples[j>>1][z];
                    if (q==0) cost+=2*difference(p,other);
                    else if(q<0) cost+=difference(samples[j>>1][-q-1],other);
                    else if(!!other!=!!p) cost+=280;
                }
            }
            int stay=score[k]<=score[last]+14000;
            path[t][k]=stay?k:last;
            next[k]=score[path[t][k]]+cost;
            if (!k || next[k]<next[best]) best=k;
        }
        memcpy(score,next,sizeof score);
    }
    for(int t=15;t>=0;t--) {
        choice[t]=best+MIN_SHIFT;
        best=path[t][best];
    }
    memcpy(v->seam[side].choice,choice,sizeof v->seam[side].choice);
}
static int empty_tile(terrain a) {
    static const uint8_t zero[256]={0};
    unsigned code=a.tile|((a.attr<<12)&0xf0000u);
    return !(a.tile|a.attr) || !memcmp(zero,s_spr+((size_t)(code&s_spr_tiles_mask)<<8),256);
}

/* A map can be rounded up to a tile boundary with partially used
 * columns. Only extend rows that are empty across the entire visible extension.
 * Never classify a destruction write as original padding. */
static unsigned padded_rows(const terrain_view *v,uint32_t data,int w,int h,
                            int edge,int dir,int first) {
    int count=dir>0?w-1-edge:edge;
    if (count<1 || count>8) return 0;
    /* Some maps pack unrelated artwork past a four-column gutter.
     * Bound the search to the wider field and one guard column. */
    if (count>4) count=4;
    unsigned mask=0;
    for(int t=0;t<16;t++) {
        int y=first+t;
        if(y<0 || y>=h || empty_tile(lookup(v,edge,y))) continue;
        int k;
        for(k=1;k<=count;k++) {
            int col=edge+k*dir;
            uint32_t p=data+4u*(col*h+y);
            if(!map_address(p) || !empty_tile((terrain){bus_peek16(p),bus_peek16(p+2)})) break;
            if (captured(v,col,y) && !empty_tile(lookup(v,col,y))) break;
        }
        if(k>count) mask|=1u<<t;
    }
    return mask;
}
static void put_cell(margin_column *c,int t,terrain a) {
    c->cells[t][0]=a.tile;
    c->cells[t][1]=a.attr;
}

/* Match a pixel-aligned strip without reversing the artwork. Preserve
 * the original palette, animation bits and flips of both source tiles. */
static void continue_row(margin_column *c,int t,const terrain_view *v,int world,
                         int dir,int distance,int y,int first_join) {
    /* An exact map or history column always has priority. Only join
     * the first synthetic column to its live neighbour. */
    terrain edge=lookup(v,world-dir,y);
    if(first_join && (edge.tile || edge.attr)){
        c->join_dir[t]=dir;
        c->anchor[t][0]=edge.tile;
        c->anchor[t][1]=edge.attr;
    }
    int sx=world*16-dir*distance;
    put_cell(c,t,lookup(v,sx>>4,y));
    c->skip[t]=sx&15;
    c->next[t][0]=c->next[t][1]=0;
    if (sx&15) {
        terrain a=lookup(v,(sx>>4)+1,y);
        c->next[t][0]=a.tile; c->next[t][1]=a.attr;
    }
}


/* A streamed foreground actor can span the gap between the right
 * margin and X=512. Its trailing columns then alias the left edge.
 * Match live unscaled strips to the actor's signed position before
 * accepting the hardware's nine-bit X. */
static struct { int tile, rows, x; } wrapped[64];
static int wrapped_count,signal_x,carrier;
static void collect_wrapped_scenery(void) {
    for (unsigned a=0x1008a0; a<0x106e00; a+=0xa0) {
        unsigned handler=map_long(a);
        if (handler==0x7311a && (int16_t)bus_peek16(a+34)>340)
            carrier=1;
        if (handler==0x53a18 && (int16_t)bus_peek16(a+34)>400)
            signal_x=(int16_t)bus_peek16(a+34);
        if (handler!=0x4d72e) continue;
        int anchor=(int16_t)bus_peek16(a+0x22);
        if (anchor<200) continue;
        unsigned anim=map_long(a+0x40);
        if (anim<0x200000 || anim>0x2ffff8) continue;
        unsigned p=map_long(anim+2);
        if (p<0x200000 || p>0x2ffff0) continue;
        int groups=bus_peek16(p)>>8;
        if (groups>32 || (bus_peek16(p)&255)) continue;
        p+=2;
        for (int j=0;j<groups && p<0x2ffff8;j++) {
            int left=anchor+(int16_t)bus_peek16(p);
            int size=bus_peek16(p+4),cols=size>>8,rows=size&255;
            if (!rows || rows>32 || !cols || cols>32) break;
            p+=6;
            if (p+2*cols*rows>0x300000) break;
            for (int c=0;c<cols;c++,p+=2*rows) {
                int x=left+16*c;
                if (x<512-(ng_screen_w-320)/2-32) continue;
                if (wrapped_count==64) return;
                wrapped[wrapped_count].tile=bus_peek16(p);
                wrapped[wrapped_count].rows=rows;
                wrapped[wrapped_count++].x=x;
            }
        }
    }
}

/* VRAM slots may change between line zero and the visible strip. */
static int wrapped_strip(int n, int x, int rows) {
    /* The signal swaps frames before the previous frame has
     * cleared VRAM. Check the entire signal tile family. */
    /* The carrier spans both sides of the sprite coordinate wrap.
     * Only discard its far-right components, never the leading end. */
    if (carrier && (x>=448 || x<96)) {
        int bank=lspc_vram[n*64+1]>>8;
        int t=lspc_vram[n*64];
        if ((bank==0x96 && t>=0x7400 && t<0x7700) ||
            ((bank==0xc2 || bank==0xa6) && t>=0x9100 && t<0x9400) ||
            (bank==0xa8 && t>=0xe500 && t<0xe700)) return 1;
    }
    if (signal_x && (x<64 || x>432)) {
        unsigned t=lspc_vram[n*64];
        if (!t && rows>1) t=lspc_vram[n*64+2];
        if (t>=0xa650 && t<=0xa6ef && abs(x+(x<64?512:0)-signal_x)<=64) return 1;
    }
    if (!wrapped_count || (x>160 && x<416)) return 0;
    for (int i=0;i<wrapped_count;i++) {
        if (wrapped[i].tile!=lspc_vram[n*64] || wrapped[i].rows!=rows) continue;
        int dx=((x-wrapped[i].x+768)&511)-256;
        if (dx>=-16 && dx<=16) return 1;
    }
    return 0;
}

static void prepare_margins(void) {
    static const uint32_t records[]={0x106f6c,0x107fe8,0x108064,0x1080e0};
    int margin=(ng_screen_w-320)/2;
    memset(at_slot,0,sizeof at_slot);
    carrier=signal_x=0; wrapped_count=0; memset(stale_slot,0,sizeof stale_slot);
    if (margin<=0 || margin>80) return;
    collect_wrapped_scenery();
    sample_animation();
    for (int i=0;i<4;i++) {
        uint32_t r=records[i], map=map_long(r+14);
        if (!(bus_peek16(r+12)&0x100) || !map_address(map)) continue;
        int base=1+bus_peek16(r+40), w=bus_peek16(map), h=bus_peek16(map+2);
        uint32_t data=map_long(map+4), runs=map_long(r+18);
        if (base>349 || !w || !h || w>4096 || h>1024 || !map_address(data)) continue;
        int cx=(int16_t)bus_peek16(r+4), cy=(int16_t)bus_peek16(r+8);
        int shift=bus_peek16(r+34), left=cx>>4;
        /* On a busy frame the scheduled camera can lead the hardware.
         * Anchor the seams to a submitted column, including wrapped X. */
        for (int k=9;k<=19;k++) {
            int slot=base+((left+shift+k)&31);
            uint16_t ctl=lspc_vram[0x8200+slot];
            if (!(ctl&63) || (ctl&64)) continue;
            int shown=lspc_vram[0x8400+slot]>>7;
            int dx = (left + k) * 16 - shown - cx;
            if (dx < -15 || dx > 15) continue;
            cx += dx;
            int dy=(((ctl>>7)-cy+8)&15)-8;
            if (dy >= -5 && dy <= 5) cy += dy;
            left = cx >> 4;
            break;
        }
        margin_layer *out=&margins[i];
        memset(out,0,sizeof *out);
        at_slot[base]=out;
        terrain_view *v=&history[i];
        capture_ring(v,r,map,base,shift);
        int shown_cols=0;
        for (int n=base;n<base+32;n++)
            if ((lspc_vram[0x8200+n]&63) && !(lspc_vram[0x8200+n]&64)) shown_cols++;
        /* A layer can be hidden for a cut or an explosion without
         * clearing its map record. Its margins must disappear too. */
        if (!shown_cols) continue;
        /* The boat stops 32 pixels short of the torn girder. Carry
         * the top flange into the break only while its supports exist.
         * The opening underneath and the moving wreck stay live. */
        if(map==0x9396a && w==72 && h==18 && cx+320+margin>704 && cx<=384 &&
           !empty_tile(lookup(v,41,5)) && !empty_tile(lookup(v,41,8)) &&
           !empty_tile(lookup(v,42,5)) && !empty_tile(lookup(v,43,5))){
            out->truss_x=704-cx+margin;
            out->truss_y=80-cy;
        }
        /* The cloud curtain is updated during scanout. Its controller
         * can lead the live tiles by a full vertical scroll step. */
        if (map==0x938f2 && w==20 && h==16) continue;
        int zone=0, origin=0, dir=-1;
        if (map==0x91940 && w==120 && h==18 && cx>=0 && cx<margin) zone=1;
        if (map==0x9373a && w==123 && h==16 && cx>=0 && cx<margin) zone=2;
        if (map==0x92f16 && w==158 && h==19){
            if(cx<=2208 && cx+margin>2208){zone=3;origin=2528;dir=1;}
            /* The original facade occupies column 51. Require the live
             * empty upper wall and the exposed lower ruins together. */
            if(cx>=816 && cx-margin<816 && captured(v,51,4) &&
               empty_tile(lookup(v,51,4)) && !empty_tile(lookup(v,51,9))){
                zone=5;origin=816;
            }
        }
        if(map==0x93ae6 && w==83 && h==26 && cx<=1008 && cx+margin>1008){
            zone=4; origin=1328; dir=1;
        }
        if(zone && margin<=48 && zones_available()){
            out->zone=zone;out->direction=dir;out->origin=origin-cx+margin;
            /* Both jungle entry rings have an eight-line offset relative
             * to their map records. Match the actual submitted tile phase. */
            out->pass_y=cy+(zone==1?-8:zone==2?8:0);
        }
        if (map==0x92dc4 && w==20 && h==51 && cx==0 && margin<=48 && load_pass()) {
            out->custom=2; out->pass_y=cy;
            continue;
        }
        if (map==0x92d94 && w==32 && h==85 && cx==64 && margin<=48 && load_pass()) {
            out->custom=1;
            /* The mountain battery swaps its flat back plate for a
             * brown hub. Inspect the live pen, independent of fades. */
            if(have_wreck && captured(v,23,42)){
                terrain a=lookup(v,23,42);
                unsigned code=a.tile|((a.attr<<12)&0xf0000u);
                int u=(a.attr&1)?0:15, t=(a.attr&2)?11:4;
                unsigned ink=s_spr[((size_t)(code&s_spr_tiles_mask)<<8)+16*t+u];
                if((a.attr>>8)==0x4e && ink>0 && ink<9)out->custom=3;
            }
            /* The three live hub tiles cover that plate for two more
             * frames during destruction. Follow their palette banks,
             * including hit flashes, without assuming a sprite slot. */
            if(cy+NG_FIRST_VISIBLE<688 && cy+NG_FIRST_VISIBLE+224>651){
                for(int n=1;n<381;n++){
                    int addr=n*64;
                    unsigned tile=lspc_vram[addr];
                    if(tile!=0xbfe9 && tile!=0xbff8 && tile!=0xc006 && tile!=0xbfd1)continue;
                    if(lspc_vram[addr+2]!=tile+1 || lspc_vram[addr+4]!=tile+2 ||
                       (lspc_vram[0x8200+n]&63)!=3 ||
                       (lspc_vram[0x8400+n]>>7)!=304)continue;
                    for(int j=0;j<3;j++)out->hub_pal[j]=1+(lspc_vram[addr+2*j+1]>>8);
                    break;
                }
            }
            out->pass_y=cy;
            continue;
        }
        int first=(cy+NG_FIRST_VISIBLE)>>4;
        /* The lower lip changes from open water to a seven-tile
         * waterfall. One frame can still have the old four-row height.
         * Submit the incoming lip at the same horizontal phase. */
        int lip=(map==0x91d3c && w==28 && h==24 && cx>=128-margin && cx<=143);
        int handoff=(map==0x91ddc && w==26 && h==7 && cx>=-320 && cx<-304);
        if(lip || handoff){
            int x0=(lip?448:0)-cx+margin;
            unsigned next=map_long(0x91ddc + 4);
            int top=lip?cy-192:cy;
            for(int k=0;k<4 && x0+16*k<ng_screen_w;k++){
                int x=x0+16*k;
                int slot=base+(((lip?28:0)+k+shift)&31);
                if(!map_address(next) || (handoff && (k || (lspc_vram[0x8200+slot]&63)!=4)))continue;
                margin_column *c=&out->col[out->count++];
                c->sx=x;c->top=top;
                /* Only the stale four-row slot can expose a sliver
                 * inside the original view. Limit repair to four pixels. */
                int pending=(lspc_vram[0x8200+slot]&63)==4;
                c->clip_left=margin+320-(pending?4:0);
                for(int t=0;t<16;t++){
                    int y=((top+NG_FIRST_VISIBLE)>>4)+t;
                    if(y<0||y>=7)continue;
                    unsigned p=next+4u*(k*7+y);
                    put_cell(c,t,(terrain){bus_peek16(p),bus_peek16(p+2)});
                }
            }
        }
        /* If the seam tile straddles the viewport, the hardware is
         * still showing the old transparent tile. Clip its replacement
         * to the exposed part of the margin. */
        if(map==0x919de && cx>1200 && cx<1216 && map_long(records[3]+14)==0x91c3e){
            unsigned next=map_long(0x91e0e + 4);
            if(map_address(next)){
                margin_column *c=&out->col[out->count++];
                c->sx=1520-cx+margin;c->top=cy;c->clip_left=margin+320;
                for(int t=0;t<16;t++){
                    int y=first+t+1;
                    if(y>=0 && y<12)
                        put_cell(c,t,(terrain){bus_peek16(next+4*y),bus_peek16(next+4*y+2)});
                }
            }
        }
        int bounded=left>=0 && left<w && w>=20 && cx+320<=w*16+15;
        int loop=left>=0 && left+19>=w && !bounded && w>=16;
        /* Some long parallax layers wrap a shorter tile map. Only use
         * modulo indexing if the submitted tiles confirm the period. */
        if (loop) {
            int matches=0, tested=0;
            for(int j=0;j<20;j+=3) for(int t=0;t<15;t+=2) {
                int y=first+t, world=left+j;
                if (y<0 || y>=h) continue;
                terrain a=lookup(v,world,y);
                if (!(a.tile|a.attr)) continue;
                uint32_t p=data+4u*((world%w)*h+y);
                if (!map_address(p)) continue;
                matches+=a.tile==bus_peek16(p); tested++;
            }
            loop=matches>=4 && matches*4>=tested*3;
        }
        for (int side=0;side<2;side++) {
            int dir=side?1:-1;
            int edge=left+(side ? 19+((cx&15)!=0) : 0);
            unsigned pad=bounded && edge<w?padded_rows(v,data,w,h,edge,dir,first):0;
            int choice[16], matched=0;
            int start_j=side && (!(cx&15) || (bounded && edge>=w))?0:1;
            for (int j=start_j;j<=5 && out->count<10;j++) {
                int world=left+(side ? 20+j : -j);
                int x=16*world-cx+margin;
                if (x>=ng_screen_w || x+16<=0) break;
                int slot=base+((world+shift)&31);
                if(lip && world>=28)continue;
                if(out->zone && dir==out->direction &&
                   (dir>0 ? x>=out->origin : x+16<=out->origin)){
                    if ((lspc_vram[0x8400+slot]>>7)==((x-margin)&511)) stale_slot[slot]=1;
                    continue;
                }
                int located=(lspc_vram[0x8400+slot]>>7)==((x-margin)&511);
                int submitted=located && (lspc_vram[0x8200+slot]&63);
                /* Camera shake can cross zero repeatedly. Keep the
                 * outgoing ring on both sides of zero, even after a
                 * new foreground has replaced the visible map. */
                if(world<0 && (map==0x91d3c || map==0x91d98 || map==0x91ddc || map==0x91e0e || map==0x92f16)){
                    if(!submitted) retained_column(out,r,slot,slot-base,x,cy);
                    continue;
                }
                /* Keep the previous town columns until they actually
                 * leave the wide view. The camera origin crosses zero
                 * before the remaining rooftops have scrolled out. */
                if(world<0 && map==0x9230c && w==24 && h==24 && cx>=0 && cx<margin){
                    if(!submitted) retained_column(out,r,slot,slot-base,x,cy);
                    continue;
                }
                /* The incoming cliff first appears in the old ring's
                 * last column. Draw the next columns one row lower in
                 * map coordinates, matching the incoming vertical origin. */
                if(map==0x919de && w==96 && h==18 && world>=95 && x>=margin+320 &&
                   map_long(records[3]+14)==0x91c3e && !submitted){
                    unsigned next=map_long(0x91e0e + 4);
                    if(map_address(next) && bus_peek16(0x91e0e)==16 && bus_peek16(0x91e10)==12){
                        margin_column *c=&out->col[out->count++];
                        c->sx=x;c->top=cy;
                        for(int t=0;t<16;t++){
                            int y=first+t+1;
                            if(y<0||y>=12)continue;
                            unsigned p=next+4u*((world-95)*12+y);
                            put_cell(c,t,(terrain){bus_peek16(p),bus_peek16(p+2)});
                        }
                        continue;
                    }
                }
                /* The waterfall ring switches to a single row of foam
                 * beyond the cliff. Do not loop the shipwreck there. */
                if(map==0x91c3e && world>=w && w==18 && h==19){
                    if(!submitted) retained_column(out,r,slot,slot-base,x,cy);
                    continue;
                }
                /* During village handover a four-tile water slot can
                 * carry the new hut tiles before its height is committed. */
                if(map==0x91b82 && world>=0 && world<w && x>=margin+320 &&
                   submitted && (lspc_vram[0x8200+slot]&63)==4 && (ring_byte(r+50+slot-base)&63)==11){
                    stale_slot[slot]=1;
                    margin_column *c=&out->col[out->count++];
                    c->sx=x;c->top=cy;
                    for(int t=0;t<16;t++){
                        int y=first+t;
                        if(y>=0 && y<h) put_cell(c,t,lookup(v,world,y));
                    }
                    continue;
                }
                if (world<0 && cx<0) {
                    if (submitted) continue;
                    int first_streamed=(cx+(int16_t)bus_peek16(r+0x16))>>4;
                    if (!side || world<first_streamed+bus_peek16(r+0x1a))
                        retained_column(out,r,slot,slot-base,x,cy);
                    continue;
                }
                /* Second river truss. Finish the flange and underside
                 * only where the outermost live girder is still present. */
                if(map==0x9396a && w==72 && h==18 && world==68 && x>=margin+320 && cx<=736 && out->count<9 &&
                   lookup(v,66,5).tile==0xc8c7 && lookup(v,66,6).tile==0xc8cb){
                    margin_column *c=&out->col[out->count++];
                    c->sx=x;c->top=cy;
                    for(int t=0;t<16;t++){
                        int y=first+t;
                        if(y<5 || y>7)continue;
                        unsigned p=data+4u*(67*h+y);
                        put_cell(c,t,(terrain){bus_peek16(p),bus_peek16(p+2)});
                    }
                }
                int col = loop ? ((world % w) + w) % w : world;
                /* Airfield sky. The final cloud bank continues the
                 * pattern from columns 17..19 at 29..31. Follow the
                 * matching live columns past the map's right end.
                 * Keep the sky's own scroll phase, even during shake. */
                if (map==0x93b86 && w==32 && h==7 && world>=32 && world<=34 &&
                    cx>=0 && cx+320<=512 && !submitted) {
                    margin_column *c=&out->col[out->count++];
                    c->sx=x; c->top=cy;
                    for(int t=0;t<16;t++){
                        int y=first+t;
                        if(y>=0 && y<h) put_cell(c,t,lookup(v,world-12,y));
                    }
                    continue;
                }
                int missing=col<0 || col>=w;
                if (pad && !matched) {
                    match_strips(v,edge,dir,first,choice);
                    matched=1;
                }
                /* The ascending railway repeats every four columns,
                 * one row higher. Continue the actual sleeper phase
                 * through the left edge, including transparent gaps. */
                if(map==0x9237c && w==64 && h==35 && world<0 && world>=-4 && cx>=0 && cy<224){
                    if(submitted)stale_slot[slot]=1;
                    margin_column *c=&out->col[out->count++];
                    c->sx=x;c->top=cy;
                    for(int t=0;t<16;t++)
                        put_cell(c,t,lookup(v,world+4,first+t-1));
                    continue;
                }
                if (missing) {
                    if (submitted) stale_slot[slot]=1;
                    if (!matched) {
                        match_strips(v,world-dir,dir,first,choice);
                        matched=1;
                    }
                    margin_column *c=&out->col[out->count++];
                    c->sx=x; c->top=cy;
                    if(!side && world<0 && cx>=0 &&
                       (map==0x934b6 || map==0x921f2 || map==0x92728)){
                        c->scene=i+1;
                        c->origin=margin-cx;
                    }
                    if(side && map==0x91d98 && w==24 && h==18 && cx>=24 && cx<=79) {
                        c->finish=lookup(v,23,8).tile==0x6957?2:1;
                        c->origin=392-cx+margin;
                        c->metal=lookup(v,23,9).attr>>8;
                    }
                    if(side && map==0x934b6 && w==270 && h==16 && cx<=4000) {
                        c->finish=3;
                        c->origin=4320-cx+margin;
                    }
                    for(int t=0;t<16;t++){
                        int y=first+t;
                        /* Both river surfaces repeat on an eight-tile boundary.
                         * Keep their live animation flags, including the foam. */
                        if(!side && world<0 && cx>=0 && (map==0x939ae ||
                           (map==0x9396a && (y==12 || y==13)))){
                            put_cell(c,t,lookup(v,world+8,y));
                            continue;
                        }
                        int distance=choice[t];
                        if(!side && world<0 && cx>=0){
                            /* Fixed source offsets by absolute map row. Moving
                             * the camera or fading the palette cannot change
                             * the layout. continue_row still reads live tiles. */
                            static const uint16_t ruins[18]={
                                136,136,136,320,320,320,320,320,320,
                                141,166,129,123,182,64,83,83,83};
                            if(map==0x92728 && y>=0 && y<18)distance=ruins[y];
                            if(map==0x9275a || map==0x934b6 || map==0x921f2)distance=48;
                        }
                        int join=(pad&(1u<<t)) ? world==edge+dir : (world==-1 || world==w);
                        continue_row(c,t,v,world,dir,distance,y,join);
                    }
                    continue;
                }
                if (submitted && !pad) continue;
                margin_column *c=&out->col[out->count++];
                c->sx=x; c->top=cy;
                int start=map_top(runs,col);
                for (int t=0;t<16;t++) {
                    int y=first+t;
                    if (pad&(1u<<t)) {
                        continue_row(c,t,v,world,dir,choice[t],y,world==edge+dir);
                        continue;
                    }
                    if (submitted) {
                        put_cell(c,t,(terrain){0,0});
                        continue;
                    }
                    if (captured(v,world,y)) {
                        put_cell(c,t,lookup(v,world,y));
                        continue;
                    }
                    put_cell(c,t,(terrain){0,0});
                    if (y<start || y>=h) continue;
                    uint32_t p=data+4u*(col*h+y);
                    if (!map_address(p)) continue;
                    c->cells[t][0]=bus_peek16(p);
                    c->cells[t][1]=bus_peek16(p+2);
                    int flags = animation_flags[(16 * y - cy) & 511];
                    // Another layer on the same scanline may animate. Keep transparent map padding on its original
                    // tile.
                    if (flags && !(c->cells[t][1] & 12) && !(c->cells[t][0] & 7) &&
                        !empty_tile((terrain){c->cells[t][0], c->cells[t][1]}))
                        c->cells[t][1] |= flags;
                }
            }
        }
    }
}


/* Reconstruct the join in layer coordinates, before sprite compositing.
 * Use the live animation phase and choose only existing palette colours.
 * A transparent sample ends the run, preserving holes and silhouettes. */
static uint32_t join_pixel(const uint16_t *cell,int x,int y) {
    unsigned a = cell[1], code = cell[0] | ((a << 12) & 0xf0000u);
    if (!a && !code) return 0;
    if (lspc_animation_enabled()) {
        if (a & 8)
            code = (code & ~7u) | (lspc_anim_counter & 7);
        else if (a & 4)
            code = (code & ~3u) | (lspc_anim_counter & 3);
    }
    unsigned off = (((y & 15) ^ ((a & 2) ? 15 : 0)) * 16) + (x ^ ((a & 1) ? 15 : 0));
    unsigned pen = s_spr[((size_t)(code & s_spr_tiles_mask) << 8) + off];
    return pen ? s_pens[s_pal_bank][(a >> 8) * 16 + pen] : 0;
}
static int colour_cost(uint32_t a,uint32_t b){
    int r=(int)(a&255)-(int)(b&255);
    int g=(int)((a>>8)&255)-(int)((b>>8)&255);
    int l=(int)((a>>16)&255)-(int)((b>>16)&255);
    return r*r+g*g+l*l;
}
static void join_strip(uint32_t *row,const margin_column *c,int t,int y){
    static const int weights[]={41,31,20,12,6};
    int dir=c->join_dir[t],start=dir>0?0:15;
    uint32_t prev=join_pixel(c->anchor[t],15-start,y);
    if(!prev)return;
    int margin = (ng_screen_w - 320) / 2;
    for(int d=0;d<5;d++){
        int x=c->sx+start+dir*d;
        if (x < 0 || x >= ng_screen_w || (x >= margin && x < margin + 320)) break;
        int u=start+dir*d+c->skip[t],v=u+dir;
        const uint16_t *cell=u<16?c->cells[t]:c->next[t];
        uint32_t cur=join_pixel(cell,u&15,y);
        uint32_t next=join_pixel(v<16?c->cells[t]:c->next[t],v&15,y);
        if(!cur || !next) break;
        int w=weights[d];
        if(colour_cost(prev,cur)<400)w/=2;
        uint32_t best=cur;
        int score=w*colour_cost(cur,prev)+10*colour_cost(cur,next);
        if(score){
            const uint32_t *pal=s_pens[s_pal_bank]+(cell[1]>>8)*16;
            for(int k=0;k<16;k++){
                uint32_t p=k?pal[k]:prev;
                int cost=w*colour_cost(p,prev)+(90-w)*colour_cost(p,cur)+10*colour_cost(p,next);
                if(cost<score){best=p;score=cost;}
            }
        }
        row[x]=prev=best;
    }
}
/* Details at solid map ends. Coordinates belong to the map, not the
 * window. Index zero leaves the reconstructed surface visible. */
static int boss_casting(int x,int y,int broken) {
    static const unsigned char pipe[]={6,4,2,1,2,3,4,4,5,6,6};
    static const unsigned char brass[]={12,10,8,7,8,9,9,10,12};
    static const unsigned char band[]={6,1,3,4,5,6};
    static const unsigned char stud[5][5]={
        {0,6,6,6,0},{6,1,11,3,6},{6,2,3,4,6},{6,4,5,5,6},{0,6,6,6,0}};
    if(y<0 || y>206 || x<0 || x>=48)return 0;
    unsigned noise=(x*179u+y*263u+x*y*71u)%103;
    /* A bent oil line and two brass couplings disappear behind the
     * upper lip. The rupture follows the live wreck tile change. */
    int bend=y<41?12:(y<65?(65-y)/2:0);
    int u=x-5-bend;
    int rim=133-x/5;
    if(y<rim){
        int k=y<55?y-26:y-90;
        if(broken && y>36+x/4 && y<49+x/4 && u>=-2 && u<=12){
            if(y==48+x/4)return 2;
            if(y==47+x/4)return 5;
            return 0;
        }
        if(u>=-2 && u<=12 && k>=0 && k<8){
            if(k==0 || k==7)return 6;
            if(k==1)return u<6?7:9;
            if(k==6)return 10;
            return brass[(u+2)*8/14];
        }
        if(u>=0 && u<=10){
            if(y>=99 && (y%6)<2)return y%6?5:6;
            if(noise<4 && u>2 && u<8)return 5;
            if(u==3 && y%31<11 && y%7!=0)return 11;
            if(u==2 && noise<24)return 4;
            return pipe[u];
        }
        if(y>110 && y<126 && u>=-3 && u<=13) {
            int w=y-111;
            if(w<3 || w>11)return w%2?8:10;
            if(u==-3||u==13)return 6;
        }
        int v=x-25-(y<95?(95-y)/9:0);
        if(y>53 && v>=0 && v<9)return brass[v];
        return 0;
    }
    /* Curved gunmetal cheek, rolled lower flange and a slanted
     * reinforcement. Keep the rubble and spray below it untouched. */
    int z=y-rim;
    /* Small cast irregularities and a double row of highlights. */
    if(x<3 && z>1 && y<196)return 0;
    int bottom=203-x/4;
    if(y>=bottom+4)return 0;
    if(y>=bottom-1)return (int[]){6,15,10,6,6}[y-bottom+1];
    if(y>=bottom-6)return (int[]){6,2,3,4,5}[y-bottom+6];
    if(z<6){
        if(z==1 && ((x+4)%11<4 || noise<36))return 11;
        if(z==2 && noise<38)return 2;
        return band[z];
    }
    int rib=x-9-(z-6)/5;
    if (rib>=-4 && rib<=11 && (z==7||y==bottom-9))return 6;
    if (rib>=-4 && rib<=11 && (z==8||y==bottom-8))return rib>6?4:1;
    if(rib>=-2 && rib<=9){
        if(rib>=1 && rib<6 && ((z>=9 && z<14)||(y>=bottom-15 && y<bottom-10)))
            { int p=stud[(z<14?z-9:y-bottom+15)][rib-1];return p?p:4; }
        if(rib==-1 && noise<55)return noise<21?11:1;
        if(rib==0 && noise<57)return 1;
        if(rib>1 && rib<6 && z%11==2)return 5;
        return (int[]){6,3,2,3,4,4,4,5,5,6,6,5}[rib+2];
    }
    if(x<4)return 0;
    if (rib<-2) {
        if(x<6+(z/10))return 0;
        if(z>15 && (z%15)<4)return (int[]){5,6,3,2}[z%15];
        if(z%15==4 && noise<55)return 1;
    }
    if(z>8 && z<15 && (x+z)%13<3)return noise>47?3:1;
    if(y>bottom-13 && y<bottom-9 && x%13>=4 && x%13<9) {
        int p=stud[y-bottom+14][x%13-4]; if(p)return p;
    }
    int shade=z<11?2:z<19?3:z<32?4:5;
    if(x>25 && z>=19 && z<41 && (z-19)%7<5){
        int q=(z-19)%7;
        if(x>28+abs(q-2))return (int[]){5,6,6,5,3}[q];
    }
    if(broken && x>20 && z>6 && z<40){
        int scar=x+z/2+((z/6)&1)*2;
        if(scar>=37 && scar<=40)return scar==40?3:6;
    }
    if(noise<12 && shade<5)shade++;
    if(noise>86 && shade>3)shade--;
    return shade;
}

static int tenement_drain(int x,int y) {
    /* Run the pipe down the masonry, turn it out above the curb.
     * Leave the cobbles and the road layer free to scroll. */
    static const unsigned char barrel[]={5,4,2,1,2,3,3,4,5,15};
    if(y<0 || y>186 || x<0)return 0;
    int foot=y>160?(y-160)/2:0;
    int u=x-8-foot;
    if(y>=175) {
        int dx=x-22, dy=y-178;
        if(dx*dx+dy*dy*3<44)return dy<0?5:15;
        if(dx*dx+dy*dy*3<68)return dy<=0?2:4;
        if(y>=181 && y<186 && abs(dx)<(186-y)*2)return 5;
        if(y>177)return 0;
    }
    if((y>=29&&y<=34)||(y>=103&&y<=108)||(y>=154&&y<=159)){
        int v=y<35?y-29:y<109?y-103:y-154;
        if(u>=-4 && u<=14){
            if(u<0 || u>9)return v==2 && (u==-2 || u==12)?2:5;
            return v==1?2:v==0||v>=4?5:barrel[u];
        }
    }
    if(u==3 && (y*7)%37<5)return 2;
    if(u>=0 && u<10)return y%53==20?4:barrel[u];
    if(u>=10 && u<=12)return 5;
    return 0;
}

/* The opening station, ruins and shops terminate at column zero.
 * Build their returns from map pixels. The camera only clips the
 * result, so panning cannot change which blocks form a window. */
static uint32_t facade_sample(const terrain_view *v,int x,int y) {
    terrain a=lookup(v,x>>4,y>>4);
    uint16_t cell[2]={a.tile,a.attr};
    return join_pixel(cell,x&15,y);
}

static uint32_t left_detail(const margin_column *c,int d,int y) {
    const terrain_view *v=&history[c->scene-1];
    int x=40-d;
    if(x<0 || x>=40 || y<0)return 0;
    const uint32_t *pens=s_pens[s_pal_bank];
    if(v->map==0x934b6){
        /* Upper sash. The original map ends halfway through the glass.
         * Reuse the matching left jamb and sill of the lower window. */
        int h=y-16;
        if(h>=52 && h<98 && x<21){
            int u=(x+4*((h/5)&1))%9;
            if(x<=5+(h>75?3:0) && (u==0 || h%5==0))return pens[0x113];
            return facade_sample(v,24+x,y);
        }
        if(h>=54 && h<98 && x>=21){
            if(h>=57 && x>=23)
                return facade_sample(v,x-23,h+56+16);
            return facade_sample(v,33+x%7,y);
        }
        if(h>=98 && h<160){
            if(x<31)return facade_sample(v,152+x,y);
            return facade_sample(v,33+(x-31),y);
        }
    }
    if(v->map==0x921f2){
        int h=y-16;
        /* Return pilaster and iron sill. Leave the train and the
         * rubble in front of it on the original sprite plane. */
        if(h>=0 && h<134){
            /* The arch ends on a narrow fluted upright. */
            if(x>=31){
                static const unsigned char post[]={6,10,8,7,9,6,9,8,10};
                if((h>=31 && h<=41) || (h>=120 && h<=128))
                    return pens[0x110+(int[]){6,11,13,14,10}[(h+4)%5]];
                return pens[0x110+post[x-31]];
            }
            return facade_sample(v,(h<40?99:48)+x,y);
        }
        if(h>=156 && h<195)
            return facade_sample(v,94+x,y);
    }
    if(v->map==0x92728){
        /* Stagger the brick courses where the plaster has broken away. */
        int h=y-48;
        if(h>=52 && h<=125){
            int b=(h-52)/5;
            static const int end[]={6,11,12,10,21,25,28,24,31,27,20,18,11,9,3};
            if(x<end[b] && h<102+(x/3)){
                int u=(x+5*(b&1))%11, j=(h-52)%5;
                int q=(x*11+h*7+x*h)%13;
                int p=j==0?(q<4?10:12):u==0?12:j==4?8:q<2?6:q>8?8:7;
                if(x+1==end[b] || ((b==4 || b==7) && x+4>=end[b]))p=q>5?10:11;
                return pens[0x150+p];
            }
        }
    }
    return 0;
}

static void draw_margins(uint32_t *row,int line,const margin_layer *layer) {
    if(layer->truss_x){
        static const unsigned char tip[9][8]={
            {11,10,11,11,10,10,11,0},{14,14,14,14,14,14,14,11},
            {12,12,12,12,12,12,12,14},{15,15,15,15,15,15,12,12},
            {15,14,14,14,14,13,12,15},{12,12,12,12,11,12,15,0},
            {12,11,12,15,15,15,0,0},{11,12,15,0,0,0,0,0},
            {12,15,0,0,0,0,0,0}};
        int j=line-layer->truss_y;
        if(j>=0 && j<9)for(int d=0;d<8 && layer->truss_x+d<ng_screen_w;d++){
            int c=tip[j][d];
            if(c)row[layer->truss_x+d]=s_pens[s_pal_bank][0x110+c];
        }
    }
    if(layer->zone){
        int y = layer->pass_y + line, pad = (ng_screen_w - 320) / 2;
        if(y>=0 && y<320) for(int d=0;d<48;d++){
            int x=layer->origin+(layer->direction>0?d:-1-d);
            if(x<0 || x>=ng_screen_w)break;
            if (x >= pad && x < pad + 320) continue;
            uint16_t pen=zones[layer->zone-1][d][y];
            if (pen && pen < 4096) row[x] = s_pens[s_pal_bank][pen];
        }
    }
    if (layer->custom) {
        int y=layer->pass_y+line;
        int pad=(ng_screen_w-320)/2;
        if(y>=0 && y<1360) for(int side=0;side<2;side++){
            for(int d=0;d<pad;d++) {
                int x=side ? pad+320+d : pad-1-d;
                uint16_t pen=layer->custom==2 ? (y<264 ? woods[side][d][y] : 0) : pass[side][d][y];
                if(layer->custom!=2 && side && y>=651 && y<784){
                    if(y<688 && layer->hub_pal[(y-640)/16])
                        pen=16*(layer->hub_pal[(y-640)/16]-1)+(pen&15);
                    else if(layer->custom==3)pen=wreck[d][y-651];
                    else if(y<688)pen=0x4ea;
                }
                if(pen && pen<4096) row[x]=s_pens[s_pal_bank][pen];
            }
        }
        return;
    }
    for (int j=0;j<layer->count;j++) {
        const margin_column *c=&layer->col[j];
        int y=c->top+line, t=(y>>4)-((c->top+NG_FIRST_VISIBLE)>>4);
        int skip=c->skip[t];
        for(int piece=0;piece<=(skip!=0);piece++) {
            const uint16_t *cell=piece?c->next[t]:c->cells[t];
            uint16_t attr=cell[1];
            uint32_t code = cell[0] | (((uint32_t)attr << 12) & 0xF0000u);
            if (!code && !attr) continue;
            if (lspc_animation_enabled()) {
                if (attr & 8)
                    code = (code & ~7u) | (lspc_anim_counter & 7);
                else if (attr & 4)
                    code = (code & ~3u) | (lspc_anim_counter & 3);
            }
            int ty = (y & 15) ^ ((attr & 2) ? 15 : 0);
            const uint8_t *px = s_spr + ((size_t)(code & s_spr_tiles_mask) << 8) + ty * 16;
            const uint32_t *pal = s_pens[s_pal_bank] + ((attr >> 8) << 4);
            int flip = attr & 1;
            for (int p = piece ? 0 : skip; p < (piece ? skip : 16); p++) {
                int x = c->sx + p + piece * 16 - skip;
                if (x < c->clip_left || x >= ng_screen_w) continue;
                int color = px[flip ? 15 - p : p];
                if (color) row[x] = pal[color];
            }
        }
        if(c->join_dir[t]) join_strip(row,c,t,y);
        if(c->scene){
            for(int x=c->sx;x<c->sx+16 && x<c->origin;x++){
                if(x<0)continue;
                uint32_t pixel=left_detail(c,c->origin-x,y);
                if(pixel)row[x]=pixel;
            }
        }
        if(c->finish){
            int pad=(ng_screen_w-320)/2;
            for(int x=c->sx;x<c->sx+16 && x<ng_screen_w;x++){
                if(x<pad+320 || x<c->origin)continue;
                int d=x-c->origin;
                int pen=c->finish==3?tenement_drain(d,y):boss_casting(d,y,c->finish==2);
                if(pen)row[x]=s_pens[s_pal_bank][16*(c->finish==3?0x3d:(c->metal?c->metal:0x5e))+pen];
            }
        }
    }
}

static void draw_sprites(int scanline, uint32_t *row) {
    int x = 0, y = 0, rows = 0, zoom_y = 0, zoom_x = 0, drawn = 0;
    /* Keep the hardware budget for game sprites. Extra scenery is
     * presentation only and is drawn separately. */
    int max_per_line = 96;

    int active = 0, previous_active = 0, exits60 = 0;
    int64_t start = ng_frame_start + scanline * NG_CLOCKS_PER_LINE + NG_RASTER_SHIFT;
    int dot = 2 * ng_cpu_factor;
    int soft_group = 0;
    for (int n = 0; n < 381; n++) {
        if (soft12_active) soft12_group(0);
        if (ms2_cart) {
            if (!n) {
                fringe_open(scanline);
                fringe_walls(scanline);
                exits_open();
                gates_open();
                jamb_open();
                mouth_open();
                exits60 = exit_slot || jamb_plane >= 0 || rock_slot || mouth_slot || gate_slot;
            }
            if (exits60) exits_after(n - 1, scanline, row);

            if (n && n == fringe_ring) draw_fringe(scanline, row, -2);
            if (n == 105 && slot_for[105] == 1) draw_fringe(scanline, row, -1);
            if (slot_for[n]) edge_draw(&planes[slot_for[n] - 1], scanline, row);
            if (fringe_first[n] >= 0) {
                draw_fringe(scanline, row, n);
                fringe_first[n] = -1;
            }
        } else if (at_slot[n])
            draw_margins(row, scanline, at_slot[n]);
        /* The fast VRAM sequencer has five list slots per four dots.
         * A selected column consumes a write slot after the next probe.
         * A chain inherits eligibility even if the Y word changes later. */
        int slot = n + drawn - previous_active;
        previous_active = active;
        int parse_dot = 4 * (slot / 5) + 2 + ((slot % 5) >= 2);
        uint16_t test = lspc_sprite_at(0x200 + n, start - 2 * NG_CLOCKS_PER_LINE + dot * parse_dot);
        if (!(test & 0x40))
            active = (test & 63) && on_line(scanline, 512 - (test >> 7), test & 63);
        if (!active) continue;
        if (drawn >= max_per_line) break;
        int64_t fetch = start - NG_CLOCKS_PER_LINE + dot * (4 * drawn++);
        uint16_t zoom = lspc_sprite_at(n, fetch);
        uint16_t ctl = lspc_sprite_at(0x200 + n, fetch + dot);
        if (ctl & 0x40) {
            x = (x + zoom_x + 1) & 0x1FF;
            zoom_x = (zoom >> 8) & 0x0F;
        } else {
            y = 0x200 - (ctl >> 7);
            x = lspc_sprite_at(0x400 + n, fetch + dot) >> 7;
            zoom_y = zoom & 0xFF;
            zoom_x = (zoom >> 8) & 0x0F;
            rows = ctl & 0x3F;
        }
        if (!(ctl & 0x40) || !soft_group) soft_group = n + 1;
        if (soft12_active) soft12_group(soft_group);
        int sprite_line = (scanline - y) & 0x1FF;
        int sx = screen_x(x);
        if (ms2_cart && n > fringe_ring && screen_x(x) < ng_screen_w &&
            screen_x(x) + 16 > fringe_wall + (ng_screen_w - 320) / 2 && !slot_of_plane(n)) {
            // An object halfway through a doorway: the wall in the margin stands in front of it.
            uint32_t keep[16];
            int cut = fringe_wall + (ng_screen_w - 320) / 2, m = 0;
            for (int i = cut; i < cut + 16 && i < ng_screen_w; i++) keep[m++] = row[i];
            draw_column(row, n, sx, sprite_line, rows, zoom_y, zoom_x, NULL);
            for (int i = 0; i < m; i++) row[cut + i] = keep[i];
            continue;
        }
        if (ms2_cart && fringe_both && fringe_kept[n] && sx + 16 <= ng_screen_w) {
            uint32_t keep[16];
            memcpy(keep, row + sx, sizeof keep);
            draw_column(row, n, sx, sprite_line, rows, zoom_y, zoom_x, NULL);
            for (int i = 0; i < 16; i++)
                if (ext_margin(ext_view(ng_screen_w, 304), sx + i)) row[sx + i] = keep[i];
            continue;
        }
        if ((ms2_cart || (!stale_slot[n] && !wrapped_strip(n, x, rows))) && (sx < ng_screen_w || sx > 0x1F0))
            draw_column(row, n, sx, sprite_line, rows, zoom_y, zoom_x, NULL);
        for (int e = s_extra_at[n]; e < s_extra_at[n + 1]; e++) {
            int ex = screen_x(s_extra[e].x);
            if (ex < ng_screen_w || ex > 0x1F0)
                draw_column(row, n, ex, sprite_line, rows, zoom_y, zoom_x, &s_extra[e]);
        }
    }
    if (soft12_active) soft12_group(0);
}

/* The FIX map is fetched four pixels at a time while the line
 * is being displayed. Keep each half's value until its fetch strobe.
 * CPU timestamps are in main-CPU clocks, not host wall time. */
static struct {
    int bios, shadow;
    uint32_t pens[256], backdrop;
    int64_t start;
} fix_line;

static void draw_fix(int scanline, uint32_t *row) {
    const uint32_t *pens = fix_line.pens;
    const uint8_t *gfx = fix_line.bios ? s_fix_bios : s_fix_cart;
    size_t tiles = fix_line.bios ? 0x20000 / 32 : s_fix_cart_tiles;
    int y = scanline & 7;
    row += (ng_screen_w - NG_SCREEN_W) / 2;     /* the fix layer covers only the hardware width */
    /* Games blank columns 0 and 39, which CRTs hid in the overscan; with
     * margins they would be bars down the middle of the picture. */
    int first = ng_screen_w > NG_SCREEN_W ? 1 : 0, last = ng_screen_w > NG_SCREEN_W ? 39 : 40;
    // NGH-241 wipes use three FIX columns per opacity level. Carry the moving gradient past both sides, without
    // duplicating text or HUD.
    if (ms2_cart && !ng_raw_wide && first && !fix_line.bios && tiles > 0x4e8) {
        int begin = -1, end = -1, a = 0, b = 0, closed = 0;
        int16_t wipe[40] = {0};
        for (int col = 1; col < 39; col++) {
            int v = lspc_fix_at(col * 32 + (scanline >> 3), fix_line.start + (9 + 8 * col) * 2 * ng_cpu_factor);
            wipe[col] = v;
            if (!v) closed++;
            if (v >= 0x4e0 && v <= 0x4e8) {
                if (begin < 0) {
                    begin = col;
                    a = v - 0x4e0;
                }
                end = col;
                b = v - 0x4e0;
            }
        }
        if (closed == 38 || begin >= 0) {
            int margin = (ng_screen_w - 320) / 2, extra = (margin + 7) / 8;
            int step = b >= a ? 1 : -1;
            // There is only one level so far. Whether it is next to black or next to the clear picture tells which way
            // it goes.
            if (a == b) {
                if (begin > 1)
                    step = wipe[begin - 1] ? -1 : 1;
                else if (end < 38)
                    step = wipe[end + 1] ? 1 : -1;
            }
            for (int side = 0; side < 2; side++) {
                for (int col = side ? 39 : -extra; col < (side ? 40 + extra : 1); col++) {
                    // Levels stand on multiples of three columns: 0 belongs to the group of 1 and 2. The gradient
                    // comes in at the edge of the 4:3 picture, so its first two steps reach a margin without the levels
                    // already past.
                    int far = side ? (col - end + 2) / 3 : begin == 1 ? (3 - col) / 3 : (begin - col + 2) / 3;
                    if (side ? end == 38 && step < 0 : begin == 1 && step > 0) {
                        int room = 8 - (side ? b : a);
                        if (far > room) far = room;
                    }
                    int q = side ? b + step * far : a - step * far;
                    if (closed == 38) q = -1;
                    if (q > 8) continue;
                    const uint8_t *px = gfx + (q < 0 ? 0 : 0x4e0 + q) * 64 + y * 8;
                    for (int i = 0; i < 8; i++) {
                        int x = 8 * col + i;
                        if (x >= -margin && x < 320 + margin && px[i]) soft12_hud(row + x, pens[px[i]]);
                    }
                }
            }
        }
    }
    for (int col = first; col < last; col++) {
        for (int half = 0; half < 2; ++half) {
            int64_t fetch = fix_line.start + (9 + 8 * col + 4 * half) * 2 * ng_cpu_factor;
            uint16_t e = lspc_fix_at((col << 5) + (scanline >> 3), fetch);
            uint32_t code = e & 0x0FFF;
            if (code >= tiles) continue;
            const uint8_t *px = gfx + code * 64 + y * 8;
            const uint32_t *pal = pens + ((e >> 12) << 4);
            for (int i = half * 4; i < half * 4 + 4; i++)
                if (px[i]) soft12_hud(row + col * 8 + i, pal[px[i]]);
        }
    }
}

/* How to Play combines its framed demo and repeating wallpaper in
 * one map. Continue only the wallpaper beyond the hardware viewport.
 * Its unobstructed 9 x 5 pattern spans the first and last tile rows. */
static void tutorial_border(int line, uint32_t *row, uint32_t backdrop) {
    static int base;
    int pad=(ng_screen_w-NG_SCREEN_W)/2;
    if (pad<=0) return;
    if (!line) {
        base=0;
        for (int n=1;n<=361;n++) {
            if (lspc_vram[n * 64] != 0xdf5a ||
                lspc_vram[n*64+2]!=0xdf62 ||
                lspc_vram[(n+8)*64]!=0xdf7c ||
                lspc_vram[(n+19)*64+2]!=0xdf90) continue;
            base=n;
            break;
        }
    }
    if (!base) return;
    int phase=((line>>4)+1)%5;
    for (int side=0;side<2;side++) {
        int start=side?pad+NG_SCREEN_W:0;
        for (int x=start;x<start+pad;x++) {
            int u=(x-pad+144)%144;
            int col=u>>4;
            int n=base+col+(phase && col?9:0);
            int t=phase?10+phase:0;
            /* The top copy has a rule at its foot and the lower
             * copy has the panel rim at its head. Use the clean halves. */
            if (phase==1 && (line&15)<8) { n=base+col; t=1; }
            int addr=64*n+2*t;
            int flags=lspc_vram[addr+1];
            unsigned tile=lspc_vram[addr]|((flags&0xf0)<<12);
            int ink=s_spr[((tile&s_spr_tiles_mask)<<8)+16*(line&15)+(u&15)];
            row[x]=ink?s_pens[s_pal_bank][(flags>>8)*16+ink]:backdrop;
        }
    }
}

#include "xmenu.inc"
void video_render_line(int line, uint32_t *row) {
    if (!line) start60();
    mark60(line, 0);
    int scanline = line + NG_FIRST_VISIBLE;
    uint32_t backdrop = s_pens[s_pal_bank][0xFFF];
    if (line == 0 && ms2_cart) {
        edge_prepare();
        actor_frame();
    } else if (line == 0 && !ng_raw_wide) {
        collect_extra();
        prepare_margins();
    }
    soft12_begin(line, row, ng_screen_w, NG_SCREEN_H, backdrop, ng_raw_wide);
    for (int i = 0; i < ng_screen_w; i++) row[i] = backdrop;
    if (ms2_cart && !ng_raw_wide && ng_screen_w > 320 && edge_changed(line)) {
        ram60at();
        edge_prepare();
    }
    if (ms2_cart) wide_menu_line(line, row, 1);
    draw_sprites(scanline, row);
    fix_line.start = ng_frame_start + scanline * NG_CLOCKS_PER_LINE + NG_RASTER_SHIFT;
    fix_line.bios = s_fix_use_bios;
    fix_line.shadow = s_shadow;
    fix_line.backdrop = backdrop;
    memcpy(fix_line.pens, s_pens[s_pal_bank], sizeof fix_line.pens);

}

void video_finish_line(int line, uint32_t *row) {
    mark60(line, 1);
    if (ms2_cart && fringe_line == line + NG_FIRST_VISIBLE) {
        draw_fringe(line + NG_FIRST_VISIBLE, row, -3);
        exits_after(381, line + NG_FIRST_VISIBLE, row);
    }
    if (soft12_active) soft12_before_fix(row);
    draw_fix(line + NG_FIRST_VISIBLE, row);
    if (ms2_cart) wide_menu_line(line, row, 0);
    if (!ms2_cart && !ng_raw_wide) tutorial_border(line, row, fix_line.backdrop);
    if(fix_line.shadow) for(int i=0;i<ng_screen_w;i++) row[i]=0xff000000u|((row[i]>>1)&0x7f7f7fu);
    if (soft12_active) {
        soft12_line_done(line, row, fix_line.shadow);
        if (line == NG_SCREEN_H - 1) soft12_finish(row);
    }
    if (line == NG_SCREEN_H - 1 && !in60) end60(row);
}

#include "xstate.inc"

#include "../60/fps60.inc"
