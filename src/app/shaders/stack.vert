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
layout(location = 0) flat out uint base;
layout(location = 1) out float coverage;
const int corner[6] = int[6](0, 1, 2, 0, 2, 3);

void main() {
    uint i = uint(gl_InstanceIndex);
    // The first 4096 three-word slots describe capture groups. The packed sample
    // columns follow in their own serial-indexed ring in the same storage buffer.
    const uint capacity = 4096u;
    uint index = ((view.first + i) & (capacity - 1u)) * 3u;
    uvec3 group;
    if (i == 0u && (view.patches & 1u) != 0u)
        group = view.left.xyz;
    else if (i + 1u == view.count && (view.patches & 2u) != 0u)
        group = view.right.xyz;
    else
        group = uvec3(words[index], words[index + 1u], words[index + 2u]);
    base = 3u * capacity + group.z * view.stride;
    int c = corner[gl_VertexIndex % 6];
    int delta = clamp(int((c == 0 || c == 3 ? group.x : group.y) - view.startMs), 0, view.durationMs);
    precise float x = view.origin.x + float(delta) * (view.size.x / float(view.durationMs));
    float bottom = view.origin.y + view.size.y;
    float y;
    coverage = 0.0;
    if (gl_VertexIndex < 6) {
        y = c < 2 ? bottom - float(words[base + 1u]) / view.density : bottom;
    } else {
        float height = uintBitsToFloat(words[base]);
        float center = (bottom - 1.0 - height) + 0.5;
        x += 0.5;
        coverage = c < 2 ? -view.fringe : view.fringe;
        y = center + coverage;
        base = 0u;
    }
    gl_Position = vec4(vec2(x, y) * view.scale + view.translate, 0, 1);
}
