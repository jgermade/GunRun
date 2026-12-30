// SPDX-License-Identifier: GPL-3.0-only
namespace ms3edge {
static int delta(uint32_t a,uint32_t b) {
    if(!a||!b)return a==b?0:640;
    return std::abs(int(a&255)-int(b&255))+std::abs(int(a>>8&255)-int(b>>8&255))+std::abs(int(a>>16&255)-int(b>>16&255));
}
void Ring::step(){
    int next=0,n=0;
    for(int i=0;i<512;i++)if(votes[i]){
        int count=0;
        for(unsigned v=votes[i];v;v&=v-1)count++;
        if(count>n){n=count;next=i;}
    }
    int left=320,right=0;
    for(int bit=0;bit<32;bit++)if((votes[next]>>bit)&1){
        int x=((next+16*bit+128)&511)-128;
        if(x>=-24&&x<336){left=std::min(left,x);right=std::max(right,x+15);}
    }
    live=n>=18&&left<=8&&right>=311;
    if (!live) {
        phase = -1;
        saved = ahead = 0;
        forget();
        return;
    }
    left=8;right=311; // preserve every strip as it crosses the 304px aperture
    const int dx = ext_delta512(next, phase);

    int nextY = 0, best = 0;
    for (int i = 0; i < 16; i++) {
        int count = 0;
        for (unsigned v = verticalVotes[i]; v; v &= v - 1) count++;
        if (count > best) {
            best = count;
            nextY = i;
        }
    }
    const int shiftY = ((nextY - phaseY + 8) & 15) - 8;
    const bool keep = phase >= 0 && ext_can_reuse(dx, shiftY, 12);
    const int dy = keep ? shiftY : 0;
    vertical = keep ? vertical + dy : 0;
    if (!keep) forget();
    phaseY = nextY;
    world=keep?world-dx:((512-next)&511);
    int from=keep?std::clamp(lo-saved+dx,-B,left):left;
    int to=keep?std::clamp(hi+ahead+dx,right,319+B):right;
    for(int y=0;y<H;y++){
        auto *row = index[y] + B;
        int sy = y - dy;
        for (int x = from; x < left; x++) row[x] = (sy >= 0 && sy < H) ? tail[sy][x - dx + B] : row[x + 64];
        for (int x = right + 1; x <= to; x++) row[x] = (sy >= 0 && sy < H) ? head[sy][x - dx - 288] : row[x - 64];
    }
    for (int y = 0; y < H; y++) {
        auto *row = index[y] + B;
        std::copy_n(row-B,B+32,tail[y]);
        std::copy_n(row+288,B+32,head[y]);
    }
    saved=left-from;ahead=to-right;
    phase=next;lo=left;hi=right;
}
void Streams::finish(){
    ring[0].step();
    ring[1].step();
    ring[2].step();
    if (ms3rom::flight)
        ring[0].live = ring[1].live = ring[2].live = false; // The map alone says what is beside the picture
    active=ring[0].live&&ring[1].live;
    if(active)publish(*this);
    else if (ring[2].live)
        active = true;
    else if (ring[0].live || ring[1].live) {
        const auto &r = ring[ring[0].live ? 0 : 1];
        int filled = 0;
        for (int y = 0; y < H; y += 8)
            for (int x = 8; x < 312; x += 8) filled += r.index[y][B + x] != 0;
        active = filled >= 28 * 38 * 2 / 3;
    }
}
// Select contiguous donor runs, with displacement constant for a group of rows.
// Keep dither phase and transparent ink on each independently scrolling plane.
static void widen(Ring& r,int dir,int pad) {
    int x=dir>0?r.hi+r.ahead:r.lo-r.saved;
    int need=dir>0?319+pad-x:pad+x;
    if(need<=0)return;
    // Forest trees are tall and narrow. A single source strip keeps trunks
    // continuous from canopy to ground when the horizon is unavailable.
    if (dir > 0 && &r == &streams.ring[0] && (r.world > 480 || r.vertical == 0)) {
        int score = 100000000, best = 48;
        auto holes = [&](int d) {
            int n = 0;
            for (int y = 0; y < H; y += 2) {
                auto *p = r.index[y] + B + x;
                n += (!p[0] != !p[-d]) + (!p[-3] != !p[-d - 3]);
            }
            return n;
        };
        const bool kept = r.tall && holes(r.tall) <= r.tallOdd + 12;
        if (kept)
            best = r.tall;
        else
            for (int d = 48; d <= 144; d += 2) {
                int cost = d * 8;
                for (int y = 0; y < H; y += 2) {
                    auto *p = r.index[y] + B + x;
                    cost += delta(streams.shade(y, p[0]), streams.shade(y, p[-d])) * 2 +
                        delta(streams.shade(y, p[-3]), streams.shade(y, p[-d - 3]));
                }
                if (cost < score) {
                    score = cost;
                    best = d;
                }
            }
        if (!kept) {
            r.tall = best;
            r.tallOdd = holes(best);
        }
        for (int y = 0; y < H; y++)
            for (int j = 1; j <= need; j++) r.index[y][B + x + j] = r.index[y][B + x + j - best];
        return;
    }
    // Picked anew in every picture, the distance changed with every wave, shot and palette step, and the added art
    // jumped. The bands go up and down with the art, and each keeps its pick while its join is no more broken.
    for (int y = ((r.vertical % 8) + 8) % 8 - 8; y < H; y += 8) {
        const int j0 = std::max(0, -y), j1 = std::min(8, H - y), row = (y - r.vertical) >> 3;
        if (j0 >= j1) continue;
        auto &kept = r.pick[dir > 0][row & 63];
        auto odd = [&](int dx, int off) {
            int n = 0;
            for (int j = j0; j < j1; j++) {
                auto *t = r.index[y + j] + B + x;
                auto *s = r.index[y + j + off] + B + x - dx * dir;
                for (const int d : {0, -dir, -2 * dir, -4 * dir}) n += !t[d] != !s[d];
            }
            return n;
        };
        const bool hold = kept.shift && kept.row == row && y + j0 + kept.dy >= 0 && y + j1 - 1 + kept.dy < H &&
            odd(kept.shift, kept.dy) <= kept.odd + 8;
        int bestCost=100000000,shift=16,dy=0;
        if(hold){shift=kept.shift;dy=kept.dy;}
        else for(int dx=12;dx<=72;dx+=4)for(int off=-12;off<=12;off+=2){
            if(y+j0+off<0||y+j1-1+off>=H)continue;
            int cost=dx*6+std::abs(off)*45;
            for (int j = j0; j < j1 && cost < bestCost; j++) {
                auto *t = r.index[y + j] + B + x;
                auto *s = r.index[y + j + off] + B + x - dx * dir;
                auto d = [&](int x) { return delta(streams.shade(y + j, t[x]), streams.shade(y + j + off, s[x])); };
                cost += d(0) * 4 + d(-dir) * 3 + d(-2 * dir) + d(-4 * dir);
            }
            if(cost<bestCost){shift=dx;dy=off;bestCost=cost;}
        }
        if (!hold) kept = {shift, dy, row, y + j0 + dy >= 0 && y + j1 - 1 + dy < H ? odd(shift, dy) : 0};
        for (int j = j0; j < j1; j++) {
            auto *t = r.index[y + j] + B + x;
            auto *s = r.index[y + j + dy] + B + x;
            for(int d=1;d<=need;d++)t[dir*d]=s[((d-1)%shift+1-shift)*dir];
        }
    }
}

void sized(const uint32_t *in, std::vector<uint32_t> &out, int w) {
    const ExtView view = ext_view(w, 304);
    const int pad = view.pad;
    out.resize(w*H);
    using Soft = neogecomp::SoftWideImage;
    std::vector<uint16_t> softSources;
    if (edge.soft.Ready(w)) softSources.assign(out.size(), Soft::kProtected);
    const auto sourceAt = [&](int x, int y, uint16_t source) {
        if (!softSources.empty()) softSources[static_cast<size_t>(y) * w + x + pad] = source;
    };
    const bool fill=extended()&&streams.active&&!ms3rom::fill.title;
    if(fill)for(int i=0;i<3;i++){
        auto& r=streams.ring[i];
        if (!r.live) continue;
        widen(r,-1,pad);
        int extra = i < 2 && streams.ring[0].live && streams.ring[1].live ? right(r, i, pad) : 0;
        r.ahead+=extra;
        widen(r,1,pad);
        r.ahead-=extra;
    }
    // Where a map is known for the sprites of stream ring 2, that map alone says what is there, empty cells included:
    // the ring's own guess (the picture repeated) would show through them. Not past a wall that stops dead (l.cut).
    auto asked60 = [&](int x) {
        if (ms3rom::fill.title || !ms3rom::fill.active || streams.extra < 0) return false;
        for (int i = 0; i < ms3rom::fill.n; i++) {
            const auto &l = ms3rom::fill.L[i];
            if (l.ok && !l.terrain && !l.mirror && std::abs(l.first - streams.extra) < 32 && x >= l.X + 16 * l.lo &&
                x < l.X + 16 * l.hi && (x < l.cut || x >= l.cut + 80))
                return true;
        }
        return false;
    };
    bool map60[W] = {}, cover60[ms3rom::kL] = {}, covers60 = false; // The same on every line
    for (int x = -pad; x < 320 + pad; x++)
        if (ext_margin(view, x + pad)) map60[B + x] = asked60(x);
    for (int i = 0; i < ms3rom::fill.n; i++)
        if (ms3rom::fill.L[i].ok)
            for (const auto &e : ms3rom::ends)
                if (e.on && e.cover && e.base == ms3rom::fill.L[i].base) cover60[i] = covers60 = true;
    const auto mapped = [&](int x) { return map60[B + x]; };
    const bool plain60 = !(extended() && howto::on);
    for(int y=0;y<H;y++){
        auto *row=out.data()+w*y;
        for(int x=-pad;x<320+pad;x++){
            if (pad && extended() && howto::on && howto::shaded(y) && (x < howto::kLit || x >= 320 - howto::kLit)) {
                if (x < 0 || x >= 320) {
                    // From the wide picture's nearer edge
                    const int from = x + pad < w - 1 - x - pad ? x + pad : w - 1 - x - pad, j = howto::slot(x);
                    row[x + pad] = ((from < howto::kLit ? howto::rgb : howto::dark)[y][j] & 0xffffffu) |
                        (edge.rgb[y][x & 511] & 0xff000000u);
                } else {
                    // The picture's own outer columns, now inside the dark area; whatever stands in front of the wall
                    // stays
                    const auto own = ext_margin(view, x + pad) ? edge.rgb[y][x] : in[320 * y + x];
                    const int j = x < howto::kLit ? x : x - 320 + 2 * howto::kLit;
                    row[x + pad] = ((own ^ howto::lit[y][j]) & 0xffffffu)
                        ? own
                        : (howto::dim[y][j] & 0xffffffu) | (own & 0xff000000u);
                }
                continue;
            }
            if (!ext_margin(view, x + pad)) {
                if (!plain60) {
                    row[x + pad] = in[320 * y + x];
                    sourceAt(x, y, Soft::kHardware);
                    continue;
                }
                const int n = view.right - pad - x;
                std::copy_n(in + 320 * y + x, n, row + x + pad);
                if (!softSources.empty()) std::fill_n(softSources.data() + y * w + x + pad, n, Soft::kHardware);
                x += n - 1;
                continue;
            }
            const auto live = edge.rgb[y][x & 511];
            auto p = live;
            uint16_t softSource = Soft::kHardware;
            const auto selectSource = [&](uint32_t pixel, uint16_t source) {
                if (pixel) softSource = source;
                return pixel;
            };
            const auto fxSource = [&](int slot) -> uint16_t {
                const int pri = slot < 0 ? 0 : fxedge::pri[y][slot];
                return pri > 0 && pri < 382 ? static_cast<uint16_t>(100 + pri) : Soft::kProtected;
            };
            if (extended() && howto::on) {
                row[x + pad] =
                    x < 0 || x >= 320 ? (howto::rgb[y][howto::slot(x)] & 0xffffffu) | (live & 0xff000000u) : live;
                continue;
            }
            if (extended() && spin::on && spin::slot(x) >= 0) {
                const auto q = spin::rgb[y][spin::slot(x)];
                row[x + pad] = q ? q : live;
                continue;
            }
            if (extended() && ms3rom::fill.page && !howto::on) {
                // Game Over: as in Metal Slug 1 and 2, the lit sand tapers off into the soil around it with a fixed
                // pixel dither, taken from the outside edge of the live artwork; the helmet is never repeated.
                if (x < 0 || x >= 320) {
                    const int d = x < 0 ? -1 - x : x - 320, radius = x < 0 ? 20 : 12, dy = y - 130,
                              side = x < 0 ? 0 : 319;
                    const int from = 130 + dy * (radius + d) / (d < radius ? radius - d / 2 : radius);
                    const bool lit = d < radius && from >= 0 && from < H &&
                        d * 16 < radius * (16 - ((x * 7 + y * 11 + (y & 3) * 3) & 15));
                    p = edge.rgb[lit ? from : 0][side];
                }
                row[x + pad] = p;
                continue;
            }
            if (extended() && ms3rom::fill.select) {
                // The outer 14 pixels of the live picture, mirrored back and forth (Metal Slug 2 does the same).
                if (x < 0 || x >= 320) {
                    constexpr int n = 14;
                    int k = (x < 0 ? -1 - x : x - 320) % (2 * n);
                    if (k >= n) k = 2 * n - 1 - k;
                    p = edge.rgb[y][x < 0 ? k : 319 - k]; // sprites only: never the text layer
                }
                row[x + pad] = p;
                continue;
            }
            if(fill&&!streams.overlay[y][B+x]){
                auto q = streams.ring[2].live && !mapped(x) ? streams.ring[2].index[y][B + x] : 0u;
                int ring = 2;
                if (!q) {
                    q = streams.ring[1].live ? streams.ring[1].index[y][B + x] : 0u;
                    ring = 1;
                }
                if (!q && streams.ring[0].live) {
                    q = streams.ring[0].index[y][B + x];
                    ring = 0;
                }
                if (q) p = selectSource(streams.shade(y, q), static_cast<uint16_t>(10 + ring));
                if (x + pad >= view.right && x < 360) {
                    auto actor = trims::current().extension[y][x - 312];
                    if (actor) p = selectSource(actor, 20);
                }
            }
            const auto side = [&](uint32_t p) {
                if (extended() && !ms3rom::fill.title && ms3rom::fill.active && ms3rom::slot(x) >= 0) {
                    // The game's own scenery (romfill.inc) in its sprite order: layers from sprite 65 on cover the
                    // characters, which cover the zoomed far layer (stream ring 2), which covers the layers below.
                    // Where no map reaches (before a map's first column), the fill above stays.
                    const int j = ms3rom::slot(x);
                    const auto &F = ms3rom::fill;
                    uint32_t q = 0;
                    // Past a place the picture fades away from (ends.inc) the scenery is in front of everybody
                    if (covers60)
                        for (int i = F.n - 1; i >= 0 && !q; i--)
                            if (cover60[i] && ms3rom::endat(F.L[i], x, y + 16, true)) q = selectSource(F.rgb[i][y][j], static_cast<uint16_t>(30 + i));
                    // On the desert route the ridge and actors are in front of
                    // the sand map, and the extra stream is the sand itself.
                    if (F.dunes) {
                        if (fxedge::slot(x) >= 0) q = selectSource(fxedge::rgb[y][fxedge::slot(x)], fxSource(fxedge::slot(x)));
                        if (!q && streams.overlay[y][B + x]) q = selectSource(live | 0xff000000u, Soft::kHardware);
                    }
                    const int fs = fxedge::slot(x);
                    const uint32_t fxq = fs >= 0 ? fxedge::rgb[y][fs] : 0u;
                    const int top = fs < 0          ? 0
                        : fxq                       ? fxedge::pri[y][fs]
                        : streams.overlay[y][B + x] ? fxedge::live[y][fs]
                                                    : 0;
                    for (int i = F.n - 1; i >= 0 && !q; i--)
                        if (F.L[i].first >= 65 && top <= F.L[i].first + 31) q = selectSource(F.rgb[i][y][j], static_cast<uint16_t>(30 + i));
                    if (!q && fxedge::slot(x) >= 0) q = selectSource(fxedge::rgb[y][fxedge::slot(x)], fxSource(fxedge::slot(x)));
                    if (!q && streams.overlay[y][B + x]) q = selectSource(live | 0xff000000u, Soft::kHardware);
                    if (!q && !F.dunes && !F.brain && fill && streams.ring[2].live && !mapped(x)) {
                        auto e = streams.ring[2].index[y][B + x];
                        if (e) q = selectSource(streams.shade(y, e) | 0xff000000u, 12);
                    }
                    for (int i = F.n - 1; i >= 0 && !q; i--)
                        if (F.L[i].first < 65) q = selectSource(F.rgb[i][y][j], static_cast<uint16_t>(30 + i));
                    if (q) p = (q & 0xffffffu) | (p & 0xff000000u);
                    if (F.dark[x >= 160]) {
                        p &= 0xff000000u;
                        softSource = Soft::kProtected;
                    }
                    if (const auto fx = ms3rom::fixm[y][j]) {
                        p = (fx & 0xffffffu) | (p & 0xff000000u);
                        softSource = Soft::kProtected;
                    }
                } else if (extended() && !ms3rom::fill.title && !ms3rom::fill.active && fxedge::slot(x) >= 0) {
                    if (const auto q = fxedge::rgb[y][fxedge::slot(x)]) {
                        p = (q & 0xffffffu) | (p & 0xff000000u);
                        softSource = fxSource(fxedge::slot(x));
                    }
                    if (ms3rom::slot(x) >= 0)
                        if (const auto fx = ms3rom::fixm[y][ms3rom::slot(x)]) {
                            p = (fx & 0xffffffu) | (p & 0xff000000u);
                            softSource = Soft::kProtected;
                        }
                }
                return p;
            };
            // A thing that is fading away (leavers.inc): so much of it over what is there without it
            const int fs = fxedge::slot(x);
            if (const int part = fs >= 0 ? fxedge::soft[y][fs] : 0) {
                auto &c = fxedge::rgb[y][fs];
                auto &n = fxedge::pri[y][fs];
                const uint32_t high = side(p), was = c;
                const int level = n;
                c = fxedge::under[y][fs];
                n = fxedge::underPri[y][fs];
                const uint32_t low = side(p);
                c = was;
                n = level;
                p = low & 0xff000000u;
                for (int k = 0; k < 24; k += 8)
                    p |= (((high >> k & 255) * part + (low >> k & 255) * (255 - part)) / 255) << k;
                softSource = Soft::kProtected; // Preserve reconstructed fades and their under-layer blend.
            } else
                p = side(p);
            row[x+pad]=p;
            sourceAt(x, y, softSource);
        }
    }
    edge.soft.Apply(out, softSources, w);
}
}

namespace ms3edge {
void compose(const uint32_t *in, std::vector<uint32_t> &out) { sized(in, out, width()); }

void sample(int *v) {
    v[0] = streams.active;
    for (int i = 0; i < 2; i++) {
        v[1 + i * 2] = streams.ring[i].world;
        v[2 + i * 2] = streams.ring[i].vertical;
    }
    v[5] = trims::current().good;
    v[6] = trims::current().unknown;
    v[7] = trims::current().ambiguous;
}
} // namespace ms3edge
