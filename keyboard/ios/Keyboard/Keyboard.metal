#include <metal_stdlib>
using namespace metal;

struct Instance {
  float4 rect, color, region;
};
struct Vertex {
  float4 position [[position]];
  float3 normal;
  float4 crown [[flat]];
  float2 board;
  float2 local, size, uv;
  float4 color;
  float pressed, angle;
};

float rounded(float2 p, float2 size, float radius) {
  float2 d = abs(p - size * .5) - size * .5 + radius;
  return length(max(d, 0.f)) + min(max(d.x, d.y), 0.f) - radius;
}

float crownDistance(float2 p, float2 size, float4 crown) {
  float2 extent = crown.xy * .5f;
  float2 q = abs(p - size * .5f);
  float2 t = q.yx / extent.yx;
  float2 d = q + crown.w * t * t - extent + crown.z;
  return length(max(d, 0.f)) + min(max(d.x, d.y), 0.f) - crown.z;
}

// Interpolate between the skirt and the measured face, including unequal bevels.
float shoulder(float depth, float distanceToFace) {
  float rise = max(depth + .032f, 0.f);
  return rise / max(rise + max(distanceToFace, 0.f), .0001f);
}

float capHeight(float2 p, float2 size, float press, float4 crown) {
  float2 q = p / size - .5;
  float2 shift = q * .065;
  float t = shoulder(-rounded(p, size, .085), crownDistance(p, size, crown));
  float dish = dot(shift, q * float2(1.9, .8));
  return smoothstep(0.f, 1.f, t) * (.152 - .065 * press + dish);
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
  float3 normal = float3(0, 0, 1);
  if (kind == 3) {
    // Keep bevels the same width on a space bar and on a unit key.
    p.x += (size.x - 1.f) * (smoothstep(.2f, .8f, st.x) - st.x);
    z = capHeight(p, size, press, item.region);
    float2 h = float2(.023, 0);
    float dx = capHeight(p + h, size, press, item.region) - capHeight(p - h, size, press, item.region);
    float dy = capHeight(p + h.yx, size, press, item.region) - capHeight(p - h.yx, size, press, item.region);
    normal = normalize(float3(-dx, -dy, 2 * h.x));
  }
  float2 xy = item.rect.xy + p;
  if (kind >= 3) xy.y += press * .036;
  Vertex out;
  out.normal = normal;
  out.crown = item.region;
  out.board = xy;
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
  float grain = noise(floor(in.board * 183));
  float d = -rounded(p, s, kind == 0 ? .17 : .085);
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
    // Project the visible arc of a cylinder into its recessed slot.
    // Knurl spacing contracts toward the ends with the surface tangent.
    float x = clamp(q.x * 1.16f, -.999f, .999f);
    float z = sqrt(1 - x * x);
    float arc = asin(x);
    float rim = abs(q.y + .30 * z) - (.36 + .23 * z);
    float body = (1 - smoothstep(-.05f, .05f, rim)) *
                 (1 - smoothstep(.83f, .88f, abs(q.x)));
    float u = 63 * arc + in.angle;
    float v = q.y * 16;
    float knurl = sin(u + v) * sin(u - v);
    float glint = exp(-12 * (x + .10) * (x + .10));
    float light = .60 + .72 * z + 1.07 * glint + 1.30 * knurl * z;
    light *= 1 - .5 * smoothstep(.12f, .48f, q.y);
    return float4(mix(base * .26, base * light + .055 * grain, body), alpha);
  }
  if (kind == 2) {
    float2 offset = float2(.016, .038) * (1 - in.pressed);
    float shadow = -rounded(p - offset, s, .14);
    return float4(base, max(smoothstep(.03f, .06f, d),
                            .72 * smoothstep(0.f, .10f, shadow)));
  }
  float3 normal = normalize(in.normal);
  float3 light = normalize(float3(-.35, -.55, 1));
  float diffuse = max(0.f, dot(normal, light));
  float spec = pow(max(0.f, dot(normal, normalize(light + float3(0, 0, 1)))), 13.f);
  float rim = crownDistance(p, s, in.crown);
  float edge = smoothstep(0.f, 1.f, shoulder(d, rim));
  float shade = (.46 + .61 * diffuse) * (.81 + .19 * edge) * (1 - .14 * in.pressed);
  float texture = .048 * grain + .016 * noise(floor(in.board * 74));
  // Keep the narrow shoulder highlight independent of mesh subdivision.
  float lip = exp(-abs(rim) * 140);
  float face = 1 - smoothstep(-.008f, .008f, rim);
  return float4(base * shade + .031 * spec + .10 * lip + .055 * face + texture,
                smoothstep(.008f, .008f + aa, d));
}
