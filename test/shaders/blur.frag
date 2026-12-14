#version 130
#extension GL_ARB_explicit_attrib_location : require
#extension GL_ARB_explicit_uniform_location : require
precision highp float;

in vec2 v_texCoord;
out vec4 fragColor;

layout(location = 0) uniform sampler2D u_texture;
layout(location = 1) uniform vec2 u_texelSize;
layout(location = 2) uniform vec2 u_direction;
layout(location = 3) uniform float u_weights[3];

void main() {
    vec4 color = texture(u_texture, v_texCoord) * u_weights[0];
    color += texture(u_texture, v_texCoord + u_direction * u_texelSize) * u_weights[1];
    color += textureLod(u_texture, v_texCoord - u_direction * u_texelSize, 0.0) * u_weights[2];
    fragColor = vec4(round(color.rgb * 255.0) / 255.0, color.a);
}
