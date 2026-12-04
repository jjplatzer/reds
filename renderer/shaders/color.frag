#version 450
layout(location = 0) out vec4 result;
layout(set = 2, binding = 0) uniform sampler2D radar;
layout(set = 2, binding = 1) uniform sampler3D colors;
void main() {
    vec4 signal = texelFetch(radar, ivec2(gl_FragCoord.xy), 0);
    float side = float(textureSize(colors, 0).x);
    vec3 address = (clamp(signal.rgb, 0.0, 1.0) * (side - 1.0) + 0.5) / side;
    result = vec4(texture(colors, address).rgb, signal.a);
}
