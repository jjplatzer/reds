#version 450
layout(set = 2, binding = 0) uniform sampler2D image;
layout(set = 3, binding = 0, std140) uniform Parameters { vec4 options; } params;
layout(location = 0) in vec2 texcoord;
layout(location = 1) in vec4 foreground;
layout(location = 2) in vec4 backdrop;
layout(location = 0) out vec4 outputColor;
layout(set = 3, binding = 1, std140) uniform Stipple { uvec4 rows[8]; } mask;
// Exact restrictionAreaStipple bitmap from VICE STARS (OpenGL polygon stipple).
const uint restrictionAreaPattern[32] = uint[32](
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u,
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u,
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u,
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u,
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u,
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u,
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u,
    0x88888888u, 0x00000000u, 0x22222222u, 0x00000000u
);

// Exact restrictionAreaHighDPIStipple bitmap from VICE STARS (OpenGL polygon stipple).
const uint restrictionAreaHighDPIPattern[32] = uint[32](
    0xC0C0C0C0u, 0xC0C0C0C0u, 0x00000000u, 0x00000000u,
    0x0C0C0C0Cu, 0x0C0C0C0Cu, 0x00000000u, 0x00000000u,
    0xC0C0C0C0u, 0xC0C0C0C0u, 0x00000000u, 0x00000000u,
    0x0C0C0C0Cu, 0x0C0C0C0Cu, 0x00000000u, 0x00000000u,
    0xC0C0C0C0u, 0xC0C0C0C0u, 0x00000000u, 0x00000000u,
    0x0C0C0C0Cu, 0x0C0C0C0Cu, 0x00000000u, 0x00000000u,
    0xC0C0C0C0u, 0xC0C0C0C0u, 0x00000000u, 0x00000000u,
    0x0C0C0C0Cu, 0x0C0C0C0Cu, 0x00000000u, 0x00000000u
);

void main() {
    int mode = int(params.options.x);
    if (mode >= 3) {
        int x = int(floor(gl_FragCoord.x)) & 31;
        int y = int(floor(params.options.y - gl_FragCoord.y)) & 31;
        uint row = mode == 6 ? restrictionAreaPattern[y] : mode == 7 ? restrictionAreaHighDPIPattern[y] : mask.rows[y/4][y%4];
        if ((row & (1u << uint(31 - x))) == 0u) discard;
    }
    if (mode == 1) outputColor = texture(image, texcoord) * foreground;
    else if (mode == 2) {
        float alpha = texture(image, texcoord).r;
        // Preserve REDS' bitmap compositing, including its alpha calculation.
        outputColor = mix(backdrop, vec4(foreground.rgb, alpha), alpha);
    } else outputColor = foreground;
}
