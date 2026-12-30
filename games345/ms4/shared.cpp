#include "../margin/fps60.h"
#include <vector>

namespace neogecomp {
int near60(fps60::Place *);
fps60::Place ring60(uint64_t **);
void *fill60();
void wide60(const uint32_t *, std::vector<uint32_t> &);
} // namespace neogecomp

namespace fps60 {
inline void gamewide60(const uint32_t *in, std::vector<uint32_t> &out) { neogecomp::wide60(in, out); }
} // namespace fps60

namespace {
inline int game60(fps60::Place *o) { return neogecomp::near60(o); }

inline fps60::Place gamering60(uint64_t **t) { return neogecomp::ring60(t); }

inline const void *gamefill60() { return neogecomp::fill60(); }
} // namespace

#include "neogeo.h"
#include "normal/line.h"
#include "margin/reach.h"
#include "../margin/dips.h"
#include "margin/leavers.inc"
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of neogecomp.
// Modified by deaconblue5 for GunRun, December 2026.
// The line renderer and its timing are from vornoff's Neo Geo Launcher (MIT): see neogeo_video.h.
#include "neogeo_video.h"
#include "neogeo.h"
#include <cstddef>

#include "../runtime/state.h"

#include <algorithm>

namespace neogecomp {
#if !defined(__linux__) && !defined(__APPLE__) // there: slug_one_copy.h
extern thread_local NeoGeo *slugRedraw;        // neogeo.cpp: Redraw
#endif

namespace {
    constexpr int kMaxSprites = 381, kMaxPerLine = 96;
    // The order pixels are added in as a sprite is zoomed wider
    constexpr uint8_t kZoomOrder[16] = {8, 4, 12, 2, 14, 6, 10, 0, 9, 3, 15, 7, 13, 1, 11, 5};

    // The colour DAC: each 5-bit component (its four bits and the colour's own low bit) through resistors of 3900, 2200,
    // 1000, 470 and 220 ohms, the dark bit pulling every one down through 8.2k, the shadow (REG_SHADOW) through 150.
    // MAME's model of the board's network (src/mame/snk/neogeo_v.cpp create_rgb_lookups, BSD-3-Clause), the same sums
    // as its resnet.cpp
    struct Dac {
        uint8_t level[4][32]; // [dark + 2 x shadow][component]
        Dac() {
            static constexpr double kOhms[5] = {3900, 2200, 1000, 470, 220};
            auto weights = [](double pulldown, double out[5]) {
                for (int i = 0; i < 5; i++) {
                    double others = pulldown > 0 ? 1.0 / pulldown : 0.0;
                    for (int j = 0; j < 5; j++) {
                        if (j != i) {
                            others += 1.0 / kOhms[j];
                        }
                    }
                    const double r0 = 1.0 / others;
                    out[i] = r0 / (kOhms[i] + r0);
                }
            };
            double w[4][5];
            weights(0, w[0]);
            weights(8200, w[1]);
            weights(150, w[2]);
            weights(1.0 / (1.0 / 8200 + 1.0 / 150), w[3]);
            double sum = 0;
            for (double v : w[0]) {
                sum += v;
            }
            const double scale = 255.0 / sum; // (every network scaled as the plain one, whose top is 255)
            for (int k = 0; k < 4; k++) {
                for (int c = 0; c < 32; c++) {
                    double v = 0;
                    for (int i = 0; i < 5; i++) {
                        v += ((c >> i) & 1) * w[k][i] * scale;
                    }
                    level[k][c] = static_cast<uint8_t>(static_cast<int>(v + 0.5));
                }
            }
        }
    };

    struct Tables {
        uint32_t colour[0x10000], shadowed[0x10000];
        uint8_t zoomX[16][16];
        Tables() {
            const Dac dac;
            for (int c = 0; c < 0x10000; c++) {
                const int r = ((c >> 8) & 0xF) << 1 | ((c >> 14) & 1);
                const int g = ((c >> 4) & 0xF) << 1 | ((c >> 13) & 1);
                const int b = ((c >> 0) & 0xF) << 1 | ((c >> 12) & 1);
                const int dark = (c >> 15) & 1;
                for (int sh = 0; sh < 2; sh++) {
                    const uint8_t *l = dac.level[dark + 2 * sh];
                    (sh ? shadowed : colour)[c] = 0xFF000000u | static_cast<uint32_t>(l[b]) << 16 | static_cast<uint32_t>(l[g]) << 8 | l[r];
                }
            }
            std::memset(zoomX, 0, sizeof zoomX);
            for (int z = 0; z < 16; z++) {
                for (int k = 0; k <= z; k++) {
                    zoomX[z][kZoomOrder[k]] = 1;
                }
            }
        }
    };
    const Tables &T() {
        static const Tables t;
        return t;
    }

    using margin::SpritePixel;
    inline int FixPixel(const uint8_t *tile, int x, int y) {
        static constexpr uint8_t kColumn[4] = {0x10, 0x18, 0x00, 0x08};
        const uint8_t v = tile[kColumn[x >> 1] + y];
        return (x & 1) ? v >> 4 : v & 15;
    }
} // namespace

uint32_t NeoVideo::Colour(uint16_t c) {
    return T().colour[c];
}

NeoVideo::NeoVideo() {
    std::memset(&s, 0, sizeof s);
    s.line = 0;
    m_stamp.assign(0x8800, 0);
    sceneSprites.assign(static_cast<size_t>(kWidth) * kHeight, 0);
    sceneFix.assign(static_cast<size_t>(kWidth) * kHeight, 0);
    m_writes.reserve(1024);
    m_paletteWrites.reserve(1024);
    // (no 000-lo.lo: an even choice of lines)
    for (int z = 0; z < 256; z++) {
        for (int l = 0; l < 256; l++) {
            zoomY[z << 8 | l] = static_cast<uint8_t>(l <= z ? (l * 256) / (z + 1) : 255);
        }
    }
}

uint16_t NeoVideo::ReadRegister(uint32_t address, bool nextLine) const {
    switch (address & 0xE) {
    case 0x0:
    case 0x2:
        return s.vram[s.vramAddress];
    case 0x4:
        return s.vramModulo;
    case 0x6:
    case 0xE: {
        // The line counter: F8-FF the sync, 100-10F the top border, 110-1EF the picture, 1F0-1FF the bottom
        const int now = nextLine ? (s.line + 1) % kLines : s.line;
        const unsigned line = now < 0x100 ? static_cast<unsigned>(now) + 0x100 : static_cast<unsigned>(now) - 8;
        return static_cast<uint16_t>(line << 7 | (s.animCounter & 7));
    }
    }
    return 0xFFFF;
}

int NeoVideo::Lands(uint16_t address, int pixel) {
    // The chip carries a CPU write out at its next slot for it: fast VRAM (8000 up) at pixels 1 mod 4, slow VRAM (SCB1,
    // the fix map) at 0 mod 4 and at least a pixel later
    return address >= 0x8000 ? pixel + ((1 - pixel) & 3) : pixel + 1 + ((-(pixel + 1)) & 3);
}

int NeoVideo::LogVram(uint16_t address, int pixel) {
    if (address >= 0x8800 || m_writes.size() >= 1024) {
        return -1;
    }
    m_writes.push_back({address, s.vram[address], Lands(address, pixel)});
    m_stamp[address] = m_lineStamp;
    return static_cast<int>(m_writes.size()) - 1;
}

bool NeoVideo::WriteRegister(uint32_t address, uint16_t value, int pixel) {
    const int reg = static_cast<int>(address & 0xE);
    bool timerChanged = false;
    if (fps60::on) fps60::reg(s.line, address, value, pixel);
    // (a long write's two words: the first came 4 cycles, 2 pixels, before the second)
    if (reg == m_lastRegister + 2 && pixel == m_lastPixel && s.line == m_lastLine) {
        if (m_lastRegister == 0x2 && m_lastWrite >= 0) {
            m_writes[static_cast<size_t>(m_lastWrite)].pixel = Lands(m_writes[static_cast<size_t>(m_lastWrite)].address, pixel - 2);
        }
        if (m_lastRegister == 0xA && (s.mode & 0x20)) {
            s.timerCount -= 2;
        }
    }
    m_lastRegister = reg;
    m_lastPixel = pixel;
    m_lastWrite = -1;
    m_lastLine = s.line;
    switch (reg) {
    case 0x0:
        s.vramAddress = value;
        break;
    case 0x2:
        m_lastWrite = LogVram(s.vramAddress, pixel);
        s.vram[s.vramAddress] = value;
        s.vramAddress = static_cast<uint16_t>((s.vramAddress & 0x8000) | ((s.vramAddress + s.vramModulo) & 0x7FFF));
        break;
    case 0x4:
        s.vramModulo = value;
        break;
    case 0x6:
        s.mode = value;
        break;
    case 0x8:
        s.timerReload = (s.timerReload & 0xFFFF) | static_cast<uint32_t>(value) << 16;
        break;
    case 0xA:
        s.timerReload = (s.timerReload & 0xFFFF0000u) | value;
        if (s.mode & 0x20) { // (loaded 2 pixels after the write)
            s.timerCount = pixel + 2 + static_cast<int64_t>(s.timerReload) + 1;
            timerChanged = true;
        }
        break;
    case 0xC:
        acknowledged |= value;
        break;
    }
    return timerChanged;
}

void NeoVideo::WritePalette(uint32_t address, uint16_t value, uint16_t mask, int pixel) {
    const int index = static_cast<int>((address >> 1) & 0xFFF), bank = s.paletteBank;
    if (fps60::on) fps60::pal(s.line | bank << 16, address, value, mask, pixel);
    if (m_paletteWrites.size() < 1024) {
        m_paletteWrites.push_back({static_cast<uint16_t>(index), s.palette[bank][index], static_cast<uint8_t>(bank), pixel});
        m_paletteStamp[bank][index] = m_lineStamp;
    }
    uint16_t &p = s.palette[bank][index];
    p = static_cast<uint16_t>((p & ~mask) | (value & mask));
}

uint16_t NeoVideo::VramAt(uint16_t address, int pixel) const {
    uint16_t v = s.vram[address];
    if (m_stamp[address] != m_lineStamp) {
        return v;
    }
    for (size_t i = m_writes.size(); i-- > 0;) {
        if (m_writes[i].address == address && m_writes[i].pixel > pixel) {
            v = m_writes[i].old;
        }
    }
    return v;
}

uint16_t NeoVideo::PaletteAt(int bank, int index, int pixel) const {
    uint16_t v = s.palette[bank][index];
    if (m_paletteStamp[bank][index] != m_lineStamp) {
        return v;
    }
    for (size_t i = m_paletteWrites.size(); i-- > 0;) {
        const PaletteWrite &w = m_paletteWrites[i];
        if (w.index == index && w.bank == bank && w.pixel > pixel) {
            v = w.old;
        }
    }
    return v;
}

void NeoVideo::LineBegin() {
    // Writes the last instruction of the line before made past its end belong to this line
    m_lineStamp++;
    size_t keep = 0;
    for (size_t i = 0; i < m_paletteWrites.size(); i++) {
        if (m_paletteWrites[i].pixel >= kLinePixels) {
            m_paletteWrites[keep] = m_paletteWrites[i];
            m_paletteWrites[keep].pixel -= kLinePixels;
            m_paletteStamp[m_paletteWrites[keep].bank][m_paletteWrites[keep].index] = m_lineStamp;
            keep++;
        }
    }
    m_paletteWrites.resize(keep);
    keep = 0;
    for (size_t i = 0; i < m_writes.size(); i++) {
        if (m_writes[i].pixel >= kLinePixels) {
            m_writes[keep] = m_writes[i];
            m_writes[keep].pixel -= kLinePixels;
            m_stamp[m_writes[keep].address] = m_lineStamp;
            keep++;
        }
    }
    m_writes.resize(keep);
    m_lastWrite = -1;
}

// The sprites on line `line`, found at the end of line `line` - 2: SCB3 of sprites 1, 2... in turn from about pixel 1,
// 0.8 pixels a sprite, 1.6 for one that goes into the list (up to 96)
void NeoVideo::FindSprites(int line) {
    uint16_t *list = s.active[line & 3];
    int count = 0, y = 0, rows = 0, t5 = 5; // (t5: the time in fifths of a pixel)
    for (int n = 1; n < kMaxSprites && count < kMaxPerLine; n++) {
        const uint16_t scb3 = VramAt(static_cast<uint16_t>(0x8200 + n), t5 / 5);
        if (!(scb3 & 0x40)) {
            y = 0x200 - (scb3 >> 7);
            rows = scb3 & 0x3F;
        }
        bool on = false;
        if (rows) {
            const int sline = (line - y) & 0x1FF;
            on = rows > 0x20 || sline < rows * 16;
        }
        if (on) {
            list[count++] = static_cast<uint16_t>(n);
        }
        t5 += on ? 8 : 4;
    }
    list[count] = 0;
}

// The board this chip is part of, for the margins: its work RAM and program, read only
static margin::Screen ScreenOf(const NeoVideo &video, int line) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
    const auto *board = (slugRedraw
            ? static_cast<const NeoGeo *>(slugRedraw)
            : reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(&video) - offsetof(NeoGeo, video)));
#pragma clang diagnostic pop
    return {board->ram.data(), board->program, video.s.vram, video.sprites, video.spriteBytes, board->frame, line,
        NeoVideo::kFirstLine, video.s.palette[video.s.paletteBank]};
}

// The list of line `line` drawn into the line buffer at the end of line `line` - 1: entry k reads SCB2-4 at pixel 4k
// and its SCB1 tile at 4k + 6
void NeoVideo::DrawSprites(int line) {
    uint16_t *buffer = s.lineBuffer[line & 1];
    auto *monitor=(ms3edge::width()!=320&&ms3edge::extended())?&ms3edge::streams:nullptr;
    if (line == kFirstLine && (monitor || margin::dips::chosen().on)) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
        auto &board = *const_cast<NeoGeo *>((slugRedraw
                ? static_cast<const NeoGeo *>(slugRedraw)
                : reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video))));
#pragma clang diagnostic pop
        // The two things that reach into the game itself: the board's settings, and the walking limits in Extended
        if (!slugRedraw) margin::dips::frame(board);
        if (monitor && !slugRedraw && !std::getenv("MS3_ROMFILL_OFF"))
            margin::reach::frame(board.program, board.ram.data());
    }
    if (!monitor && !slugRedraw) leavers::turn(false);
    if (line == kFirstLine && fps60::on && !slugRedraw) fps60::ram(ScreenOf(*this, line).ram);
    if (monitor) {
        const auto screen = ScreenOf(*this, line);
        if (line == kFirstLine && !slugRedraw) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
            const auto *owner =
                reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video));
#pragma clang diagnostic pop
            {
                leavers::picture(*owner, s);
                if (fps60::on) {
                    static std::vector<uint8_t> v;
                    leavers::give(v);
                    fps60::left(v);
                }
            }
        }
        leavers::keep();
        margin::beforeSprites(screen);
        fxedge::npre = leavers::line(line, (ms3edge::width() - 320) / 2, fxedge::pre, fxedge::npre);
        if (line == kFirstLine) {
            if (margin::fill.active || !std::getenv("MS3_ROMFILL_OFF"))
                margin::spin::prepare(
                    &s.vram[0], screen.prog, [&](unsigned tile, int x, int y) { return screen.ink(tile, x, y); },
                    [](int z, int i) { return T().zoomX[z][i] != 0; });
            else
                margin::spin::on = false;
        }
    }
    auto *actors = monitor ? &ms3edge::trims::current() : nullptr;
    if (actors && line == kFirstLine) actors->start();
    std::memset(buffer, 0, sizeof s.lineBuffer[0]);
    uint16_t *owners = spriteOwners.empty() ? nullptr : m_ownerBuffer[line & 1];
    if (owners) {
        std::memset(owners, 0, sizeof m_ownerBuffer[0]);
    }
    auto &softLine = m_softLines[line & 1];
    softLine.clear();
    const bool soften = softEdges && ms3edge::width() == kWidth;
    int group = 0;
    const uint16_t *list = s.active[line & 3];
    if (!sprites || !spriteBytes) {
        return;
    }
    const Tables &t = T();
    int y = 0, rows = 0, zoomYv = 0xFF, x = 0, zoomXv = 0xF;
    const uint8_t anim = s.animCounter;
    const uint32_t tiles = spriteBytes / 128;
    uint32_t mask = 1;
    while (mask < tiles) {
        mask <<= 1;
    }
    mask--;
    const bool animOff = s.mode & 0x08;
    for (int k = 0; k < kMaxPerLine && list[k]; k++) {
        const int n = list[k], ta = 4 * k, tt = 4 * k + 6;
        const uint16_t scb2 = VramAt(static_cast<uint16_t>(0x8000 + n), ta), scb3 = VramAt(static_cast<uint16_t>(0x8200 + n), ta),
                       scb4 = VramAt(static_cast<uint16_t>(0x8400 + n), ta);
        // Sticky columns belong to the same image, even across a tile boundary.
        if (!(scb3 & 0x40) || !group) {
            group = n;
        }
        if (scb3 & 0x40) {
            x = (x + zoomXv + 1) & 0x1FF;
            zoomXv = (scb2 >> 8) & 0xF;
        } else {
            y = 0x200 - (scb3 >> 7);
            rows = scb3 & 0x3F;
            zoomYv = scb2 & 0xFF;
            x = scb4 >> 7;
            zoomXv = (scb2 >> 8) & 0xF;
        }
        // Only where a scenery map is locked: Soldier Select's backdrop is itself an object, and is extended as scenery
        const int tracked =
            monitor && !(preclip::actor[n] && margin::fill.active) ? monitor->mark(n, x, zoomXv, y) : -1;
        const int sline = (line - y) & 0x1FF;
        int zline = sline & 0xFF;
        bool invert = sline & 0x100;
        if (invert) {
            zline ^= 0xFF;
        }
        if ((rows & 0x21) == 0x21 && zline > zoomYv) {
            // (33 to 63 tall, odd, past the end of one zoomed copy: the chip goes on with a second line, 2 * (0x7F - zoom)
            // further on, counted backwards, and reads the tile rows the other way round)
            zline = ~(zline + ((~zoomYv & 0x7F) << 1)) & 0xFF;
            invert = !invert;
        }
        const uint8_t zy = zoomY[zoomYv << 8 | zline];
        int tileRow = zy >> 4, pixelRow = zy & 0xF;
        if (invert) {
            tileRow ^= 0x1F;
            pixelRow ^= 0xF;
        }
        tileRow &= 0x1F;
        const uint16_t lo = VramAt(static_cast<uint16_t>(n * 64 + tileRow * 2), tt);
        const uint16_t attr = VramAt(static_cast<uint16_t>(n * 64 + tileRow * 2 + 1), tt);
        uint32_t tile = lo | static_cast<uint32_t>(attr & 0xF0) << 12;
        if (!animOff) {
            if (attr & 0x08) {
                tile = (tile & ~7u) | (anim & 7);
            } else if (attr & 0x04) {
                tile = (tile & ~3u) | (anim & 3);
            }
        }
        if (tile >= tiles) {
            tile &= mask;
            if (tile >= tiles) {
                continue;
            }
        }
        const uint8_t *data = sprites + static_cast<size_t>(tile) * 128;
        if (attr & 2) {
            pixelRow ^= 0xF;
        }
        const uint16_t base = static_cast<uint16_t>((attr >> 8) << 4);
        auto *piece =
            actors ? actors->mark(n, x, y - kFirstLine, rows, zoomXv, zoomYv, attr >> 8, line - kFirstLine) : nullptr;
        const bool flip = attr & 1;
        int ox = x;
        for (int i = 0; i < 16; i++) {
            if (!t.zoomX[zoomXv][i]) {
                continue;
            }
            const int c = SpritePixel(data, flip ? 15 - i : i, pixelRow);
            if (c) {
                if (piece && ox >= x && ox < x + 16) {
                    piece->shape.ink[line - y][ox - x] = c;
                    piece->paint++;
                }
                if(monitor)monitor->dot(tracked,ox,static_cast<uint16_t>(base|c));
                if (monitor) {
                    const int j = fxedge::slot(((ox + 128) & 511) - 128);
                    if (j >= 0) fxedge::owner[line & 1][j] = tracked < 0 ? n : 0;
                }
                if (soften && (ox & 0x1FF) < kWidth) {
                    softLine.push_back({static_cast<uint16_t>(ox & 0x1FF), static_cast<uint16_t>(group),
                        static_cast<uint16_t>(base | c)});
                }
                buffer[ox & 0x1FF] = static_cast<uint16_t>((base | c) | 0x8000);
                if (owners) {
                    owners[ox & 0x1FF] = static_cast<uint16_t>(n);
                }
            }
            ox++;
        }
    }
}

void NeoVideo::ShowLine(int line, uint32_t *out) {
    const Tables &t = T();
    const uint16_t *pal = s.palette[s.paletteBank];
    uint16_t pix[kWidth];
    const uint16_t *buffer = s.lineBuffer[line & 1];
    if(ms3edge::width()!=320){
        const auto *table=s.shadow?t.shadowed:t.colour;
        const int row=line-kFirstLine;
        if(row>=0 && row<224){
            auto& stream=ms3edge::streams;
            if (ms3edge::extended()) stream.map(row, pal, table);
            for(int sx=-ms3edge::B;sx<320+ms3edge::B;sx++){
                const int x=sx&511;
                const int dot=14+std::clamp(sx,0,319);
                auto rgb=[&](int idx){return table[m_paletteWrites.empty()?pal[idx]:PaletteAt(s.paletteBank,idx,dot)];};
                ms3edge::edge.rgb[row][x]=rgb(buffer[x]?(buffer[x]&0xfff):0xfff);
                if(ms3edge::extended()){
                    for (int i = 0; i < 3; i++) {
                        int p=stream.plane[i][x]&0xfff;
                        if (i == 1) p = margin::Scene::props(stream, row, sx, p);
                        stream.ring[i].index[row][sx + ms3edge::B] = p;
                    }
                    stream.overlay[row][sx+ms3edge::B]=stream.fore[x]!=0;
                }
            }
            if (ms3edge::extended()) {
                auto &moving = ms3edge::trims::current();
                for (int k = 0; k < moving.used; k++) {
                    auto &a = moving.strip[moving.ids[k]];
                    int dy = row - a.y;
                    if (dy != 0) continue;
                    for (int i = 1; i < 16; i++) {
                        int p = a.pal * 16 + i;
                        a.shades[i] = table[m_paletteWrites.empty() ? pal[p] : PaletteAt(s.paletteBank, p, 14 + a.x)] |
                            0xff000000u;
                    }
                }
                fxedge::line(row, line, sprites, uint32_t(spriteBytes / 128), SpritePixel, [&](int idx, int sx) {
                    if (idx & 0x10000) return table[idx & 0xffff]; // A colour given outright (Extra::own)
                    return table[m_paletteWrites.empty() ? pal[idx]
                                                         : PaletteAt(s.paletteBank, idx, 14 + std::clamp(sx, 0, 319))];
                });
                if (margin::fill.active)
                    margin::showLayers(ScreenOf(*this, line), s.mode & 0x08, s.animCounter, [&](int idx, int sx) {
                        return table[m_paletteWrites.empty() ? pal[idx] : PaletteAt(s.paletteBank, idx, 14 + sx)];
                    });
                if (row == 223) {
                    stream.finish();
                    moving.finish(stream);
                }
            }
        }
    }
    // (the scene export's layers: each pixel's palette entry by layer, 0 where the layer has nothing)
    uint16_t spriteIdx[kWidth], fixIdx[kWidth] = {};
    for (int i = 0; i < kWidth; i++) {
        spriteIdx[i] = buffer[i] ? (buffer[i] & 0xFFF) : 0;
        pix[i] = buffer[i] ? (buffer[i] & 0xFFF) : 0xFFF;
    }
    const uint8_t *board = s.useBoardFix ? boardFix : nullptr;
    if (board || fix) {
        const int row = (line >> 3) & 31, py = line & 7;
        const bool banked = !board && fixBytes > 0x20000 && fixBankType;
        int bankOf[34] = {};
        if (banked && fixBankType == 1) {
            int bank = 0, k = 0, yy = 0;
            while (yy < 32) {
                if (s.vram[0x7500 + k] == 0x0200 && (s.vram[0x7580 + k] & 0xFF00) == 0xFF00) {
                    bank = s.vram[0x7580 + k] & 3;
                    bankOf[yy++] = bank;
                }
                bankOf[yy++] = bank;
                k += 2;
            }
        }
        const uint32_t fixMask = (fixBytes ? fixBytes : 0x20000) - 1;
        // The map entry of a column is read during the line: for its left 4 pixels at line pixel 9 + 8 col, for its
        // right 4 at 13 + 8 col
        for (int half = 0; half < kWidth / 4; half++) {
            const int col = half >> 1;
            const uint16_t e = VramAt(static_cast<uint16_t>(0x7000 + col * 32 + row), 9 + 4 * half);
            uint32_t code = e & 0xFFF;
            if (banked) {
                if (fixBankType == 1) {
                    code += 0x1000 * (bankOf[(row - 2) & 31] ^ 3);
                } else if (fixBankType == 3) {
                    code += 0x3000;
                } else {
                    code += 0x1000 * (((s.vram[0x7500 + ((row - 1) & 31) + 32 * (col / 6)] >> (5 - (col % 6)) * 2) & 3) ^ 3);
                }
            }
            const uint8_t *tile = board ? &board[((e & 0xFFF) * 32) & 0x1FFFF] : &fix[(code * 32) & fixMask];
            const uint16_t base = static_cast<uint16_t>((e >> 12) << 4);
            for (int k = (half & 1) * 4; k < (half & 1) * 4 + 4; k++) {
                const int c = FixPixel(tile, k, py);
                if (c) {
                    pix[col * 8 + k] = static_cast<uint16_t>(base | c);
                    fixIdx[col * 8 + k] = static_cast<uint16_t>(base | c);
                }
            }
        }
        if (ms3edge::extended() && line >= kFirstLine && line < kFirstLine + kHeight) {
            margin::readWipe([&](int c) { return VramAt(static_cast<uint16_t>(0x7000 + c * 32 + row), 13 + 8 * c); },
                [&](uint32_t code, int k) {
                    if (banked)
                        code += fixBankType == 1 ? 0x1000 * (bankOf[(row - 2) & 31] ^ 3)
                            : fixBankType == 3   ? 0x3000
                                                 : 0x1000 * (((s.vram[0x7500 + ((row - 1) & 31)] >> 8) & 3) ^ 3);
                    return FixPixel(
                        board ? &board[((code & 0xFFF) * 32) & 0x1FFFF] : &fix[(code * 32) & fixMask], k, py);
                });
        }
    }
    const uint32_t *colours = s.shadow ? t.shadowed : t.colour;
    if (ms3edge::extended() && line >= kFirstLine && line < kFirstLine + kHeight) {
        const int frow = (line >> 3) & 31;
        margin::showText(
            line - kFirstLine, fixIdx,
            [&](int c) { return VramAt(static_cast<uint16_t>(0x7000 + c * 32 + frow), 13 + 8 * c); },
            [&](uint16_t idx, int x) {
                return colours[m_paletteWrites.empty() ? pal[idx] : PaletteAt(s.paletteBank, idx, 14 + x)] |
                    0xFF000000u;
            });
    }
    if (!m_paletteWrites.empty()) {
        for (int x = 0; x < kWidth; x++) {
            out[x] = colours[PaletteAt(s.paletteBank, pix[x], 14 + x)];
        }
    } else {
        for (int x = 0; x < kWidth; x++) {
            out[x] = colours[pal[pix[x]]];
        }
    }
    // The layers by themselves (alpha 0xFF where the layer has a pixel), and the backdrop's colour
    const int row = line - kFirstLine;
    if (row >= 0 && row < kHeight && sceneSprites.size() == static_cast<size_t>(kWidth) * kHeight) {
        const bool late = !m_paletteWrites.empty();
        const auto colourOf = [&](int idx, int x) { return (late ? colours[PaletteAt(s.paletteBank, idx, 14 + x)] : colours[pal[idx]]) | 0xFF000000u; };
        for (int x = 0; x < kWidth; x++) {
            sceneSprites[static_cast<size_t>(row) * kWidth + x] = spriteIdx[x] ? colourOf(spriteIdx[x], x) : 0;
            sceneFix[static_cast<size_t>(row) * kWidth + x] = fixIdx[x] ? colourOf(fixIdx[x], x) : 0;
        }
        sceneBackdrop = colourOf(0xFFF, 0) & 0xFFFFFFu;
    }
    if (softEdges && ms3edge::width() == kWidth) {
        CaptureSoftRow(line, colours);
    }
    if (row >= 0 && row < kHeight && spriteOwners.size() == static_cast<size_t>(kWidth) * kHeight) {
        std::memcpy(&spriteOwners[static_cast<size_t>(row) * kWidth], m_ownerBuffer[line & 1], kWidth * sizeof(uint16_t));
    }
}

void NeoVideo::LineEnd(int line, uint32_t *picture, bool draw) {
    if (fps60::on && !slugRedraw) fps60::line(line, &s, preclip::total, false);
    if (draw && line >= kFirstLine && line < kFirstLine + kHeight) {
        ShowLine(line, &picture[(line - kFirstLine) * kWidth]);
        FinishSoftPicture(line, picture);
    }
    const int next = (line + 1) % kLines, after = (line + 2) % kLines;
    if (next >= kFirstLine && next < kFirstLine + kHeight) {
        DrawSprites(next);
    }
    if (after >= kFirstLine && after < kFirstLine + kHeight) {
        FindSprites(after);
    }
}

void NeoVideo::FrameEnd() {
    // (the auto-animation counter, at the line counter's bit 8 rise, as the LSPC2 is (the MiSTer core's autoanim.v): an
    // 8-bit timer counting up, the count going on at 0xFF and the timer back to the speed's complement, so a speed of n
    // is n + 1 frames a step. It counts whether auto-animation is on or not (the mode's bit 3 keeps only the tiles from
    // it), and a watchdog reset leaves it be; a game that reads 3C0006 gets the count, KOF '97's random numbers among them)
    if (s.animTimer == 0xFF) {
        s.animTimer = static_cast<uint8_t>(~(s.mode >> 8));
        s.animCounter++;
    } else {
        s.animTimer++;
    }
}

void NeoVideo::Serialize(Archive &ar) {
    ar.Pod(s);
    if (!ar.Saving()) {
        m_softNextRow = -1;
        m_writes.clear();
        m_paletteWrites.clear();
        m_lineStamp++;
        m_lastRegister = m_lastWrite = m_lastLine = -1;
        fps60::lost();
        // SLUG_DEMO (a loaded state may be a game where a demo was, or the other way round: the program follows at
        // once)
        if (ms3edge::width() != 320 && ms3edge::extended() && !slugRedraw && !std::getenv("MS3_ROMFILL_OFF")) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
            auto &board = *reinterpret_cast<NeoGeo *>(reinterpret_cast<char *>(this) - offsetof(NeoGeo, video));
#pragma clang diagnostic pop
            margin::reach::mode(board.program, board.ram.data());
        }
    }
}

} // namespace neogecomp

#include "normal/compose.h"
#include "../margin/warm.inc"

// The drawing's own memory from one picture to the next, in the same order in both copies of this file
namespace neogecomp {
int near60(fps60::Place *o) {
    int n = 0;
    auto &t = ms3edge::streams;
    // Not `index` and `overlay`: every line writes its own before anything reads them
    for (auto &r : t.ring) {
        char *a = reinterpret_cast<char *>(&r), *i = reinterpret_cast<char *>(r.index),
             *b = reinterpret_cast<char *>(r.tail);
        o[n++] = {a, size_t(i - a)};
        o[n++] = {b, size_t(a + sizeof r - b)};
    }
    o[n++] = {&t.extra, sizeof t.extra};
    o[n++] = {&t.active, sizeof t.active};
    o[n++] = {&margin::memory, sizeof margin::memory};
    o[n++] = {ms4::airship::own, sizeof ms4::airship::own};
    o[n++] = {&ms4::airship::last, sizeof ms4::airship::last};
    o[n++] = {&margin::Scene::shown60, sizeof margin::Scene::shown60};
    o[n++] = {&margin::Scene::open60, sizeof margin::Scene::open60};
    return n;
}

// The map layers hold lists of their own: never copied byte by byte
void *fill60() { return &margin::fill; }

void wide60(const uint32_t *in, std::vector<uint32_t> &out) {
    if (ms3edge::width() != 320)
        ms3edge::compose(in, out);
    else
        out.assign(in, in + 320 * 224);
}

fps60::Place ring60(uint64_t **t) {
    *t = &preclip::total;
    return {preclip::ring, sizeof preclip::ring};
}
} // namespace neogecomp
