#version 450
layout(set = 0, binding = 0) uniform sampler2D tex;
layout(push_constant) uniform PC {
    vec2 halfpixel;
    float offset;
} pc;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outCol;

void main() {
    vec2 d = pc.halfpixel * pc.offset;
    vec4 sum = texture(tex, fragUV) * 4.0;
    sum += texture(tex, fragUV - d);
    sum += texture(tex, fragUV + d);
    sum += texture(tex, fragUV + vec2(d.x, -d.y));
    sum += texture(tex, fragUV - vec2(d.x, -d.y));
    outCol = sum * 0.125;
}
