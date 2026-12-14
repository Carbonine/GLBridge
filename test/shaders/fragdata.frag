#version 130
in vec2 v_texCoord;
out vec4 fragColor;
uniform sampler2D u_texture;
void main() {
    gl_FragData[0] = vec4(texture2D(u_texture, v_texCoord).rgb, 1.0);
}
