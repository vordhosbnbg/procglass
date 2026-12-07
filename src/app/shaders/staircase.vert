#version 450

layout(location = 0) in uvec2 capture;
layout(location = 1) in vec2 values;
layout(location = 0) out vec4 ink;

layout(push_constant) uniform View {
    vec2 scale;
    vec2 translation;
    vec2 origin;
    vec2 size;
    uint startMs;
    int durationMs;
    float limit;
    float fringe;
    uint stroke;
    uint fill;
    uint firstSlot;
} view;

float heightAt(float value) {
    return view.origin.y + view.size.y - 1.0 - clamp(value / view.limit, 0.0, 1.0) * (view.size.y - 1.0);
}

void main() {
    // Subtraction modulo 2^32 keeps a five-minute capture local even after weeks of uptime.
    ivec2 delta = clamp(ivec2(capture - view.startMs), ivec2(0), ivec2(view.durationMs));
    vec2 x = view.origin.x + vec2(delta) * (view.size.x / float(view.durationMs));
    float y = heightAt(values.x);
    int vertex = gl_VertexIndex;
    vec2 pos;
    if (vertex < 4) {
        pos = vec2(vertex == 0 || vertex == 3 ? x.x : x.y, vertex < 2 ? y : view.origin.y + view.size.y);
        ink = unpackUnorm4x8(view.fill);
    } else {
        // Four fringe/core vertices at each independent end. A gap or a leading span
        // collapses its incoming vertical stroke to a degenerate triangle.
        bool horizontal = vertex >= 12;
        int local = (vertex - 4) % 8;
        float previous = uint(gl_InstanceIndex) != view.firstSlot && values.y >= 0.0 ? heightAt(values.y) : y;
        float normal = horizontal ? -sign(x.y - x.x) : sign(y - previous);
        pos = vec2(horizontal && local >= 4 ? x.y : x.x, !horizontal && local < 4 ? previous : y) + 0.5;
        int edge = local % 4;
        float inner = (1.3 - view.fringe) * 0.5;
        float distance = edge == 0 || edge == 3 ? inner + view.fringe : inner;
        distance *= edge < 2 ? normal : -normal;
        pos += horizontal ? vec2(0.0, distance) : vec2(distance, 0.0);
        ink = unpackUnorm4x8(view.stroke);
        if (edge == 0 || edge == 3)
            ink.a = 0.0;
    }
    gl_Position = vec4(pos * view.scale + view.translation, 0, 1);
}
