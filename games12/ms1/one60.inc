// Included at the end of 1's video.c. The same as 60/fps60.inc for 2 and X, but with 1's own layers and objects. 1 has
// no lists of the sides: everything stands in the sprite slots, and the lists in video.c say which call of the game's
// drawing routine each slot came from.
#define KEPT60 STAYS60
KEPT60 static FILE *csv60 = NULL;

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

// Goes with sides[3].
static struct {
    call60 call[512];
    short key[512];
    int calls;
} own60[3];

static int layer_on60(const uint8_t *r, int k) { return r[LAYER60[k] + ON60] & 1; }

static uint32_t scene60(int k) {
    const uint8_t *r = k60.ram + (k < 4 ? LAYER60[k] + MAP60 : k < 5 ? MISSION60 : PART60);
    return k < 4 ? layer_on60(k60.ram, k) ? (uint32_t)r[0] << 24 | r[1] << 16 | r[2] << 8 | r[3] : 0
                 : (uint32_t)r[0] << 8 | r[1];
}

static void less60(int o, int d) {
    int v = (int16_t)(k60.wram[o] << 8 | k60.wram[o + 1]) - d;
    k60.wram[o] = v >> 8;
    k60.wram[o + 1] = v;
}

// The layers' places, halfway. The camera (x, y, and how far the waves have come) goes with the first.
static void camera60(void) {
    for (int k = 0; k < 4; k++)
        for (int i = 0; i < 2; i++)
            if (k60.camera[k][i]) less60(LAYER60[k] + (i ? 8 : 4), i ? k60.camera[k][i] : -k60.camera[k][i]);
    less60(0x6f50, -k60.camera[0][0]);
    less60(0x6f5c, -k60.camera[0][0]);
    less60(0x6f54, k60.camera[0][1]);
    less60(0x6f58, k60.camera[0][1]);
}

// The game lists the next picture's columns while this one is shown, and other_side() looks in all three lists on
// every line. The halfway picture takes them as they were at the first line.
#define LISTS60 (sizeof sides + sizeof side_now)

static void mark60(int line, int k) {
    if (!on60 || in60) return;
    k60.mark[line][k] = n60;
    if (k) return;
    const uint8_t *r = bus_wram();
    k60.line = line;
    k60.key[line][0] = r[KEY60] << 8 | r[KEY60 + 1];
    k60.key[line][1] = s_pal_bank | s_shadow << 1 | (s_fix_use_bios != 0) << 2;
    k60.palmark[line] = k60.pals;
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
    if (!k60.half)
        for (; *snap < k60.nsnaps && k60.snaps[*snap].line <= l; ++*snap) {
            const char *p = k60.snaps[*snap].lists;
            memcpy(sides, p, sizeof sides);
            memcpy(&side_now, p + sizeof sides, sizeof side_now);
        }
}

static uint16_t shift60(int at, uint16_t v, int e);
// A strip of scenery that has left the old picture is put away or used again at once, for some layers in the middle of
// a picture. New tiles are often written while the picture is already shown. Halfway, the strip is still in view, so it
// keeps the height of its place (stay60, for each of its values in the picture; 0 means nothing to keep) and its tiles
// (back60).
KEPT60 static uint8_t back60[381] = {0};
KEPT60 static uint16_t stay60[381][8] = {{0}};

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
// A call of the drawing routine, from exec.c. The list being made is sides[side_now], and the call is own60's newest.
int call60y; // exec.c passes the low half of the register with the object's place

static void call60begin(void) { own60[side_now].calls = 0; }

// Its number + 1.
static int call60add(void) {
    int n = own60[side_now].calls;
    call60 *c = &own60[side_now].call[n];
    uint16_t obj = (uint16_t)video_object;
    int x = side_call.x, y = (int16_t)call60y;
    if (n >= 512) return 0;
    *c = (call60){obj, 0, x, y};
    for (int i = 0; i < n; i++) c->order += own60[side_now].call[i].obj == obj;
    own60[side_now].key[n] = (short)side_call.key;
    own60[side_now].calls = n + 1;
    return n + 1;
}

// KEPT: not among the variables that are put back.
#define KEPT STAYS60
KEPT static short col60[381] = {0}; // From slot to column of that list, + 1

static unsigned r16(uint32_t a) { return k60.ram[a & 65535] << 8 | k60.ram[(a + 1) & 65535]; }

static uint32_t r32(uint32_t a) { return r16(a) << 16 | r16(a + 2); }

// Compares the slots of a list, as side_finish works them out, with the ones on screen. Returns how many are not in
// place.
#define THEN60(v)                                                                                                      \
    ((typeof(v) *)(k60.state + ((char *)&(v) - first60))) // A variable as it was at the picture's first line
typedef typeof(own60[0]) owner60;
#define LIST60(v) THEN60(v)

static uint16_t ring60(unsigned i) { return in60 && k60.half ? k60.vram[i] : vram60[i]; }

static int in_ring60(int s) {
    for (int k = 0; k < 4; k++) {
        int b = r16(LAYER60[k] + RING60) + 1;
        if (layer_on60(k60.ram, k) && s >= b && s < b + 32) return 1;
    }
    return 0;
}

// Finds the list whose columns stand in the slots (one of the last three). col60 says which column each slot is.
// Returns how many of the slots known to one of the lists are not of this one.
KEPT60 static int zone60[2] = {0, 0}; // The slots the objects take: first, last + 1

static int find60(int *many) {
    static short keep[381];
    static uint8_t any[381];
    int best = -1, most = 0, all = 0;
    const side_list *q = LIST60(sides[0]);
    int now = *THEN60(side_now);
    shown60 = -1;
    memset(col60, 0, sizeof col60);
    memset(any, 0, sizeof any);
    for (int i = 0; i < 3; i++) {
        int b = (now + 3 - i) % 3, hit = 0;
        static uint8_t used[384];
        memset(used, 0, sizeof used);
        memset(keep, 0, sizeof keep);
        for (int n = 1; n < 381; n++) {
            int ctl = k60.vram[0x8200 + n], x = k60.vram[0x8400 + n] >> 7;
            if (!(ctl & 63) || (ctl & 64) || in_ring60(n)) continue;
            const int up = k60.vram[64 * n + 1] >> 1 & 1; // Drawn upside down: the list gives it by its end
            for (int k = q[b].head[x]; k >= 0; k = q[b].c[k].next)
                if (!used[k] && q[b].c[k].ctl == ctl && q[b].c[k].tile[up] == k60.vram[64 * n]) {
                    used[k] = 1;
                    keep[n] = k + 1;
                    hit++;
                    any[n] = 1;
                    break;
                }
        }
        if (hit > most) {
            most = hit;
            best = b;
            memcpy(col60, keep, sizeof keep);
        }
    }
    zone60[0] = 381;
    zone60[1] = 0;
    for (int n = 1; n < 381; n++) {
        all += any[n];
        if (col60[n]) {
            if (n < zone60[0]) zone60[0] = n;
            zone60[1] = n + 1;
        }
    }
    shown60 = best;
    *many = most;
    return best < 0 ? 0 : all - most;
}

static int d9(int a, int b) { return ((a - b + 256) & 511) - 256; }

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
KEPT static short move60[381][2][8] = {{{0}}};
// before60: its height in the picture before. there60: its place now. Both for each of its values.
KEPT static uint16_t before60[381][8] = {{0}}, there60[381][8] = {{0}};
KEPT static uint8_t moves60[381] = {0}; // How many. 0: leave it.

// The objects' columns in this picture, including the ones left out by the game.
static int half60(int d) { return d / 2; }

// The columns of the picture before: the call each slot came from + 1, and its place with its sign. A column that the
// game has left out since, because it is now just past the picture's edge, may still be in it halfway. It is drawn from
// the old picture's memory.
KEPT static short call0[381] = {0}, x0of[381] = {0};

KEPT static struct {
    short slot, x, y, at;
} out60[96] = {{0}};

static void leave60(int call, int before, int dx, int dy, int key) {
    int pad = (ng_screen_w - 320) / 2;
    for (int s = 1; s < 381 && outs60 < 96; s++)
        if (call0[s] == before + 1) {
            int now = x0of[s] + dx, half = now - half60(dx), c = k60.was[0x8200 + s];
            if ((now > -16 - pad && now < 320 + pad) || half <= -16 - pad || half >= 320 + pad || (c & 64) || !(c & 63))
                continue;
            // Just past the edge the game may still have it. It isn't drawn twice then.
            if (now == -16 - pad) {
                int in = 0;
                for (int u = zone60[0]; u < zone60[1] && !in; u++)
                    in = col60[u] && k60.vram[0x8400 + u] >> 7 == (now & 511) && k60.vram[64 * u] == k60.was[64 * s] &&
                        (k60.vram[0x8200 + u] & 127) == (c & 127);
                if (in) continue;
            }
            out60[outs60].slot = (short)s;
            out60[outs60].x = (short)half;
            out60[outs60].y = (short)((512 - (c >> 7) - (dy - half60(dy))) & 511);
            out60[outs60++].at = (short)key;
        }
}

// Called before slot n is drawn.
static void(outer60)(uint32_t *row, int line, int n) {
    if (!in60 || !k60.half) return;
    for (int i = 0; i < outs60; i++) {
        if (line == NG_FIRST_VISIBLE && n == 0) out60[i].at = (short)(out60[i].at < 0 ? 381 : ahead_slot(out60[i].at));
        if (out60[i].at != n) continue;
        int s = out60[i].slot, rows = k60.was[0x8200 + s] & 63, zoom = k60.was[0x8000 + s];
        if (!on_line(line, out60[i].y, rows)) continue;
        uint16_t *v = vram60;
        vram60 = k60.was;
        draw_column(
            row, s, screen_x(out60[i].x & 511), (line - out60[i].y) & 511, rows, zoom & 255, zoom >> 8 & 15, NULL);
        vram60 = v;
    }
}

static void pieces60(void) {
    int n = 0;
    k60.pieces = 0;
    if (shown60 < 0) return;
    const owner60 *o = LIST60(own60[0]) + shown60;
    const side_list *q = LIST60(sides[0]) + shown60;
    for (int s = 1; s < 381; s++) {
        int m = col60[s] ? q->c[col60[s] - 1].call : 0;
        if (!m || m > o->calls || n >= 600) continue;
        int c = k60.vram[0x8200 + s], r = c & 63;
        uint32_t h = r;
        if (r > 32) r = 32;
        for (int i = 0; i < r; i++)
            h = (h * 31 + k60.vram[64 * s + 2 * i]) * 16777619u + (k60.vram[64 * s + 2 * i + 1] & 255);
        k60.piece[n++] = (piece60){o->call[m - 1].obj, q->c[col60[s] - 1].x, c >> 7, m - 1, h};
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
#define BUG60 0
#define BUG61 0
#define JUMP60 24

static int plan60(void) {
#define NO(...) return snprintf(k60.why, sizeof k60.why, __VA_ARGS__), 0
    int many, off = find60(&many);
    outs60 = 0;
    static uint8_t ring[381], list[381], count[2][2][381];
    static uint16_t val[2][2][381][8];
    static short when[2][2][381][8];
    memset(moves60, 0, sizeof moves60);
    memset(ring, 0, sizeof ring);
    memset(list, 0, sizeof list);
    memset(count, 0, sizeof count);
    memset(k60.camera, 0, sizeof k60.camera);
    for (int k = 0; k < 6; k++)
        if (k60.scene[k] != scene60(k)) NO("new scene (%d: %x, %x)", k, k60.scene[k], scene60(k));
    if (k60.over || k60.palmark[223] > 8192) NO("too much changes");
    if (off > 2 && off * 8 > many) NO("list %d of %d off", off, many);
    for (int s = zone60[0]; s < zone60[1]; s++)
        if (!in_ring60(s)) list[s] = 1;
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
            if (count[q][a][s] < 8) {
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
        if (layer_on60(k60.ram, k) && r + 31 < 381 && !ring[r] && !list[r]) {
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
    static short cam[2], turn[2][381][8];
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
        int seen = 0, was = 0, dx[8] = {0}, dy[8] = {0}, nx = 1, ny = 1, share = 0;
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
        if (!seen && !BUG60) continue;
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
            int go[2][8];
            // The game moves a layer strip by strip, often just as the picture begins. One strip has its new place
            // before the first line, the next only after it. So a strip goes its own way if that is one of the layer's.
            for (int a = 0; a < 2; a++)
                for (int e = 0; e < 8; e++) {
                    const int *d = a ? dy : dx;
                    int m = a ? ny : nx;
                    go[a][e] = d[e];
                    if (e < count[1][a][s])
                        for (int i = 0; i < m && i < 8; i++)
                            if (turn[a][s][e] == d[i]) go[a][e] = d[i];
                    move60[s][a][e] = half60(go[a][e]);
                }
            // Only the layers: a slot an object has left stays empty.
            if (ring[start[g]] || BUG60)
                for (int e = 0; e < count[1][1][s]; e++) {
                    int c = before60[s][e], i = e < count[1][0][s] ? e : count[1][0][s] - 1,
                        off = !(val[1][1][s][e] & 63) && (c & 63);
                    // 1 only switches off a strip that has left the 4:3 picture, and leaves it where it was.
                    int b = d9(off ? (k60.was[0x8400 + s] >> 7) + go[0][i] : there60[s][e] >> 7, 152) + 152,
                        h = b - half60(go[0][i]);
                    if (!(c & 63) || (c & 64) || (val[1][1][s][e] & 64) || (!off && b > -16 && b < 320) || h <= -16 ||
                        h >= 320)
                        continue;
                    if (off) move60[s][0][i] = (short)d9(there60[s][e] >> 7, h);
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
    static short match0[512];
    if (shown60 >= 0) {
        owner60 *o = LIST60(own60[0]) + shown60;
        call60 *c = o->call;
        int n = o->calls;
        const side_list *of = LIST60(sides[0]) + shown60;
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
                    dx = c[i].x - b->x;
                    dy = c[i].y - b->y;
                    c[i].known = 2;
                }
            }
            // Is this another thing in the memory of one that has gone? Then it belongs at its own place, not between
            // the two. It is one if the picture is another and it jumps as no real mover does, or if it is one of the
            // balls behind a shell, which never move.
            if (b && c[i].known) {
                int jx = abs(dx - cam[0]), jy = abs(dy - cam[1]), ball = r32(c[i].obj) == 0x76f56;
                if (jy > jx) jx = jy;
                if ((ball ? jx > 2 : c[i].known == 2 && jx > JUMP60) && !BUG61) {
                    b = NULL;
                    c[i].known = 4;
                    dx = cam[0];
                    dy = cam[1];
                }
            }
            c[i].dx = dx;
            c[i].dy = dy;
            match0[i] = (short)(b ? b - k60.call : -1);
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
            if (match0[i] >= 0 && c[i].known) leave60(i, match0[i], c[i].dx, c[i].dy, o->key[i]);
            c[i].dx = half60(c[i].dx);
            c[i].dy = half60(c[i].dy);
        }
        for (int s = 1; s < 381; s++) {
            if (!list[s] || !(k60.vram[0x8200 + s] & 63)) continue;
            int m = col60[s] ? of->c[col60[s] - 1].call : 0;
            if (m && m <= n) {
                const call60 *q = &c[m - 1];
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
                old += o->call[i].known || match0[i] >= 0;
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
    if (a && stay60[s][e < 8 ? e : 7]) return stay60[s][e < 8 ? e : 7];
    if (a && (v & 64)) return v;
    return (uint16_t)((((v >> 7) - move60[s][a][e < 8 ? e : 7]) & 511) << 7 | (v & 127));
}

// Moves the columns video.c adds at the sides with their objects. video.c's variables are the ones of the picture's
// first line.
// The list on screen, its columns moved with their objects.
static void lists60(void) {
    if (shown60 < 0) return;
    side_list *q = &sides[shown60];
    const owner60 *o = &own60[shown60];
    memset(q->head, -1, sizeof q->head);
    for (int k = 0; k < q->count; k++) {
        side_column *c = &q->c[k];
        int m = c->call, nine = 0;
        if (m && m <= o->calls) {
            const call60 *a = &o->call[m - 1];
            c->x -= a->dx;
            c->from -= a->dx;
            c->ctl = (uint16_t)((((c->ctl >> 7) - a->dy) & 511) << 7 | (c->ctl & 127));
        }
        nine = c->x & 511;
        c->next = q->head[nine];
        q->head[nine] = (int16_t)k;
    }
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
    for (uint32_t i = k60.start, to = k60.mark[223][0]; i != to;) {
        const write60 *w = &log60[++i % LOG60];
        int s = w->at < 0x7000 ? w->at >> 6 : w->at & 511;
        if (w->same || (w->at >= 0x7000 && w->at < 0x8000) || w->at >= 0x8600 || s < 1 || s > 380) continue;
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
        for (int e = 0; e < 8; e++) back60[s] |= stay60[s][e] != 0;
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
    {
        const side_list *q = shown60 < 0 ? NULL : LIST60(sides[0]) + shown60;
        for (int s = 1; s < 381; s++) {
            call0[s] = q && col60[s] ? q->c[col60[s] - 1].call : 0;
            x0of[s] = q && col60[s] ? q->c[col60[s] - 1].x : 0;
        }
    }
    memcpy(k60.piece0, k60.piece, sizeof k60.piece);
    k60.pieces0 = k60.pieces;
    if (shown60 >= 0) {
        const owner60 *o = LIST60(own60[0]) + shown60;
        k60.calls = o->calls;
        memcpy(k60.call, o->call, sizeof k60.call);
    }
}

// The end of a real picture, which is never changed here. Makes the halfway one from the picture before, for show60.
// Counts the points of the picture that differ from the one before.
static int fresh60(const uint32_t *fb) {
    KEPT static uint32_t had[400 * 224] = {0};
    int d = 0;
    for (int y = 0; y < 224; y++) {
        uint32_t *h = had + y * ng_screen_w;
        const uint32_t *f = fb + y * ng_screen_w;
        if (!memcmp(h, f, ng_screen_w * 4)) continue;
        for (int x = 0; x < ng_screen_w; x++) d += h[x] != f[x];
        memcpy(h, f, ng_screen_w * 4);
    }
    return d;
}

static void live60(const uint32_t *fb) {
    const uint32_t *pens = &(*THEN60(s_pens))[0][0];
    KEPT static uint32_t colours[2][0x1000] = {{0}};
    double t = clock60();
    KEPT static uint64_t before = 0;
    uint64_t mid = meanwhile60();
    int fresh = fresh60(fb), alike = k60.seen && alike60(), calm = alike && mid == before,
        same = !memcmp(colours, pens, sizeof colours);
    // In the busiest scenes 1 goes on writing while the picture is shown, which changes a few points.
    int still = (calm && same) || (alike && fresh < 1200);
    // Only after a picture that has been shown twice. Also if the second showing had other colours (something flashes)
    // and the new picture has those too: then they are the halfway picture's colours.
    // When 1 is slow it begins to write the next list while the picture is shown for the second time. Hardly a point
    // changes, but its memory is half the next picture's. Then the first showing stays the one before. This only
    // applies right after a new picture.
    KEPT static int held = 0;
    int torn = k60.seen && !alike && (held ? held < 4 && fresh < 200 : !k60.still && fresh < 1200);
    held = torn ? held + 1 : 0;
    // The same for a picture that is shown three or four times.
    if (torn) still = 1;
    int now = (k60.still == 1 && !still) || (k60.still == 2 && !calm && same);
    before = mid;
    memcpy(colours, pens, sizeof colours);
    k60.have = 0;
    // Only after a picture that has been shown twice.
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
        } // One long hitch must not stop them for long
    }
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
    if (on60 && !in60) {
        k60.line = 0;
        live60(soft12_source(last - 223 * ng_screen_w));
    }
}
