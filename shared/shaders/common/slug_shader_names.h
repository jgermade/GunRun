// SPDX-License-Identifier: GPL-3.0-only
// The Shader setting's choices in all six games and the launcher, in the menu's order: the one table.
// runtime/own_shader.h's ids and their numbers in older files are checked against it.
#pragma once
#include "own_shader.h"
#include "../recomp-common/settings.h"
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace neogecomp {
struct SlugShader {
    const char *id, *name, *file; // In settings.ini; in the menus; under shaders/ beside the program
};

constexpr SlugShader kSlugShaders[] = {
    {"off", "Off", ""},
    {"crt", "CRT Geom", "crt/crt-geom.slangp"},
    {"crt-lottes", "CRT Lottes", "crt/crt-lottes.slangp"},
    {"crt-royale", "CRT Royale", "crt/crt-royale.slangp"},
    {"crt-guest", "CRT Guest", "crt/crt-guest-advanced-fast.slangp"},
    {"crt-light", "CRT Light", "crt/zfast-crt.slangp"},
    {"crt-newpixie", "CRT Newpixie", "crt/newpixie-crt.slangp"},
    {"scanlines-light", "Scanlines: light", "scanlines/scanline-fract.slangp"},
    {"scanlines-strong", "Scanlines: strong", "interpolation/sharp-bilinear-scanlines.slangp"},
    {"scanlines-ossc", "Scanlines: OSSC", "slug/scanlines-ossc.slangp"},
    {"scanlines-dark", "Scanlines: dark", "slug/scanlines-dark.slangp"},
    {"sharp-bilinear", "Sharp bilinear", "slug/sharp-bilinear.slangp"},
    {"bilinear", "Bilinear", "slug/bilinear.slangp"},
    {"xbrz", "xBRZ", "xbrz/xbrz-freescale-multipass.slangp"},
    {"scalefx", "ScaleFX", "scalefx/scalefx.slangp"},
    {"soft-edges-screen", "Soft edges (screen)", "slug/soft-edges-screen.slangp"},
    {"your-own", "Your own", ""},
};
static_assert(std::size(kSlugShaders) == kShaderCount);

constexpr bool SlugShaderIdsAgree() {
    for (size_t i = 0; i < kShaderCount; i++) {
        if (std::string_view(kSlugShaders[i].id) != kShaderIds[i]) {
            return false;
        }
    }
    return true;
}

static_assert(SlugShaderIdsAgree(), "the ids are runtime/own_shader.h's");

inline std::vector<std::string> SlugShaderNames() {
    std::vector<std::string> names;
    for (const SlugShader &shader : kSlugShaders) {
        names.push_back(shader.name);
    }
    return names;
}

// The Shader setting itself, for every list it is in: 3, 4 and 5's (runtime/features.cpp), 1, 2 and X's menu and the
// launcher's
inline recomp::FeatureInfo SlugShaderFeature(const char *category = "Display", unsigned flags = 0) {
    return {"shader", category, "Shader",
        "Makes the picture look like an old monitor, using RetroArch's shaders. CRT Geom is a curved arcade monitor. "
        "CRT Lottes is bright and slightly curved. CRT Guest is flat and sharp. CRT Royale is the closest to a real monitor's glass, and "
        "the slowest. CRT Light suits slower computers. CRT Newpixie adds ghosting, a slight curve and color fringes. "
        "Scanlines adds only the lines. Bilinear softens the whole picture, and Sharp bilinear only the edges of the pixels. "
        "xBRZ and ScaleFX smooth out the pixels instead. Soft edges (screen) rounds diagonal pixel corners in the composed picture, including the HUD; unlike native Soft edges, it cannot separate objects. Your own uses a .slangp preset "
        "from the shaders folder, which you pick under Your own preset.",
        flags | recomp::kFeatureMenuChoices, SlugShaderNames(), {kShaderIds, kShaderIds + kShaderCount},
        {std::begin(kShaderNumbered), std::end(kShaderNumbered)}};
}

// What draws them (slug_shade_vk.h, or OpenGL), for the same lists; only looked at while there is a shader
inline recomp::FeatureInfo SlugShaderDriver(const char *category = "Display", unsigned flags = 0) {
    return {"shader_driver", category, "Graphics driver",
        "What draws the shaders. Automatic uses Vulkan, or OpenGL if your PC can't run it. Only change this if the "
        "picture looks wrong.",
        flags, {"Automatic", "Vulkan", "OpenGL"}, {"auto", "vulkan", "opengl"}};
}
} // namespace neogecomp
