#version 450
layout(set = 0, binding = 0) uniform UBO { vec4 scale; } ubo;
layout(set = 0, binding = 1) uniform sampler2D tex;
layout(push_constant) uniform PC { vec4 bias; } pc;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 outCol;
void main() {
    outCol = texture(tex, uv) * ubo.scale + pc.bias;
}
