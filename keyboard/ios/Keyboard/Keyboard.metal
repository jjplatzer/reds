#include <metal_stdlib>
using namespace metal;

struct Instance {
  float4 rect, color, region;
};
struct Vertex {
  float4 position [[position]];
  float3 surface;
  float2 local, size, uv;
  float4 color;
  float pressed, angle;
};

float rounded(float2 p, float2 size, float radius) {
  float2 d = abs(p - size * .5) - size * .5 + radius;
  return length(max(d, 0.f)) + min(max(d.x, d.y), 0.f) - radius;
}

vertex Vertex keyboardVertex(uint v [[vertex_id]], uint i [[instance_id]],
                             constant Instance* items [[buffer(0)]],
                             constant float4& transform [[buffer(1)]],
                             constant float4& screen [[buffer(2)]],
                             constant float* travel [[buffer(3)]]) {
  Instance item = items[i];
  // The alpha slot holds two exact integers, keeping UVs at full precision.
  uint code = uint(item.color.w);
  int kind = int(code & 7);
  uint key = code >> 3;
  item.color.w = float(kind);
  float press = travel[key];
  float2 st = kind == 3 ? float2(v % 25, v / 25) / 24.f : float2(v % 2, v / 2);
  float2 size = item.rect.zw;
  float2 p = st * size;
  float z = 0;
  if (kind == 3) {
    // Keep bevels the same width on a space bar and on a unit key.
    p.x += (size.x - 1.f) * (smoothstep(.2f, .8f, st.x) - st.x);
    float edge = -rounded(p, size, .13);
    float dish = dot(st - .5, st - .5);
    z = (.16 - .07 * press) * smoothstep(.01f, .195f, edge) + .092 * dish;
  }
  float2 xy = item.rect.xy + p;
  if (kind >= 3) xy.y += press * .036;
  Vertex out;
  out.surface = float3(xy, z);
  out.local = p;
  out.size = size;
  out.color = item.color;
  out.pressed = press;
  out.angle = screen.z;
  out.uv = mix(item.region.xy, item.region.zw, st);
  float2 ndc = (xy * transform.zw + transform.xy) / screen.xy * 2 - 1;
  out.position = float4(ndc.x, -ndc.y, .5 - z, 1);
  return out;
}

float noise(float2 p) {
  float3 a = fract(float3(p.xyx) * float3(.1031, .103, .0973));
  a += dot(a, a.yzx + 33.33);
  return fract((a.x + a.y) * a.z) - .5;
}
fragment float4 plastic(Vertex in [[stage_in]],
                        texture2d<float> ink [[texture(0)]]) {
  float2 p = in.local, s = in.size;
  float3 base = in.color.rgb;
  int kind = int(in.color.w + .5);
  if (kind == 4) {
    constexpr sampler linearFilter(coord::normalized, filter::linear,
                                   address::clamp_to_edge);
    return float4(base, ink.sample(linearFilter, in.uv).r);
  }
  float grain = noise(floor(in.surface.xy * 183));
  float d = -rounded(p, s, kind == 0 ? .17 : .09);
  float aa = max(fwidth(d), .0001f);
  float alpha = smoothstep(0.f, aa, d);
  if (kind == 0) {
    float seam = abs(d - .69);
    float light = .98 + .25 * in.local.x / s.x - .36 * p.y / s.y;
    light += .28 * exp(-length((p / s - float2(.71, .15)) * float2(3, 5)));
    light -= .18 * smoothstep(s.y - .28, s.y - .21, p.y);
    light += .17 * exp(-abs(d - .08) * 33) - .32 * exp(-seam * 72);
    light -= .31 * (1 - smoothstep(.04f, .31f, d));
    return float4(base * light + .077 * grain, alpha);
  }
  if (kind == 1) {
    float2 q = p / s * 2 - 1;
    float hub = 1 - smoothstep(.82f, .90f, length(q * float2(1.03, .86)));
    float ridge = sin(70 * q.x + in.angle + q.y * 12) *
                  sin(70 * q.x + in.angle - q.y * 12);
    return float4(
        base * (.28 + hub * (1.15 + .51 * ridge + .92 * (1 - abs(q.x)))) +
            .04 * grain,
        alpha);
  }
  if (kind == 2) {
    float2 offset = float2(.016, .038) * (1 - in.pressed);
    float shadow = -rounded(p - offset, s, .14);
    return float4(base, max(smoothstep(.03f, .06f, d),
                            .72 * smoothstep(0.f, .10f, shadow)));
  }
  float3 normal = normalize(cross(dfdx(in.surface), dfdy(in.surface)));
  float3 light = normalize(float3(-.25, -.46, 1));
  float diffuse = max(0.f, dot(normal, light));
  float spec =
      pow(max(0.f, dot(normal, normalize(light + float3(0, 0, 1)))), 56.f);
  float edge = smoothstep(.012f, .16f, d);
  float shade =
      (.44 + .61 * diffuse) * (.64 + .36 * edge) * (1 - .14 * in.pressed);
  float rim = exp(-abs(d - .17) * 75);
  return float4(base * shade + .09 * spec + .06 * rim + .047 * grain,
                smoothstep(.013f, .013f + aa, d));
}
