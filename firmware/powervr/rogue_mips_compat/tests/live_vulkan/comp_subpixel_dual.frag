#version 450
layout(set = 0, binding = 0) uniform sampler2D texMask;
layout(push_constant) uniform PC {
    uint order; /* 0=RGB, 1=BGR, 2=VRGB, 3=VBGR */
} pc;
layout(location = 0) in vec2 fragUV;
layout(location = 0, index = 0) out vec4 outColor;
layout(location = 0, index = 1) out vec4 outMask;

void main() {
    vec2 uv = (pc.order >= 2u) ? fragUV.yx : fragUV;
    vec3 m = texture(texMask, uv).rgb;
    if ((pc.order & 1u) != 0u)
        m = m.bgr;
    outColor = vec4(1.0, 1.0, 1.0, 1.0);
    outMask = vec4(m, 1.0);
}
