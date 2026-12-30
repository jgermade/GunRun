// SPDX-License-Identifier: GPL-3.0-only
// Synthetic pixels and VRAM only: no game ROM files needed.
// Use the very same interpolation renderer selected by each executable,
// including its private preclip ring, rather than a separate model renderer.
#if TEST_GAME == 3
#include "../games345/ms3/shared60.cpp"
#elif TEST_GAME == 4
#include "../games345/ms4/shared60.cpp"
#elif TEST_GAME == 5
#include "../games345/ms5/shared60.cpp"
#else
#error TEST_GAME must be 3, 4 or 5
#endif
#include "../lib/neogecomp/runtime/state.h"
// The real game-side right60 uses scenery history. This case has no
// reconstructed ring and must never enter it.
#undef neogecomp
namespace neogecomp { int right60(void *, int, int, const void *) { std::abort(); } }
#define neogecomp neogecomp60


#include <algorithm>
#include <array>
#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

using neogecomp::NeoVideo;
using neogecomp::SoftEdges;
using Pixel = uint32_t;
constexpr Pixel red = 0xFF0000FF, green = 0xFF00FF00, blue = 0xFFFF0000;
constexpr Pixel white = 0xFFFFFFFF, black = 0xFF000000;

void testLayers() {
    SoftEdges edge;
    constexpr int w = 12, h = 12;
    std::array<Pixel, w * h> frame{}, fix{};
    edge.Begin(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            edge.Backdrop(x, y, red);
            edge.Pixel(1, x, y, blue);
            if (x + y >= 11) {
                edge.Pixel(2, x, y, green);
            }
        }
    }
    fix[0] = white;
    edge.Finish(frame.data(), fix.data());
    assert(frame[0] == white);
    assert(frame[2] == blue);
    assert(frame.back() == green);
    const auto mix = [](Pixel p) { return p != blue && p != green && p != white; };
    assert(std::any_of(frame.begin(), frame.end(), mix));
    // Hidden blue is still underneath the rounded green silhouette. Red must
    // never bleed through it. The HUD is not removed or softened.
    for (size_t i = 1; i < frame.size(); ++i) {
        assert((frame[i] & 255) == 0);
    }
    // Straight edges and flat colour do not change; the setting must not
    // implement blanket bilinear filtering.
    edge.Begin(w, h);
    fix.fill(0);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            edge.Backdrop(x, y, white);
            if (x < 6) {
                edge.Pixel(1, x, y, blue);
            }
        }
    }
    edge.Finish(frame.data(), fix.data());
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            assert(frame[y * w + x] == (x < 6 ? blue : white));
        }
    }
    // Long shallow stair-step needs MLAA, not only corner interpolation.
    edge.Begin(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            edge.Backdrop(x, y, black);
            if (y >= x / 4 + 3) {
                edge.Pixel(1, x, y, white);
            }
        }
    }
    edge.Finish(frame.data(), fix.data());
    assert(frame[4 * w + 6] != white && frame[4 * w + 6] != black);
    // A previous frame's layer must never leak when it disappears.
    edge.Begin(w, h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            edge.Backdrop(x, y, red);
        }
    }
    edge.Finish(frame.data(), fix.data());
    assert(std::all_of(frame.begin(), frame.end(), [](Pixel p) { return p == red; }));
}

// Inverse of the Neo Geo C-ROM pixel decoder for a synthetic tile.
void putPixel(std::vector<uint8_t> &rom, int tile, int x, int y, int colour) {
    constexpr int planes[] = {0, 2, 1, 3};
    const int block = (x < 8 ? 2 : 0) + (y >= 8 ? 1 : 0);
    auto *p = rom.data() + tile * 128 + block * 32 + (y & 7) * 4;
    for (int j = 0; j < 4; ++j) {
        if (colour & (1 << planes[j])) {
            p[j] |= 1 << (x & 7);
        }
    }
}

void setColumn(NeoVideo &video, int n, int x, int tile, int palette, bool sticky) {
    video.s.vram[0x8000 + n] = 0xFFF;
    video.s.vram[0x8200 + n] = sticky ? 0x40 :
        static_cast<uint16_t>(((512 - NeoVideo::kFirstLine) << 7) | 1);
    video.s.vram[0x8400 + n] = static_cast<uint16_t>(x << 7);
    video.s.vram[n * 64] = static_cast<uint16_t>(tile);
    video.s.vram[n * 64 + 1] = static_cast<uint16_t>(palette << 8);
}

void draw(NeoVideo &video, std::vector<Pixel> &frame) {
    for (int line = 0; line < NeoVideo::kLines; ++line) {
        video.s.line = line;
        video.LineBegin();
        video.LineEnd(line, frame.data(), true);
    }
}

void testRenderer() {
    constexpr int w = NeoVideo::kWidth, h = NeoVideo::kHeight;
    std::vector<uint8_t> rom(4 * 128);
    for (int y = 0; y < 16; ++y) {
        for (int x = 0; x < 16; ++x) {
            putPixel(rom, 0, x, y, 1);
            // Diagonal plus a solid area spanning two sticky columns.
            if (x + y >= 8) {
                putPixel(rom, 1, x, y, 1);
            }
            putPixel(rom, 2, x, y, 1);
        }
    }
    NeoVideo video;
    video.sprites = rom.data();
    video.spriteBytes = static_cast<uint32_t>(rom.size());
    video.s.palette[0][1] = 0x000F; // blue under both green columns
    video.s.palette[0][17] = 0x00F0;
    video.s.palette[0][0xFFF] = 0x0F00;
    setColumn(video, 1, 0, 0, 0, false);
    setColumn(video, 2, 16, 0, 0, true);
    setColumn(video, 3, 0, 1, 1, false);
    setColumn(video, 4, 16, 2, 1, true);
    // A clipped strip moved in by the interpolation worker. No hardware
    // slot is visible beside it; the preclip resolver admits a lone column.
    auto &synthetic = preclip::ring[0];
    synthetic = {};
    synthetic.frame = 1;
    synthetic.slot = 50;
    synthetic.x = 60;
    synthetic.y = NeoVideo::kFirstLine;
    synthetic.h = 1;
    synthetic.attr = 0x100;
#if TEST_GAME == 5
    synthetic.attrs[0] = synthetic.attr;
#endif
    synthetic.tiles[0] = 1; // diagonal; should not be lost during filtering
    synthetic.clipped = true;
    preclip::total = 1;
    const auto blueInk = NeoVideo::Colour(0x000F), greenInk = NeoVideo::Colour(0x00F0);
    const auto backdrop = NeoVideo::Colour(0x0F00);
    std::vector<Pixel> sharp(w * h), soft(w * h), sharpAgain(w * h);
    draw(video, sharp);
    assert(sharp[0] == blueInk && sharp[10] == greenInk && sharp[40] == backdrop);
    assert(sharp[60] == backdrop && sharp[72] == greenInk);
    const bool wide = ms3edge::width() != w;
    std::vector<Pixel> wideSharp;
    if (wide) ms3edge::compose(sharp.data(), wideSharp);
    auto copy = video;
    copy.softEdges = true;
    draw(copy, soft);
#ifdef NDEBUG
#error Tests must run with assertions enabled
#endif
    if (wide) {
        assert(sharp == soft);
        std::vector<Pixel> wideSoft;
        ms3edge::compose(soft.data(), wideSoft);
        assert(wideSoft != wideSharp);
        const int W = ms3edge::width(), pad = (W - w) / 2;
        for (int y = 0; y < 17; ++y)
            for (int x = 59; x < 77; ++x)
                assert(wideSoft[y * W + x + pad] == wideSharp[y * W + x + pad]);
        copy.softEdges = false;
        draw(copy, sharpAgain);
        std::vector<Pixel> restored;
        ms3edge::compose(sharpAgain.data(), restored);
        assert(restored == wideSharp);
        return;
    }
    assert(sharp != soft);
    assert(soft[8 * w + 15] == greenInk && soft[8 * w + 16] == greenInk); // sticky seam
    assert(soft[40] == backdrop);
    // Exact synthetic pixels and neighboring contour must remain unmodified.
    for (int y = 0; y < 17; ++y)
        for (int x = 59; x < 77; ++x)
            assert(soft[y * w + x] == sharp[y * w + x]);
    // Display and emulation state are distinct. Save bytes and raw scene export
    // must not change when the optional presentation filter is enabled.
    std::vector<uint8_t> a, b;
    neogecomp::Archive sa(a, true), sb(b, true);
    video.Serialize(sa);
    copy.Serialize(sb);
    assert(a == b);
    assert(video.sceneSprites == copy.sceneSprites && video.sceneFix == copy.sceneFix);
    copy.softEdges = false;
    draw(copy, sharpAgain);
    assert(sharpAgain == sharp);
}

int main() {
    auto *alias = static_cast<neogecomp::NeoGeo *>(::operator new(sizeof(neogecomp::NeoGeo), std::align_val_t(64)));
    std::memset(static_cast<void *>(alias), 0, sizeof(neogecomp::NeoGeo));
    new (&alias->ram) std::vector<uint8_t>(65536);
    alias->frame = 1;
    neogecomp::slugRedraw = alias;
    testLayers();
    testRenderer();
    alias->ram.~vector();
    ::operator delete(alias, std::align_val_t(64));
    neogecomp::slugRedraw = nullptr;
    std::puts("Soft edges: layer priority, contours, sticky columns and real NeoVideo passed");
}
