#version 450
layout(location = 0) in vec4 fragCol;
layout(location = 0) out vec4 out0;
layout(location = 1) out vec4 out1;
void main() {
    out0 = fragCol;
    out1 = vec4(1.0 - fragCol.r, 1.0 - fragCol.g, fragCol.b, 1.0);
}
