#version 450
layout(location = 0) in vec4 ink;
layout(location = 1) in vec2 atlasUV;
layout(location = 0) out vec4 color;
layout(set = 0, binding = 0) uniform texture2D atlas;
layout(set = 1, binding = 0) uniform sampler linearSampler;
void main() {
    color = ink * texture(sampler2D(atlas, linearSampler), atlasUV);
}
