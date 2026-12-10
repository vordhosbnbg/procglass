#version 450

layout(location = 0) in uvec2 capture;
layout(location = 1) in vec2 values;
layout(location = 0) out vec4 ink;
layout(location = 1) out float dashPosition;
layout(location = 2) flat out uint dashed;

struct Span { uvec2 capture; vec2 values; };

#ifdef RESIDENT_VIEW
struct View {
#else
layout(push_constant) uniform View {
#endif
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
    uint spanInfo;
    Span edges[4];
#ifdef RESIDENT_VIEW
};
struct Entry { View parameters; uint indirect[12]; };
layout(set = 2, binding = 0, std430) readonly buffer Parameters { Entry entries[]; };
layout(push_constant) uniform Draw { uint index; } draw;
#define view entries[draw.index].parameters
#else
} view;
#endif

float heightAt(float value) {
    return view.origin.y + view.size.y - 1.0 - clamp(value / view.limit, 0.0, 1.0) * (view.size.y - 1.0);
}

void main() {
    Span span = Span(capture, values);
    if ((view.spanInfo & 0x80000000u) != 0u) {
        uint count = view.spanInfo & 0x3fffffffu;
        uint i = (uint(gl_InstanceIndex) - view.firstSlot) & 4095u;
        if (count <= 4u || i < 2u)
            span = view.edges[i];
        else if (i >= count - 2u)
            span = view.edges[4u - (count - i)];
        else if (i == 2u)
            span.values.y = span.capture.x == view.edges[1].capture.y ? view.edges[1].values.x : -1.0;
    }
    // Subtraction modulo 2^32 keeps a five-minute capture local even after weeks of uptime.
    ivec2 delta = clamp(ivec2(span.capture - view.startMs), ivec2(0), ivec2(view.durationMs));
    vec2 x = view.origin.x + vec2(delta) * (view.size.x / float(view.durationMs));
    float y = heightAt(span.values.x);
    int vertex = gl_VertexIndex;
    dashed = (view.spanInfo >> 30u) & 1u;
    vec2 pos;
    if (vertex < 4) {
        pos = vec2(vertex == 0 || vertex == 3 ? x.x : x.y, vertex < 2 ? y : view.origin.y + view.size.y);
        ink = unpackUnorm4x8(view.fill);
    } else {
        // Four fringe/core vertices at each independent end. A gap or a leading span
        // collapses its incoming vertical stroke to a degenerate triangle.
        bool horizontal = vertex >= 12;
        int local = (vertex - 4) % 8;
        float previous = uint(gl_InstanceIndex) != view.firstSlot && span.values.y >= 0.0 ? heightAt(span.values.y) : y;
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
    dashPosition = vertex >= 12 ? pos.x - view.origin.x : pos.y - view.origin.y;
    gl_Position = vec4(pos * view.scale + view.translation, 0, 1);
}
