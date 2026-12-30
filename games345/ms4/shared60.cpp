// From neogecomp by Tommy McLeroy (GPL-3.0). Modified by deaconblue5 for GunRun, December 2026.
#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <functional>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <unordered_map>
#include <utility>
#include <vector>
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

#define private public
#define thread_local
static uint64_t sprites60, palettes60; // They go up when the sprites or the colours change
#define neogecomp neogecomp60
#define ms3edge ms3edge60
#define margin margin60
#define preclip preclip60
#define fxedge fxedge60
#define ms4 ms460
#define ms5 ms560
#define leavers leavers60
#include "neogeo.h"
#include "sixty/line.h"
#include "margin/reach.h"
#include "../margin/dips.h"
#include "margin/leavers.inc"
// SPDX-License-Identifier: GPL-3.0-only
// Copyright (C) 2026 Tommy McLeroy. Part of neogecomp.
// The line renderer and its timing are from vornoff's Neo Geo Launcher (MIT): see neogeo_video.h.
#include "neogeo_video.h"
#include "neogeo.h"
#include <cstddef>

#include "../runtime/state.h"

#include <algorithm>

namespace neogecomp {
extern NeoGeo *slugRedraw; // neogeo.cpp: Redraw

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
    if (m_paletteWrites.size() < 1024) {
        m_paletteWrites.push_back({static_cast<uint16_t>(index), s.palette[bank][index], static_cast<uint8_t>(bank), pixel});
        m_paletteStamp[bank][index] = m_lineStamp;
    }
    palettes60++;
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
// Interpolated preclip columns have a synthetic priority and no reliable
// hardware sticky-chain identity. Preserve their exact final composite and
// the neighboring contour instead of giving them an incorrect layer order.
// All of this storage belongs to the interpolation renderer, never save state.
static std::array<uint8_t, NeoVideo::kWidth * NeoVideo::kHeight> softGuard;
static bool softGuardUsed;
static std::vector<uint32_t> softGuardRaw;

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
    if (monitor) {
        const auto screen = ScreenOf(*this, line);
        if (line == kFirstLine && !slugRedraw) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
            const auto *owner =
                reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video));
#pragma clang diagnostic pop
            leavers::picture(*owner, s);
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
    } else {
        const auto screen = ScreenOf(*this, line);
        fxedge::npre = preclip::resolve(screen.frame, line, screen.v, fxedge::pre, margin::Scene::neverShown);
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
    const bool soften = softEdges;
    int group = 0;
    if (soften && line == kFirstLine) {
        softGuard.fill(0);
        softGuardUsed = false;
    }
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
    int pre60 = 0;
    const auto inside60 = [&](int to) {
        for (; pre60 < fxedge::npre && fxedge::pre[pre60].priority <= to; pre60++) {
            const auto &e = fxedge::pre[pre60];
            const int row = (line - e.y) & 511;
            if (e.x + 16 <= 8 || e.x >= 312 || row >= 16 * e.rows) continue;
            const uint16_t *cell = e.words + 2 * (row >> 4);
            const int attr = cell[1];
            const uint32_t tile = cell[0] | ((attr & 0xf0) << 12);
            if (tile >= tiles) continue;
            for (int i = std::max(0, 8 - e.x); i < 16 && e.x + i < 312; i++)
                if (const int ink = SpritePixel(
                        sprites + 128 * size_t(tile), (attr & 1) ? 15 - i : i, (row & 15) ^ ((attr & 2) ? 15 : 0))) {
                    buffer[e.x + i] = uint16_t(((attr >> 8) << 4) + ink) | 0x8000;
                    if (soften) {
                        softGuardUsed = true;
                        for (int yy = std::max(0, line - kFirstLine - 1); yy <= std::min(kHeight - 1, line - kFirstLine + 1); ++yy)
                            for (int xx = e.x + i - 1; xx <= e.x + i + 1; ++xx)
                                softGuard[size_t(yy) * kWidth + xx] = 1;
                    }
                }
        }
    };
    for (int k = 0; k < kMaxPerLine && list[k]; k++) {
        const int n = list[k], ta = 4 * k, tt = 4 * k + 6;
        inside60(n);
        const uint16_t scb2 = VramAt(static_cast<uint16_t>(0x8000 + n), ta), scb3 = VramAt(static_cast<uint16_t>(0x8200 + n), ta),
                       scb4 = VramAt(static_cast<uint16_t>(0x8400 + n), ta);
        if (!(scb3 & 0x40) || !group) group = n;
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
        uint8_t ink60[16];
        if (!margin::inks60(data, pixelRow, ink60)) continue;
        for (int i = 0; i < 16; i++) {
            if (!t.zoomX[zoomXv][i]) {
                continue;
            }
            const int c = ink60[flip ? 15 - i : i];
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
                if (soften && (ox & 0x1FF) < kWidth)
                    softLine.push_back({static_cast<uint16_t>(ox & 0x1FF), static_cast<uint16_t>(group),
                        static_cast<uint16_t>(base | c)});
                buffer[ox & 0x1FF] = static_cast<uint16_t>((base | c) | 0x8000);
                if (owners) {
                    owners[ox & 0x1FF] = static_cast<uint16_t>(n);
                }
            }
            ox++;
        }
    }
    inside60(999);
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
            if (ms3edge::extended())
                for (const auto &[from, to, n] : {std::array{512 - ms3edge::B, 0, int(ms3edge::B)},
                         std::array{0, int(ms3edge::B), 320 + ms3edge::B}}) {
                    for (int i = 0; i < 3; i++) {
                        const uint16_t *a = stream.plane[i] + from;
                        uint32_t *b = stream.ring[i].index[row] + to;
                        for (int k = 0; k < n; k++) b[k] = a[k] & 0xfff;
                    }
                    const uint16_t *a = stream.fore + from;
                    bool *b = stream.overlay[row] + to;
                    for (int k = 0; k < n; k++) b[k] = a[k] != 0;
                }
            for(int sx=-ms3edge::B;sx<320+ms3edge::B;sx++){
                if (sx == 24 && row != 223) sx = 296; // The last line: a page's colour is read in its middle
                const int x=sx&511;
                const int dot=14+std::clamp(sx,0,319);
                auto rgb=[&](int idx){return table[m_paletteWrites.empty()?pal[idx]:PaletteAt(s.paletteBank,idx,dot)];};
                ms3edge::edge.rgb[row][x]=rgb(buffer[x]?(buffer[x]&0xfff):0xfff);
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
    if (row == 0) ms3edge::edge.soft.Clear();
    if (softEdges) CaptureSoftRow(line, colours, ms3edge::width());
    if (row >= 0 && row < kHeight && spriteOwners.size() == static_cast<size_t>(kWidth) * kHeight) {
        std::memcpy(&spriteOwners[static_cast<size_t>(row) * kWidth], m_ownerBuffer[line & 1], kWidth * sizeof(uint16_t));
    }
}

void NeoVideo::LineEnd(int line, uint32_t *picture, bool draw) {
    if (draw && line >= kFirstLine && line < kFirstLine + kHeight) {
        ShowLine(line, &picture[(line - kFirstLine) * kWidth]);
        const bool preserve = softEdges && ms3edge::width() == kWidth && softGuardUsed &&
            line == kFirstLine + kHeight - 1 && m_softNextRow == kHeight;
        if (preserve) softGuardRaw.assign(picture, picture + kWidth * kHeight);
        FinishSoftPicture(line, picture, &ms3edge::edge.soft);
        if (softEdges && softGuardUsed && line == kFirstLine + kHeight - 1 &&
            ms3edge::edge.soft.Ready(ms3edge::width())) {
            auto &wide = ms3edge::edge.soft;
            const int pad = (wide.width - kWidth) / 2;
            for (size_t i = 0; i < softGuard.size(); ++i) {
                if (softGuard[i]) {
                    wide.fix[(i / kWidth) * wide.width + i % kWidth + pad] = 1;
                }
            }
        }
        if (preserve)
            for (size_t i = 0; i < softGuard.size(); ++i)
                if (softGuard[i]) picture[i] = softGuardRaw[i];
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
    }
}

} // namespace neogecomp

#include "sixty/compose.h"

namespace ms3edge {
static void publish(Streams &) {}

static int right(Ring &, int, int) { return 0; }
} // namespace ms3edge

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

#undef private
#undef thread_local

// 60fps (experimental) for 4 and 5: a picture halfway between two of the game's, drawn by this second copy of its
// drawing. Nothing the game uses is written here.
namespace neogecomp {
NeoGeo *slugRedraw = nullptr;
}

namespace fps60 {
using namespace neogecomp;
#ifdef TEST60
int on = std::getenv("FPS60") ? std::atoi(std::getenv("FPS60")) : 0;
#else
int on = 0;
#endif
struct Note {
    uint8_t kind, bank;
    int16_t line;
    int pixel;
    uint32_t address;
    uint16_t value, mask;
};

struct Line {
    uint64_t total;
    size_t log;
    uint8_t bank, shadow, boardFix;
};

struct Kept {
    NeoVideo::State s;
    std::vector<Note> log;
    Line lines[NeoVideo::kLines];
    std::vector<uint8_t> ram, mem, left;
    std::vector<uint32_t> picture;
    const NeoGeo *board = nullptr;
    uint64_t frame = 0;
    int run = 0;
    bool ram_ = false;
    bool softEdges = false; // Immutable per worker request, not emulated state.
    // The sprites' places and tiles near the top of the picture
    uint16_t mid[2][381];
    std::vector<uint16_t> tiles;
    std::unique_ptr<margin::Fill> fill;
    uint64_t midTotal = 0;
};

// Same layout in both copies of the file; rgb is made anew for each picture
static void copyfill(margin::Fill &a, const margin::Fill &b) {
    a.title = b.title;
    a.panel = b.panel;
    a.page = b.page;
    a.select = b.select;
    a.end = b.end;
    a.objectsFirst = b.objectsFirst;
    a.dark[0] = b.dark[0];
    a.dark[1] = b.dark[1];
    a.whole = b.whole;
    a.n = b.n;
    a.active = b.active;
    a.L = b.L;
    std::memcpy(a.sway, b.sway, sizeof a.sway);
}

static_assert(offsetof(margin::Fill, sway) + sizeof(int) * margin::kL * 256 <= sizeof(margin::Fill));
// So many pictures are written down before the first halfway one: a column drawn may have been handed in 8 pictures ago
// (preclip)
constexpr int kKnown = 10;
static Kept kept[2];
static int at, contiguous;
static bool open_ = false;
static uint64_t asked = ~0ull; // Last frame requested by the presentation cache
static bool visualModeKnown, visualMode;

static Kept &now() { return kept[at]; }

static Kept &before() { return kept[at ^ 1]; }

// x, y: its place on the screen, y up
struct Drawing {
    uint32_t obj;
    uint64_t order;
    int x, y;
};

// By the entry's address
static Drawing drawn[0x4000];
static uint64_t orders;
static Drawing of[8192]; // whose column each of the ring is
static uint64_t seen;

void made(uint32_t e, uint32_t obj, uint32_t d0, uint32_t d7) {
    drawn[(e & 0xffff) >> 2] = {obj & 0xffffff, ++orders, int16_t(d0) >> 6, int(d7 >> 23)};
}

// Columns that are just out of the wide picture: the game's own ring does not take them, half a step back they may be
// in it. Here they stand between the others where the game came to them: a place in this copy's ring = the game's + how
// many of these before.
static void fillcolumn(
    preclip::Column &column, bool flipped, unsigned attr, const uint8_t *data) { // As preclip::observe has it
    for (int i = 0; i < column.h; i++) {
        const int k = flipped ? column.h - 1 - i : i;
#if MARGIN_GAME == 5
        column.attrs[i] = uint16_t(((data[4 * k] << 8 | data[4 * k + 1]) + (attr & 0xff00)) ^ (attr & 0xff));
        column.tiles[i] = uint16_t(data[4 * k + 2] << 8 | data[4 * k + 3]);
#else
        column.tiles[i] = uint16_t(data[2 * k] << 8 | data[2 * k + 1]);
#endif
    }
}

static struct Far {
    uint64_t at;
    preclip::Column c;
} fars[1024];

static uint64_t outs, outseen;

void tag(uint64_t total, uint32_t e) { of[(total + outs) & 8191] = drawn[(e & 0xffff) >> 2]; }

void out(uint64_t total, uint32_t e, uint64_t frame, bool down, bool flipped, int slot, int x, int y, int h,
    unsigned attr, const uint8_t *data) {
    if (outs - outseen >= 1024) return;
    of[(total + outs) & 8191] = drawn[(e & 0xffff) >> 2];
    auto &away = fars[outs++ & 1023];
    away.at = total;
    auto &c = away.c;
    c.frame = frame;
    c.slot = slot;
    c.x = x;
    c.y = y;
    c.h = h;
    c.attr = uint16_t(attr);
    c.clipped = true;
    c.down = down;
    c.tick = 0;
    c.key = 0;
    c.nth = 0;
    fillcolumn(c, flipped, attr, data);
}

// The second copy draws on a thread of its own, one line behind the game, from the line `top` on: by then the game has
// put this picture's sprites in place, as the last 16 pictures had it (in Mission 1 it is still at it some way down the
// screen). It works only between there and end(): end() waits for it no longer than the frame's time allows, then has
// it stop at its next line. So nothing of the game's is ever read while it may change.
#ifdef TEST60
static bool drawing = false;

static void PROFILE() {}
#else
static void PROFILE() {}
#endif
constexpr int kMarks[] = {20, 32, 48, 64, 96, 128};
static int top = 20, settled, settle[16];
static uint16_t atMark[2][381];
static std::vector<uint16_t> tilesAtMark;

struct Worker {
    std::mutex m;
    std::condition_variable c;
    std::function<void()> job;
    bool busy = false;
    std::atomic<bool> done{true};
    std::atomic<int> ready{-1};
    std::atomic<bool> stop{false};

    Worker() {
        std::thread([this] {
            PROFILE();
            for (;;) {
                std::unique_lock<std::mutex> l(m);
                c.wait(l, [&] { return busy; });
                auto f = std::move(job);
                busy = false;
                l.unlock();
                f();
                done.store(true, std::memory_order_release);
            }
        }).detach();
    }

    void post(std::function<void()> f) {
        done.store(false);
        {
            std::lock_guard<std::mutex> l(m);
            job = std::move(f);
            busy = true;
        }
        c.notify_one();
    }

    void wait() {
        while (!done.load(std::memory_order_acquire)) std::this_thread::yield();
    }
};

static void halt();

// Never taken down: it may be asleep when the program ends
static Worker &worker() {
    static Worker *w = [] {
        auto *n = new Worker;
        std::atexit([] { halt(); });
        return n;
    }();
    return *w;
}

// The worker has this picture; more writes than are kept; the sprites changed after `top`
static bool live = false, over = false, changed = false;
static bool have;

static void halt() {
    if (live) {
        worker().stop = true;
        worker().wait();
        live = false;
        have = false;
    }
}

static bool room() {
    auto &l = now().log;
    if (l.size() < l.capacity()) return true;
    over = true;
    return false;
}

void reg(int line, uint32_t address, uint16_t value, int pixel) {
    if (open_ && room()) now().log.push_back({0, 0, int16_t(line), pixel, address, value, 0});
}

void pal(int line, uint32_t address, uint16_t value, uint16_t mask, int pixel) {
    if (open_ && room()) now().log.push_back({1, uint8_t(line >> 16), int16_t(line), pixel, address, value, mask});
}

void ram(const uint8_t *r) {
    if (open_) {
        now().ram.assign(r, r + 65536);
        now().ram_ = true;
    }
}

void left(const std::vector<uint8_t> &v) {
    if (open_) now().left = v;
}

static void begun();
static void columns();

void line(int l, const void *state, uint64_t total, bool) {
    if (!open_) return;
    total += outs;
    const auto &s = *static_cast<const NeoVideo::State *>(state);
    Kept &kept = now();
    kept.lines[l] = {total, kept.log.size(), s.paletteBank, s.shadow, s.useBoardFix};
    if (std::find(std::begin(kMarks), std::end(kMarks), l) != std::end(kMarks)) {
        if (l == kMarks[0] || std::memcmp(atMark[0], s.vram + 0x8200, sizeof atMark[0]) ||
            std::memcmp(atMark[1], s.vram + 0x8400, sizeof atMark[1]) ||
            std::memcmp(tilesAtMark.data(), s.vram, 381 * 128)) {
            settled = l;
            std::memcpy(atMark[0], s.vram + 0x8200, sizeof atMark[0]);
            std::memcpy(atMark[1], s.vram + 0x8400, sizeof atMark[1]);
            tilesAtMark.assign(s.vram, s.vram + 381 * 64);
        }
        if (l == top) {
            std::memcpy(kept.mid, atMark, sizeof kept.mid);
            kept.tiles = tilesAtMark;
            kept.midTotal = total;
            begun();
        }
        if (l == 128) {
            changed = settled > top;
            settle[kept.frame & 15] = settled;
        }
    }
    if (live) {
        columns();
        worker().ready.store(l, std::memory_order_release);
    }
}

// frames nobody sees, slug::Unseen: the game is put back after them, nothing is lost
static bool unseen = false;
static int unseenOn;

void lost() {
    if (unseen) return;
    halt();
    open_ = false;
    contiguous = 0;
    seen = 0;
    outseen = outs;
}

// The columns the game has submitted since, into this copy's longer ring
static void columns() {
    uint64_t *t;
    const auto r = gamering60(&t);
    const auto *from = static_cast<const preclip::Column *>(r.at);
    if (*t < seen) seen = 0, outseen = outs;
    if (*t > 2048 && seen < *t - 2048) seen = *t - 2048;
    for (;; seen++) {
        for (; outseen < outs && fars[outseen & 1023].at <= seen; outseen++)
            preclip::ring[(seen + outseen) & 8191] = fars[outseen & 1023].c;
        if (seen >= *t) break;
        preclip::ring[(seen + outseen) & 8191] = from[seen & 2047];
    }
}

// The game's own drawing's memory: asked for on its thread
static Place place60[24];
static int places60;

static double ms() {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// The late guard: a halfway picture is shown only if it is ready well before the frame's time is up (59.185606 a
// second); none is tried while the game runs faster than that (fast forward, catching up), and few while they keep
// coming late.
static double began, due, gap, gap0, copying, whole, waited, widening;
static long late60;
static int missed;
static uint64_t upto;
// tests: as if the drawing took that much longer
static const int slow = std::getenv("FPS60_SLOW") ? std::atoi(std::getenv("FPS60_SLOW")) : 0;
#ifdef TEST60
static const int guard = std::getenv("FPS60_GUARD") ? 1 : 0;
#else
static const int guard = std::getenv("FPS60_NOGUARD") ? 0 : 1; // tests: every halfway picture, however late
#endif
// counted from when this picture should have begun: a late one has the less time, and is no reason to leave it out
constexpr double kFrame = 1000 / 59.185606;

static double limit() { return guard ? due + kFrame - 2.5 : 1e300; }

// After misses in a row a few are left out, so that a slow machine is spared most of them, but never so many that one
// busy moment costs more than itself
void begin(const void *board, const void *state, size_t size, uint64_t frame) {
    if (size != sizeof(NeoVideo::State)) abort();
    halt();
    have = false;
    {
        const double t = ms();
        gap0 = gap;
        gap = t - began;
        began = t;
        due += kFrame;
        if (due > t || t - due > kFrame) due = t;
        due += (t - due) * 0.1;
    }

    struct Took {
        double a = ms();

        ~Took() { copying += ms() - a; }
    } took;

    columns();
    at ^= 1;
    Kept &kept = now();
    contiguous = contiguous && before().frame + 1 == frame ? contiguous + 1 : 1;
    kept.board = static_cast<const NeoGeo *>(board);
    kept.softEdges = kept.board->video.softEdges;
    if (visualModeKnown && visualMode != kept.softEdges) {
        // Old delayed/halfway frames belong to a different presentation mode.
        // Prime the delay with the new real picture before showing either again.
        asked = ~0ull;
        contiguous = 1;
    }
    visualMode = kept.softEdges;
    visualModeKnown = true;
    kept.frame = frame;
    kept.log.clear();
    kept.log.reserve(65536);
    kept.left.clear();
    over = changed = false;
    top = std::max(kMarks[0], *std::max_element(std::begin(settle), std::end(settle)));
    kept.ram_ = false;
    std::memcpy(&kept.s, state, size);
    Place *p = place60;
    const int n = places60 = game60(p);
    size_t all = 0;
    for (int i = 0; i < n; i++) all += p[i].size;
    kept.mem.resize(all);
    char *q = reinterpret_cast<char *>(kept.mem.data());
    for (int i = 0; i < n; i++) {
        if (p[i].at) std::memcpy(q, p[i].at, p[i].size);
        q += p[i].size;
    }
    if (!kept.fill) kept.fill = std::make_unique<margin::Fill>();
    copyfill(*kept.fill, *static_cast<const margin::Fill *>(gamefill60()));
    open_ = true;
}

static NeoVideo *chip;
static NeoGeo *alias;
static int16_t dx[381], dy[381]; // How far each slot is moved (halfway pictures; y as the chip has it, up)
// A strip of scenery that has left the old picture is used again at the other side at once. Half a step back it is
// still needed at the side it left, and not yet at the other: the slot then shows what it had in the picture before.
static bool back[381], anyback;
static std::vector<std::pair<uint32_t, preclip::Column>> put; // The ring's columns moved, as they were
#include "sixty/move.inc"

static uint16_t moved(uint32_t a, uint16_t v) {
    if (anyback) {
        if (a < 381 * 64 && back[a >> 6]) return before().tiles[a];
        if (a >= 0x8200 && a < 0x8200 + 381 && back[a - 0x8200]) v = before().mid[0][a - 0x8200];
        if (a >= 0x8400 && a < 0x8400 + 381 && back[a - 0x8400]) v = before().mid[1][a - 0x8400];
    }
    if (a >= 0x8200 && a < 0x8200 + 381 && dy[a - 0x8200])
        return uint16_t((v & 127) | (((v >> 7) + dy[a - 0x8200]) & 511) << 7);
    if (a >= 0x8400 && a < 0x8400 + 381 && dx[a - 0x8400])
        return uint16_t((v & 127) | (((v >> 7) + dx[a - 0x8400]) & 511) << 7);
    return v;
}
#ifdef TEST60
static double parts[8], partat;
static long redraws;

static void PART(int i) {
    const double t = ms();
    if (i)
        parts[i] += t - partat;
    else
        redraws++;
    partat = t;
}
#else
#define PART(i) ((void)0)
#endif
static bool redraw(Kept &kept, const std::vector<uint8_t> &ram, std::vector<uint32_t> &picture,
    std::vector<uint32_t> &wide, bool follow = false) {
    const NeoGeo &board = *kept.board;
    PART(0);
    sprites60++;
    palettes60++;
    if (!chip) {
        // The layers by themselves: nobody asks this copy for them
        chip = new NeoVideo;
        chip->sceneSprites.clear();
        alias = static_cast<NeoGeo *>(::operator new(sizeof(NeoGeo), std::align_val_t(64)));
        std::memset(static_cast<void *>(alias), 0, sizeof(NeoGeo));
        new (&alias->ram) std::vector<uint8_t>(65536);
    }
    chip->softEdges = kept.softEdges;
    chip->m_softNextRow = -1;
    if (chip->softEdges) {
        chip->sceneSprites.resize(NeoVideo::kWidth * NeoVideo::kHeight);
        chip->sceneFix.resize(NeoVideo::kWidth * NeoVideo::kHeight);
    } else {
        chip->sceneSprites.clear();
        chip->sceneFix.clear();
    }
    // The game's own program, read only
    std::memcpy(static_cast<void *>(&alias->program), static_cast<const void *>(&board.program), sizeof board.program);
    alias->ram = ram;
    alias->frame = kept.frame;
    chip->sprites = board.video.sprites;
    chip->spriteBytes = board.video.spriteBytes;
    chip->fix = board.video.fix;
    chip->fixBytes = board.video.fixBytes;
    chip->boardFix = board.video.boardFix;
    if (std::memcmp(chip->zoomY, board.video.zoomY, sizeof chip->zoomY))
        std::memcpy(chip->zoomY, board.video.zoomY, sizeof chip->zoomY);
    chip->fixBankType = board.video.fixBankType;
    chip->s = kept.s;
    chip->m_writes.clear();
    chip->m_paletteWrites.clear();
    chip->m_lineStamp++;
    chip->m_lastRegister = chip->m_lastWrite = chip->m_lastLine = -1;
    for (int n = 1; n < 381; n++) {
        for (int a : {0x8200, 0x8400}) chip->s.vram[a + n] = moved(a + n, chip->s.vram[a + n]);
        if (anyback && back[n]) std::memcpy(&chip->s.vram[64 * n], &before().tiles[64 * n], 128);
    }
    Place p[24];
    const int n = neogecomp::near60(p);
    if (n != places60) abort();
    const Place *g = place60;
    const char *q = reinterpret_cast<const char *>(kept.mem.data());
    for (int i = 0; i < n; i++) {
        if (g[i].at && p[i].at) {
            if (p[i].size != g[i].size) abort();
            std::memcpy(p[i].at, q, p[i].size);
        }
        q += g[i].size;
    }
    leavers::take(kept.left);
    PART(1);
    copyfill(margin::fill, *kept.fill);
    PART(2);

    struct Mine {
        Mine() { slugRedraw = alias; }

        ~Mine() { slugRedraw = nullptr; }
    } mine;

    picture.resize(320 * 224);
    size_t w = 0;
    Worker &f = worker();
    for (int l = 0; l < NeoVideo::kBlankLine; l++) {
        if (follow) {
            while (f.ready.load(std::memory_order_acquire) < l) {
                if (f.stop) return false;
                std::this_thread::yield();
            }
            if (f.stop) return false;
            // tests: three of four stopped somewhere
            static const bool cut = std::getenv("FPS60_CUT");
            if (cut && (uint32_t(kept.frame) * 2654435761u >> 30) &&
                l == 40 + int((uint32_t(kept.frame) * 2654435761u >> 8) % 200))
                return false;
            if (slow)
                for (const double t = ms(); ms() - t < slow / double(NeoVideo::kBlankLine);) {
                }
        }
        const size_t logged = follow ? kept.lines[l].log : kept.log.size();
        const Note *notes = kept.log.data();
        chip->s.line = l;
        chip->LineBegin();
        for (; w < logged && notes[w].line <= l; w++) {
            const Note &e = notes[w];
            if (e.kind) {
                chip->s.paletteBank = e.bank;
                chip->WritePalette(e.address, e.value, e.mask, e.pixel);
            } else {
                if ((e.address & 0xE) == 2) sprites60++;
                chip->WriteRegister(
                    e.address, (e.address & 0xE) == 2 ? moved(chip->s.vramAddress, e.value) : e.value, e.pixel);
            }
        }
        chip->s.paletteBank = kept.lines[l].bank;
        chip->s.shadow = kept.lines[l].shadow;
        chip->s.useBoardFix = kept.lines[l].boardFix;
        preclip::total = kept.lines[l].total;
        PART(3);
        chip->LineEnd(l, picture.data(), true);
        PART(l == NeoVideo::kFirstLine ? 4 : l < NeoVideo::kFirstLine ? 5 : 6);
    }
    // What follows can not be stopped; less each time, or one slow moment would end it for good
    const double t0 = ms();
    if (follow && t0 + widening > limit()) {
        widening *= 0.7;
        return false;
    }
    if (ms3edge::width() != 320)
        ms3edge::compose(picture.data(), wide);
    else
        wide = picture;
    {
        const double u = ms() - t0;
        widening = u > widening ? std::min(u, 17.0) : widening * 0.95 + u * 0.05;
    }
    PART(7);
    return true;
}

// The game's own, widened by its own copy
static void wideof(const uint32_t *in, std::vector<uint32_t> &out) { gamewide60(in, out); }

static bool ready60;
static double took;
static std::vector<uint32_t> half, halfWide;
static long pictures;
static double spent, longest;
#ifdef TEST60
// What the last one was made with, for test.inc
static int16_t dxT[381], dyT[381];
static bool backT[381];
#endif
static bool make(bool follow) {
    if (!plan()) return false;
    std::vector<uint8_t> r = now().ram;
    places(r);
    move();
    leavers::halfway = true;
    const bool all = redraw(now(), r, half, halfWide, follow);
    leavers::halfway = false;
    unmove();
    if (!all) why = "no time";
#ifdef TEST60
    std::memcpy(dxT, dx, sizeof dx);
    std::memcpy(dyT, dy, sizeof dy);
    std::memcpy(backT, back, sizeof back);
#endif
    std::memset(dx, 0, sizeof dx);
    std::memset(dy, 0, sizeof dy);
    std::memset(back, 0, sizeof back);
    anyback = false;
    return all;
}

// Its memory is that thread's: every drawing is made there
static void sync(std::function<void()> f) {
    worker().stop = false;
    worker().post(std::move(f));
    worker().wait();
}
#ifdef TEST60
#include "test.inc" // The tests' own, not in this tree
#else
static void test(bool) {}

static void note() {}

static void each() {}
#endif
// Nothing moved from one picture to the next: the game moves its drawings every second picture, and in the one between
// them often only colours change (a flash), so the pictures themselves need not be the same
static bool still(const Kept &a, const Kept &b) {
    if (a.tiles.empty() || b.tiles.empty()) return false;
    for (int s = 1; s < 381; s++) {
        const int h = b.mid[0][s] & 63;
        if (!h && !(a.mid[0][s] & 63)) continue;
        if (a.mid[0][s] != b.mid[0][s] || a.mid[1][s] != b.mid[1][s] ||
            std::memcmp(&a.tiles[64 * s], &b.tiles[64 * s], 4 * std::min(32, h)))
            return false;
    }
    return true;
}

static void begun() { // The sprites of this picture are known: is a halfway one wanted, and may it be tried
    Kept &kept = now();
    kept.run = contiguous > 1 && still(before(), kept) ? before().run + 1 : 1;
    static uint64_t tries = 0;
    if (on != 2 || lagOption() || !ready60 || !kept.ram_ || before().run < 2 || kept.run != 1 || contiguous < kKnown)
        return;
    // tests: three of four left out
    static const bool some = std::getenv("FPS60_SOME");
    if (some && (uint32_t(kept.frame) * 2654435761u >> 30)) return;
    if (guard && (gap + gap0 <= 26 || (missed >= 8 && ++tries % (missed < 16 ? 2 : missed < 32 ? 4 : 8)))) {
        late60++;
        why = "not tried";
        return;
    }
    have = false;
    columns();
    upto = seen + outseen;
    Worker &w = worker();
    w.stop = false;
    w.ready = -1;
    live = true;
    w.post([] {
        const double t = ms();
        have = make(true);
        took = ms() - t;
    });
}

// The halfway picture is waited for, no longer than there is time: after the game's own picture has been widened, so
// that both are done side by side (tests: at once)
static void finish() {
    if (!live) return;
    const double t = ms(), l = limit();
    while (!worker().done.load(std::memory_order_acquire)) {
        if (ms() > l) worker().stop = true;
        std::this_thread::yield();
    }
    worker().wait();
    live = false;
    waited += ms() - t;
    if (have && (changed || over)) {
        have = false;
        why = "the sprites changed while shown";
    }
    if (have) {
        pictures++;
        spent += took;
        longest = std::max(longest, took);
        missed = 0;
    } else if (why == "no time") {
        late60++;
        missed++;
    }
}

void end(const uint32_t *picture) {
    if (!open_) return;
    whole += ms() - began;
    const bool tried = live;
#ifdef TEST60
    finish();
#endif
    columns();
    Kept &kept = now();
    kept.picture.assign(picture, picture + 320 * 224);
    open_ = false;
    if (over) {
        contiguous = 0;
        return;
    }
    if (!kept.ram_) return;
    // Its own memory is known only once it has drawn
    if (!ready60) {
        ready60 = true;
        upto = seen + outseen;
        sync([&kept] {
            std::vector<uint32_t> a, b;
            redraw(kept, kept.ram, a, b);
        });
    }
    if (!live) upto = seen + outseen;
    test(tried);
    if (on != 2 || live) return;
    if (tried) note();
    each();
}

static bool washalf, waslate, still_ = false;

// tests: FPS60_SHOWN=FILE: for every frame shown its number, a sum of the picture and whether it is a halfway one; at
// the end how many were made
static void showlog(uint64_t frame, const std::vector<uint32_t> &p, bool h) {
    static const char *n = std::getenv("FPS60_SHOWN");
    if (!n) return;
    static FILE *f = fopen(n, "w");
    static uint64_t at = ~0ull;
    static bool st;
    if (!f || (frame == at && st == still_)) return;
    at = frame;
    st = still_;
    // FPS60_PICS=a-b: the pictures themselves
    static const char *pics = std::getenv("FPS60_PICS");
    if (pics && frame >= std::strtoull(pics, nullptr, 10) &&
        frame < std::strtoull(std::strchr(pics, '-') + 1, nullptr, 10)) {
        static FILE *g = fopen("pics.raw", "wb");
        fwrite(p.data(), 4, p.size(), g);
        fflush(g);
    }
    uint64_t v = 0xCBF29CE484222325ull;
    for (uint32_t x : p) v = (v ^ (x & 0xffffff)) * 0x100000001B3ull;
    fprintf(f, "%llu %016llx %d %ld %ld %.2f %.2f %.2f\n", static_cast<unsigned long long>(frame),
        static_cast<unsigned long long>(v), h, pictures, late60, pictures ? spent / pictures : 0, longest, ms());
    fflush(f);
}

void still(bool s) { still_ = s; }

int behind(uint64_t frame) {
    if (on != 2 || lagOption() || still_ || asked == ~0ull) return 0;
    if (frame == asked) return washalf ? 2 : waslate;
    if (frame != asked + 1) return 0;
    // asked for the hit boxes only: the halfway picture is waited for now
    finish();
    return have ? 2 : 1;
}

void compose(uint64_t frame, const uint32_t *in, std::vector<uint32_t> &out) {
    static std::vector<uint32_t> last, own;
    uint64_t &at = asked;
    if (on != 2 || lagOption()) {
        at = ~0ull;
        wideof(in, out);
        showlog(frame, out, false);
        return;
    }
    // A loaded state, a rewind, frames not shown: the game's own
    if (frame != at || last.empty()) {
        wideof(in, own);
        finish();
        const auto *q = shown(own);
        last = frame == at + 1 ? *q : own;
        washalf = q == &halfWide && frame == at + 1;
        waslate = frame == at + 1 && q != &own;
        at = frame;
    }
    out = still_ ? own : last;
    showlog(frame, out, washalf && !still_);
}

// between two pictures
void set(bool o) {
    if (o != (on == 2)) {
        on = o ? 2 : 0;
        lost();
    }
}

bool get() { return on == 2; }
#ifdef FPS60_LAG
static const bool told = (
    slug::sixtyUnseen =
        [](bool in) {
            if (in) {
                halt();
                unseenOn = on;
                on = 0;
            } else
                on = unseenOn;
            unseen = in;
        },
    true);
#endif
// One picture late: the game's last one, or in place of a second showing of it the halfway one.
const std::vector<uint32_t> *shown(const std::vector<uint32_t> &real) {
    static std::vector<uint32_t> late[2];
    static int k = 0;
    if (on != 2) return &real;
    late[k] = real;
    k ^= 1;
    if (late[k].size() != real.size()) return &real;
    const bool h = have && halfWide.size() == real.size();
    have = false;
    return h ? &halfWide : &late[k];
}
} // namespace fps60
