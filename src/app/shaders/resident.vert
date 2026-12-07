#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 color;
layout(location = 0) out vec4 ink;
layout(location = 1) out vec2 atlasUV;

struct Entry { vec4 transform; vec4 reserved[10]; };
layout(set = 2, binding = 0, std430) readonly buffer Parameters { Entry entries[]; };
layout(push_constant) uniform Draw { uint index; } draw;

void main() {
    vec4 transform = entries[draw.index].transform;
    gl_Position = vec4(position * transform.xy + transform.zw, 0, 1);
    atlasUV = uv;
    ink = color;
}
