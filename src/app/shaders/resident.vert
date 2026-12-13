#version 450
layout(location = 0) in vec2 position;
layout(location = 1) in vec2 uv;
layout(location = 2) in vec4 color;
layout(location = 0) out vec4 ink;
layout(location = 1) out vec2 atlasUV;

struct Entry {
    vec4 transform;
    vec4 endpoints;
    vec4 normals;
    uint lineBase; // First vertex plus one. Zero selects ordinary mesh translation.
    vec4 reserved[7];
};
layout(set = 2, binding = 0, std430) readonly buffer Parameters { Entry entries[]; };
layout(push_constant) uniform Draw { uint index; } draw;

void main() {
    vec4 transform = entries[draw.index].transform;
    vec2 point = position;
    uint base = entries[draw.index].lineBase;
    if (base != 0u) {
        uint corner = uint(gl_VertexIndex) + 1u - base;
        vec4 ends = entries[draw.index].endpoints;
        vec4 offsets = entries[draw.index].normals;
        vec2 normal = corner < 2u ? offsets.xy : offsets.zw;
        point = (corner < 2u ? ends.xy : ends.zw) + ((corner & 1u) == 0u ? normal : -normal);
    }
    gl_Position = vec4(point * transform.xy + transform.zw, 0, 1);
    atlasUV = uv;
    ink = color;
}
