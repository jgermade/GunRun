// SPDX-License-Identifier: GPL-3.0-only
// Screen-space corner coverage. The input is already composited: this is
// deliberately separate from native, object-aware Soft edges.
#version 450

layout(std140, set = 0, binding = 0) uniform UBO {
    mat4 MVP;
} global;

#pragma stage vertex
layout(location = 0) in vec4 Position;
layout(location = 1) in vec2 TexCoord;
layout(location = 0) out vec2 vTexCoord;
void main() {
    gl_Position = global.MVP * Position;
    vTexCoord = TexCoord;
}

#pragma stage fragment
layout(set = 0, binding = 1) uniform sampler2D Source;
layout(location = 0) in vec2 vTexCoord;
layout(location = 0) out vec4 FragColor;

vec4 pixel(ivec2 p, ivec2 extent) {
    return texelFetch(Source, clamp(p, ivec2(0), extent - 1), 0);
}
bool same(vec4 a, vec4 b) {
    // Match exact source texels; don't blur gradients or texture noise.
    return all(lessThanEqual(abs(a - b), vec4(0.5 / 255.0)));
}
vec4 corner(vec4 center, vec4 a, vec4 b, vec4 oppositeA, vec4 oppositeB) {
    return same(a,b) && !same(a,oppositeA) && !same(b,oppositeB)
           ? (a - center) : vec4(0.0);
}
void main() {
    ivec2 extent = textureSize(Source, 0);
    ivec2 p = ivec2(vTexCoord * vec2(extent));
    vec4 c = pixel(p, extent), n = pixel(p + ivec2(0,-1), extent);
    vec4 s = pixel(p + ivec2(0,1), extent), w = pixel(p + ivec2(-1,0), extent);
    vec4 e = pixel(p + ivec2(1,0), extent);
    // 3x3 EPX-style corner coverage at the source resolution (four
    // corners, each worth one of nine subpixels). Horizontal and vertical
    // lines, uniform colors and single pixels are left unchanged.
    vec4 delta = corner(c,n,w,s,e) + corner(c,n,e,s,w)
               + corner(c,s,w,n,e) + corner(c,s,e,n,w);
    FragColor = c + delta / 9.0;
}
