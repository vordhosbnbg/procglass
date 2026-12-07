#version 450
layout(std430, binding = 0) readonly buffer History { uint words[]; };
layout(push_constant) uniform View {
    vec2 scale, translate, origin, size;
    uint startMs; int durationMs; float density, fringe;
    uvec4 palette;
    uint first, count, stride, patches;
    uvec4 left, right;
    float bottomPixel;
} view;
layout(location = 0) flat in uint base;
layout(location = 1) in float coverage;
layout(location = 0) out vec4 color;

void main() {
    if (base == 0u) {
        color = unpackUnorm4x8(view.palette.x);
        // The one-pixel upper stroke has linear falloff about its center.
        color.a *= max(0.0, 1.0 - abs(coverage));
    } else {
        uint pixel = uint(clamp(view.bottomPixel - floor(gl_FragCoord.y), 0.0, float(words[base + 1u] - 1u)));
        uint packed = words[base + 2u + (pixel >> 4)];
        color = unpackUnorm4x8(view.palette[(packed >> ((pixel & 15u) * 2u)) & 3u]);
    }
}
