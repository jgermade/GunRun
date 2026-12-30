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
#include "../../shared/extended/layers.h"
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include "pre60.inc"

static uint16_t s_palram[2][0x1000];
static uint32_t s_pens[2][0x1000];
static int      s_pal_bank, s_shadow;
void pal_shadow(int on){s_shadow=!!on;}

static void sides_clear(void);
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
    sides_clear();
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
    s_spr = (uint8_t *)malloc(tiles * 256);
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
    sides_clear();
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

    /* The first explosion cel can arrive in the extension with
     * the unused green palette. Do not cover the scene with its
     * uninitialized silhouette while the effect is off screen. */
    int flash=!copy && ng_screen_w>320 && sx>=(ng_screen_w+320)/2 &&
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
STAYS60 static uint16_t wreck[48][136] = {0};
STAYS60 static int have_wreck = {0};
STAYS60 static uint16_t pass[2][48][1360] = {0};
STAYS60 static uint16_t woods[2][48][264] = {0};
// Edge strips in map coordinates. Zero is transparent, remaining entries use the current layer palette.
STAYS60 static uint16_t zones[5][48][320] = {0};
#include "scenery_rom.inc"

// All the strips are made once, from the player's ROM, when first needed. If the data they are made from isn't there,
// there are none.
static int scenery(void) {
    STAYS60 static int status = 0;
    if (!status) {
        status = scenery_rom() ? 1 : -1;
        have_wreck = status > 0;
    }
    return status>0;
}
static margin_layer margins[4];
// The rocks left of the scrap ship, repeated under its far side.
static uint16_t boss_rubble[5][4][2];
static margin_layer *at_slot[381];
// 1: not drawn. 2: only inside the 4:3 picture, because hidden there it left a black slit.
static unsigned char stale_slot[381];

static uint32_t map_long(uint32_t p) {
    return ((uint32_t)bus_peek16(p)<<16) | bus_peek16(p+2);
}
static int map_address(uint32_t p) {
    return !(p&1) && ((p>=0x100 && p<0x100000) || (p>=0x200000 && p<0x300000));
}

/* Column layout runs store the first world column, then height and
 * vertical offset. The game's pointer can be in the middle of a run. */
static int map_run(uint32_t p, int col) {
    if (!map_address(p)) return 0;
    for (int i=0;i<64;i++) {
        int start=bus_peek16(p), next=bus_peek16(p+4);
        if (start>col && start && p>=4) p-=4;
        else if (next<=col && next>start) p+=4;
        else
            return bus_peek16(p + 2);
    }
    return 0;
}

static int map_top(uint32_t p, int col) { return map_run(p, col) & 255; }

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
typedef ExtCell terrain;
typedef struct {
    uint32_t map;
    ExtLayer layer;
    int ring_world[32];
    // Which column each slot holds, and for how many pictures.
    unsigned char ring_age[32];
    // Columns ahead of the map's own start that the game has shown. Bit 0 is the last of them.
    uint32_t before;
    /* Keep the donor selection stable through palette flashes. */
    struct {
        int edge,first,valid,choice[16];

        // What was picked for each row of the map, while its end is in view.
        struct {
            int row, distance, holes;
        } kept[64];
        terrain key[18][16];
    } seam[2];
} terrain_view;
static terrain_view history[4];

static terrain lookup(const terrain_view *v,int x,int y) {
    const ExtCell *cell=ext_read(&v->layer,x,y);
    return cell?*cell:(terrain){0,0};
}
static int captured(const terrain_view *v,int x,int y) {
    return ext_read(&v->layer,x,y)!=NULL;
}
static void capture_ring(terrain_view *v,uint32_t r,uint32_t map,int base,int shift) {
    int start=(int16_t)bus_peek16(r+30), top=(int16_t)bus_peek16(r+32);
    int cols=bus_peek16(r+26), rows=bus_peek16(r+28);
    if(ext_begin(&v->layer,map,base,0,start,top,8,ng_frame_start,NG_CLOCKS_PER_FRAME))
        memset(v->seam, 0, sizeof v->seam), memset(v->ring_age, 0, sizeof v->ring_age), v->before = 0;
    v->map=map;
    if (cols>32 || rows>32) return;
    int delta = bus_peek16(r + 36), w = bus_peek16(map), h = bus_peek16(map + 2);
    uint32_t data = map_long(map + 4);
    for (int j=0;j<cols;j++) {
        int x=start+j, k=(x+shift)&31;
        int height = ring_byte(r + 50 + k) & 63, offset = delta + ring_byte(r + 82 + k);
        // A new column is filled over several pictures while it is still switched off. At first it still holds the
        // column that left on the other side, then empty cells: the map says what they will be. Later on, empty means
        // empty.
        if (v->ring_world[k] != x || !v->ring_age[k])
            v->ring_world[k] = x, v->ring_age[k] = 1;
        else if (v->ring_age[k] < 9)
            v->ring_age[k]++;
        int loading = v->ring_age[k] < 9 && !(ring60(0x8200 + base + k) & 63) && x >= 0 && x < w && map_address(data);
        if (loading && !height) continue; // Not begun
        ExtStrip *s=ext_strip(&v->layer,x,top,1);
        for(int y=top;y<top+rows;y++) {
            int n=(y+offset)&31, a=(base+k)*64+2*n;
            unsigned tile = n < height ? ring60(a) : 0, attr = n < height ? ring60(a + 1) : 0;
            uint32_t from = data + 4u * (x * h + y);
            if (loading && n < height && (v->ring_age[k] < 4 || !(tile | attr)) && y >= 0 && y < h && map_address(from))
                tile = bus_peek16(from), attr = bus_peek16(from + 2);
            ext_store(s, y, tile, attr);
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
    if (!v->seam[side].valid || edge != v->seam[side].edge) memset(v->seam[side].kept, 0, sizeof v->seam[side].kept);
    v->seam[side].edge=edge;
    v->seam[side].first=first;
    v->seam[side].valid=1;
    int score[N] = {0}, path[16][N], holes[16][N], best = 0;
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
            holes[t][k] = 0;
            for (int j = 0; j < 8; j++) holes[t][k] += !sample_tile(a, x, j * 2) != !samples[j][k + MIN_SHIFT - 1];
        }
        // A row keeps what was picked for it unless the art it was taken from is no longer there. Otherwise waves,
        // shots and columns that have left the view would change the pick, and the added art would jump sideways.
        int keep = y >= 0 && v->seam[side].kept[y & 63].distance && v->seam[side].kept[y & 63].row == y
            ? v->seam[side].kept[y & 63].distance - MIN_SHIFT
            : -1;
        if (keep >= 0 && holes[t][keep] > v->seam[side].kept[y & 63].holes + 2) keep = -1;
        for (int k = 0; k < N; k++) {
            int distance = k + MIN_SHIFT, cost = k * 3 + (keep >= 0 && k != keep ? 1000000 : 0);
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
        int y = first + t;
        if (y >= 0 && (v->seam[side].kept[y & 63].row != y || v->seam[side].kept[y & 63].distance != choice[t])) {
            v->seam[side].kept[y & 63].row = y;
            v->seam[side].kept[y & 63].distance = choice[t];
            v->seam[side].kept[y & 63].holes = holes[t][best];
        }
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

static void ahead_clear(void);
static int main_dx, main_dy; // How far the scenery on screen is behind the game's own camera

// Which side a sprite column really belongs to. Only for Full width, and display only. The game adds a column's offset
// to its object's position and keeps nine bits of the sum for the hardware. If an object waits further than about 172
// pixels to the left of the 4:3 picture, the nine bits of some columns also name a place just right of it, and the wide
// picture would show them there: the stern of a boat that is still on its way in from the left. The same happens the
// other way round, from the right into the left margin. The game's own drawing routine (5a9ec) still has the whole
// position. video_submit() is told of every call: once on the way in, with the object's position and its list of
// pieces, and once on the way out, when the finished columns stand in the game's table (12 bytes each: tiles,
// attribute, shrink, y/rows, x). Together they give each column's place with its sign. The renderer looks its columns
// up by what the hardware got, so nothing depends on slots or timing. A column it doesn't find is drawn as before.
typedef struct {
    int16_t x, next;
    uint16_t ctl, attr, tile[2], key;
    uint8_t front;
    int16_t own;
    uint32_t life;
    int16_t from;
    uint32_t list;
    int16_t park;
    uint16_t call;
} side_column;

typedef struct {
    int count;
    int16_t head[512];
    side_column c[384];
} side_list;

static side_list sides[3]; // The newest and the two before it, because VRAM can still hold those
static int side_now;

static struct {
    int open, x, flip, scale;
    uint32_t list, at;
    int key, park;
} side_call;

static void sides_clear(void) {
    memset(sides, 0, sizeof sides);
    for (int i = 0; i < 3; i++) memset(sides[i].head, -1, sizeof sides[i].head);
    side_call.open = 0;
    ahead_clear();
}

// Parts of the Mission 1 scrap ship wait at x 384, just outside the 4:3 picture, until the camera reaches their real
// place in the level. 750c0 clamps them there; the world x below is what each one hands to it. Their edges reach into
// the wider picture and would stand still there while the level scrolls. So those columns are drawn where the part
// really is.
uint32_t video_object; // The object whose columns are being listed (exec.c)

static int parked_by(void) {
    static const struct {
        uint32_t handler;
        int world;
    } part[] = {{0x764b0, 4064}, {0x7606c, 4064}, {0x7692c, 4064}, {0x76ae8, 4040}, {0x76c1a, 4136}, {0x76cfa, 4136}};

    uint32_t o = video_object & 0xffffff;
    if (o < 0x100000 || o >= 0x10fff0) return 0;
    uint32_t h = map_long(o) & 0xffffff;
    // The Mission 2 plane waits there with only the tip of its tail in view. The tail comes in with the rest.
    if (h == 0x6fb64)
        for (uint32_t a = 0x1008a0; a < 0x106e00; a += 0xa0) {
            uint32_t s = map_long(a) & 0xffffff;
            if (s == 0x6f340 || s == 0x6f36e || s == 0x6f38c) return 1024;
        }
    if (bus_peek16(o + 0x22) != 384) return 0;
    for (int i = 0; i < 6; i++)
        if (part[i].handler == h) {
            int far = part[i].world - (int16_t)bus_peek16(0x106f50) - 384;
            return far > 0 && far < 1024 ? far : 0;
        }
    return 0;
}

static void leave_begin(int b);
static int leave_own(int b, uint32_t *life);
static void call60begin(void);
static int call60add(void);

// variant: the routine's own choice, 1 = turned round, 4 = shrunk. table: where the next column goes.
void video_submit(int variant, int x, int shrink, uint32_t list, uint32_t table) {
    if ((ng_raw_wide || ng_screen_w <= NG_SCREEN_W) && !on60) return;
    const uint32_t first = 0x10c2d8;
    if (variant >= 0) {
        side_call.open = 1;
        side_call.x = (int16_t)x;
        side_call.flip = variant & 1;
        side_call.scale = variant & 4 ? (shrink & 255) + 1 : 256;
        side_call.list = list & 0xffffff;
        side_call.at = table & 0xffffff;
        side_call.park = parked_by();
        // Its depth: the entry just written, the last of the ordinary ones or the first of the front ones (kept as
        // -1).
        uint32_t e = 0x10d4a8 + ((bus_peek16(0x10e1c8) - 4) & 0xffff);
        side_call.key = bus_peek16(e + 2) == side_call.at - first ? bus_peek16(e) : -1;
        return;
    }
    if (!side_call.open) return;
    side_call.open = 0;
    uint32_t at = side_call.at, end = table & 0xffffff, p = side_call.list;
    if (at < first || at >= first + 12 * 384 || end > first + 12 * 384) return;
    // A new picture.
    if (at == first) {
        side_now = (side_now + 1) % 3;
        sides[side_now].count = 0;
        leave_begin(side_now);
        memset(sides[side_now].head, -1, sizeof sides[side_now].head);
        call60begin();
    }
    int call = on60 ? call60add() : 0;
    side_list *s = &sides[side_now];
    int pieces = bus_peek16(p) >> 8;
    uint32_t life = 0;
    int own = leave_own(side_now, &life);
    // The columns stand in the table in the order of the list.
    for (p += 2; pieces > 0 && at < end; pieces--) {
        int dx = (int16_t)bus_peek16(p), size = bus_peek16(p + 4), cols = size >> 8, rows = size & 255;
        if (!cols || cols > 64 || !rows || rows > 32) return;
        for (p += 6; at < end; at += 12) {
            uint32_t tiles = map_long(at) & 0xffffff;
            if (tiles < p || tiles > p + 2 * cols * rows) break;
            int k = (tiles - p) / (2 * rows);
            // A column drawn upside down is given by its end. Half a column doesn't matter here.
            int guess = side_call.x + (side_call.flip ? -dx - 16 * (k + 1) : dx + 16 * k) * side_call.scale / 256;
            int nine = bus_peek16(at + 10) >> 7;
            if (s->count >= 384) return;
            side_column *c = &s->c[s->count];
            c->x = (int16_t)(guess + ((nine - guess + 256) & 511) - 256);
            c->key = (uint16_t)side_call.key;
            c->front = side_call.key < 0;
            c->from = (int16_t)side_call.x;
            c->list = side_call.list;
            c->park = (int16_t)side_call.park;
            c->ctl = bus_peek16(at + 8);
            c->attr = bus_peek16(at + 4);
            c->call = (uint16_t)call;
            c->tile[0] = bus_peek16(tiles);
            c->own = (int16_t)own;
            c->life = life;
            c->tile[1] = tiles >= 2 ? bus_peek16(tiles - 2) : 0;
            c->next = s->head[nine];
            s->head[nine] = (int16_t)s->count++;
        }
        p += 2 * cols * rows;
    }
}

// The depth of what stands in every sprite slot, or -1 where the game's list doesn't say.
static int slot_key[381];
static const side_column *slot_from[381]; // The call it came from

static void read_slot_keys(void) {
    for (int n = 0; n < 381; n++) {
        slot_key[n] = -1;
        slot_from[n] = NULL;
        int ctl = lspc_vram[0x8200 + n], tile = lspc_vram[64 * n], x = lspc_vram[0x8400 + n] >> 7;
        if (!(ctl & 63) || (ctl & 64)) continue;
        for (int i = 0; i < 3 && !slot_from[n]; i++) {
            const side_list *s = &sides[(side_now + 3 - i) % 3];
            for (int k = s->head[x]; k >= 0; k = s->c[k].next)
                if (s->c[k].ctl == ctl && s->c[k].tile[0] == tile) {
                    slot_from[n] = &s->c[k];
                    if (!s->c[k].front) slot_key[n] = s->c[k].key;
                    break;
                }
        }
    }
}

// 1: this column stands on the other side. Every list that knows it has to agree.
static int other_side(int n, int x, int left) {
    int found = 0, ctl = lspc_vram[0x8200 + n], tile = lspc_vram[64 * n];
    for (int i = 0; i < 3; i++)
        for (int k = sides[i].head[x & 511]; k >= 0; k = sides[i].c[k].next) {
            const side_column *c = &sides[i].c[k];
            if (c->ctl != ctl || (c->tile[0] != tile && c->tile[1] != tile)) continue;
            if ((c->x < 160) == left) return 0;
            found = 1;
        }
    return found;
}

#include "leave1.inc"
#include "ahead.inc"
#include "cliff.inc"

#include "next-layer.inc"
static uint32_t next_begun[4]; // The map drawn ahead at the last picture

// A layer's height at the last pictures. The hardware shows a new height one picture late, and a fast climb moves by
// up to eight lines at a time: more than the tile phase alone can tell.
static struct {
    uint32_t map;
    int now, before, age, off; // off: rests half a tile off
} layer_height[4];

static int layer_behind(int i, uint32_t map, int cy) {
    if (layer_height[i].map != map || abs(cy - layer_height[i].now) > 32) {
        layer_height[i].map = map;
        layer_height[i].off = 0;
        layer_height[i].now = layer_height[i].before = cy;
        layer_height[i].age = 99;
    } else if (cy != layer_height[i].now) {
        layer_height[i].before = layer_height[i].now;
        layer_height[i].now = cy;
        layer_height[i].age = 0;
    } else if (layer_height[i].age < 99)
        layer_height[i].age++;
    int d = layer_height[i].before - cy;
    return !layer_height[i].off && layer_height[i].age < 3 && abs(d) < 16 ? d : 0;
}
// At the mountain's summit the camera goes on to the right. The left side's own art goes with the map, and then with the
// one that follows it, until it is out.
static void summit_side(margin_layer *out, uint32_t map, int cx, int cy, int margin) {
    int next = map == 0x92f16 && bus_peek16(0x106ed0) == 0x200;
    if (next) cx += 512; // It begins one screen of columns further right, and one row lower.
    if ((!next && map != 0x92d94) || cx <= 64 || cx >= 64 + margin || margin > 48 || !scenery()) return;
    out->custom = 4;
    out->pass_y = cy + 16 * next;
    out->origin = 64 - cx;
}

static void prepare_margins(void) {
    static const uint32_t records[]={0x106f6c,0x107fe8,0x108064,0x1080e0};
    int margin=(ng_screen_w-320)/2;
    memset(at_slot,0,sizeof at_slot);
    carrier=signal_x=0; wrapped_count=0; memset(stale_slot,0,sizeof stale_slot);
    if (margin<=0 || margin>80) return;
    collect_wrapped_scenery();
    read_next_layers();
    for (int i=0;i<4;i++) {
        uint32_t r=records[i], map=map_long(r+14);
        // These hand over to the next layer below, each in its own way.
        if (map == 0x919de || map == 0x91d3c || map == 0x91d98) next_layer[i].map = 0;
        if (next_layer[i].map && !(bus_peek16(r + 12) & 0x100)) {
            int base = 1 + bus_peek16(r + 40);
            next_begun[i] = next_layer[i].map;
            if (base <= 349) {
                memset(&margins[i], 0, sizeof margins[i]);
                at_slot[base] = &margins[i];
                draw_next_layer(i, &margins[i], main_dx, main_dy);
            }
            continue;
        }
        if (!(bus_peek16(r+12)&0x100) || !map_address(map)) continue;
        int base=1+bus_peek16(r+40), w=bus_peek16(map), h=bus_peek16(map+2);
        uint32_t data=map_long(map+4), runs=map_long(r+18);
        if (base>349 || !w || !h || w>4096 || h>1024 || !map_address(data)) continue;
        int cx=(int16_t)bus_peek16(r+4), cy=(int16_t)bus_peek16(r+8);
        int shift=bus_peek16(r+34), left=cx>>4;
        /* On a busy frame the scheduled camera can lead the hardware.
         * Anchor the seams to a submitted column, including wrapped X. */
        int xx[11], yy[11], votes = 0, behind = layer_behind(i, map, cy);
        for (int k=9;k<=19;k++) {
            int slot=base+((left+shift+k)&31);
            uint16_t ctl=lspc_vram[0x8200+slot];
            if (!(ctl&63) || (ctl&64)) continue;
            int shown=lspc_vram[0x8400+slot]>>7;
            int dx=ext_delta512((left+k)*16-cx,shown);
            if (!ext_pose_allowed(map,cx+dx,map,cx,15)) continue;
            int dy=(((ctl>>7)-cy+8)&15)-8;
            xx[votes]=cx+dx;
            if (dy == -8 && layer_height[i].age > 3) layer_height[i].off = 1;
            yy[votes++] = cy + (behind && dy && !((dy - behind) & 15) ? behind : (dy >= -5 && dy <= 5) ? dy : 0);
        }
        // The first slot may already belong to the incoming camera.
        // Resolve X and Y together from the strongest submitted pose.
        if(votes){ext_consensus(xx,yy,votes,&cx,&cy);left=cx>>4;}
        if (!i) {
            main_dx = cx - (int16_t)bus_peek16(r + 4);
            main_dy = cy - (int16_t)bus_peek16(r + 8);
        }
        margin_layer *out=&margins[i];
        memset(out,0,sizeof *out);
        at_slot[base]=out;
        terrain_view *v=&history[i];
        capture_ring(v,r,map,base,shift);
        int shown_cols = 0, own_cols = 0;
        for (int k = 0; k < 32; k++) {
            int ring = (left + shift + k) & 31, n = base + ring, rows = lspc_vram[0x8200 + n] & 63;
            if (!rows || (lspc_vram[0x8200 + n] & 64)) continue;
            shown_cols++;
            own_cols += rows == (ring_byte(r + 0x32 + ring) & 63) &&
                abs(ext_delta512((left + k) * 16 - cx, lspc_vram[0x8400 + n] >> 7)) <= 32;
        }
        for (int world = left; world < 0; world++) {
            int slot = base + ((world + shift) & 31), x = 16 * world - cx;
            if (world >= -32 && x < 304 && (lspc_vram[0x8200 + slot] & 63) &&
                (lspc_vram[0x8400 + slot] >> 7) == (x & 511))
                v->before |= 1u << (-1 - world);
        }
        // The results screen puts its own picture in the slots of a layer whose record still says it is on.
        if (shown_cols >= 8 && own_cols * 4 < shown_cols) continue;
        /* A layer can be hidden for a cut or an explosion without
         * clearing its map record. Its margins must disappear too. */
        if (!shown_cols) {
            // Started, but not on screen yet.
            if (next_begun[i] == map) {
                next_layer[i].map = map;
                next_layer[i].runs = runs;
                next_layer[i].x = cx;
                next_layer[i].y = cy;
                summit_side(out, map, cx, cy, margin);
                draw_next_layer(i, out, 0, 0);
            }
            continue;
        }
        next_begun[i] = next_layer[i].map;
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
        if (zone && margin <= 48 && scenery()) {
            out->zone=zone;out->direction=dir;out->origin=origin-cx+margin;
            /* Both jungle entry rings have an eight-line offset relative
             * to their map records. Match the actual submitted tile phase. */
            out->pass_y=cy+(zone==1?-8:zone==2?8:0);
        }
        if (map == 0x92dc4 && w == 20 && h == 51 && cx == 0 && margin <= 48 && scenery()) {
            out->custom=2; out->pass_y=cy;
            continue;
        }
        if (map == 0x92d94 && w == 32 && h == 85 && cx == 64 && margin <= 48 && scenery()) {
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
        summit_side(out, map, cx, cy, margin);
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
        if (map == 0x919de && cx > 1200 - half60now() && cx < 1216 && map_long(records[3] + 14) == 0x91c3e) {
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
            unsigned pad=bounded && edge<w && map!=0x92276?padded_rows(v,data,w,h,edge,dir,first):0;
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
                // The credits' jungle starts its strip of water at the left edge of the 4:3 picture (column -11), so
                // the pale sky would stand in the corner. The strip's four tiles repeat, so they go on. The sky behind the
                // mountain's summit begins at column -20, and goes on too.
                const int begins = map == 0x94e10 ? -11 : map == 0x92ed2 ? -20 : -512;
                if (!side && cx < 0 && world < begins && !submitted) {
                    int like = world;
                    while (like < begins) like += 4;
                    int from = (like + shift) & 31;
                    retained_column(out, r, base + from, from, x, cy);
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
                int col=ext_column(world,0,w,loop);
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
                if (side && missing && next_layer[i].map && x + 16 > margin - next_layer[i].x) {
                    // The next layer takes over here.
                    if (submitted) stale_slot[slot] = x < margin + 312 ? 2 : 1;
                    continue;
                }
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
                // The cloud bank over the bridge goes down one row every two columns, so it goes on that way.
                if (map == 0x92276 && missing && !side && world < 0) {
                    if (submitted) stale_slot[slot] = 1;
                    margin_column *c = &out->col[out->count++];
                    c->sx = x;
                    c->top = cy;
                    int up = (1 - world) / 2;
                    for (int t = 0; t < 16; t++) {
                        int y = first + t;
                        if (y >= 0 && y + up < h) put_cell(c, t, lookup(v, world + 2 * up, y + up));
                    }
                    continue;
                }
                // The game led into this map with other art. It stays until it has left the wide view too. Otherwise a
                // copy of the map's first columns would take its place in one jump.
                if (!side && world >= -32 && world < 0 && (v->before >> (-1 - world) & 1)) {
                    int had = 0;
                    for (int t = 0; t < 16; t++) had += captured(v, world, first + t);
                    if (had >= 14) {
                        if (submitted) continue;
                        margin_column *c = &out->col[out->count++];
                        c->sx = x;
                        c->top = cy;
                        for (int t = 0; t < 16; t++) put_cell(c, t, lookup(v, world, first + t));
                        continue;
                    }
                }
                if (missing) {
                    if (submitted) stale_slot[slot] = x < margin + 312 ? 2 : 1;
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
                        for (int k = 0; k < 5; k++)
                            for (int j = 0; j < 4; j++) {
                                terrain a = lookup(v, 14 + k, 13 + j);
                                // One still picture of the water, because a running one flickers in the corner.
                                if (a.attr & 8)
                                    a.tile = (a.tile & ~7u) | 2;
                                else if (a.attr & 4)
                                    a.tile = (a.tile & ~3u) | 2;
                                boss_rubble[k][j][0] = a.tile;
                                boss_rubble[k][j][1] = a.attr & ~12u;
                            }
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
                int run = map_run(runs, col), start = run & 255;
                // A map with its own column heights draws its outline itself. Past it the layer behind shows and
                // nothing is missing. The rearmost layer has nothing behind it and is carried on.
                int own = 0;
                for (int q = 0; (run >> 8) && q < 4; q++)
                    own |= q != i && (bus_peek16(records[q] + 12) & 0x100) && map_long(records[q] + 14) &&
                        1 + bus_peek16(records[q] + 40) < base;
                int end = own ? start + (run >> 8) : h;
                unsigned holes = own ? 0 : pad;
                // The sky over the ruins repeats every 16 columns, but turns black at the bottom where a wall hides it
                // in 4:3.
                int sky = map == 0x93082 && col >= 20 ? 7 : h;
                if (submitted && !holes && sky == h) continue;
                margin_column *c=&out->col[out->count++];
                c->sx=x; c->top=cy;
                for (int t=0;t<16;t++) {
                    int y=first+t;
                    if (holes & (1u << t)) {
                        continue_row(c,t,v,world,dir,choice[t],y,world==edge+dir);
                        continue;
                    }
                    if (submitted && y < sky) {
                        put_cell(c,t,(terrain){0,0});
                        continue;
                    }
                    if (y < sky && captured(v,world,y)) {
                        put_cell(c,t,lookup(v,world,y));
                        continue;
                    }
                    put_cell(c,t,(terrain){0,0});
                    if (y < start || y >= h || y >= end) continue;
                    uint32_t p=data+4u*((y < sky ? col : col & 15)*h+y);
                    if (!map_address(p)) continue;
                    c->cells[t][0]=bus_peek16(p);
                    c->cells[t][1]=bus_peek16(p+2);
                    c->cells[t][1]|=ext_streamed_animation(&v->layer,v->layer.x,bus_peek16(r+26),
                                                       y,c->cells[t][0],c->cells[t][1]);
                }
            }
        }
        if (next_layer[i].map) draw_next_layer(i, out, main_dx, main_dy);
    }
}


/* Reconstruct the join in layer coordinates, before sprite compositing.
 * Use the live animation phase and choose only existing palette colours.
 * A transparent sample ends the run, preserving holes and silhouettes. */
static uint32_t join_pixel(const uint16_t *cell,int x,int y) {
    if(!(cell[0]|cell[1]))return 0;
    unsigned pen=ext_tile_pen(s_spr,s_spr_tiles_mask,cell[0],cell[1],x,y,lspc_animation_enabled(),lspc_anim_counter);
    return pen?s_pens[s_pal_bank][pen]:0;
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
    ExtView view=ext_view(ng_screen_w,320);
    for(int d=0;d<5;d++){
        int x=c->sx+start+dir*d;
        if(!ext_margin(view,x)) break;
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
        int y=layer->pass_y+line; ExtView view=ext_view(ng_screen_w,320);
        if(y>=0 && y<320) for(int d=0;d<48;d++){
            int x=layer->origin+(layer->direction>0?d:-1-d);
            if(x<0 || x>=ng_screen_w)break;
            uint16_t pen=zones[layer->zone-1][d][y];
            if(pen<4096) ext_put(view,row,x,pen,s_pens[s_pal_bank]);
        }
    }
    if (layer->custom) {
        int y=layer->pass_y+line;
        int pad=(ng_screen_w-320)/2;
        if(y>=0 && y<1360) for(int side=0;side<(layer->custom==4 ? 1 : 2);side++){
            for(int d=0;d<pad;d++) {
                int x=side ? pad+320+d : pad-1-d+layer->origin;
                if (x < 0) break;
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
        if (layer->custom != 4) return;
    }
    for (int j=0;j<layer->count;j++) {
        const margin_column *c=&layer->col[j];
        int y=c->top+line, t=(y>>4)-((c->top+NG_FIRST_VISIBLE)>>4);
        int skip=c->skip[t];
        for(int piece=0;piece<=(skip!=0);piece++) {
            const uint16_t *cell=piece?c->next[t]:c->cells[t];
            uint16_t attr=cell[1];
            if(!(cell[0]|attr))continue;
            for(int u=piece?0:skip;u<(piece?skip:16);u++){
                int x=c->sx+u+piece*16-skip;
                if(x<c->clip_left)continue;
                ext_draw(ext_view(ng_screen_w,304),row,x,s_spr,s_spr_tiles_mask,
                    cell[0],attr,u,y,lspc_animation_enabled(),lspc_anim_counter,s_pens[s_pal_bank]);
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
            for (int x = c->sx - (c->sx == c->origin ? 8 : 0); x < c->sx + 16 && x < ng_screen_w; x++) {
                if (x < pad + (c->finish == 3 ? 320 : 312)) continue;
                int d=x-c->origin;
                // Past the map's end the ship's underside stands on the same rocks as left of the bow, mirrored. They
                // meet the last of the game's own along the outlines of the stones, not in a straight line.
                if (c->finish != 3) {
                    static const unsigned char join[48] = {1, 1, 1, 2, 2, 2, 2, 1, 1, 1, 1, 0, 2, 1, 2, 2, 2, 2, 2, 2,
                        0, 0, 1, 1, 3, 4, 5, 7, 8, 8, 8, 7, 7, 7, 7, 7, 6, 7, 7, 7, 7, 5, 3, 4, 5, 6, 7, 7};
                    int edge = y < 208 ? 0 : -join[y < 256 ? y - 208 : 47], u = 57 - d, q = y + 16 - 208;
                    if (d >= edge && (d < 0 || y >= 200 - d / 4) && u >= 0 && u < 80 && q >= 0 && q < 64) {
                        uint32_t p = join_pixel(boss_rubble[u >> 4][q >> 4], u & 15, q & 15);
                        if (p) row[x] = p;
                    }
                }
                if (d < 0) continue;
                int pen=c->finish==3?tenement_drain(d,y):boss_casting(d,y,c->finish==2);
                if(pen)row[x]=s_pens[s_pal_bank][16*(c->finish==3?0x3d:(c->metal?c->metal:0x5e))+pen];
            }
        }
    }
}

/* The intro switches sprite banks each update. Its paired matte strips
 * mark a 304-wide inset. Move the side masks out to the new edges while
 * keeping the animated barrel under the original top and bottom mattes. */
static int intro_inset(void){
    if(ng_screen_w<=320 || s_fix_use_bios)return 0;
    for(int n=47;n<=343;n++){
        if(lspc_vram[n*64]!=0x792 || (lspc_vram[0x8200+n]&63)!=16 ||
           (lspc_vram[n*64+8]!=0x793 && lspc_vram[n*64+8]!=0x798) || lspc_vram[(n+37)*64]!=0x792 ||
           (lspc_vram[0x8200+n+37]&63)!=16)continue;
        int x=lspc_vram[0x8400+n]>>7, end=lspc_vram[0x8400+n+37]>>7;
        if((x==0 && end==304)||(x==304 && end==0))return n;
    }
    return 0;
}

// The tank on its lit ground, in the attract sequence. The art is 304 pixels wide: what lies further left are cut-off
// pieces of trees and ground that no original picture shows. Twenty columns of ground, side by side, name the scene.
static int tank_scene(void) {
    if (ng_screen_w <= 320 || ng_raw_wide || s_fix_use_bios) return 0;
    for (int n = 33; n <= 340; n++) {
        int seen = 0, k = 0;
        for (; k < 20; k++) {
            int ctl = lspc_vram[0x8200 + n + k], x = lspc_vram[0x8400 + n + k] >> 7;
            if (lspc_vram[64 * (n + k)] != 0x3ff || (ctl & 127) != 8 || (x & 15) || x > 304) break;
            seen |= 1 << (x >> 4);
        }
        int next = lspc_vram[64 * (n + 20)];
        if (k == 20 && seen == 0xfffff && (next == 0x3f7 || next == 0x3fb)) return 0x200 - (lspc_vram[0x8200 + n] >> 7);
    }
    return 0;
}

// Beside the art the ground goes on for a few pixels and is lost in the dark; the pieces are left out.
static void tank_sides(uint32_t *row, int line, int pad, int top) {
    static const uint8_t grain[4][4] = {{0, 8, 2, 10}, {12, 4, 14, 6}, {3, 11, 1, 9}, {15, 7, 13, 5}};
    uint32_t back = s_pens[s_pal_bank][0xfff];
    int ground = ((line - top) & 511) < 128; // Only the ground, never the tank's own tracks
    for (int side = 0; side < 2; side++) {
        int width = side ? pad : pad + 8, edge = side ? ng_screen_w - pad - 1 : pad + 8, dir = side ? -1 : 1;
        for (int d = 0; d < width; d++) {
            int u = (d % 10) < 6 ? d % 10 : 10 - d % 10, x = edge - dir * (d + 1);
            row[x] = ground && d < 20 && grain[line & 3][x & 3] >= d * 16 / 20 ? row[edge + dir * u] : back;
        }
    }
}

// The gatling close-up of the attract sequence is 304 pixels of art: beside it each margin pixel is the one at the old
// border along the burst's own slant (one down for two across), so the burst, its flash and the shaft go on.
static uint32_t burst_edge(int line, int xe, uint32_t back) {
    uint32_t t[512];
    int x = 0, y = 0, rows = 0, zy = 255, zx = 15;
    t[xe] = back;
    for (int n = 0; n < 381; n++) {
        int ctl = lspc_vram[0x8200 + n], zoom = lspc_vram[0x8000 + n];
        if (ctl & 0x40) {
            x = (x + zx + 1) & 511;
            zx = (zoom >> 8) & 15;
        } else {
            y = 0x200 - (ctl >> 7);
            rows = ctl & 63;
            x = lspc_vram[0x8400 + n] >> 7;
            zy = zoom & 255;
            zx = (zoom >> 8) & 15;
        }
        int sx = screen_x(x);
        if (!rows || sx > xe || sx + zx < xe || sx + 16 > ng_screen_w || !on_line(line, y, rows)) continue;
        draw_column(t, n, sx, (line - y) & 0x1ff, rows, zy, zx, NULL);
    }
    return t[xe];
}

static int burst_scene(void) {
    for (int n = 33; n < 360; n++) {
        int tile = lspc_vram[64 * n];
        if (tile >= 0x0a5d && tile < 0x0ac0 && (lspc_vram[0x8200 + n] & 63)) return 1;
    }
    return 0;
}

// One column of the game's own. Beside the inner 304 pixels it is left out where it belongs to the other side.
static void draw_side(uint32_t *row, int n, int x, int sprite_line, int rows, int zoom_y, int zoom_x) {
    int sx = screen_x(x), a = 0, b = 0;
    if (!ng_raw_wide && ng_screen_w > NG_SCREEN_W) {
        int in = (ng_screen_w - 304) / 2; // a..b: the part of the margin this column can reach
        if (sx > 0x1F0 || sx < in) {
            if (other_side(n, x, 1)) b = in;
        } else if (sx + 16 > ng_screen_w - in && other_side(n, x, 0)) {
            a = ng_screen_w - in;
            b = ng_screen_w;
        }
    }
    uint32_t keep[64];
    if (b > a) memcpy(keep, row + a, (size_t)(b - a) * 4);
    draw_column(row, n, sx, sprite_line, rows, zoom_y, zoom_x, NULL);
    if (b > a) memcpy(row + a, keep, (size_t)(b - a) * 4);
}

// Mission 5's rolling gates bar the road. Their art ends exactly at the right edge of the 4:3 picture, and beside them
// the wide picture would show open road. So the last two strips go on, eight lines lower each time as the gate itself
// slopes, at the gate's own depth and with its present damage.
static struct {
    int here, last, prev;
} gate;

static int gate_at(int n, int m) {
    int before = lspc_vram[64 * m];
    return lspc_vram[64 * n] == 0xa302 && (lspc_vram[0x8200 + n] & 0x7f) == 8 &&
        (lspc_vram[0x8000 + n] & 0xfff) == 0xfff && (before == 0xa2fb || before == 0xa338) &&
        (lspc_vram[0x8200 + m] & 0x7f) == 7;
}

// Asked on every line: on busy pictures the game deals out its sprite slots anew while the screen is being drawn.
static void find_gate(int scanline) {
    if (scanline == NG_FIRST_VISIBLE)
        gate.here = !ng_raw_wide && ng_screen_w > 320 && map_long(0x106f6c + 14) == 0x934b6;
    if (!gate.here) {
        gate.last = 0;
        return;
    }
    if (gate.last && gate_at(gate.last, gate.prev)) return;
    gate.last = 0;
    for (int n = 2; n < 380; n++)
        for (int m = n - 1; m <= n + 1; m += 2)
            if (gate_at(n, m)) {
                gate.last = n;
                gate.prev = m;
                return;
            }
}

static void draw_gate(uint32_t *row, int scanline, int64_t now) {
    int x = lspc_sprite_at(0x400 + gate.last, now) >> 7, y = 0x200 - (lspc_sprite_at(0x200 + gate.last, now) >> 7);
    // Only past the 4:3 picture. Inside it, it stands whenever it is whole.
    if (x < 304 || x >= 400) return;
    for (int k = 0; k < 3; k++) {
        int m = k == 1 ? gate.last : gate.prev, sx = screen_x(x) + 16 * (k + 1), rows = k == 1 ? 8 : 7;
        int line = (scanline - y - (k == 2 ? 16 : 8)) & 0x1ff;
        if (sx < ng_screen_w && line < 16 * rows) draw_column(row, m, sx, line, rows, 255, 15, NULL);
    }
}

// Mission 3's lift (the one marked 12) is only drawn to hardware x 328, and beyond that the wall behind it would show.
// Its last column is one that the deck itself repeats, so it goes on to the edge of the picture.
static int lift_end(int n, int x, int rows) {
    if (ng_raw_wide || ng_screen_w <= 320 || n < 1 || n > 379 || rows != 4 || x < 300 || x >= 400 ||
        lspc_vram[64 * n] != 0xbee5)
        return 0;
    int before = 0; // The deck's columns are listed in either order
    for (int m = n - 1; m <= n + 1; m += 2) {
        if (lspc_vram[64 * m] != 0xbee5) continue;
        int dx = ((lspc_vram[0x8400 + m] >> 7) - x) & 511;
        if (dx == 16) return 0;
        before |= dx == 496;
    }
    return before;
}
static void draw_sprites(int scanline, uint32_t *row) {
    int x = 0, y = 0, rows = 0, zoom_y = 0, zoom_x = 0, drawn = 0, used = 0;
    /* Keep the hardware budget for game sprites. Extra scenery is
     * presentation only and is drawn separately. */
    int max_per_line = 96;
    static int matte;
    if(scanline==NG_FIRST_VISIBLE)matte=intro_inset();
    find_gate(scanline);
    int pad=(ng_screen_w-320)/2;
    int inside=matte && scanline>=65 && scanline<201;
    static int blue;
    if(scanline==NG_FIRST_VISIBLE){
        blue=0;
        for (int n = 33; matte && n <= 360; n++) {
            if((lspc_vram[n+0x8200]&63)==9 && lspc_vram[64*n]==0xb4e &&
               lspc_vram[64*n+2]==0xb4f && (lspc_vram[0x8400+n]>>7)==8){
                blue=n;break;
            }
        }
    }
    if(inside && blue){
            for(int x=pad+8-16;x>=-15;x-=16)
                draw_column(row,blue,x&511,scanline-65,9,255,15,NULL);
            for(int x=pad+312;x<ng_screen_w;x+=16)
                draw_column(row,blue,x,scanline-65,9,255,15,NULL);
    }

    int active = 0, previous_active = 0, ahead_done = 0, park = 0;
    int64_t start = ng_frame_start + scanline * NG_CLOCKS_PER_LINE + NG_RASTER_SHIFT;
    int dot = 2 * ng_cpu_factor;
    int soft_group = 0;
    for (int n = 0; n < 381; n++) {
        if (soft12_active) soft12_group(0);
        if (at_slot[n]) draw_margins(row,scanline,at_slot[n]);
        outer60(row, scanline, n);
        if (leave_at[n]) leave_line(scanline, row, n);
        if (gate.last && gate.last == n) draw_gate(row, scanline, start);
        if (ahead_n && !matte) {
            draw_ahead(row, scanline, n);
            ahead_done = n + 1;
        }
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
        if (used >= max_per_line) break;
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
        if (!(ctl & 0x40)) park = slot_from[n] ? slot_from[n]->park : 0;
        // Only what reaches the 4:3 picture counts against the line's 96. Full width lists columns for the added sides
        // that the cartridge would have left out, and they pushed others off the line for a frame at a time.
        used += ng_screen_w <= NG_SCREEN_W || ng_raw_wide || x < 320 || x > 496;
        if(inside && (n==matte || n==matte+37))continue;
        // From parked_by(): further right, where it really stands.
        if (park && (x >= 320 || park == 1024) && x < 448) {
            if (sx + park < ng_screen_w) draw_column(row, n, sx + park, sprite_line, rows, zoom_y, zoom_x, NULL);
            continue;
        }
        if (!stale_slot[n] && !wrapped_strip(n,x,rows) && (sx < ng_screen_w || sx > 0x1F0))
            draw_side(row, n, x, sprite_line, rows, zoom_y, zoom_x);
        else if (stale_slot[n] == 2 && sx >= pad + 297 && sx < pad + 312) {
            uint32_t beside[16];
            memcpy(beside, row + pad + 312, sizeof beside);
            draw_column(row, n, sx, sprite_line, rows, zoom_y, zoom_x, NULL);
            memcpy(row + pad + 312, beside, sizeof beside);
        }
        if (zoom_x == 15 && !stale_slot[n] && lift_end(n, x, rows))
            for (int e = sx + 16; e < ng_screen_w; e += 16)
                draw_column(row, n, e, sprite_line, rows, zoom_y, zoom_x, NULL);
        if(matte)continue;
        for (int e = s_extra_at[n]; e < s_extra_at[n + 1]; e++) {
            int ex = screen_x(s_extra[e].x);
            if (ex < ng_screen_w || ex > 0x1F0)
                draw_column(row, n, ex, sprite_line, rows, zoom_y, zoom_x, &s_extra[e]);
        }
    }
    if (soft12_active) soft12_group(0);
    for (; ahead_n && !matte && ahead_done <= 381; ahead_done++) draw_ahead(row, scanline, ahead_done);
    outer60(row, scanline, 381);
    static int tank;
    if (scanline == NG_FIRST_VISIBLE) tank = matte ? 0 : tank_scene();
    if (tank) tank_sides(row, scanline, pad, tank);
    static int burst;
    if (scanline == NG_FIRST_VISIBLE) burst = matte && !blue && burst_scene();
    if (burst && inside && ng_screen_w > 320 && !ng_raw_wide) {
        uint32_t back = s_pens[s_pal_bank][0xfff];
        for (int d = 1; d <= pad + 8; d++) {
            int up = scanline - d / 2, down = scanline + d / 2;
            row[pad + 8 - d] = burst_edge(up < 65 ? 65 : up, pad + 8, back);
            row[pad + 311 + d] = burst_edge(down > 200 ? 200 : down, pad + 311, back);
        }
    }
    if(matte){
        for(int side=0;side<2;side++){
            int extent=pad+(inside && !blue && lspc_vram[64]==0xd480 &&
                (lspc_vram[0x8201]&63)==9 ? 8 : 0);
            int origin=side?ng_screen_w-extent:extent-1;
            int dir=side?1:-1;
            for(int i=0;i<extent;i++){
                if(!inside)row[origin+dir*i]=row[origin-dir];
                else if(extent>pad){
                    /* The machinery cutaway has only 320 source pixels.
                       Dissolve the rim into the matte instead of wrapping. */
                    int k=(i+1)*16/extent;
                    row[origin+dir*i]=((scanline*3+i*7)&15)<k ?
                        s_pens[s_pal_bank][0xfff] : row[origin-dir*(1+(i&3))];
                }
            }
        }
    }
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
    /* A bar drawn with one solid tile across the whole text layer hides the
     * picture behind it (the ending's credits): carry it into the margins. */
    int pad = (ng_screen_w - NG_SCREEN_W) / 2;
    if (pad <= 0 || fix_line.bios) return;
    uint16_t e = lspc_vram[0x7000 + (1 << 5) + (scanline >> 3)];
    if ((size_t)(e & 0x0FFF) >= tiles) return;
    const uint8_t *px = gfx + (e & 0x0FFF) * 64;
    for (int i = 0; i < 64; i++) if (!px[i] || px[i] != px[0]) return;
    for (int col = 2; col < 39; col++)
        if (lspc_vram[0x7000 + (col << 5) + (scanline >> 3)] != e) return;
    uint32_t ink = pens[((e >> 12) << 4) + px[0]];
    for (int i = -pad; i < 8; i++) { soft12_hud(row + i, ink); soft12_hud(row + NG_SCREEN_W - 1 - i, ink); }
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
            if (!(lspc_vram[0x8200+n]&63) ||     /* left over from the last showing */
                lspc_vram[n*64]!=0xdf5a ||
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

#include "../../shared/extended/menu.h"
void video_render_line(int line, uint32_t *row) {
    if (!line) start60();
    mark60(line, 0);
    int scanline = line + NG_FIRST_VISIBLE;
    uint32_t backdrop = s_pens[s_pal_bank][0xFFF];
    if (line == 0 && !ng_raw_wide) {
        collect_extra();
        prepare_margins();
        read_slot_keys();
        prepare_ahead();
        prepare_cliff();
        leave_picture();
    }
    soft12_begin(line, row, ng_screen_w, NG_SCREEN_H, backdrop, ng_raw_wide);
    for (int i = 0; i < ng_screen_w; i++) row[i] = backdrop;
    wide_menu_line(1,line,row,1);
    draw_sprites(scanline, row);
    fix_line.start = ng_frame_start + scanline * NG_CLOCKS_PER_LINE + NG_RASTER_SHIFT;
    fix_line.bios = s_fix_use_bios;
    fix_line.shadow = s_shadow;
    fix_line.backdrop = backdrop;
    memcpy(fix_line.pens, s_pens[s_pal_bank], sizeof fix_line.pens);

}

void video_finish_line(int line, uint32_t *row) {
    mark60(line, 1);
    if (soft12_active) soft12_before_fix(row);
    draw_fix(line + NG_FIRST_VISIBLE, row);
    if (ng_screen_w>320) tutorial_border(line,row,fix_line.backdrop);
    wide_menu_line(1,line,row,0);
    if(fix_line.shadow) for(int i=0;i<ng_screen_w;i++) row[i]=0xff000000u|((row[i]>>1)&0x7f7f7fu);
    if (soft12_active) {
        soft12_line_done(line, row, fix_line.shadow);
        if (line == NG_SCREEN_H - 1) soft12_finish(row);
    }
    if (line == NG_SCREEN_H - 1 && !in60) end60(row);
}

#include "one60.inc"
