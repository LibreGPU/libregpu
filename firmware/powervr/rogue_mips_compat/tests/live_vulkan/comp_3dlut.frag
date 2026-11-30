#version 450
layout(set = 0, binding = 0) uniform sampler3D lut3d;
layout(location = 0) in vec4 fragCol;
layout(location = 0) out vec4 outCol;

void main() {
    /* 2x2x2 3D LUT texel-center remap: c * (N - 1)/N + 0.5/N = c * 0.5 + 0.25 */
    vec3 coord = fragCol.rgb * 0.5 + vec3(0.25);
    outCol = vec4(texture(lut3d, coord).rgb, 1.0);
}
