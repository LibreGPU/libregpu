#version 450
layout(set = 0, binding = 0) uniform sampler2D texMask;
layout(push_constant) uniform PC {
    uint order; /* 0=RGB, 1=BGR, 2=VRGB, 3=VBGR */
} pc;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outColor;

void main() {
    vec2 uv = (pc.order >= 2u) ? fragUV.yx : fragUV;
    vec3 m = texture(texMask, uv).rgb;
    if ((pc.order & 1u) != 0u)
        m = m.bgr;
    vec3 bg = vec3(0.0);
    vec3 fg = vec3(1.0);
    outColor = vec4(mix(bg, fg, m), 1.0);
}
