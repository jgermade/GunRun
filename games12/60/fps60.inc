// Included at the end of video.c. Draws a picture again from copies of the memory as it was at its first line, with
// everything that moves halfway between its last place and its new one.
#define KEPT60 STAYS60
KEPT60 static FILE *csv60 = NULL;
static void gone60(int b);

static void start60(void) {
    if (!on60 || in60) return;
    double t0 = clock60();
    if (!k60.state) {
        k60.size = last60 - first60;
        k60.state = malloc(k60.size);
        k60.after = malloc(k60.size);
    }
    // After loading a state or a reset.
    if (ng_frame_start - k60.clock != NG_CLOCKS_PER_FRAME || k60.wide != ng_screen_w) {
        k60.seen = k60.have = k60.still = 0;
        gone60(0);
        gone60(1);
    }
    k60.clock = ng_frame_start;
    k60.wide = ng_screen_w;
    memcpy(k60.vram, vram60, sizeof k60.vram);
    memcpy(k60.ram, bus_wram(), 65536);
    memcpy(k60.state, first60, k60.size);
    memcpy(k60.head, head60, sizeof head60);
    k60.start = n60;
    k60.nrams = k60.nsnaps = k60.pals = k60.over = k60.line = 0;
    k60.part[3] += clock60() - t0;
    k60.starts++;
}
#ifdef X60
// As each list was put on screen.
static struct {
    call60 call[512];
    int calls;
    uint16_t of[381], side[192], ctl[381], x[381];
    uint8_t extra[192];
} own60[2];
#else
static struct {
    call60 call[512];
    int calls;
    uint16_t of[380], side[192];
} own60[2];
#endif
// The columns just outside the wide picture. The lists don't have them, but halfway they may still be in it.
#ifdef X60
#define BANK60 xs.bank
#else
#define BANK60 ms.list
#endif
typedef struct {
    SideColumn c;
    short before;
    uint16_t call;
    uint8_t extra;
} Past60;

KEPT60 static struct {
    int n;
    Past60 p[64];
} left60[2] = {{0}};

static void gone60(int b) { left60[b].n = 0; }

static uint16_t caller60(int b);

static SideColumn *past60(int b, int before, int extra) {
    if (in60 || left60[b].n >= 64) return NULL;
    Past60 *p = &left60[b].p[left60[b].n++];
    p->before = before;
    p->call = caller60(b);
    p->extra = extra;
    return &p->c;
}

// Makes a list with them in it, each where the game left it out.
static int with60(int b, SideList *to, uint16_t *side, uint8_t *extra) {
    const SideList *q = &BANK60[b];
    int n = 0, k = 0;
    *to = *q;
    if (!left60[b].n || q->count + left60[b].n > 192) return 0;
    for (int i = 0; i <= q->count; i++) {
        for (; k < left60[b].n && (left60[b].p[k].before <= i || i == q->count); k++) {
            to->c[n] = left60[b].p[k].c;
            side[n] = left60[b].p[k].call;
            extra[n++] = left60[b].p[k].extra;
        }
        if (i < q->count) {
            to->c[n] = q->c[i];
            side[n] = own60[b].side[i];
#ifdef X60
            extra[n] = own60[b].extra[i];
#endif
            n++;
        }
    }
    to->count = n;
    return 1;
}

// Work memory at this moment: while the game draws, the sides are fitted again now. In the redraw it is put back as it
// was then.
static uint32_t scene60(int k) {
    const uint8_t *r = k60.ram + (k < 4 ? LAYER60[k] + RING60 + 2 : k < 5 ? MISSION60 : PART60);
    return k < 4 ? (uint32_t)r[0] << 24 | r[1] << 16 | r[2] << 8 | r[3] : (uint32_t)r[0] << 8 | r[1];
}

// The layers' places, halfway.
static void camera60(void) {
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 2; i++)
            if (k60.camera[k][i]) {
                int o = LAYER60[k] + (i ? 0x20 : 0x1c),
                    v = (int16_t)(k60.wram[o] << 8 | k60.wram[o + 1]) - k60.camera[k][i];
                k60.wram[o] = v >> 8;
                k60.wram[o + 1] = v;
            }
}

static void ram60at(void) {
    if (!on60 || !k60.line) return;
    if (!in60) {
        if (k60.nrams && k60.rams[k60.nrams - 1].line == k60.line) return;
        if (k60.nrams == 24) {
            k60.over |= 1;
            return;
        }
        int n = k60.nrams++;
        if (!k60.rams[n].ram) k60.rams[n].ram = malloc(65536);
        k60.rams[n].line = k60.line;
        memcpy(k60.rams[n].ram, bus_wram(), 65536);
    } else
        for (int n = k60.nrams - 1; n >= 0; n--)
            if (k60.rams[n].line <= k60.line) {
                memcpy(k60.wram, k60.rams[n].ram, 65536);
                k60.wram[KEY60] = k60.key[k60.line][0] >> 8;
                k60.wram[KEY60 + 1] = k60.key[k60.line][0];
                if (k60.half) camera60();
                return;
            }
}

// The lists of the sides as they are before this line, when the game has begun, finished or shown one since the last
// line.
#ifdef X60
// X puts a new list on screen from the vertical blank to about line 20 of the picture and then leaves it alone. The
// halfway picture takes it as it is at the picture's end.
static struct {
    void *at;
    size_t size;
} parts60[] = {{&xs, sizeof xs}, {xs_past, sizeof xs_past}, {xs_from, sizeof xs_from}, {xs_to, sizeof xs_to},
    {own60, sizeof own60}};

#define EACH60 for (int i = 0; i < 5; i++)
#else
#define OWN60 sizeof own60
#define LISTS60 (sizeof ms + OWN60)

static void lists60at(int line) {
    KEPT60 static int was[6] = {0};
    int now[6] = {ms.list[0].done, ms.list[1].done, ms.shown, ms.toggle, ms.writing,
        (ms.list[0].done ? ms.list[0].nw : 0) << 8 | (ms.list[1].done ? ms.list[1].nw : 0)};
    if (line && memcmp(was, now, sizeof was)) {
        if (k60.nsnaps == LINES60)
            k60.over |= 2;
        else {
            int n = k60.nsnaps++;
            if (!k60.snaps[n].lists) k60.snaps[n].lists = malloc(LISTS60);
            k60.snaps[n].line = line;
            memcpy(k60.snaps[n].lists, &ms, sizeof ms);
            memcpy(k60.snaps[n].lists + sizeof ms, own60, OWN60);
        }
    }
    memcpy(was, now, sizeof was);
}
#endif
static void mark60(int line, int k) {
    if (!on60 || in60) return;
    k60.mark[line][k] = n60;
    if (k) return;
    const uint8_t *r = bus_wram();
    k60.line = line;
    k60.key[line][0] = r[KEY60] << 8 | r[KEY60 + 1];
    k60.key[line][1] = s_pal_bank | s_shadow << 1 | (s_fix_use_bios != 0) << 2;
    k60.palmark[line] = k60.pals;
#ifndef X60
    lists60at(line);
#endif
}

KEPT60 static int shown60 = -1; // The list on screen, or -1

// The redraw comes to this line.
static void line60(int l, int *pal, int *snap) {
    k60.line = l;
    if (l) {
        k60.wram[KEY60] = k60.key[l][0] >> 8;
        k60.wram[KEY60 + 1] = k60.key[l][0];
    }
    for (; *pal < k60.palmark[l] && *pal < 8192; ++*pal) (&s_pens[0][0])[k60.pal[*pal].at] = k60.pal[*pal].now;
    s_pal_bank = k60.key[l][1] & 1;
    s_shadow = k60.key[l][1] >> 1 & 1;
    s_fix_use_bios = k60.key[l][1] >> 2 & 1;
#ifdef X60
    if (!k60.half)
        for (; *snap < k60.nsnaps && k60.snaps[*snap].line <= l; ++*snap) {
            const char *p = k60.snaps[*snap].lists;
            EACH60 {
                memcpy(parts60[i].at, p, parts60[i].size);
                p += parts60[i].size;
            }
        }
#else
    for (; *snap < k60.nsnaps && k60.snaps[*snap].line <= l; ++*snap) {
        const char *p = k60.snaps[*snap].lists;
        static SideList q;
        static char o[sizeof own60[0]];
        int keep = k60.half && shown60 >= 0;
        if (keep) {
            q = ms.list[shown60];
            memcpy(o, &own60[shown60], sizeof o);
        }
        memcpy(&ms, p, sizeof ms);
        memcpy(own60, p + sizeof ms, OWN60);
        // This list has been moved halfway already.
        if (keep) {
            ms.list[shown60] = q;
            memcpy(&own60[shown60], o, sizeof o);
        }
    }
#endif
}

static uint16_t shift60(int at, uint16_t v, int e);
// A strip of scenery that has left the old picture is put away or used again at once, for some layers in the middle of
// a picture. New tiles are often written while the picture is already shown. Halfway, the strip is still in view, so it
// keeps the height of its place (stay60, for each of its values in the picture; 0 means nothing to keep) and its tiles
// (back60).
// The most values a column can take in one picture. 2's desert shimmer has a new height every 4 lines.
#define MOST60 64
KEPT60 static uint8_t back60[381] = {0};
KEPT60 static uint16_t stay60[381][MOST60] = {{0}};

static int kept60(const write60 *w) {
    return w->at < 0x7000 ? (w->at >> 6) < 381 && back60[w->at >> 6]
                          : w->at >= 0x8000 && w->at < 0x8200 && (w->at & 511) < 381 && back60[w->at & 511];
}

// Applies the changes up to this position.
static void to60(uint32_t pos) {
    while (k60.pos != pos) {
        write60 *w = &log60[++k60.pos % LOG60];
        if (SETTLED60 && k60.half && w->at >= 0x8000 && k60.listed[w->at & 511]) continue;
        if (k60.half && kept60(w)) continue;
        int lay = k60.half && w->at >= 0x8200 && !k60.listed[w->at & 511];
        w->nth = lay ? ++k60.nth[w->at >= 0x8400][w->at & 511] : 0;
        k60.draw[w->at] = lay ? shift60(w->at, w->now, w->nth) : w->now;
        if (!w->slow && !w->same) k60.now[w->at < 0x8000 ? 0x600 + w->at - 0x7000 : w->at - 0x8000] = k60.pos;
    }
}

static void lists60(void);

// Draws from k60.draw and k60.wram, with the variables as they were at the first line.
static int draw60(uint32_t *out, int half) {
    memcpy(k60.after, first60, k60.size);
    memcpy(first60, k60.state, k60.size);
    k60.line = 0;
    uint16_t *real = vram60;
    // The columns video.c adds at the sides.
    if (half) {
        lists60();
    }
    in60 = 1;
    vram60 = k60.draw;
    ram60 = k60.wram;
    k60.pos = k60.start;
    k60.half = half;
    memset(k60.nth, 0, sizeof k60.nth);
    memcpy(k60.now, k60.head, sizeof k60.now);
    // Changes well before the first line can't matter any more, so they are not looked up again on every line.
    for (int h = 0; h < 0xb00; h++)
        if (k60.now[h] &&
            (n60 - k60.now[h] > LOG60 - 4096 ||
                log60[k60.now[h] % LOG60].clock < ng_frame_start + (NG_FIRST_VISIBLE - 6) * NG_CLOCKS_PER_LINE))
            k60.now[h] = 0;
    int pal = 0, snap = 0, ok = 1;
    KEPT60 static int slow = -1;
    // For tests: this many microseconds more for each line.
    if (slow < 0) slow = getenv("FPS60_SLOW") ? atoi(getenv("FPS60_SLOW")) : 0;
    for (int l = 0; l < 224; l++) {
        // Too late, so it is dropped.
        if (half && clock60() > k60.left) {
            ok = 0;
            break;
        }
        to60(k60.mark[l][0]);
        line60(l, &pal, &snap);
        if (slow && half)
            for (double e = clock60() + slow / 1000.0; clock60() < e;);
        double t = clock60();
        video_render_line(l, out + l * ng_screen_w);
        t = clock60() - t;
        k60.part[l == 0 ? 0 : l == 12 ? 1 : 2] += t;
        to60(k60.mark[l][1]);
        video_finish_line(l, out + l * ng_screen_w);
    }
    in60 = 0;
    vram60 = real;
    memcpy(first60, k60.after, k60.size);
    return ok;
}

// ---- The game's own drawing list: which object every column belongs to, and where that object stands ----
// These go back with video.c's variables, like the lists of actors.inc they belong to.
#ifdef X60
// X: a list is a table of drawings, 12 bytes each from its end down: place, colour and zone, shape. It is made while
// the game runs its objects, with the object in a6. Every column is then worked out from its drawing as the list is put
// on screen.
static struct {
    uint16_t obj;
    short x, y;
} made60[2][256];

static int now60x; // The drawing whose columns are being put on screen, + 1

static uint16_t caller60(int b) {
    (void)b;
    return now60x;
}

// Called from exec.c.
void made60x(uint32_t entry, uint32_t at, uint32_t obj) {
    int b = entry >= 0x10a94e, e = (int)(entry - (b ? 0x10a94e : 0x109948) - 0x404);
    if (e < 0 || e >= 256 * 12 || e % 12) return;
    made60[b][e / 12].obj = (uint16_t)obj;
    made60[b][e / 12].x = (short)(at >> 16);
    made60[b][e / 12].y = (short)at;
}

// Also from exec.c, at the return to 00A044: the drawing goes to the next free place.
void next60x(const unsigned *d, const unsigned *a) {
    if (!d[7]) return;
    const uint8_t *r = bus_wram();
    uint32_t l = r[0x9946] & 0x80 ? 0xa94e : 0x9948;
    made60x(0x100000 + l + (uint16_t)((r[l + 0x1004] << 8 | r[l + 0x1005]) - 12), d[0], a[6]);
}

// A column goes on screen.
static void drawn60x(int b, int slot, const unsigned *d, const unsigned *a) {
    static int64_t last;
    static int list = -1;
    const uint8_t *r = bus_wram();
    uint32_t l = a[0] & 0xffff;
    if (!on60) return;
    if (list != b || ng_cycles - last > NG_CLOCKS_PER_FRAME / 2 || ng_cycles < last) {
        int n = (0x1004 - (int)(r[l + 0x1004] << 8 | r[l + 0x1005])) / 12;
        if (n < 0 || n > 256) n = 0;
        memset(&own60[b], 0, sizeof own60[b]);
        own60[b].calls = n;
        for (int k = 0; k < n; k++) {
            uint32_t p = l + 0x404 + 12 * (255 - k);
            int x = (short)(r[p] << 8 | r[p + 1]), y = (short)(r[p + 2] << 8 | r[p + 3]),
                known = made60[b][255 - k].x == x && made60[b][255 - k].y == y;
            call60 *c = &own60[b].call[k];
            // Not seen as it was made, so it is known by its shape.
            *c = (call60){known ? made60[b][255 - k].obj : (uint16_t)((r[p + 10] << 8 | r[p + 11]) | 1), 0, x, y};
            for (int i = 0; i < k; i++) c->order += own60[b].call[i].obj == c->obj;
        }
    }
    list = b;
    last = ng_cycles;
    int e = (int)(a[2] - a[0]) - 0x404;
    now60x = e >= 0 && e < 256 * 12 ? 256 - e / 12 : 0;
    if (now60x > own60[b].calls) now60x = 0;
    if ((uint16_t)d[2] < 0x5000 && slot >= 1 && slot <= 380) {
        own60[b].of[slot] = now60x;
        own60[b].ctl[slot] = d[6] >> 16;
        own60[b].x[slot] = (uint16_t)d[5];
    }
}

// +4096 marks a column the game doesn't draw at all.
static void side60(int b, int i) {
    if (on60 && (i & 0xfff) < 192) {
        own60[b].side[i & 0xfff] = now60x;
        own60[b].extra[i & 0xfff] = i >> 12;
    }
}
#else
static void list60(int b) {
    own60[b].calls = 0;
    if (!in60) gone60(b);
}

static uint16_t caller60(int b) { return own60[b].calls; }

// The sorted list with them and their slots, beside the real one.
KEPT60 static struct {
    int ok, count;
    SideList list;
    uint16_t side[192];
} full_[2] = {{0}};

static void full60(int b) {
    static SideList real;
    static uint8_t none[192];
    full_[b].count = ms.list[b].count;
    full_[b].ok = with60(b, &full_[b].list, full_[b].side, none);
    if (!full_[b].ok) return;
    real = ms.list[b];
    ms.list[b] = full_[b].list;
    finish60(b);
    full_[b].list = ms.list[b];
    ms.list[b] = real;
}

static void note60(int b, int index) {
    if (!on60) return;
    uint16_t obj = ng_cpu.a[6];
    int x = (int16_t)(ng_cpu.d[0] >> 16), y = (int16_t)ng_cpu.d[0];
    int n = own60[b].calls;
    call60 *c = &own60[b].call[n - 1];
    if (!n || c->obj != obj || c->x != x || c->y != y) {
        if (n >= 512) return;
        c = &own60[b].call[n];
        *c = (call60){obj, 0, x, y};
        for (int i = 0; i < n; i++) c->order += own60[b].call[i].obj == obj;
        own60[b].calls = ++n;
    }
    if (index / 12 < 380) own60[b].of[index / 12] = n;
}

// 4:3 has no lists of the sides. There this only notes which object each column belongs to.
static void narrow60(unsigned a1, unsigned a2) {
    static int last, before;
    int b = a2 == 0x107828 ? 0 : a2 == 0x108dfe ? 1 : -1, index = (int)(a1 - (a2 - LIST_BYTES));
    if (!on60 || b < 0 || index < 0 || index >= LIST_BYTES) return;
    if (b != last || (!index && before && !bus_peek16(a2 + 0x402))) list60(b);
    last = b;
    before = index;
    note60(b, index);
}

static void side60(int b, int i) {
    if (on60 && i < 192) own60[b].side[i] = own60[b].calls;
}
#endif

// KEPT: not among the variables that are put back.
#define KEPT STAYS60
KEPT static short col60[381] = {0}; // From slot to column of that list, + 1

static unsigned r16(uint32_t a) { return k60.ram[a & 65535] << 8 | k60.ram[(a + 1) & 65535]; }

static uint32_t r32(uint32_t a) { return r16(a) << 16 | r16(a + 2); }
#ifdef X60
// Finds the list whose columns stand in their slots. Returns how many of it do not.
static int find60(int *many) {
    int best = -1, off = 999, most = 0;
    shown60 = -1;
    memset(col60, 0, sizeof col60);
    for (int b = 0; b < 2; b++) {
        int hit = 0, miss = 0;
        for (int n = 1; n < 381; n++)
            if (own60[b].of[n]) {
                if (k60.vram[0x8200 + n] == own60[b].ctl[n] && (k60.vram[0x8400 + n] & ~127) == (own60[b].x[n] & ~127))
                    hit++;
                else
                    miss++;
            }
        if (hit > most || (hit == most && hit && miss < off)) {
            most = hit;
            off = miss;
            best = b;
        }
    }
    if (best >= 0)
        for (int n = 1; n < 381; n++)
            if (own60[best].of[n] && k60.vram[0x8200 + n] == own60[best].ctl[n] &&
                (k60.vram[0x8400 + n] & ~127) == (own60[best].x[n] & ~127))
                col60[n] = n + 1;
    shown60 = best;
    *many = most;
    return best < 0 ? 0 : off;
}
#else
// Compares the slots of a list, as side_finish works them out, with the ones on screen. Returns how many are not in
// place.
static int find60(int *many) {
    int first[2] = {r16(ZONE60) + 1, r16(ZONE60 + ZSTEP60) + 1},
        end[2] = {r16(ZONE60 + 2) + 1, r16(ZONE60 + ZSTEP60 + 2) + 1}, best = -1, off = 999, most = 0;

    static struct {
        uint32_t key;
        short at, slot[2];
    } k[380];

    static short keep[381];
    shown60 = -1;
    memset(col60, 0, sizeof col60);
    for (int b = 0; b < 2; b++) {
        uint32_t base = b ? 0x7c2e : 0x6658, table = base + LIST_BYTES + 2;
        int records = r16(base + 0x15d2) / 4, n = 0;
        if (records > 255) continue;
        int up[2] = {first[0], first[1]}, down[2] = {end[0], end[1]};
        for (int r = 0; r < records; r++) {
            uint32_t key = r32(table + 4 * r);
            for (int i = key & 65535; i < LIST_BYTES && n < 380; i += 12) {
                k[n].key = key;
                k[n].at = i / 12;
                k[n].slot[0] = up[r16(base + i + 2) >> 12 & 1]++;
                n++;
                if (r16(base + i + 2) & 0x8000) break;
            }
        }
        for (int e = n; e > 0;) {
            int s = e - 1;
            while (s > 0 && k[s - 1].key == k[e - 1].key) s--;
            for (int i = s; i < e; i++) k[i].slot[1] = --down[r16(base + 12 * k[i].at + 2) >> 12 & 1];
            e = s;
        }
        for (int d = 0; d < 2; d++) {
            int hit = 0, miss = 0;
            memset(keep, 0, sizeof keep);
            for (int i = 0; i < n; i++) {
                int s = k[i].slot[d], z = r16(base + 12 * k[i].at + 2) >> 12 & 1;
                if (s < first[z] || s >= end[z] || s < 1 || s > 380) continue;
                if (k60.vram[0x8200 + s] == r16(base + 12 * k[i].at + 4) &&
                    k60.vram[0x8400 + s] == r16(base + 12 * k[i].at + 6)) {
                    hit++;
                    keep[s] = k[i].at + 1;
                } else
                    miss++;
            }
            if (hit > most || (hit == most && hit && miss < off)) {
                most = hit;
                off = miss;
                best = b;
                memcpy(col60, keep, sizeof keep);
            }
        }
    }
    shown60 = best;
    *many = most;
    return best < 0 ? 0 : off;
}
#endif
typedef typeof(own60[0]) owner60;

// A column just outside the old picture may stand a little inside it halfway. The game drew that part itself in the
// picture before, or does in the next one, so it is drawn there too. This doesn't apply to columns the game never
// draws.
static int seam60(const void *column) {
    if (!in60 || !k60.half) return 304;
#ifdef X60
    for (int b = 0; b < 2; b++) {
        long i = ((const char *)column - (const char *)xs.bank[b].c) / (long)sizeof xs.bank[b].c[0];
        if ((const char *)column >= (const char *)xs.bank[b].c && i < 192) return own60[b].extra[i] ? 304 : 0;
    }
#else
    (void)column;
#endif
    return 0;
}

#define THEN60(v)                                                                                                      \
    ((typeof(v) *)(k60.state + ((char *)&(v) - first60))) // A variable as it was at the picture's first line
#ifdef X60
#define LIST60(v) (&(v)) // X: as they are at the picture's end
#define SIDES60 xs.bank
#else
#define LIST60(v) THEN60(v)
#define SIDES60 ms.list
#endif
static int d9(int a, int b) { return ((a - b + 256) & 511) - 256; }

static int half60(int d) { return d / 2; }

// Is any of it in the wide picture?
static int seen60(unsigned ctl, unsigned x) {
    int p = (ng_screen_w - 320) / 2, sx = screen_x(x >> 7), r = ctl & 63;
    (void)p;
    if (!r || !(sx < ng_screen_w || sx > 0x1f0)) return 0;
    if (r > 32) return 1;
    int y = (512 - (ctl >> 7)) & 511;
    return y < 240 || y + 16 * r > 528;
}

static int tiles60(const uint16_t *a, const uint16_t *b, int n, int rows) {
    int h = 0;
    if (rows > 32) rows = 32;
    for (int r = 0; r < rows; r++)
        h += a[64 * n + 2 * r] == b[64 * n + 2 * r] &&
            (a[64 * n + 2 * r + 1] & ~0xff00) == (b[64 * n + 2 * r + 1] & ~0xff00);
    return h;
}

// By slot, x or y, and which of its values in this picture. A layer in strips has several.
KEPT static short move60[381][2][MOST60] = {{{0}}};
// before60: its height in the picture before. there60: its place now. Both for each of its values.
KEPT static uint16_t before60[381][MOST60] = {{0}}, there60[381][MOST60] = {{0}};
KEPT static uint8_t moves60[381] = {0}; // How many. 0: leave it.

// The objects' columns in this picture, including the ones left out by the game.
static void pieces60(void) {
    int n = 0;
    k60.pieces = 0;
    if (shown60 < 0) return;
    const owner60 *o = LIST60(own60[0]) + shown60;
    const SideList *q = LIST60(SIDES60[0]) + shown60;
    for (int s = 1; s < 381; s++) {
        int m = col60[s] ? o->of[col60[s] - 1] : 0;
        if (!m || m > o->calls || n >= 400) continue;
        int c = k60.vram[0x8200 + s], r = c & 63;
        uint32_t h = r;
        if (r > 32) r = 32;
        for (int i = 0; i < r; i++)
            h = (h * 31 + k60.vram[64 * s + 2 * i]) * 16777619u + (k60.vram[64 * s + 2 * i + 1] & 255);
        k60.piece[n++] = (piece60){o->call[m - 1].obj, d9(k60.vram[0x8400 + s] >> 7, 152) + 152, c >> 7, m - 1, h};
    }
    for (int i = 0; i < q->count && n < 600; i++) {
        int m = o->side[i];
        const SideColumn *c = &q->c[i];
        if (!m || m > o->calls) continue;
        uint32_t h = c->rows;
        for (int j = 0; j < c->rows && j < 32; j++) h = (h * 31 + c->tile[j]) * 16777619u + (c->attr & 255);
        k60.piece[n++] = (piece60){o->call[m - 1].obj, c->x, (512 - c->y) & 511, m - 1, h};
    }
    k60.pieces = n;
}

// How far a call's columns stand from the same columns of the same object in the picture before. Returns 1 and the
// shift most of them agree on, or 0. near: the shift that is expected.
static int agree60(int call, int obj, int near_x, int near_y, int *dx, int *dy) {
    static struct {
        short x, y, n;
    } v[400];

    int n = 0, best = -1;
    for (int i = 0; i < k60.pieces; i++)
        if (obj >= 0 ? k60.piece[i].obj == obj : k60.piece[i].call == call)
            for (int j = 0; j < k60.pieces0; j++) {
                const piece60 *b = &k60.piece[i], *a = &k60.piece0[j];
                if (a->obj != b->obj || a->sig != b->sig) continue;
                int x = b->x - a->x, y = d9(b->y, a->y), k;
                if (abs(x) > 48 || abs(y) > 48) continue;
                for (k = 0; k < n && (v[k].x != x || v[k].y != y); k++);
                if (k == n) {
                    if (n == 400) continue;
                    v[n].x = x;
                    v[n].y = y;
                    v[n++].n = 0;
                }
                v[k].n++;
            }
    for (int k = 0; k < n; k++) {
        if (best >= 0) {
            int a = abs(v[k].x - near_x) + abs(v[k].y - near_y), b = abs(v[best].x - near_x) + abs(v[best].y - near_y);
            if (v[k].n < v[best].n || (v[k].n == v[best].n && a >= b)) continue;
        }
        best = k;
    }
    if (best < 0) return 0;
    *dx = v[best].x;
    *dy = v[best].y;
    return 1;
}

// The middle of its foot.
static int box60(const piece60 *p, int n, int call, int *x, int *y) {
    int l = 9999, r = -9999, b = 9999;
    for (int i = 0; i < n; i++)
        if (p[i].call == call) {
            int f = p[i].y;
            if (p[i].x < l) l = p[i].x;
            if (p[i].x > r) r = p[i].x;
            (void)f;
            if (p[i].y < b) b = p[i].y;
        }
    *x = (l + r) / 2;
    *y = b;
    return l < 9999;
}

// Works out every shift. A picture may be made between k60.was and k60.vram. Returns 0 if the game's own picture
// should be shown instead.
// The last step of each thing. When a thing has gone, the game uses its memory again at once. So another picture that
// is more than 12 away against the camera (24 if the last step isn't known), and not at the step made before, is
// another thing. It is shown at its own place (known = 4), not between the two.
KEPT static short step0[512][2] = {{0}}, step1[512][2] = {{0}};
KEPT static int stepped = 0;

static int plan60(void) {
#define NO(...) return snprintf(k60.why, sizeof k60.why, __VA_ARGS__), 0
    int many, off = find60(&many);
    KEPT static uint8_t ring[381] = {0}, list[381] = {0}, count[2][2][381] = {{{0}}};
    KEPT static uint16_t val[2][2][381][MOST60] = {{{{0}}}};
    // KEPT: not among the variables copied for every picture.
    KEPT static short when[2][2][381][MOST60] = {{{{0}}}};
    memset(moves60, 0, sizeof moves60);
    memset(ring, 0, sizeof ring);
    memset(list, 0, sizeof list);
    memset(count, 0, sizeof count);
    memset(k60.camera, 0, sizeof k60.camera);
    for (int k = 0; k < 6; k++)
        if (k60.scene[k] != scene60(k)) NO("new scene (%d: %x, %x)", k, k60.scene[k], scene60(k));
    if (k60.over || k60.palmark[223] > 8192) NO("too much changes");
#ifndef X60
    if (shown60 >= 0)
        for (int n = 0; n < k60.nsnaps; n++) {
            const SideList *a = THEN60(ms.list[0]) + shown60, *b = &((typeof(&ms))k60.snaps[n].lists)->list[shown60];
            if (b->done != a->done || b->count != a->count || b->nw != a->nw)
                NO("the list changes, line %d", k60.snaps[n].line);
        }
#endif
    if (off > 2 && off * 8 > many) NO("list %d of %d off", off, many);
    int first[2] = {r16(ZONE60) + 1, r16(ZONE60 + ZSTEP60) + 1},
        end[2] = {r16(ZONE60 + 2) + 1, r16(ZONE60 + ZSTEP60 + 2) + 1};
    for (int z = 0; z < 2; z++)
        for (int s = first[z]; s < end[z]; s++)
            if (s > 0 && s < 381) list[s] = 1;
    memcpy(k60.listed, list, sizeof list);
    // The values each slot takes while the picture is shown.
    for (int q = 0; q < 2; q++) {
        const uint16_t *v = q ? k60.vram : k60.was;
        for (int s = 1; s < 381; s++)
            for (int a = 0; a < 2; a++) {
                val[q][a][s][0] = v[(a ? 0x8200 : 0x8400) + s];
                count[q][a][s] = 1;
                when[q][a][s][0] = -99;
            }
        for (uint32_t i = q ? k60.start : k60.mark0[0], to = q ? k60.mark[223][0] : k60.mark0[1]; i != to;) {
            const write60 *w = &log60[++i % LOG60];
            int s = w->at & 511, a = w->at >= 0x8400 ? 0 : w->at >= 0x8200 ? 1 : 2;
            if (w->at < 0x8200 || s < 1 || s > 380) continue;
            int l = 0;
            while (l < 224 && (int32_t)((q ? k60.mark[l][0] : k60.line0[l]) - i) < 0) l++;
            if (list[s]) {
                if (!SETTLED60 && q && a == 1 && !w->same && l < 220 &&
                    (seen60(w->now, k60.vram[0x8400 + s]) || seen60(w->was, k60.vram[0x8400 + s])))
                    NO("late list, line %d slot %d", l, s);
                continue;
            }
            if (count[q][a][s] < MOST60) {
                when[q][a][s][count[q][a][s]] = l;
                val[q][a][s][count[q][a][s]++] = w->now;
            } else
                NO("slot %d changes often", s);
        }
    }
    // Scrolling layers.
    int start[40], length[40], groups = 0;
    for (int k = 0; k < 4; k++) {
        int r = r16(LAYER60[k] + RING60) + 1;
        if (r32(LAYER60[k] + RING60 + 2) && r + 31 < 381 && !ring[r] && !list[r]) {
            start[groups] = r;
            length[groups++] = 32;
            for (int i = 0; i < 32; i++) ring[r + i] = k + 1;
        }
    }
    for (int s = 1; s < 381 && groups < 40;) {
        int n = 0;
        while (s + n < 381 && n < 32 && !ring[s + n] && !list[s + n]) n++;
        if (n) {
            start[groups] = s;
            length[groups++] = n;
        }
        s += n ? n : 1;
    }
    KEPT static short cam[2] = {0}, turn[2][381][MOST60] = {{{0}}};
    memset(stay60, 0, sizeof stay60);
    memset(before60, 0, sizeof before60);
    int ground = 0;
    // How far each value is from the one that stood there in the picture before.
    for (int s = 1; s < 381; s++)
        if (!list[s])
            for (int a = 0; a < 2; a++)
                for (int e = 0; e < count[1][a][s]; e++) {
                    int b = 0, l = when[1][a][s][e];
                    if (e) {
                        int near = 13;
                        for (int j = 0; j < count[0][a][s]; j++)
                            if (when[0][a][s][j] <= l) b = j;
                        for (int j = 1; j < count[0][a][s]; j++)
                            if (abs(when[0][a][s][j] - l) < near) {
                                near = abs(when[0][a][s][j] - l);
                                b = j;
                            }
                    }
                    if (a) {
                        before60[s][e] = val[0][1][s][b];
                        there60[s][e] = val[1][0][s][e < count[1][0][s] ? e : count[1][0][s] - 1];
                    }
                    turn[a][s][e] = (k60.was[0x8200 + s] & 63) ? d9(val[1][a][s][e] >> 7, val[0][a][s][b] >> 7) : 999;
                }
    for (int g = 0; g < groups; g++) {
        int seen = 0, was = 0, dx[MOST60] = {0}, dy[MOST60] = {0}, nx = 1, ny = 1, share = 0;
        for (int s = start[g]; s < start[g] + length[g]; s++) {
            unsigned c = k60.vram[0x8200 + s], c0 = k60.was[0x8200 + s];
            was += seen60(c0, k60.was[0x8400 + s]) && !(c0 & 64);
            if (c & 64 || !seen60(c, k60.vram[0x8400 + s])) continue;
            seen++;
            if (!(c0 & 63) || (c0 & 64)) continue;
            int r = c & 63;
            if (r > 32) r = 32;
            share += 2 * tiles60(k60.was, k60.vram, s, r) >= r;
        }
        if (!seen) continue;
        // The shift most of its columns agree on, for each of the values.
        for (int a = 0; a < 2; a++) {
            int n = 0;
            for (int s = start[g]; s < start[g] + length[g]; s++) {
                if (!seen60(k60.vram[0x8200 + s], k60.vram[0x8400 + s])) continue;
                if (count[1][a][s] > n) n = count[1][a][s];
            }
            for (int e = 0; e < n; e++) {
                int best = 0, d = 0, all = 0;
                for (int s = start[g]; s < start[g] + length[g]; s++) {
                    if ((k60.vram[0x8200 + s] & 64) || !seen60(k60.vram[0x8200 + s], k60.vram[0x8400 + s]) ||
                        count[1][a][s] <= e)
                        continue;
                    all++;
                    if (turn[a][s][e] == 999) continue;
                    int t = turn[a][s][e], h = 0;
                    for (int u = start[g]; u < start[g] + length[g]; u++)
                        h += count[1][a][u] > e && seen60(k60.vram[0x8200 + u], k60.vram[0x8400 + u]) &&
                            turn[a][u][e] == t;
                    if (h > best) {
                        best = h;
                        d = t;
                    }
                    if (h > 15) break;
                }
                if (length[g] == 32 && seen >= 8 && best * 2 < all)
                    NO("layer %d: %d of %d agree on %c%d", start[g], best, all, a ? 'y' : 'x', e);
                if (abs(d) > 48) {
                    if (seen >= 4) NO("layer %d jumps %d", start[g], d);
                    d = 0;
                }

                (a ? dy : dx)[e] = d;
            }
            *(a ? &ny : &nx) = n;
        }
        if (length[g] == 32 && seen >= 10 && (was < 4 || share * 5 < seen * 2) && (dx[0] || dy[0] || was < 4))
            NO("layer %d new: %d of %d kept", start[g], share, seen);
        for (int s = start[g]; s < start[g] + length[g]; s++) {
            moves60[s] = 1;
            int go[2][MOST60];
            // The game moves a layer strip by strip, often just as the picture begins. One strip has its new place
            // before the first line, the next only after it. So a strip goes its own way if that is one of the layer's.
            for (int a = 0; a < 2; a++)
                for (int e = 0; e < MOST60; e++) {
                    const int *d = a ? dy : dx;
                    int m = a ? ny : nx;
                    go[a][e] = d[e];
                    if (e < count[1][a][s])
                        for (int i = 0; i < m; i++)
                            if (turn[a][s][e] == d[i]) go[a][e] = d[i];
                    move60[s][a][e] = half60(go[a][e]);
                }
            for (int e = 0; e < count[1][1][s]; e++) {
                int c = before60[s][e], b = d9(there60[s][e] >> 7, 152) + 152,
                    h = b - half60(go[0][e < count[1][0][s] ? e : count[1][0][s] - 1]);
                if (!(c & 63) || (c & 64) || (val[1][1][s][e] & 64) || (b > -8 && b < 312) || h <= -8 || h >= 312)
                    continue;
                stay60[s][e] = (uint16_t)((((c >> 7) + go[1][e] - half60(go[1][e])) & 511) << 7 | (c & 127));
            }
        }
        int k = ring[start[g]] - 1;
        if (k >= 0) {
            for (int i = 0; i < 2; i++) k60.camera[k][i] = half60(i ? dy[0] : dx[0]);
        }
        if (k == 0) {
            ground = 1;
            cam[0] = dx[0];
            cam[1] = dy[0];
        }
    }
    camera60();
    if (!ground) cam[0] = cam[1] = 0;
    // The objects.
    int lost = 0, kept = 0;
    if (shown60 >= 0) {
        owner60 *o = LIST60(own60[0]) + shown60;
        call60 *c = o->call;
        int n = o->calls;
        const uint16_t *of = o->of;
        pieces60();
        for (int i = 0; i < n; i++) {
            int same = 0, same0 = 0, cost = 97, dx = cam[0], dy = cam[1];
            const call60 *b = NULL;
            c[i].known = 0;
            for (int j = 0; j < n; j++) same += c[j].obj == c[i].obj;
            for (int j = 0; j < k60.calls; j++) same0 += k60.call[j].obj == c[i].obj;
            for (int j = 0; j < k60.calls; j++) {
                const call60 *p = &k60.call[j];
                if (p->obj != c[i].obj || (same == same0 && p->order != c[i].order)) continue;
                int d = abs(c[i].x - p->x) + abs(c[i].y - p->y);
                if (d < cost) {
                    cost = d;
                    b = p;
                }
            }
            int ox = b ? c[i].x - b->x : cam[0], oy = b ? c[i].y - b->y : cam[1];
            // The whole object first. That makes it possible to tell like columns of its parts apart.
            if (same > 1) agree60(i, c[i].obj, ox, oy, &ox, &oy);
            if (agree60(i, -1, ox, oy, &dx, &dy))
                c[i].known = 1;
            else if (b) {
                // Another picture of it: it is shown at its own place if what is drawn went the same way.
                int x, y, x0, y0;
                if (box60(k60.piece, k60.pieces, i, &x, &y) && box60(k60.piece0, k60.pieces0, b - k60.call, &x0, &y0) &&
                    abs(x - x0 - (c[i].x - b->x)) <= 12 && abs(d9(y, y0) - (c[i].y - b->y)) <= 12) {
                    int mx = c[i].x - b->x, my = c[i].y - b->y;
                    const short *m0 = step0[b - k60.call];
                    if (abs(mx - cam[0]) + abs(my - cam[1]) > (m0[0] == 999 ? 24 : 12) &&
                        abs(mx - m0[0]) + abs(my - m0[1]) > 12)
                        c[i].known = 4;
                    else {
                        dx = c[i].x - b->x;
                        dy = c[i].y - b->y;
                        c[i].known = 2;
                    }
                }
            }
            c[i].dx = dx;
            c[i].dy = dy;
            step1[i][0] = b ? c[i].x - b->x : 999;
            step1[i][1] = b ? c[i].y - b->y : 999;
            stepped = 1;
        }
        // The other parts of the same object are more certain.
        for (int i = 0; i < n; i++)
            if (c[i].known != 1) {
                for (int j = 0; j < n; j++)
                    if (c[j].obj == c[i].obj && c[j].known == 1) {
                        c[i].dx = c[j].dx;
                        c[i].dy = c[j].dy;
                        c[i].known = 3;
                        break;
                    }
            }
        for (int i = 0; i < n; i++) {
            if (getenv("FPS60_CALLS") && atoi(getenv("FPS60_CALLS")) == k60.at)
                fprintf(stderr, "call %d obj %x order %d at %d %d code %x: known %d moved %d %d\n", i, c[i].obj,
                    c[i].order, c[i].x, c[i].y, r32(c[i].obj), c[i].known, c[i].dx, c[i].dy);
            c[i].dx = half60(c[i].dx);
            c[i].dy = half60(c[i].dy);
        }
        for (int s = 1; s < 381; s++) {
            if (!list[s] || !(k60.vram[0x8200 + s] & 63)) continue;
            if (col60[s] && of[col60[s] - 1] && of[col60[s] - 1] <= n) {
                const call60 *q = &c[of[col60[s] - 1] - 1];
                moves60[s] = 1;
                move60[s][0][0] = q->dx;
                move60[s][1][0] = q->dy;
                kept += !!q->known;
            } else
                lost += seen60(k60.vram[0x8200 + s], k60.vram[0x8400 + s]);
        }
    } else
        for (int s = 1; s < 381; s++) lost += list[s] && seen60(k60.vram[0x8200 + s], k60.vram[0x8400 + s]);
    if (shown60 >= 0) {
        const owner60 *o = LIST60(own60[0]) + shown60;
        // What has only just appeared (shells, debris) cannot be known yet: it does not count, unless hardly anything is.
        int all = 0, know = 0, old = 0;
        for (int i = 0; i < o->calls; i++)
            if (abs(o->call[i].x - 160) < 200) {
                all++;
                know += !!o->call[i].known;
                old += o->call[i].known || step1[i][0] != 999;
            }
        if (all >= 6 && (know * 2 < old || know * 5 < all)) NO("%d of %d objects known", know, all);
    }
    if (lost > 2) NO("%d columns of no object", lost);
    snprintf(k60.why, sizeof k60.why, "ok %d known %d lost, ground %d %d", kept, lost, cam[0], cam[1]);
    return 1;
}

// A word of the fast memory, halfway.
static uint16_t shift60(int at, uint16_t v, int e) {
    int s = at & 511, a = at >= 0x8400 ? 0 : 1;
    if (at < 0x8200 || s < 1 || s > 380 || !moves60[s]) return v;
    if (a && stay60[s][e < MOST60 ? e : MOST60 - 1]) return stay60[s][e < MOST60 ? e : MOST60 - 1];
    if (a && (v & 64)) return v;
    return (uint16_t)((((v >> 7) - move60[s][a][e < MOST60 ? e : MOST60 - 1]) & 511) << 7 | (v & 127));
}

// Moves the columns video.c adds at the sides with their objects. video.c's variables are the ones of the picture's
// first line.
static void lists60(void) {
#ifdef X60
    EACH60 memcpy(parts60[i].at, k60.after + ((char *)parts60[i].at - first60), parts60[i].size);
    if (shown60 < 0) return;
    SideList *q = &xs.bank[shown60];
    {
        static SideList all;
        static uint16_t side[192];
        static uint8_t extra[192];
        if (with60(shown60, &all, side, extra)) {
            *q = all;
            memcpy(own60[shown60].side, side, sizeof side);
            memcpy(own60[shown60].extra, extra, sizeof extra);
        }
    }
    for (int i = 0; i < q->nw; i++) {
        int s = q->w[i].slot;
        q->w[i].ctl = shift60(0x8200 + s, q->w[i].ctl, 0);
        q->w[i].x = shift60(0x8400 + s, q->w[i].x, 0);
    }
#else
    uint16_t *real = vram60;
    in60 = 1;
    vram60 = k60.vram;
    ram60 = k60.ram;
    side_poll();
    in60 = 0;
    vram60 = real;
    if (shown60 < 0) return;
    SideList *q = &ms.list[shown60];
    if (full_[shown60].ok && full_[shown60].count == q->count && q->done) {
        *q = full_[shown60].list;
        memcpy(own60[shown60].side, full_[shown60].side, sizeof own60[0].side);
    }
    for (int i = 0; i < q->nw; i++)
        for (int d = 0; d < 2; d++) {
            int s = q->w[i].slot[d];
            if (!s || k60.vram[0x8200 + s] != q->w[i].ctl || k60.vram[0x8400 + s] != q->w[i].x) continue;
            q->w[i].ctl = shift60(0x8200 + s, q->w[i].ctl, 0);
            q->w[i].x = shift60(0x8400 + s, q->w[i].x, 0);
            break;
        }
    if (getenv("FPS60_DBG")) {
        int h[2] = {0}, g[2] = {0};
        for (int i = 0; i < q->nw; i++)
            for (int d = 0; d < 2; d++) {
                int s = q->w[i].slot[d];
                if (!s) continue;
                h[d] += k60.draw[0x8200 + s] == q->w[i].ctl && k60.draw[0x8400 + s] == q->w[i].x;
                g[d] += col60[s] != 0;
            }
        char b[100];
        snprintf(b, 100, " | list %d done %d nw %d up %d down %d (%d %d) count %d shown %d", shown60, q->done, q->nw,
            h[0], h[1], g[0], g[1], q->count, ms.shown);
        strcat(k60.why, b);
    }
#endif
    for (int i = 0; i < q->count; i++) {
        int n = own60[shown60].side[i];
        if (!n) continue;
        const call60 *c = &own60[shown60].call[n - 1];
        q->c[i].x -= c->dx;
        q->c[i].y = (q->c[i].y + c->dy) & 511;
    }
}

// X: the slots of the lists as they are at the picture's end.
static void settle60(void) {
#ifdef X60
    for (int z = 0; z < 2; z++) {
        int a = r16(ZONE60 + z * ZSTEP60) + 1, e = r16(ZONE60 + z * ZSTEP60 + 2) + 1;
        for (int s = a; s < e && s < 381; s++)
            if (s > 0)
                for (int k = 0x8000; k < 0x8600; k += 0x200) k60.vram[k + s] = lspc_vram[k + s];
    }
#endif
}

// Has nothing in view changed since the picture before? The game also prepares columns out of sight.
static int alike60(void) {
    const uint16_t *a = k60.was, *b = k60.vram;
    for (int s = 1, on = 0, on0 = 0; s < 381; s++) {
        int c = b[0x8200 + s], c0 = a[0x8200 + s];
        if (!(c & 64)) on = seen60(c, b[0x8400 + s]) ? c & 63 : 0;
        if (!(c0 & 64)) on0 = seen60(c0, a[0x8400 + s]) ? c0 & 63 : 0;
        if (!on && !on0) continue;
        if (c != c0 || a[0x8400 + s] != b[0x8400 + s] || a[0x8000 + s] != b[0x8000 + s] ||
            memcmp(a + 64 * s, b + 64 * s, on > 32 ? 128 : 4 * on))
            return 0;
    }
    return 1;
}

// What changes in view while a picture is shown, as one number. A layer moved in the middle of a picture gives the
// same number again as long as nothing moves. A change that only comes after the first line gives another.
static uint64_t meanwhile60(void) {
    uint64_t h = 1;
    int first[2] = {r16(ZONE60) + 1, r16(ZONE60 + ZSTEP60) + 1},
        end[2] = {r16(ZONE60 + 2) + 1, r16(ZONE60 + ZSTEP60 + 2) + 1};
    for (uint32_t i = k60.start, to = k60.mark[223][0]; i != to;) {
        const write60 *w = &log60[++i % LOG60];
        int s = w->at < 0x7000 ? w->at >> 6 : w->at & 511;
        if (w->same || (w->at >= 0x7000 && w->at < 0x8000) || w->at >= 0x8600 || s < 1 || s > 380) continue;
        if (SETTLED60 && w->at >= 0x8000 && ((s >= first[0] && s < end[0]) || (s >= first[1] && s < end[1]))) continue;
        unsigned c = k60.vram[0x8200 + s], x = k60.vram[0x8400 + s];
        if (!(w->at >= 0x8400         ? seen60(c, w->now) || seen60(c, w->was)
                    : w->at >= 0x8200 ? seen60(w->now, x) || seen60(w->was, x)
                                      : seen60(c, x)))
            continue;
        h = (h ^ (uint64_t)w->at << 16 ^ w->now) * 1099511628211u;
    }
    return h;
}

// Makes the halfway picture in k60.out. Returns 0 if there is none.
static int make60(void) {
    memcpy(k60.draw, k60.vram, sizeof k60.vram);
    memcpy(k60.wram, k60.ram, 65536);
    if (!k60.seen) {
        snprintf(k60.why, sizeof k60.why, "first");
        return 0;
    }
    if (alike60()) {
        snprintf(k60.why, sizeof k60.why, "same");
        return 0;
    }
    if (!plan60()) return 0;
    for (int i = 0x8200; i < 0x8600; i++) k60.draw[i] = shift60(i, k60.draw[i], 0);
    memset(back60, 0, sizeof back60);
    for (int s = 1; s < 381; s++) {
        if (k60.listed[s]) continue;
        for (int e = 0; e < MOST60; e++) back60[s] |= stay60[s][e] != 0;
        if (stay60[s][0]) {
            memcpy(k60.draw + 64 * s, k60.was + 64 * s, 128);
            k60.draw[0x8000 + s] = k60.was[0x8000 + s];
        }
    }
    if (!draw60(k60.out, 1)) {
        k60.late++;
        snprintf(k60.why, sizeof k60.why, "late");
        return 0;
    }
    return 1;
}

static void next60(void) {
    int stays = k60.seen && k60.pieces0 && alike60();
    // This picture is the one before the next.
    // The game may have begun to write over the list of a picture that is still shown.
    memcpy(k60.was, k60.vram, sizeof k60.was);
    k60.mark0[0] = k60.start;
    k60.mark0[1] = k60.mark[223][0];
    for (int l = 0; l < 224; l++) k60.line0[l] = k60.mark[l][0];
    for (int k = 0; k < 6; k++) k60.scene[k] = scene60(k);
    k60.seen = 1;
    if (stays) return;
    int many;
    find60(&many);
    k60.calls = 0;
    pieces60();
    memcpy(k60.piece0, k60.piece, sizeof k60.piece);
    k60.pieces0 = k60.pieces;
    if (shown60 >= 0) {
        const owner60 *o = LIST60(own60[0]) + shown60;
        k60.calls = o->calls;
        memcpy(k60.call, o->call, sizeof k60.call);
    }
    if (stepped)
        memcpy(step0, step1, sizeof step0);
    else
        for (int i = 0; i < 512; i++) step0[i][0] = step0[i][1] = 999;
    stepped = 0;
}

// The end of a real picture, which is never changed here. Makes the halfway one from the picture before, for show60.
// Counts the points of the picture that differ from the one before. In its busiest scenes X goes on writing its list
// while the picture is shown, and then the second showing has a few points the first did not have. It is a repeat all
// the same.
static const uint32_t *shot60;

static int fresh60(void) {
    KEPT static uint32_t had[400 * 224] = {0};
    int d = 0;
    for (int y = 0; y < 224; y++) {
        uint32_t *h = had + y * ng_screen_w;
        const uint32_t *f = shot60 + y * ng_screen_w;
        if (!memcmp(h, f, ng_screen_w * 4)) continue;
        for (int x = 0; x < ng_screen_w; x++) d += h[x] != f[x];
        memcpy(h, f, ng_screen_w * 4);
    }
    return d;
}

static void live60(void) {
    const uint32_t *pens = &(*THEN60(s_pens))[0][0];
    KEPT static uint32_t colours[2][0x1000] = {{0}};
    double t = clock60();
    settle60();
#ifndef X60
    // demo_hold.inc has put back an earlier picture at the end of a demo.
    if (held60) {
        held60 = 0;
        k60.seen = k60.have = k60.still = 0;
        return;
    }
#endif
    KEPT static uint64_t before = 0;
    uint64_t mid = meanwhile60();
    int calm = k60.seen && alike60() && mid == before, same = !memcmp(colours, pens, sizeof colours),
        still = calm && same;
    int torn = 0;
#ifdef X60
    // In the busiest scenes X already writes its next list while the picture is shown for the second time. Hardly a
    // point changes, but its memory is half the next picture's. Then the first showing stays the one before. This only
    // applies right after a new picture.
    {
        KEPT static int held = 0;
        int fresh = fresh60(), alike = k60.seen && alike60();
        if (alike && fresh < 1200) still = 1;
        torn = k60.seen && !alike && (held ? held < 4 && fresh < 200 : !k60.still && fresh < 1200);
        held = torn ? held + 1 : 0;
        if (torn) still = 1;
    }
#else
    extern int wait60;
    int own = 0, waited = 0;
    // own: this one is shown as it is.
    KEPT static int held = 0, quick = 0, rest = 0;
    // 2 and 2 Turbo: a change of the memory right after a new picture. There are two reasons. Either the next list is
    // already being written while the picture is shown for the second time, and hardly a point changes. Or (Turbo,
    // several times a minute) the game's step comes one picture early and the next ones keep that beat. So it waits one
    // picture: the player sees one picture late, nothing is lost, and the halfway picture is made from the one before
    // to this one. If the picture changes about as much both times, the game really moves 60 times a second, and all
    // pictures are shown as they are until one stands again. If waiting was in vain (below), the early beat is not
    // followed for two seconds.
    {
        int fresh = fresh60(), alike = k60.seen && alike60();
        if (rest) rest--;
        if (!wait60)
            held = 0;
        else if (alike)
            held = quick = 0;
        else if (held) {
            if (held >= 1200 && fresh >= 1200 && fresh < held * 4 && held < fresh * 4)
                own = quick = 1;
            else
                waited = held;
            held = 0;
        } else {
            if (fresh < 1200) quick = 0;
            if (k60.seen && !k60.still && !quick && (fresh < 1200 || !rest)) {
                torn = still = 1;
                held = fresh + 1;
            }
        }
    }
#endif
    // Only after a picture that has been shown twice. Also if the second showing had other colours (something flashes)
    // and the new picture has those too: then they are the halfway picture's colours.
    int now = (k60.still == 1 && !still) || (k60.still == 2 && !calm && same);
#ifndef X60
    if (own) now = 0;
#endif
    before = mid;
    memcpy(colours, pens, sizeof colours);
    k60.have = 0;
    if (now) {
        double t1 = clock60();
        if (t1 + k60.est > k60.left) {
            k60.skipped++;
            k60.est *= .9;
            snprintf(k60.why, sizeof k60.why, "no time");
        } else {
            k60.have = make60();
            {
                double e = k60.due - clock60();
                if (!k60.tries++ || e < k60.near60) k60.near60 = e;
                k60.past += e < 0;
            }
            t1 = clock60() - t1;
            if (k60.have)
                k60.est += (t1 - k60.est) / 8;
            else if (!strcmp(k60.why, "late") && t1 > k60.est)
                k60.est = t1 < 10 ? t1 : 10;
        } // Never more, so that one long hitch doesn't keep the next ones out. It is tried again after a few pictures.
    }
#ifndef X60
    if (waited && !k60.have) {
        quick = 1;
        if (waited > 1200) rest = 120;
    }
#endif
    if (!torn) next60();
    k60.still = still ? 1 : calm ? 2 : 0;
    if (k60.have) {
        t = clock60() - t;
        k60.ms += t;
        k60.pictures++;
        if (t > k60.worst) k60.worst = t;
    }
}

static void end60(uint32_t *last) {
    (void)last;
    if (on60 && !in60) {
        k60.line = 0;
        shot60 = soft12_source(last - 223 * ng_screen_w);
        live60();
    }
}
