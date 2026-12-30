#include "soft_edges.h"
#include "../lib/neogecomp/machine/soft_edges.h"
#include <cstddef>
#include <vector>

extern "C" int qol_soft_edges(void);

int soft12_active;
namespace {
neogecomp::SoftEdges filter;
int width, height, y, group, completed;
bool finished, rawWide;
uint32_t *base, *current;
std::vector<uint32_t> predicted, raw, smoothed, noFix;
std::vector<uint8_t> hud, unknown, shadow;

uint32_t darken(uint32_t color) {
    return 0xff000000u | ((color >> 1) & 0x7f7f7fu);
}
size_t offset(int x) { return static_cast<size_t>(y) * width + x; }
}

extern "C" void soft12_begin(int line, uint32_t *row, int w, int h, uint32_t backdrop, int raw_wide) {
    if (!line) {
        finished = false;
        soft12_active = qol_soft_edges() && w > 0 && h > 0;
        if (!soft12_active) return;
        rawWide = raw_wide;
        width = w;
        height = h;
        base = row;
        completed = 0;
        const size_t count = static_cast<size_t>(w) * h;
        filter.Begin(w, h);
        predicted.resize(count);
        raw.resize(count);
        smoothed.resize(count);
        noFix.assign(count, 0);
        hud.assign(count, 0);
        unknown.assign(count, 0);
        shadow.assign(h, 0);
    }
    if (!soft12_active) return;
    if (line != completed || line >= height || row != base + static_cast<size_t>(line) * width) {
        soft12_active = 0;
        return;
    }
    y = line;
    current = row;
    group = 0;
    for (int x = 0; x < width; ++x) {
        predicted[offset(x)] = backdrop;
        filter.Backdrop(x, y, backdrop);
    }
}

extern "C" void soft12_group(int id) { group = id; }

extern "C" void soft12_pixel(uint32_t *row, int x, uint32_t color) {
    if (!soft12_active || row != current || !group || x < 0 || x >= width) return;
    const size_t i = offset(x);
    // Detect an untracked synthetic layer even when this sprite hides it.
    // A softened foreground must not expose a fabricated backdrop.
    if (row[x] != predicted[i]) unknown[i] = 1;
    predicted[i] = color;
    filter.Pixel(group, x, y, color);
}

extern "C" void soft12_fix(uint32_t *pixel) {
    // All FIX calls come from the current real row, including its rebased margins.
    if (!soft12_active) return;
    const auto x = pixel - current;
    if (x >= 0 && x < width) hud[offset(static_cast<int>(x))] = 1;
}

extern "C" void soft12_before_fix(uint32_t *row) {
    if (!soft12_active || row != current) return;
    for (int x = 0; x < width; ++x) {
        if (row[x] != predicted[offset(x)]) unknown[offset(x)] = 1;
    }
}

extern "C" void soft12_line_done(int line, uint32_t *row, int dark) {
    if (!soft12_active || row != current || line != y) return;
    shadow[y] = !!dark;
    for (int x = 0; x < width; ++x) {
        auto i = offset(x);
        uint32_t expected = dark ? darken(predicted[i]) : predicted[i];
        if (!hud[i] && row[x] != expected) unknown[i] = 1;
        raw[i] = row[x];
    }
    ++completed;
}

extern "C" void soft12_finish(uint32_t *row) {
    if (!soft12_active || row != current || completed != height) return;
    soft12_active = 0;
    filter.Finish(smoothed.data(), noFix.data());
    for (int py = 0; py < height; ++py) {
        for (int x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>(py) * width + x;
            // Keep any post-scanline attract-screen hold or unknown compositor edits.
            if (base[i] != raw[i]) unknown[i] = 1;
            raw[i] = base[i];
        }
    }
    finished = true;
    for (int py = 0; py < height; ++py) {
        for (int x = 0; x < width; ++x) {
            const size_t i = static_cast<size_t>(py) * width + x;
            if (hud[i]) continue;
            // The bespoke widescreen scenery is not a hardware sprite list. Keep
            // that extension and its junction sharp rather than invent its layers.
            const int pad = (width - 320) / 2;
            if (!rawWide && pad > 0 && (x < pad + 2 || x >= width - pad - 2)) continue;
            bool safe = true;
            for (int dy = -1; dy <= 1 && safe; ++dy) {
                for (int dx = -1; dx <= 1; ++dx) {
                    const int nx = x + dx, ny = py + dy;
                    if (nx >= 0 && nx < width && ny >= 0 && ny < height &&
                        unknown[static_cast<size_t>(ny) * width + nx]) {
                        safe = false;
                        break;
                    }
                }
            }
            if (safe) base[i] = shadow[py] ? darken(smoothed[i]) : smoothed[i];
        }
    }
}

extern "C" const uint32_t *soft12_source(const uint32_t *frame) {
    return finished && base == frame ? raw.data() : frame;
}
