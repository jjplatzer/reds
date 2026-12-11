#version 450
layout(location = 0) out vec4 result;
layout(set = 2, binding = 0) uniform sampler2D radar;
layout(set = 2, binding = 1) uniform sampler3D colors;
layout(set = 3, binding = 0, std140) uniform Parameters { vec4 spread; } params;

vec4 signalAt(ivec2 p) {
    return texelFetch(radar, clamp(p, ivec2(0), textureSize(radar, 0)-1), 0);
}

vec3 lookup(vec3 signal) {
    float side = float(textureSize(colors, 0).x);
    return texture(colors, (signal * (side - 1.0) + 0.5) / side).rgb;
}

vec3 linearTexel(ivec2 p) {
    return lookup(signalAt(p).rgb);
}

vec3 linearSample(vec2 p) {
    ivec2 base = ivec2(floor(p));
    vec2 f = fract(p);
    vec3 c = linearTexel(base);
    if (f.x == 0.0 && f.y == 0.0) return c;
    return mix(mix(c, linearTexel(base + ivec2(1,0)), f.x),
               mix(linearTexel(base + ivec2(0,1)), linearTexel(base+1), f.x), f.y);
}

void main() {
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec4 signal = signalAt(p);
    float a = params.spread.z;
    if (a == 0.0) {
        result = vec4(lookup(signal.rgb), signal.a);
        return;
    }
    vec3 sum = vec3(0);
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x) {
            float weight = (x == 0 ? 1.0-2.0*a : a) * (y == 0 ? 1.0-2.0*a : a);
            sum += weight * linearSample(vec2(p) + vec2(x,y) * params.spread.xy);
        }
    vec3 c = clamp(sum, 0.0, 1.0);
    result = vec4(mix(1.055*pow(c, vec3(1.0/2.4))-0.055, 12.92*c,
                      lessThanEqual(c, vec3(0.0031308))), signal.a);
}
