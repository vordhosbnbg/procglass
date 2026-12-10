#version 450
layout(location = 0) in vec4 ink;
layout(location = 1) in float dashPosition;
layout(location = 2) flat in uint dashed;
layout(location = 0) out vec4 color;
void main() {
    if (dashed != 0u && mod(dashPosition, 8.0) >= 5.0)
        discard;
    color = ink;
}
