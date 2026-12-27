// post_shaders.inc: the final-picture shaders (upscaler, sharpener, menu overlay). Our own code; HLSL for Direct3D 11, shader model 4.
// One source, several entry points: vs (full screen triangle), ps_easu, ps_cas, ps_dim, ps_ovl.
//   a = (source width, source height, destination width, destination height)   b = (x offset of the destination in the window, y offset, sharpness 0..1, 0)
static const char* kPostShader = R"HLSL(
cbuffer P : register(b0) { float4 a; float4 b; };
Texture2D t : register(t0);
struct VO { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
VO vs(uint id : SV_VertexID) {
  VO o; float2 uv = float2((id << 1) & 2, id & 2); o.uv = uv;
  o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1); return o;
}
float lum(float3 c) { return dot(c, float3(0.299, 0.587, 0.114)); }
float3 ld(int2 p) {
  p = clamp(p, int2(0, 0), int2((int)a.x - 1, (int)a.y - 1));
  return t.Load(int3(p, 0)).rgb;
}
// a close fit of the Lanczos 2 curve, as a function of the squared distance (zero from 2 pixels on)
float kern(float r2) {
  r2 = min(r2, 4.0);
  float wb = 0.4 * r2 - 1.0; float wa = 0.25 * r2 - 1.0;
  return (1.5625 * wb * wb - 0.5625) * wa * wa;
}
// Edge directed upscaler: finds which way the local edge runs from the 4x4 neighbourhood, then filters with a kernel that is
// narrow across the edge and long along it, so edges stay sharp and do not stair-step. Ringing is clamped to the 4 nearest pixels.
float4 ps_easu(VO i) : SV_Target {
  float2 dp = i.pos.xy - b.xy;
  float2 sp = dp * (a.xy / a.zw) - 0.5;
  float2 fl = floor(sp); float2 f = sp - fl; int2 ip = int2(fl);
  float3 c[16]; float l[16];
  [unroll] for (int y = 0; y < 4; y++) {
    [unroll] for (int x = 0; x < 4; x++) {
      float3 v = ld(ip + int2(x - 1, y - 1)); c[y * 4 + x] = v; l[y * 4 + x] = lum(v);
    }
  }
  float2 g5 = float2(l[6] - l[4], l[9] - l[1]);
  float2 g6 = float2(l[7] - l[5], l[10] - l[2]);
  float2 g9 = float2(l[10] - l[8], l[13] - l[5]);
  float2 g10 = float2(l[11] - l[9], l[14] - l[6]);
  float3 t5 = float3(g5.x * g5.x, g5.y * g5.y, g5.x * g5.y);
  float3 t6 = float3(g6.x * g6.x, g6.y * g6.y, g6.x * g6.y);
  float3 t9 = float3(g9.x * g9.x, g9.y * g9.y, g9.x * g9.y);
  float3 t10 = float3(g10.x * g10.x, g10.y * g10.y, g10.x * g10.y);
  float3 jt = lerp(lerp(t5, t6, f.x), lerp(t9, t10, f.x), f.y);
  float tr = jt.x + jt.y;
  float dd = sqrt((jt.x - jt.y) * (jt.x - jt.y) + 4.0 * jt.z * jt.z);
  float l1 = 0.5 * (tr + dd); float l2 = 0.5 * (tr - dd);
  float2 n = float2(jt.z, l1 - jt.x);
  if (dot(n, n) < 1e-10) n = float2(l1 - jt.y, jt.z);
  float nl = dot(n, n);
  if (nl > 1e-10) n = n * rsqrt(nl); else n = float2(1.0, 0.0);
  float coh = (l1 - l2) / (l1 + l2 + 1e-6);
  float st = smoothstep(0.04, 0.25, sqrt(max(l1, 0.0))) * saturate(coh);
  float2 e = float2(-n.y, n.x);
  float kc = lerp(1.0, 1.4, st); float ka = lerp(1.0, 0.75, st);
  float3 sum = float3(0, 0, 0); float ws = 0.0;
  [unroll] for (int y2 = 0; y2 < 4; y2++) {
    [unroll] for (int x2 = 0; x2 < 4; x2++) {
      float2 d = float2((float)x2 - 1.0, (float)y2 - 1.0) - f;
      float ac = dot(d, n) * kc; float al = dot(d, e) * ka;
      float w = kern(ac * ac + al * al);
      sum += c[y2 * 4 + x2] * w; ws += w;
    }
  }
  float3 o;
  if (ws > 0.01) o = sum / ws; else o = lerp(lerp(c[5], c[6], f.x), lerp(c[9], c[10], f.x), f.y);
  float3 mn = min(min(c[5], c[6]), min(c[9], c[10]));
  float3 mx = max(max(c[5], c[6]), max(c[9], c[10]));
  return float4(clamp(o, mn, mx), 1.0);
}
// Contrast adaptive sharpening: each pixel is pushed away from its four neighbours, less where the picture is already near black or white.
float4 ps_cas(VO i) : SV_Target {
  int2 p = int2(floor(i.pos.xy - b.xy));
  float3 e = ld(p); float3 n = ld(p + int2(0, -1)); float3 s2 = ld(p + int2(0, 1)); float3 w = ld(p + int2(-1, 0)); float3 r = ld(p + int2(1, 0));
  float3 mn = min(e, min(min(n, s2), min(w, r)));
  float3 mx = max(e, max(max(n, s2), max(w, r)));
  float3 amp = sqrt(saturate(min(mn, 1.0 - mx) / max(mx, 1e-4)));
  float3 wt = amp * (-0.2 * b.z);
  float3 o = ((n + s2 + w + r) * wt + e) / (1.0 + 4.0 * wt);
  return float4(saturate(o), 1.0);
}
// menu: darken what is below (premultiplied alpha: black with alpha a.z), then the menu picture itself (a texture of premultiplied RGBA)
float4 ps_dim(VO i) : SV_Target { return float4(0, 0, 0, a.z); }
float4 ps_ovl(VO i) : SV_Target { return t.Load(int3(int2(floor(i.pos.xy - b.xy)), 0)); }
)HLSL";
