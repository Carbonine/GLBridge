#version 330 core
layout(location = 0) out vec4 outColor;
layout(location = 1) out vec4 outGlow;
in vec2 uv;
uniform sampler2D tex;
in float mode;
void main() {
    vec4 c = texture(tex, uv);
    outColor = mode > 0.5 ? c : vec4(1.0);
    outGlow = c * 0.5;
}
