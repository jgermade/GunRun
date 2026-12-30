// SPDX-License-Identifier: GPL-3.0-only
// Element-local soft edges, adapted from nativemd's Scale3x/MLAA approach.
// Copyright (c) 2026 jgermade (MIT; see licenses/nativemd-soft-edges.txt).
#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <iterator>
#include <vector>

namespace neogecomp {

// Presentation only. Each element contains its original opaque pixels, including
// the ones hidden by later sprites. Pixels outside an element are transparent.
class SoftEdges {
public:
    static constexpr int kGroups = 382;
    using Block = std::array<uint32_t, 9>;

    struct Sample {
        uint16_t x, group, palette;
    };

    void Begin(int width, int height) {
        width_ = width;
        height_ = height;
        backdrop_.resize(static_cast<size_t>(width) * height);
        for (auto &layer : layers_) {
            layer.pixels.clear();
            layer.left = width;
            layer.top = height;
            layer.right = layer.bottom = -1;
        }
    }

    void Backdrop(int x, int y, uint32_t colour) {
        backdrop_[Index(x, y)] = colour;
    }

    void Pixel(int group, int x, int y, uint32_t colour) {
        if (group <= 0 || group >= kGroups || x < 0 || x >= width_ || y < 0 || y >= height_) {
            return;
        }
        auto &layer = layers_[group];
        layer.pixels.push_back({x, y, colour | 0xFF000000u});
        layer.left = std::min(layer.left, x);
        layer.right = std::max(layer.right, x);
        layer.top = std::min(layer.top, y);
        layer.bottom = std::max(layer.bottom, y);
    }

    // Fix (text/HUD) comes last and stays sharp. Keeping all nine coverage
    // samples until composition prevents a foreground contour from stealing a
    // background colour, or exposing the backdrop instead of a hidden sprite.
    void Finish(uint32_t *picture, const uint32_t *fix) {
        if (!width_ || !height_) {
            return;
        }
        // The hardware may build one opaque surface out of several independent
        // SCB chains. Rounding each chain's corners separately can otherwise
        // leave uncovered subpixels at the joins (black pinholes in terrain).
        // If the original 3x3 neighbourhood is fully covered by real sprites,
        // a missing sample must fall back to the original composite colour,
        // not to the unrelated backdrop. Real silhouettes still see the actual
        // backdrop, and covered samples retain their normal layer priority.
        original_.assign(backdrop_.size(), 0);
        for (const auto &layer : layers_) {
            for (const auto &ink : layer.pixels) {
                original_[Index(ink.x, ink.y)] = ink.colour;
            }
        }
        blocks_.resize(backdrop_.size());
        for (int y = 0; y < height_; ++y) {
            for (int x = 0; x < width_; ++x) {
                const auto p = Index(x, y);
                bool solid = original_[p] != 0;
                for (int yy = std::max(0, y - 1); solid && yy <= std::min(height_ - 1, y + 1); ++yy) {
                    for (int xx = std::max(0, x - 1); xx <= std::min(width_ - 1, x + 1); ++xx) {
                        if (!original_[Index(xx, yy)]) { solid = false; break; }
                    }
                }
                blocks_[p].fill(solid ? original_[p] : backdrop_[p]);
            }
        }
        for (const auto &layer : layers_) {
            if (!layer.pixels.empty()) {
                Draw(layer);
            }
        }
        for (size_t i = 0; i < backdrop_.size(); ++i) {
            if (fix && fix[i] >> 24) {
                picture[i] = fix[i];
                continue;
            }
            unsigned sums[3] = {};
            for (const auto colour : blocks_[i]) {
                for (int c = 0; c < 3; ++c) {
                    sums[c] += (colour >> (8 * c)) & 255;
                }
            }
            picture[i] = 0xFF000000u | (sums[2] / 9 << 16) | (sums[1] / 9 << 8) | sums[0] / 9;
        }
    }

    // A Scale3x block with the same corner and isolated-detail rules as
    // nativemd: preserve checkerboards and thin diagonals, not a blur.
    static Block Scale(uint32_t a, uint32_t b, uint32_t c, uint32_t d, uint32_t e,
                       uint32_t f, uint32_t g, uint32_t h, uint32_t i) {
        Block result;
        result.fill(e);
        if (b != h && d != f) {
            const bool db = d == b && e != a, bf = b == f && e != c;
            const bool dh = d == h && e != g, hf = h == f && e != i;
            result[0] = db ? d : e;
            result[1] = ((db && e != c) || (bf && e != a)) ? b : e;
            result[2] = bf ? f : e;
            result[3] = ((db && e != g) || (dh && e != a)) ? d : e;
            result[5] = ((bf && e != i) || (hf && e != c)) ? f : e;
            result[6] = dh ? d : e;
            result[7] = ((dh && e != i) || (hf && e != g)) ? h : e;
            result[8] = hf ? f : e;
        }
        if (e) {
            const uint32_t sides[] = {b, f, h, d};
            const int corners[] = {2, 8, 6, 0};
            for (uint32_t other : sides) {
                if (!other || other == e || std::count(std::begin(sides), std::end(sides), other) < 3) {
                    continue;
                }
                for (int j = 0; j < 4; ++j) {
                    if (sides[j] == other && sides[(j + 1) % 4] == other) {
                        result[corners[j]] = other;
                    }
                }
                break;
            }
        }
        return result;
    }

private:
    struct Ink {
        int x, y;
        uint32_t colour;
    };
    struct Layer {
        std::vector<Ink> pixels;
        int left = 0, top = 0, right = -1, bottom = -1;
    };

    int width_ = 0, height_ = 0;
    std::array<Layer, kGroups> layers_;
    std::vector<uint32_t> backdrop_, original_, pixels_, coverage_;
    std::vector<Block> blocks_;

    size_t Index(int x, int y) const {
        return static_cast<size_t>(y) * width_ + x;
    }

    static uint32_t Blend(uint32_t from, uint32_t to) {
        const unsigned alpha = from >> 24;
        if (!alpha) {
            return to;
        }
        if (alpha == 255) {
            return from;
        }
        uint32_t result = 0xFF000000u;
        for (unsigned shift = 0; shift < 24; shift += 8) {
            const unsigned v = ((from >> shift) & 255) * alpha + ((to >> shift) & 255) * (255 - alpha);
            result |= (v / 255) << shift;
        }
        return result;
    }

    // MLAA: discover long stair steps along an element's own silhouette.
    // Fractional coverage is assigned only across opaque/transparent edges,
    // never to a colour from a different element.
    void Staircases(int w, int h, bool horizontal) {
        const int length = horizontal ? w : h, cross = horizontal ? h : w;
        const auto index = [&](int a, int b) {
            return static_cast<size_t>(horizontal ? b * w + a : a * w + b);
        };
        const auto edge = [&](int a, int b, int side) {
            return a >= 0 && a < length && b > 0 && b < cross &&
                pixels_[index(a, side > 0 ? b : b - 1)] &&
                !pixels_[index(a, side > 0 ? b - 1 : b)];
        };
        for (int b = 1; b < cross; ++b) {
            for (int side : {-1, 1}) {
                for (int a = 0; a < length;) {
                    if (!edge(a, b, side)) {
                        ++a;
                        continue;
                    }
                    const int start = a++;
                    while (edge(a, b, side)) {
                        ++a;
                    }
                    const int count = a - start;
                    if (count < 2) {
                        continue;
                    }
                    const int first = edge(start - 1, b + 1, side) ? 1 :
                        edge(start - 1, b - 1, side) ? -1 : 0;
                    const int last = edge(a, b + 1, side) ? 1 : edge(a, b - 1, side) ? -1 : 0;
                    if (!first || first != -last) {
                        continue;
                    }
                    for (int j = 0; j < count; ++j) {
                        const int delta = side * first * (count - 2 * j - 1);
                        const auto inside = index(start + j, side > 0 ? b : b - 1);
                        const auto outside = index(start + j, side > 0 ? b - 1 : b);
                        if (delta > 0) {
                            const unsigned alpha = 255 - (255 * delta + count) / (2 * count);
                            if (alpha < (coverage_[inside] >> 24)) {
                                coverage_[inside] = (pixels_[inside] & 0xFFFFFFu) | (alpha << 24);
                            }
                        } else if (delta < 0) {
                            const unsigned alpha = (255 * -delta + count) / (2 * count);
                            if (alpha > (coverage_[outside] >> 24)) {
                                coverage_[outside] = (pixels_[inside] & 0xFFFFFFu) | (alpha << 24);
                            }
                        }
                    }
                }
            }
        }
    }

    void Draw(const Layer &layer) {
        const int left = std::max(0, layer.left - 2), right = std::min(width_ - 1, layer.right + 2);
        const int top = std::max(0, layer.top - 2), bottom = std::min(height_ - 1, layer.bottom + 2);
        const int w = right - left + 1, h = bottom - top + 1;
        pixels_.assign(static_cast<size_t>(w) * h, 0);
        for (const auto &ink : layer.pixels) {
            pixels_[static_cast<size_t>(ink.y - top) * w + ink.x - left] = ink.colour;
        }
        coverage_ = pixels_;
        Staircases(w, h, true);
        Staircases(w, h, false);
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                const auto at = static_cast<size_t>(y) * w + x;
                const auto e = pixels_[at];
                const auto get = [&](int dx, int dy) {
                    const int xx = x + dx, yy = y + dy;
                    return xx >= 0 && xx < w && yy >= 0 && yy < h ?
                        pixels_[static_cast<size_t>(yy) * w + xx] : e;
                };
                Block block;
                if (coverage_[at] != e) {
                    block.fill(coverage_[at]);
                } else {
                    block = Scale(get(-1, -1), get(0, -1), get(1, -1), get(-1, 0), e,
                                  get(1, 0), get(-1, 1), get(0, 1), get(1, 1));
                }
                auto &out = blocks_[Index(left + x, top + y)];
                for (size_t j = 0; j < out.size(); ++j) {
                    out[j] = Blend(block[j], out[j]);
                }
            }
        }
    }
};

// The wider reconstructed picture is a separate presentation path. Keep the
// raw hardware pixels and their fully layer-composited counterparts alongside
// the margins, so replacement is based on actual provenance, not on guessing
// which foreground colour is on the screen. POD: the wide run-ahead snapshot
// copies this along with Border; no pointers or owned memory are kept in it.
struct SoftWideImage {
    static constexpr int kMaxWidth = 400, kHeight = 224;
    static constexpr uint16_t kProtected = 0, kHardware = 1;
    int width = 0;
    uint32_t raw[kMaxWidth * kHeight] = {};
    uint32_t filtered[kMaxWidth * kHeight] = {};
    uint8_t fix[kMaxWidth * kHeight] = {};

    void Clear() { width = 0; }

    bool Ready(int w) const { return w > 320 && w == width; }

    // Apply coverage where the hardware element stack still matches the
    // displayed picture. A reconstructed margin may instead come from a
    // terrain/ring/actor layer. Soften interior edges of a proven source only;
    // crossing an unknown/occluded synthetic boundary would invent colour.
    void Apply(std::vector<uint32_t> &picture, const std::vector<uint16_t> &source, int w) const {
        if (!Ready(w) || picture.size() != static_cast<size_t>(w) * kHeight ||
            source.size() != picture.size()) {
            return;
        }
        const auto original = picture;
        for (int y = 0; y < kHeight; ++y) {
            for (int x = 0; x < w; ++x) {
                const size_t p = static_cast<size_t>(y) * w + x;
                if (source[p] == kProtected || fix[p]) {
                    continue;
                }
                const auto e = original[p];
                bool hardware = source[p] == kHardware && (e & 0xFFFFFFu) == (raw[p] & 0xFFFFFFu);
                for (int dy = -1; dy <= 1 && hardware; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int xx = x + dx, yy = y + dy;
                        if (xx < 0 || xx >= w || yy < 0 || yy >= kHeight) {
                            continue;
                        }
                        const size_t n = static_cast<size_t>(yy) * w + xx;
                        if (source[n] != kHardware || (original[n] & 0xFFFFFFu) != (raw[n] & 0xFFFFFFu)) {
                            hardware = false;
                            break;
                        }
                    }
                }
                if (hardware) {
                    picture[p] = (e & 0xFF000000u) | (filtered[p] & 0xFFFFFFu);
                    continue;
                }
                // Synthetic data supplies the visible source but not necessarily
                // its hidden samples. Keep edges between distinct sources sharp.
                if (source[p] == kHardware) {
                    continue;
                }
                const auto get = [&](int dx, int dy) {
                    const int xx = x + dx, yy = y + dy;
                    if (xx < 0 || xx >= w || yy < 0 || yy >= kHeight) {
                        return e;
                    }
                    const size_t n = static_cast<size_t>(yy) * w + xx;
                    return source[n] == source[p] && !fix[n] ? original[n] : e;
                };
                const auto block = SoftEdges::Scale(get(-1, -1), get(0, -1), get(1, -1),
                    get(-1, 0), e, get(1, 0), get(-1, 1), get(0, 1), get(1, 1));
                unsigned sums[3] = {};
                for (const auto colour : block) {
                    for (int c = 0; c < 3; ++c) {
                        sums[c] += (colour >> (8 * c)) & 255;
                    }
                }
                picture[p] = (e & 0xFF000000u) | (sums[2] / 9 << 16) | (sums[1] / 9 << 8) | sums[0] / 9;
            }
        }
    }
};

} // namespace neogecomp
