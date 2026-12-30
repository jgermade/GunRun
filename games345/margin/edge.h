// SPDX-License-Identifier: GPL-3.0-only
// Display only. Keep the original picture, FIX grid, timing and save format intact.
#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>
#include "../../lib/neogecomp/machine/soft_edges.h"
namespace ms3edge {
inline int width() {
    static const int mode=[](){
        const char *p=std::getenv("NEOGEOMP_WIDTH");
        if (!p) return 320;
        return std::strcmp(p,"400")==0?400:std::strcmp(p,"360")==0?360:320;
    }();
    return mode;
}
inline bool extended() {
    static const bool enabled=[](){
        const char *p=std::getenv("NEOGEOMP_EXTENDED");
        return p&&std::strcmp(p,"1")==0;
    }();
    return enabled;
}
// The hardware wraps X to nine bits. Keep pre-FIX pixels in native addresses and
// apply the normal line palette and shadow for off-screen samples.
struct Border {
    uint32_t rgb[224][512]{};
    neogecomp::SoftWideImage soft;
};
inline thread_local Border edge;
void compose(const uint32_t *in,std::vector<uint32_t>& out);
}
