#version 450
layout(location = 0) in uvec2 capture;
layout(location = 1) in vec4 values;
layout(location = 2) in uint coverage;
layout(location = 0) out vec4 ink;
layout(location = 1) out float dashPosition;
layout(location = 2) flat out uint dashed;

layout(push_constant) uniform View {
    vec2 scale, translate, origin;
    float width, bottom;
    uint startMs; int durationMs; float limit;
    uint oldest, metric, stroke, fill, partial;
} view;

void main() {
    dashPosition = 0.0;
    dashed = 0u;
    int v = gl_VertexIndex;
    uint bit = 1u << view.metric;
    bool marker = v >= 12;
    if ((coverage & bit) == 0u || (marker && (coverage & (bit << 4u)) == 0u)) {
        gl_Position = vec4(0, 0, 0, 1);
        ink = vec4(0);
        return;
    }
    ivec2 delta = ivec2(capture - view.startMs);
    delta.x = max(delta.x, int(view.oldest - view.startMs));
    // Match the CPU painter's multiply followed by a rounded division. Some
    // devices approximate floating-point division with a reciprocal multiply.
    precise vec2 product = view.width * vec2(delta);
    float duration = float(view.durationMs);
    precise vec2 quotient = product / duration;
    precise vec2 residual = fma(-quotient, vec2(duration), product);
    precise vec2 corrected = quotient + residual / duration;
    precise vec2 x = view.origin.x + corrected;
    precise float y = view.bottom - 1.0 - (values[view.metric] / view.limit) * (view.bottom - view.origin.y - 2.0);
    vec2 p;
    if (v < 4) {
        p = vec2(v == 0 || v == 3 ? x.x : x.y, v < 2 ? y : view.bottom);
        ink = unpackUnorm4x8(view.fill);
    } else {
        // ImGui centers strokes at a half-pixel offset. A 1.5-unit stroke has a
        // half-unit opaque core. The 1-unit partial-coverage marker peaks at its center.
        int local = (v - 4) % 8;
        int edge = local % 4;
        bool outside = edge == 0 || edge == 3;
        float offset = (marker ? 0.0 : 0.25) + (outside ? 1.0 : 0.0);
        p = vec2(local < 4 ? x.x : x.y, marker ? view.origin.y + 1.0 : y) + 0.5;
        p.y += edge < 2 ? -offset : offset;
        ink = unpackUnorm4x8(marker ? view.partial : view.stroke);
        if (outside)
            ink.a = 0.0;
    }
    gl_Position = vec4(p * view.scale + view.translate, 0, 1);
}
