#include "fps60.h"

namespace neogecomp {
int near60(fps60::Place *);
fps60::Place ring60(uint64_t **);
void *fill60();
int right60(void *, int, int, const void *);
void wide60(const uint32_t *, std::vector<uint32_t> &);
} // namespace neogecomp

namespace fps60 {
inline void gamewide60(const uint32_t *in, std::vector<uint32_t> &out) { neogecomp::wide60(in, out); }
} // namespace fps60

namespace {
inline int game60(fps60::Place *o) { return neogecomp::near60(o); }

inline fps60::Place gamering60(uint64_t **t) { return neogecomp::ring60(t); }

inline const void *gamefill60() { return neogecomp::fill60(); }

inline int gameright60(void *r, int i, int p, const void *sky) { return neogecomp::right60(r, i, p, sky); }

fps60::Place mem60[8];

void remember60(int i, void *p, size_t n) { mem60[i] = {p, n}; }
} // namespace

#include "neogeo.h"
#include "margin/preclip.h"
#include "margin/snow.h"
#include "margin/rock.h"
#include "../../shared/extended/extended.h"
#include "../margin/edge.h"
#include "margin/layer3.inc"
#include "margin/actor.inc"
#include "margin/romfill60.inc"
#include "margin/fx_edge.inc"
#include "margin/howto.inc"
#include "margin/spin.inc"
#include "margin/reach.inc"
#include "margin/dips.inc"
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
    // The C ROM pairs' bit planes (cartridge format: bytes 0, 2, 1, 3)
    constexpr int kPlanes[4] = {0, 2, 1, 3};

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

    inline int SpritePixel(const uint8_t *tile, int x, int y) {
        const int block = (x < 8 ? 2 : 0) + (y >= 8 ? 1 : 0);
        const uint8_t *p = tile + block * 32 + (y & 7) * 4;
        const int s = x & 7;
        return ((p[0] >> s) & 1) << kPlanes[0] | ((p[1] >> s) & 1) << kPlanes[1] | ((p[2] >> s) & 1) << kPlanes[2] | ((p[3] >> s) & 1) << kPlanes[3];
    }
    inline int FixPixel(const uint8_t *tile, int x, int y) {
        static constexpr uint8_t kColumn[4] = {0x10, 0x18, 0x00, 0x08};
        const uint8_t v = tile[kColumn[x >> 1] + y];
        return (x & 1) ? v >> 4 : v & 15;
    }
} // namespace
#include "margin/edges.inc"
#include "margin/pipe.h"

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

// The list of line `line` drawn into the line buffer at the end of line `line` - 1: entry k reads SCB2-4 at pixel 4k
// and its SCB1 tile at 4k + 6
void NeoVideo::DrawSprites(int line) {
    uint16_t *buffer = s.lineBuffer[line & 1];
    if (line == kFirstLine && !slugRedraw && dips::chosen().on) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
        dips::frame(*const_cast<NeoGeo *>((slugRedraw
                ? static_cast<const NeoGeo *>(slugRedraw)
                : reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video)))));
#pragma clang diagnostic pop
    }
    auto *monitor=(ms3edge::width()!=320&&ms3edge::extended())?&ms3edge::streams:nullptr;
    if (monitor && line == kFirstLine) {
        monitor->choose(&s.vram[0]);
        fxedge::count = 0;
    }
    if (monitor && line == kFirstLine && !std::getenv("MS3_ROMFILL_OFF")) {
        // The board this chip is part of: its work RAM and program, for the scenery maps (romfill.inc)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
        const auto *board = (slugRedraw
                ? static_cast<const NeoGeo *>(slugRedraw)
                : reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video)));
#pragma clang diagnostic pop
        reach::frame(const_cast<std::vector<uint8_t> &>(board->program), const_cast<uint8_t *>(board->ram.data()));
        if (fps60::on && !slugRedraw) fps60::ram(board->ram.data());
        ms3rom::prepare(board->ram.data(), board->program, &s.vram[0], kFirstLine);
        ms3rom::flight = ms3rom::fill.n == 1 && ms3rom::fill.L[0].base == 0x226be8 && ms3rom::fill.L[0].ok;
        howto::prepare(
            &s.vram[0], [&](unsigned tile, int x, int y) { return SpritePixel(sprites + 128 * tile, x, y); });
        spin::prepare(
            &s.vram[0], board->program,
            [&](unsigned tile, int x, int y) { return SpritePixel(sprites + 128 * tile, x, y); },
            [](int z, int i) { return T().zoomX[z][i] != 0; });
        // Scene-specific evidence: live explosions on the beach.

    } else if (monitor && line == kFirstLine) {
        ms3rom::fill.active = false;
        howto::on = spin::on = false;
    }
    // A still backdrop hangs on its first strip: the game can move that one anew every few lines
    if (monitor && ms3rom::fill.active && line < 256)
        for (int i = 0; i < ms3rom::fill.n; i++) {
            const auto &layer = ms3rom::fill.L[i];
            static thread_local int top[ms3rom::kL];
            const int y = -(s.vram[0x8200 + layer.first] >> 7);
            if (line == kFirstLine) top[i] = y;
            ms3rom::fill.sway[i][line] = layer.mirror ? y - top[i] : 0;
        }
    // During shake the second sprite bank is still being populated at line 16.
    // Sample just before the earliest possible top of the seabed object.
    if (monitor && line == 112 && ms3rom::fill.active) {
        const auto &f = ms3rom::fill;
        for (int i = 0; i < f.n; i++) {
            const auto &layer = f.L[i];
            const bool ridge = layer.first == 105 && layer.base == 0x5b4108; // The front dune row hangs before the sand
            if (!ridge && (layer.base != 0x246230 || layer.first != 73 || layer.h != 16 || layer.w != 196)) continue;
            const int x = layer.X + 1976;
            if (!ridge && (x <= -80 || x >= 48)) break;
            // These scanlines were shown before the object was matched.

#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
            const auto *board = (slugRedraw
                    ? static_cast<const NeoGeo *>(slugRedraw)
                    : reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video)));
#pragma clang diagnostic pop
            if (ridge && board->program.size() >= 0x2a22ae)
                fxedge::ridge(
                    &s.vram[0], [&](uint32_t p) { return ms3rom::detail::pw(board->program, p); }, layer.X, !f.dunes);
            else if (!ridge && board->program.size() >= 0x3d25a0)
                fxedge::fixed(
                    &s.vram[0], [&](uint32_t p) { return ms3rom::detail::pw(board->program, p); }, 0x3d2568, x,
                    layer.oy + 208, 0xdb20, 105, 381);
            break;
        }
    }
    // Game Over
    if (line == kFirstLine) {
        ms3rom::fill.page = false;
        for (const auto &l : ms3rom::fill.L) ms3rom::fill.page |= l.ok && l.base == 0x220000 && l.w == 20 && l.h == 16;
    }
    if (monitor && line == kFirstLine && !ms3rom::fill.title && !ms3rom::fill.select) {
        bool scene = false;
        for (const auto &l : ms3rom::fill.L) scene |= l.ok;
        // A picture exactly as wide as the old screen, made of twenty sprites side by side and standing still (the
        // clouds over Mission 4's boss): its end columns go on turned round
        const uint16_t *v = &s.vram[0];
        for (int n = 33; n + 20 <= 381; n++) {
            const int step = (v[0x8400 + n] >> 7) == 0 ? 16
                : (v[0x8400 + n] >> 7) == 304          ? -16
                                                       : 0,
                      pal = v[64 * n + 1] >> 8;
            if (!step) continue;
            bool ok = pal != 0;
            for (int i = 0; i < 20 && ok; i++) {
                const int q = n + i, t = v[0x8200 + q], h = t & 63;
                ok = !(t & 64) && h >= 1 && h <= 8 && (v[0x8000 + q] & 4095) == 4095 &&
                    (v[0x8400 + q] >> 7) == (step > 0 ? 16 * i : 304 - 16 * i) && (t >> 7) == (v[0x8200 + n] >> 7) &&
                    (v[64 * q + 1] >> 8) == pal;
            }
            for (int i = 0; i < ms3rom::fill.n && ok; i++) {
                const int f = ms3rom::fill.L[i].first;
                ok = n + 19 < f || n >= f + 32;
            }
            if (!ok) continue;
            if (!scene) break;
            for (int k = 0; k < 6 && fxedge::count < 96; k++) {
                const int c = k < 3 ? k : 16 + k - 2, q = step > 0 ? n + c : n + 19 - c; // columns 0-2, 17-19
                fxedge::Extra e{k < 3 ? -16 - 16 * c : 320 + 16 * (19 - c), (-(v[0x8200 + q] >> 7)) & 511,
                    v[0x8200 + q] & 63, q, {}};
                for (int r = 0; r < e.rows; r++) {
                    e.words[2 * r] = v[64 * q + 2 * r];
                    e.words[2 * r + 1] = v[64 * q + 2 * r + 1] ^ 1;
                }
                fxedge::extra[fxedge::count++] = e;
            }
            n += 19;
        }
    }
    fxedge::npre = 0;
    // The last column of the undersea pipe's rock, in each of its pictures
    auto pipeEnd = [](int t) {
        return t == 0xedbf || t == 0xee13 || t == 0xee64 || t == 0xeeb6 || t == 0xef07 || t == 0xef5a || t == 0xefad ||
            t == 0xefff;
    };
    static thread_local bool bridge = false, tunnel = false, hall = false, slide = false;
    if (line == kFirstLine) {
        bridge = tunnel = hall = slide = false;
        for (int i = 0; i < ms3rom::fill.n; i++) slide |= ms3rom::fill.L[i].base == 0x231240;
        for (int i = 0; i < ms3rom::fill.n; i++) {
            const auto b = ms3rom::fill.L[i].base;
            hall |= b == 0x363bd8 || b == 0x360078 || b == 0x357a00;
        }
        for (int i = 0; i < ms3rom::fill.n; i++) tunnel |= ms3rom::fill.L[i].base == 0x246230;
        // And at its first pipe, where the scroll has run past that map's end
        for (int n = 65; n < 380 && !tunnel; n++) {
            const int t = s.vram[64 * n];
            tunnel = pipeEnd(t) && s.vram[64 * n + 1] == 0x1230 &&
                (s.vram[64 * (n + 1)] == t - 16 || s.vram[64 * (n - 1)] == t - 16) && (s.vram[0x8200 + n] & 127) == 16;
        }
        for (int i = 0; i < ms3rom::fill.n; i++)
            bridge |= ms3rom::fill.L[i].base == 0x242f00 || ms3rom::fill.L[i].base == 0x242f00 + 4u * 150 * 18;
    }
    if (monitor) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
        const auto *owner = (slugRedraw
                ? static_cast<const NeoGeo *>(slugRedraw)
                : reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video)));
#pragma clang diagnostic pop
        if (line == kFirstLine && tunnel) {
            // Mission 3's sea tunnel: the rock it is set in ends at the old picture's edge; 48 columns more (pipe.h)
            static thread_local fxedge::Extra seen[96];
            static thread_local uint8_t made[8][256][48];
            static thread_local int of[8];
            static thread_local int used = 0;
            fxedge::Extra near[4]{};
            auto add = [&](const fxedge::Extra &e) {
                if (e.words[1] != 0x1230 || e.rows != 16) return;
                for (int k = 0; k < 4; k++)
                    if (pipeEnd(e.words[0] + 16 * (3 - k))) near[k] = e;
            };
            for (int n = 1; n < 381; n++) {
                const int t = s.vram[0x8200 + n], x = s.vram[0x8400 + n] >> 7;
                if ((t & 64) || (t & 63) != 16 || x < 232 || x >= 360) continue;
                fxedge::Extra e{x, (-(t >> 7)) & 511, 16, n, {}};
                std::copy_n(&s.vram[64 * n], 32, e.words);
                add(e);
            }
            const int n = preclip::resolve(owner->frame, kFirstLine + 80, &s.vram[0], seen);
            for (int i = 0; i < n; i++) add(seen[i]);
            bool whole = near[3].rows && near[3].x + 8 < 360 && fxedge::count < 96;
            for (int k = 0; k < 3; k++)
                whole &= near[k].rows && near[k].x == near[3].x - 16 * (3 - k) &&
                    near[k].words[0] == near[3].words[0] - 16 * (3 - k);
            int m = 0;
            while (m < used && of[m] != near[3].words[0]) m++;
            if (whole && m < 8) {
                if (m == used) {
                    uint8_t source[256][64];
                    for (int y = 0; y < 256; y++)
                        for (int x = 0; x < 64; x++) {
                            const auto *w = near[x >> 4].words + 2 * (y >> 4);
                            source[y][x] = uint8_t(SpritePixel(sprites +
                                    128 * size_t((w[0] | uint32_t(w[1] & 0xf0) << 12) % uint32_t(spriteBytes / 128)),
                                x & 15, y & 15));
                        }
                    pipe::make(source, made[m]);
                    of[used++] = near[3].words[0];
                }
                fxedge::Extra e = near[3];
                e.x += 8;
                e.made = made[m][0];
                e.priority++;
                fxedge::extra[fxedge::count++] = e;
            }
        }
        if (slide) {
            // Mission 2's ice cave: the snow slide at its left end goes on to the wide picture's edge (snow.h). Placed
            // anew on every line: the game moves its sprites partway down the screen
            static thread_local fxedge::Extra seen[96];
            static thread_local uint8_t made[snow::H][snow::W];
            static thread_local bool ready = false;
            static thread_local int base = 0;
            if (line == kFirstLine) base = fxedge::count;
            fxedge::count = base;
            fxedge::Extra column{};
            auto add = [&](const fxedge::Extra &e) {
                if (e.rows == 17 && e.words[1] == 0x6d30 && e.words[0] == 0xe4c2) column = e;
            };
            for (int n = 1; n < 381; n++) {
                const int t = s.vram[0x8200 + n];
                int x = s.vram[0x8400 + n] >> 7;
                if ((t & 127) != 17 || s.vram[64 * n] != 0xe4c2) continue;
                if (x >= 440) x -= 512;
                fxedge::Extra e{x, (-(t >> 7)) & 511, 17, n, {}};
                std::copy_n(&s.vram[64 * n], 34, e.words);
                add(e);
            }
            const int n = preclip::resolve(owner->frame, line, &s.vram[0], seen);
            for (int i = 0; i < n; i++) add(seen[i]);
            if (column.rows && column.x > -40 && fxedge::count < 96 && spriteBytes / 128 > 0x3e4ff) {
                if (!ready) {
                    // Its first four columns: 17, 17, 16 and 15 tiles, each down to the bottom (gap: an empty cell)
                    static constexpr uint16_t head[4] = {0xe4c2, 0xe4d3, 0xe4e4, 0xe4f3};
                    static constexpr uint32_t gap[4] = {0, 0, 1u << 15, 1u << 8 | 1u << 15};
                    static thread_local uint8_t source[snow::H][snow::SW];
                    for (int c = 0; c < 4; c++) {
                        int tile = head[c];
                        for (int r = std::max(0, c - 1); r < 17; r++) {
                            const bool empty = gap[c] >> r & 1;
                            for (int y = 0; y < 16; y++)
                                for (int x = 0; x < 16; x++)
                                    source[16 * r + y][16 * c + x] =
                                        empty ? 0 : uint8_t(SpritePixel(sprites + 128 * size_t(0x30000 | tile), x, y));
                            tile += !empty;
                        }
                    }
                    snow::make(source, made);
                    ready = true;
                }
                fxedge::Extra e = column;
                e.x -= snow::W;
                e.made = made[0];
                fxedge::extra[fxedge::count++] = e;
            }
        }
        if (line == kFirstLine && hall) {
            // Mission 3's lifts: the deck is drawn only as far as the old picture's edge. Its last two rows go on
            // turned round, on the lines where the deck reaches its outer end (so the console on it is not doubled)
            static thread_local fxedge::Extra seen[96];
            fxedge::Extra piece[24];
            int parts = 0;
            auto add = [&](const fxedge::Extra &e) {
                if ((e.words[1] & 0xfe) != 0x30 || e.words[0] < 0xf290 || e.words[0] > 0xf380 ||
                    (e.rows != 5 && e.rows != 4) || parts >= 24)
                    return;
                for (int i = 0; i < parts; i++)
                    if (piece[i].x == e.x && piece[i].words[0] == e.words[0] && piece[i].words[1] == e.words[1]) return;
                piece[parts++] = e;
            };
            for (int n = 1; n < 381; n++) {
                const int t = s.vram[0x8200 + n], h = t & 63;
                int x = s.vram[0x8400 + n] >> 7;
                if ((t & 64) || (h != 5 && h != 4)) continue;
                if (x >= 440) x -= 512;
                fxedge::Extra e{x, (-(t >> 7)) & 511, h, n, {}};
                std::copy_n(&s.vram[64 * n], 2 * h, e.words);
                add(e);
            }
            for (int y = kFirstLine; y < kFirstLine + 224; y += 16) {
                const int n = preclip::resolve(owner->frame, y, &s.vram[0], seen);
                for (int i = 0; i < n; i++) add(seen[i]);
            }
            for (int o = 0; o < parts; o++) {
                const fxedge::Extra &out = piece[o];
                if (out.rows != 5 || (out.words[0] != 0xf2c3 && out.words[0] != 0xf2a8 && out.words[0] != 0xf2e6))
                    continue;
                const bool left = out.words[1] & 1; // The left lift is the right one turned round
                uint32_t lines = 0;
                for (int q = 0; q < 32; q++) {
                    const int k = 3 + q / 16;
                    const uint32_t tile =
                        (out.words[2 * k] | uint32_t(out.words[2 * k + 1] & 0xf0) << 12) % uint32_t(spriteBytes / 128);
                    if (SpritePixel(sprites + size_t(tile) * 128, 15, q & 15)) lines |= 1u << q;
                }
                for (int i = 0; i < parts && fxedge::count < 96; i++) {
                    const fxedge::Extra &b = piece[i];
                    const int off = left ? b.x - out.x : out.x - b.x, first = b.rows - 2;
                    if (off < 0 || off > 48 || (off & 15) || b.words[1] != out.words[1] ||
                        b.y != ((out.y + 16 * (5 - b.rows)) & 511))
                        continue;
                    fxedge::Extra e{left ? out.x - 16 - off : out.x + 16 + off, (out.y + 48) & 511, 2, b.priority, {}};
                    if (e.x >= 360 || e.x <= -56) continue;
                    for (int k = 0; k < 2; k++) {
                        e.words[2 * k] = b.words[2 * (first + k)];
                        e.words[2 * k + 1] = b.words[2 * (first + k) + 1] ^ 1;
                    }
                    e.lines = lines;
                    fxedge::extra[fxedge::count++] = e;
                }
            }
        }
        if (line == kFirstLine && bridge) {
            // Mission 1's boss: the bridge is handed out a piece (32 pixels) at a time, up to 22 pixels short of the
            // wide picture. Its last piece goes on turned round, so the join is its own edge.
            constexpr int kPlank = 0x6e30;
            static thread_local fxedge::Extra seen[96];
            fxedge::Extra piece[8];
            int parts = 0, last = -512;
            auto add = [&](const fxedge::Extra &e) {
                if ((e.words[1] & 0xfffe) != kPlank || e.x < 280) return;
                if (e.x > last) {
                    last = e.x;
                    int k = 0;
                    for (int i = 0; i < parts; i++)
                        if (piece[i].x >= last - 16) piece[k++] = piece[i];
                    parts = k;
                }
                if (e.x < last - 16) return;
                for (int i = 0; i < parts; i++)
                    if (piece[i].x == e.x && piece[i].y == e.y && piece[i].words[0] == e.words[0]) return;
                if (parts < 8) piece[parts++] = e;
            };
            for (int n = 1; n < 381; n++) {
                const int t = s.vram[0x8200 + n], h = t & 63, x = s.vram[0x8400 + n] >> 7;
                if ((t & 64) || !h || h > 8 || x < 280 || x >= 360 || (s.vram[64 * n + 1] & 0xfffe) != kPlank) continue;
                fxedge::Extra e{x, (-(t >> 7)) & 511, h, n, {}};
                std::copy_n(&s.vram[64 * n], 2 * h, e.words);
                add(e);
            }
            for (int y = kFirstLine + 120; y < kFirstLine + 224; y += 16) {
                const int n = preclip::resolve(owner->frame, y, &s.vram[0], seen);
                for (int i = 0; i < n; i++) add(seen[i]);
            }
            for (int i = 0; i < parts && fxedge::count < 96; i++) {
                fxedge::Extra e = piece[i];
                e.x = 2 * last + 16 - e.x;
                if (e.x >= 360) continue;
                for (int k = 0; k < e.rows; k++) e.words[2 * k + 1] ^= 1;
                fxedge::extra[fxedge::count++] = e;
            }
        }
        edges::objects(&s.vram[0], owner->frame, line, line == kFirstLine, sprites, spriteBytes, &T().zoomX[14][0],
            &zoomY[0xF0 << 8]);
        if (line == kFirstLine && !slugRedraw) {
            leavers::picture(*owner, s);
            if (fps60::on) {
                static std::vector<uint8_t> v;
                leavers::give(v);
                fps60::left(v);
            }
        }
        leavers::keep();
        fxedge::npre = preclip::resolve(owner->frame, line, &s.vram[0], fxedge::pre);
        fxedge::npre = leavers::line(line, (ms3edge::width() - 320) / 2, fxedge::pre, fxedge::npre);
    }
    if (!monitor && !slugRedraw) leavers::turn(false);
    if (!monitor && line == kFirstLine && fps60::on && !slugRedraw) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
        fps60::ram(reinterpret_cast<const NeoGeo *>(reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video))
                ->ram.data());
#pragma clang diagnostic pop
    }
    if(monitor)monitor->open(line==kFirstLine);
    if (monitor) std::fill_n(fxedge::owner[line & 1], 96, 0);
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
            monitor && !(preclip::actor[n] && ms3rom::fill.active) ? monitor->mark(n, x, zoomXv, y) : -1;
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
                if (soften) {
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
                        if(i==1&&stream.active&&row>=136&&row<=213&&stream.debris[x]){
                            int u=sx+stream.ring[1].world;
                            if(u>=434&&u<750&&std::abs(2*stream.ring[0].world-stream.ring[1].world)<=2)p=stream.debris[x];
                        }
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
                    return table[m_paletteWrites.empty() ? pal[idx]
                                                         : PaletteAt(s.paletteBank, idx, 14 + std::clamp(sx, 0, 319))];
                });
                if (ms3rom::fill.active) {
                    // margin pixels of each locked scenery layer, from the game's map (romfill.inc)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Winvalid-offsetof"
                    const auto *board =
                        (slugRedraw ? static_cast<const NeoGeo *>(slugRedraw)
                                    : reinterpret_cast<const NeoGeo *>(
                                          reinterpret_cast<const char *>(this) - offsetof(NeoGeo, video)));
#pragma clang diagnostic pop
                    const uint32_t tiles = spriteBytes / 128;
                    uint32_t mask = 1;
                    while (mask < tiles) mask <<= 1;
                    mask--;
                    const bool animOff = s.mode & 0x08;
                    const uint8_t anim = s.animCounter;
                    auto &F = ms3rom::fill;
                    if (sprites)
                        ms3rom::makeStrips(board->program, tiles, [&](uint32_t n, int x, int y) {
                            return int(SpritePixel(sprites + size_t(n) * 128, x, y));
                        });
                    for (int i = 0; i < F.n; i++) {
                        const auto &L = F.L[i];
                        for (int j = 0; j < 2 * ms3rom::kS; j++) {
                            const int sx = ms3rom::unslot(j);
                            uint32_t out = 0;
                            uint16_t lo, attr;
                            int px, py;
                            int drawn = L.ok ? ms3rom::bowpixel(L, sx, line) : -1;
                            if (L.ok && L.base == 0x310000 && sprites && tiles > 0x12800)
                                for (int g = 0; g < 4; g++) {
                                    // beside the undersea shaft's gates (rock.h)
                                    const auto &G = rock::gates[g];
                                    const int y = line - L.oy - 16 * G.row0,
                                              k = G.right ? sx - L.X - 320 : L.X - 1 - sx;
                                    if (y < 0 || y >= 16 * (G.row1 - G.row0) || k < 0 || k >= rock::W) continue;
                                    const uint8_t c = rock::canvas(
                                        g, [&](uint32_t p) { return ms3rom::detail::pw(board->program, p); },
                                        [&](uint32_t t, int x, int yy) {
                                            return SpritePixel(sprites + size_t(t) * 128, x, yy);
                                        })[y][k];
                                    if (c != 254) drawn = c == 255 || !c ? 0 : 0x110 | c;
                                }
                            if (drawn >= 0) {
                                if (drawn)
                                    out = table[m_paletteWrites.empty() ? pal[drawn]
                                                                        : PaletteAt(s.paletteBank, drawn, 14 + 319)] |
                                        0xff000000u;
                            } else if (L.ok && ms3rom::cell(L, board->program, sx, line, lo, attr, px, py)) {
                                uint32_t tile = lo | uint32_t(attr & 0xF0) << 12;
                                if (!animOff) {
                                    if (attr & 8)
                                        tile = (tile & ~7u) | (anim & 7);
                                    else if (attr & 4)
                                        tile = (tile & ~3u) | (anim & 3);
                                }
                                if (tile >= tiles) tile &= mask;
                                if (tile < tiles && sprites) {
                                    if (attr & 2) py ^= 15;
                                    if (attr & 1) px = 15 - px;
                                    const int c = SpritePixel(sprites + size_t(tile) * 128, px, py);
                                    if (c) {
                                        const int idx = ((attr >> 8) << 4) | c;
                                        out = table[m_paletteWrites.empty()
                                                      ? pal[idx]
                                                      : PaletteAt(s.paletteBank, idx, sx < 0 ? 14 : 14 + 319)] |
                                            0xff000000u;
                                    }
                                }
                            }
                            if (!out && L.ok)
                                if (const auto *e = ms3rom::endat(L, sx, line); e && e->what == ms3rom::End::Black)
                                    out = 0xff000000u;
                            // Mission 4's sky: the white of its clouds is the backdrop, seen through holes in the
                            // lowest layer; without this the margins filled those holes from somewhere else
                            if (!out && L.ok && L.base == 0x235d40 && L.first == 1 && drawn < 0 &&
                                ms3rom::cell(L, board->program, sx, line, lo, attr, px, py))
                                out = table[m_paletteWrites.empty() ? pal[0xFFF]
                                                                    : PaletteAt(s.paletteBank, 0xFFF, 14 + 319)] |
                                    0xff000000u;
                            F.rgb[i][row][j] = out;
                        }
                    }
                }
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
    }
    const uint32_t *colours = s.shadow ? t.shadowed : t.colour;
    if (ms3edge::extended() && line >= kFirstLine && line < kFirstLine + kHeight) {
        // Sample inside the edge masks. The wipe can reach either edge alone;
        // tile 0 can be opaque even in palette 0. fixIdx filters transparent pixels.
        const int frow = (line >> 3) & 31;
        auto carryFix = [&](int col, int step) {
            auto entry = [&](int c) { return VramAt(static_cast<uint16_t>(0x7000 + c * 32 + frow), 13 + 8 * c); };
            const auto e = entry(col);
            const int code = e & 0xFFF;
            if (!code || (code >= 0x4e0 && code <= 0x4e7)) return true;
            return e == entry(col + step) && e == entry(col + 2 * step);
        };
        const bool leftRun = carryFix(1, 1), rightRun = carryFix(38, -1);
        auto colourAt = [&](uint16_t idx, int x) {
            return colours[m_paletteWrites.empty() ? pal[idx] : PaletteAt(s.paletteBank, idx, 14 + x)] | 0xFF000000u;
        };
        for (int j = 0; j < 2 * ms3rom::kS; j++) {
            const int sx = ms3rom::unslot(j);
            uint16_t idx = 0;
            // The outer 8 px columns hold the game's own edge mask, which the extended picture replaces
            if (sx < 8 && leftRun)
                idx = fixIdx[8 + (sx & 7)];
            else if (sx >= 312 && rightRun)
                idx = fixIdx[304 + (sx & 7)];
            ms3rom::fixm[line - kFirstLine][j] = idx ? colourAt(idx, std::clamp(sx, 0, kWidth - 1)) : 0;
        }
        if (spin::on)
            for (int j = 0; j < 2 * spin::kM; j++) {
                const uint16_t idx = spin::pens[line - kFirstLine][j];
                spin::rgb[line - kFirstLine][j] = idx ? colourAt(idx, j < spin::kM ? 0 : kWidth - 1) : 0;
            }
        if (howto::on)
            for (int j = 0; j < 2 * howto::kM; j++) {
                const uint8_t ink = howto::pens[line - kFirstLine][j];
                const int edge = j < howto::kM ? 0 : kWidth - 1;
                howto::rgb[line - kFirstLine][j] = colourAt(uint16_t(0x100 + ink), edge);
                howto::dark[line - kFirstLine][j] = colourAt(uint16_t(0x100 + howto::deep[j][line - kFirstLine]), edge);
            }
        if (howto::on)
            for (int j = 0; j < 2 * howto::kLit; j++) {
                const uint8_t ink = howto::rim[line - kFirstLine][j];
                const int at = j < howto::kLit ? j : kWidth - 2 * howto::kLit + j;
                howto::lit[line - kFirstLine][j] = colourAt(uint16_t(0x100 + ink), at);
                howto::dim[line - kFirstLine][j] =
                    colourAt(uint16_t(0x100 + howto::deep[2 * howto::kM + j][line - kFirstLine]), at);
            }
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
    if (softEdges) {
        CaptureSoftRow(line, colours, ms3edge::width());
    }
    if (row >= 0 && row < kHeight && spriteOwners.size() == static_cast<size_t>(kWidth) * kHeight) {
        std::memcpy(&spriteOwners[static_cast<size_t>(row) * kWidth], m_ownerBuffer[line & 1], kWidth * sizeof(uint16_t));
    }
}

void NeoVideo::LineEnd(int line, uint32_t *picture, bool draw) {
    if (fps60::on && !slugRedraw) fps60::line(line, &s, preclip::total, false);
    if (draw && line >= kFirstLine && line < kFirstLine + kHeight) {
        ShowLine(line, &picture[(line - kFirstLine) * kWidth]);
        FinishSoftPicture(line, picture, &ms3edge::edge.soft);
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
            reach::mode(board.program, board.ram.data());
        }
    }
}

} // namespace neogecomp

#include "margin/shared3.inc"
#include "margin/warm.inc"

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
    // Of the strips seen in earlier pictures only that they are old: fresh60. Of the list as much as is filled, and the
    // 0 that ends it
    auto &c = ms3edge::trims::current();
    int k = 0;
    while (k < ms3edge::trims::cap && c.local.slots[k].repeats.load(std::memory_order_relaxed)) k++;
    static_assert(offsetof(ms3edge::trims::Sample, repeats) == 0);
    o[n++] = {&c.frame, sizeof c.frame};
    o[n++] = {&c.used, sizeof c.used};
    o[n++] = {&c.local, k * sizeof(ms3edge::trims::Sample) + (k < ms3edge::trims::cap ? sizeof(int) : 0)};
    o[n++] = {&c.good, 4 * sizeof(int)};
    o[n++] = {&ms3edge::trims::shared, sizeof ms3edge::trims::shared};
    o[n++] = {&fxedge::duneLast, sizeof(int)};
    o[n++] = {&fxedge::duneSand, sizeof(int)};
    for (const auto &m : mem60) o[n++] = m;
    return n;
}

void fresh60() {
    for (auto &a : ms3edge::trims::current().strip) a.stamp = -1;
}

// The map layers hold lists of their own: never copied byte by byte
void *fill60() { return &ms3rom::fill; }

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

// On the second copy's thread `streams` is that thread's own: it is given the sky of the picture asked about
// There `streams` is the game's thread's, and there is no helper to ask: warm.inc
#if defined(__linux__) || defined(__APPLE__)
int right60(void *, int, int, const void *) { return 0; }
#else
int right60(void *r, int i, int pad, const void *sky) {
    std::memcpy(&ms3edge::streams.ring[0], sky, sizeof ms3edge::streams.ring[0]);
    return ms3edge::right(*static_cast<ms3edge::Ring *>(r), i, pad);
}
#endif
} // namespace neogecomp
