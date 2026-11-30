#version 450
layout(set = 0, binding = 0) uniform sampler2D texY;
layout(set = 0, binding = 1) uniform sampler2D texUV;
layout(location = 0) in vec2 fragUV;
layout(location = 0) out vec4 outCol;

void main() {
    /* BT.709 limited-range NV12 (Y in [16..235], Cb/Cr in [16..240]) -> RGB */
    float y = (texture(texY, fragUV).r - (16.0 / 255.0)) * (255.0 / 219.0);
    vec2 uv = texture(texUV, fragUV).rg - vec2(128.0 / 255.0);
    float r = y + 1.79274107 * uv.y;
    float g = y - 0.21324861 * uv.x - 0.53290933 * uv.y;
    float b = y + 2.11240179 * uv.x;
    outCol = vec4(clamp(vec3(r, g, b), 0.0, 1.0), 1.0);
}
