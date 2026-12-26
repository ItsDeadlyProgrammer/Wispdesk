#pragma once

struct ShaderWallpaper {
    const wchar_t* id;
    const wchar_t* name;
    const char* body;
};

// Every wallpaper implements: float3 wall(float2 uv, float2 p, float t)
// uv is 0..1 with the origin at the bottom left, p is centred and aspect-corrected (y in -1..1).
inline const char* kShaderPrelude = R"(
cbuffer Frame : register(b0) { float2 res; float time; float pad; };
static const float PI = 3.14159265;
float hash1(float n) { return frac(sin(n) * 43758.5453); }
float hash(float2 p) { p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32); return frac(p.x * p.y); }
float2 hash2(float2 p) { return float2(hash(p), hash(p + 17.17)); }
float2 rot(float2 p, float a) { float s = sin(a), c = cos(a); return float2(c * p.x - s * p.y, s * p.x + c * p.y); }
float noise(float2 p) {
    float2 i = floor(p), f = frac(p); f = f * f * (3 - 2 * f);
    return lerp(lerp(hash(i), hash(i + float2(1, 0)), f.x), lerp(hash(i + float2(0, 1)), hash(i + 1), f.x), f.y);
}
float fbm(float2 p) {
    float v = 0, a = 0.5;
    [unroll] for (int i = 0; i < 4; i++) { v += a * noise(p); p = rot(p, 0.5) * 2.03 + 11.3; a *= 0.5; }
    return v;
}
float3 pal(float t, float3 a, float3 b, float3 c, float3 d) { return a + b * cos(2 * PI * (c * t + d)); }
float stars(float2 p, float density, float t) {
    float2 i = floor(p), f = frac(p) - 0.5; float h = hash(i);
    float2 o = (hash2(i + 3.1) - 0.5) * 0.7;
    return step(1 - density, h) * smoothstep(0.09, 0, length(f - o)) * (0.65 + 0.35 * sin(t * (1 + 3 * h) + h * 90));
}
)";

inline const char* kShaderMain = R"(
float4 vs(uint id : SV_VertexID) : SV_Position { return float4(id == 2 ? 3 : -1, id == 1 ? 3 : -1, 0, 1); }
float4 ps(float4 pos : SV_Position) : SV_Target {
    float2 uv = pos.xy / res; uv.y = 1 - uv.y;
    float2 p = (uv * 2 - 1) * float2(res.x / res.y, 1);
    float3 c = saturate(wall(uv, p, time));
    return float4(c + (hash(pos.xy) - 0.5) / 255.0, 1);
}
)";

inline const ShaderWallpaper kShaders[] = {
{L"aurora", L"Aurora", R"(
float3 wall(float2 uv, float2 p, float t) {
    float3 c = lerp(float3(0.01, 0.03, 0.08), float3(0.02, 0.01, 0.05), uv.y) + stars(p * 14, 0.12, t) * uv.y;
    [unroll] for (int i = 0; i < 3; i++) {
        float y = 0.05 + i * 0.22 + 0.35 * (fbm(float2(p.x * 0.8 + i * 7, t * 0.05)) - 0.5);
        float d = p.y - y; float ray = 0.5 + 0.5 * noise(float2(p.x * 9 + i * 5, t * 0.35));
        c += step(0, d) * exp(-d * 2.6) * smoothstep(0, 0.06, d) * ray * lerp(float3(0.1, 0.8, 0.45), float3(0.45, 0.2, 0.8), saturate(d * 1.5 + i * 0.2)) * 0.6;
    }
    float h = -0.62 + 0.22 * fbm(float2(p.x * 1.6, 3));
    return p.y < h ? float3(0.005, 0.012, 0.02) : c;
})"},
{L"nebula", L"Nebula", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 q = p * 1.2 + t * 0.01; float a = fbm(q + fbm(q * 1.7 + t * 0.02) * 1.8), b = fbm(q * 2.1 - a);
    float3 c = lerp(float3(0.01, 0.01, 0.04), float3(0.45, 0.1, 0.5), smoothstep(0.35, 0.8, a));
    c += float3(0.05, 0.3, 0.5) * smoothstep(0.45, 0.85, b) + float3(0.9, 0.45, 0.25) * pow(a * b, 3) * 3;
    return c + stars(p * 12, 0.15, t) + stars(p * 25 + 9, 0.1, t) * 0.6;
})"},
{L"galaxy", L"Spiral Galaxy", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 q = rot(p, 0.4); q.y *= 1.9; float r = length(q), a = atan2(q.y, q.x);
    float arm = 0.5 + 0.5 * cos(2 * a + 5 * log(r + 0.05) - t * 0.12);
    float n = fbm(rot(q, -t * 0.03 + 1.5 * log(r + 0.05)) * 5);
    float d = exp(-r * 2.2) * (0.25 + arm * n * 2.2);
    float3 c = d * lerp(float3(1, 0.75, 0.5), float3(0.35, 0.45, 1), saturate(r * 1.3)) + exp(-r * 9) * float3(1, 0.85, 0.6);
    return c + stars(p * 16, 0.12, t) * 0.8 + float3(0.008, 0.008, 0.02);
})"},
{L"starfield", L"Warp Stars", R"(
float3 wall(float2 uv, float2 p, float t) {
    float3 c = float3(0.005, 0.008, 0.02);
    [unroll] for (int i = 0; i < 6; i++) {
        float z = frac(i / 6.0 + t * 0.03); float s = lerp(18, 1, z);
        c += stars(p * s + i * 31.7, 0.16, 0) * z * smoothstep(1, 0.8, z) * lerp(float3(0.6, 0.75, 1), 1, hash1(i)) * 1.5;
    }
    return c;
})"},
{L"ocean", L"Moonlit Ocean", R"(
float3 wall(float2 uv, float2 p, float t) {
    float hz = 0.05; float2 m = float2(0.35, 0.55); float md = length(p - m);
    float3 sky = lerp(float3(0.05, 0.1, 0.2), float3(0.01, 0.02, 0.06), saturate(p.y));
    sky += smoothstep(0.125, 0.115, md) * float3(0.95, 0.93, 0.85) + exp(-md * 3.5) * float3(0.15, 0.18, 0.25);
    if (p.y > hz) return sky + stars(p * 14, 0.1, t) * smoothstep(0.1, 0.4, md);
    float z = 0.25 / (hz - p.y + 0.012); float2 w = float2(p.x * z, z);
    float n = noise(w * float2(3, 6) + float2(t * 0.25, t * 0.9)) * 0.6 + noise(w * float2(8, 14) - float2(t * 0.4, -t)) * 0.4;
    float glint = smoothstep(0.58, 0.8, n) * exp(-abs(p.x - m.x) * 2.6);
    return lerp(float3(0.01, 0.04, 0.09), float3(0.04, 0.09, 0.17), n) + glint * float3(0.8, 0.8, 0.7);
})"},
{L"caustics", L"Underwater Light", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 q = p * 3 - 250, i = q; float c = 1;
    [unroll] for (int n = 0; n < 4; n++) {
        float s = t * 0.35 * (1 - 3.5 / (n + 1));
        i = q + float2(cos(s - i.x) + sin(s + i.y), sin(s - i.y) + cos(s + i.x));
        c += 1 / length(float2(q.x / (sin(i.x + s) * 200), q.y / (cos(i.y + s) * 200)));
    }
    float v = pow(abs(1.17 - pow(c / 4, 1.4)), 8);
    return lerp(float3(0.0, 0.12, 0.25), float3(0.02, 0.42, 0.55), uv.y) + saturate(v) * float3(0.35, 0.6, 0.55);
})"},
{L"rain", L"Rain on Glass", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 off = 0; float sh = 0;
    [unroll] for (int k = 0; k < 2; k++) {
        float2 g = float2(9 + k * 6, 3 + k * 2); float2 q = p * g; float col = floor(q.x);
        q.y += t * (0.35 + 0.5 * hash1(col + k * 40)) + hash1(col) * 20; float2 id = floor(q), f = frac(q) - 0.5;
        float2 o = float2((hash(id) - 0.5) * 0.5, 0.2); float2 d = (f - o) / float2(1, g.x / g.y);
        float drop = smoothstep(0.16, 0.05, length(d)) * step(0.45, hash(id + 5));
        off += drop * d * 1.6; sh += drop;
    }
    float2 b = p * 2.2 + off * 5; float3 c = float3(0.02, 0.03, 0.06) + 0.05 * uv.y;
    [unroll] for (int i = 0; i < 9; i++) {
        float2 l = float2(hash1(i * 3.1) * 8 - 4, hash1(i * 7.7) * 2.6 - 1.8); float r = 0.25 + 0.25 * hash1(i);
        c += smoothstep(r, r * 0.55, length(b - l)) * pal(hash1(i * 1.9), 0.5, 0.45, 1, float3(0, 0.15, 0.35)) * 0.28;
    }
    return c + sh * 0.05;
})"},
{L"snow", L"Snowfall", R"(
float3 wall(float2 uv, float2 p, float t) {
    float3 c = lerp(float3(0.22, 0.29, 0.4), float3(0.04, 0.07, 0.15), uv.y);
    [unroll] for (int k = 0; k < 3; k++) {
        float x = p.x * (1.5 + k) + k * 9; float h = -0.25 - k * 0.22 + 0.28 * fbm(float2(x, k));
        c = lerp(c, lerp(float3(0.16, 0.22, 0.32), float3(0.6, 0.68, 0.78), k * 0.5), smoothstep(0, 0.012, h - p.y));
    }
    [unroll] for (int i = 1; i < 7; i++) {
        float s = 13.0 - i * 1.7; float2 q = p * s + float2(sin(t * 0.3 + i) * 0.6 + i * 7, t * (0.5 + 0.12 * i));
        float2 id = floor(q), f = frac(q) - 0.5; float2 o = (hash2(id) - 0.5) * 0.6;
        c += smoothstep(0.1, 0.02, length(f - o)) * step(0.55, hash(id + 2)) * (0.25 + i * 0.1);
    }
    return c;
})"},
{L"mountains", L"Misty Peaks", R"(
float3 wall(float2 uv, float2 p, float t) {
    float3 c = lerp(float3(0.98, 0.65, 0.45), float3(0.3, 0.35, 0.6), saturate(uv.y * 1.3 - 0.2));
    c += exp(-length(p - float2(-0.4, 0.25)) * 4) * float3(0.6, 0.4, 0.2);
    [unroll] for (int i = 0; i < 5; i++) {
        float f = i / 4.0; float x = p.x * (0.7 + f * 0.9) + i * 13 + t * 0.006 * (i + 1);
        float h = 0.28 - f * 0.95 + (0.75 - f * 0.25) * (fbm(float2(x * 1.3, i)) - 0.4);
        float3 m = lerp(float3(0.62, 0.5, 0.58), float3(0.05, 0.07, 0.14), f);
        float mist = saturate((h - p.y) * 1.6) * (1 - f) * 0.5;
        c = lerp(c, lerp(m, float3(0.95, 0.72, 0.6), mist), smoothstep(0, 0.006, h - p.y));
    }
    return c;
})"},
{L"dunes", L"Desert Dunes", R"(
float3 wall(float2 uv, float2 p, float t) {
    float3 c = lerp(float3(0.95, 0.6, 0.35), float3(0.18, 0.2, 0.42), saturate(uv.y * 1.4 - 0.35));
    c = lerp(c, float3(1, 0.92, 0.75), smoothstep(0.17, 0.16, length(p - float2(0.5, 0.3))));
    [unroll] for (int i = 0; i < 4; i++) {
        float x = p.x * (0.8 + i * 0.25) + i * 4.7; float h = 0.05 - i * 0.27 + 0.16 * sin(x * 1.7 + i) + 0.07 * sin(x * 3.1);
        float sl = cos(x * 1.7 + i); float rip = 0.03 * sin((p.y - h) * 90 + x * 9 + noise(p * 6) * 5 - t * 0.4);
        float3 s = lerp(float3(0.42, 0.18, 0.13), float3(0.92, 0.52, 0.28), smoothstep(-0.4, 0.6, sl)) * (1 - i * 0.14) + rip;
        c = lerp(c, s, smoothstep(0, 0.005, h - p.y));
    }
    return c;
})"},
{L"clouds", L"Drifting Clouds", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 q = float2(p.x, p.y * 1.7) * 1.1 + float2(t * 0.02, 0); float n = fbm(q + 0.5 * fbm(q * 2 + t * 0.01));
    float l = fbm(q + float2(-0.08, 0.12) + 0.5 * fbm(q * 2 + t * 0.01));
    float3 sky = lerp(float3(0.55, 0.75, 0.92), float3(0.13, 0.36, 0.72), uv.y);
    return lerp(sky, lerp(float3(0.62, 0.68, 0.78), 1, saturate(0.65 + (n - l) * 5)), smoothstep(0.42, 0.68, n));
})"},
{L"synthwave", L"Synthwave Grid", R"(
float3 wall(float2 uv, float2 p, float t) {
    float hz = -0.1;
    if (p.y > hz) {
        float3 c = lerp(float3(0.45, 0.06, 0.4), float3(0.03, 0.01, 0.1), saturate((p.y - hz) * 1.1)) + stars(p * 14, 0.1, t) * uv.y;
        float2 s = p - float2(0, 0.3); float cut = step(0.0, sin(s.y * 45) + s.y * 5 + 1.0);
        return lerp(c, lerp(float3(1, 0.15, 0.5), float3(1, 0.85, 0.3), saturate(s.y * 1.3 + 0.5)), smoothstep(0.37, 0.365, length(s)) * cut);
    }
    float z = 0.35 / (hz - p.y + 0.004); float2 g = float2(p.x * z * 2.2, z * 1.6 + t * 0.5); float2 w = 0.02 * (1 + z * 0.8);
    float2 a = abs(frac(g) - 0.5); float2 ln = smoothstep(0.5 - w, 0.5, a); float glow = max(ln.x, ln.y) / (1 + z * 0.28);
    return float3(0.03, 0.0, 0.08) + glow * float3(0.95, 0.2, 0.9) + exp((p.y - hz) * 9) * float3(0.5, 0.08, 0.4);
})"},
{L"coderain", L"Code Rain", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 g = p * float2(26, 15); float col = floor(g.x); float sp = 2.5 + 5 * hash1(col);
    float y = floor(g.y); float2 cell = float2(col, y); float head = frac((y + t * sp) / 34 + hash1(col * 3.3));
    float tr = pow(1 - head, 7); float2 px = floor(frac(g) * float2(5, 7)); float ch = hash(cell + floor(t * (0.5 + hash(cell) * 2)));
    float on = step(0.5, hash(px + ch * 97)) * step(0.5, px.x) * step(px.x, 4) * step(0.5, px.y);
    return on * tr * lerp(float3(0.05, 0.75, 0.3), float3(0.8, 1, 0.85), smoothstep(0.985, 1, 1 - head)) + float3(0, 0.02, 0.012);
})"},
{L"silk", L"Silk", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 q = p * 0.9; float s = t * 0.08;
    [unroll] for (int i = 1; i < 6; i++) { q.x += 0.55 / i * sin(i * 1.6 * q.y + s + i); q.y += 0.45 / i * cos(i * 1.4 * q.x + s * 1.3); }
    float v = 0.5 + 0.5 * sin(q.x * 2.2 + q.y * 1.7);
    return lerp(lerp(float3(0.06, 0.03, 0.2), float3(0.55, 0.12, 0.45), v), float3(1, 0.6, 0.5), pow(v, 6) * 0.75);
})"},
{L"marble", L"Ink Marble", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 a = float2(fbm(p * 1.3 + t * 0.015), fbm(p * 1.3 + 5.2)); float2 b = float2(fbm(p + 3 * a + t * 0.02), fbm(p + 3 * a + 8.3));
    float n = fbm(p + 3 * b); float vein = pow(1 - abs(2 * n - 1), 9);
    return lerp(lerp(float3(0.02, 0.05, 0.08), float3(0.05, 0.28, 0.32), smoothstep(0.25, 0.75, n)), float3(0.95, 0.75, 0.4), vein * 0.5);
})"},
{L"gradient", L"Soft Gradient", R"(
float3 wall(float2 uv, float2 p, float t) {
    float s = t * 0.07; float3 c = 0; float w = 0;
    float3 k[4] = { float3(0.98, 0.45, 0.45), float3(0.35, 0.35, 0.95), float3(0.2, 0.75, 0.8), float3(0.98, 0.75, 0.45) };
    [unroll] for (int i = 0; i < 4; i++) {
        float2 o = float2(1.3 * sin(s * (1 + i * 0.3) + i * 1.7), 0.8 * cos(s * (1.2 - i * 0.15) + i * 2.1));
        float d = exp(-dot(p - o, p - o) * 1.1); c += k[i] * d; w += d;
    }
    return c / (w + 0.02);
})"},
{L"lava", L"Lava Lamp", R"(
float3 wall(float2 uv, float2 p, float t) {
    float m = 0;
    [unroll] for (int i = 0; i < 9; i++) {
        float2 o = float2((hash1(i * 5.3) - 0.5) * 3 + 0.2 * sin(t * 0.2 + i), 1.05 * sin(t * (0.06 + 0.06 * hash1(i)) + i * 2.4));
        float r = 0.14 + 0.16 * hash1(i * 2.7); m += r * r / (dot(p - o, p - o) + 0.002);
    }
    float e = smoothstep(0.95, 1.08, m); float3 bg = lerp(float3(0.16, 0.02, 0.16), float3(0.05, 0.01, 0.12), uv.y);
    return lerp(bg + saturate(m) * float3(0.25, 0.04, 0.08), lerp(float3(0.95, 0.25, 0.12), float3(1, 0.75, 0.25), saturate(m * 0.35 - 0.2)), e);
})"},
{L"fireflies", L"Fireflies", R"(
float3 wall(float2 uv, float2 p, float t) {
    float3 c = lerp(float3(0.015, 0.05, 0.05), float3(0.01, 0.02, 0.06), uv.y);
    [unroll] for (int k = 0; k < 3; k++) {
        float x = p.x * (4 - k) + k * 11; float tr = smoothstep(0.32, 0.36, abs(frac(x) - 0.5) + 0.06 * noise(float2(x, p.y * 3)) + 0.12 * hash1(floor(x)));
        c = lerp(c * 0.6, c + float3(0.008, 0.02, 0.018), tr);
    }
    [unroll] for (int i = 0; i < 22; i++) {
        float2 o = float2(hash1(i * 1.7) * 3.6 - 1.8, hash1(i * 4.1) * 1.6 - 1); o += 0.2 * float2(sin(t * 0.3 + i * 2), cos(t * 0.23 + i * 3));
        float pulse = pow(0.5 + 0.5 * sin(t * (0.5 + hash1(i)) + i * 5), 3); float d = length(p - o);
        c += pulse * (0.0012 / (d * d + 0.0006) * 0.35 + exp(-d * 14) * 0.2) * float3(0.85, 1, 0.35);
    }
    return c;
})"},
{L"embers", L"Embers", R"(
float3 wall(float2 uv, float2 p, float t) {
    float f = fbm(float2(p.x * 2, p.y * 1.3 - t * 0.35)); float3 c = float3(0.03, 0.008, 0.01) + pow(saturate(f * (1.05 - uv.y)), 2.2) * float3(1.6, 0.45, 0.08);
    [unroll] for (int k = 0; k < 4; k++) {
        float2 q = p * (5 + k * 2) + float2(0.5 * sin(t * 0.5 + p.y * 3 + k), -t * (0.6 + k * 0.2)); float2 id = floor(q), g = frac(q) - 0.5;
        float2 o = (hash2(id) - 0.5) * 0.7; c += smoothstep(0.07, 0, length(g - o)) * step(0.72, hash(id + k)) * (1.1 - uv.y) * float3(1.4, 0.6, 0.15);
    }
    return c;
})"},
{L"bokeh", L"City Bokeh", R"(
float3 wall(float2 uv, float2 p, float t) {
    float3 c = lerp(float3(0.05, 0.03, 0.08), float3(0.01, 0.02, 0.05), uv.y);
    [unroll] for (int i = 0; i < 26; i++) {
        float h = hash1(i * 3.7); float2 o = float2(frac(hash1(i * 1.3) + t * 0.004 * (h - 0.5)) * 4.4 - 2.2, hash1(i * 5.9) * 1.7 - 1.1);
        float r = 0.07 + 0.16 * h; float d = length(p - o); float ring = smoothstep(r, r - 0.012, d) * (0.55 + 0.45 * smoothstep(r * 0.6, r, d));
        c += ring * pal(hash1(i * 9.1), 0.55, 0.45, 1, float3(0, 0.12, 0.3)) * 0.22 * (0.7 + 0.3 * sin(t * 0.4 + i));
    }
    return c;
})"},
{L"topo", L"Topographic", R"(
float3 wall(float2 uv, float2 p, float t) {
    float n = fbm(p * 0.9 + t * 0.008) * 14; float w = fwidth(n) + 0.0001; float l = smoothstep(1.4 * w, 0, abs(frac(n) - 0.5));
    float major = step(4.5, floor(n) % 5 + 1); float3 bg = lerp(float3(0.05, 0.09, 0.11), float3(0.07, 0.15, 0.16), n / 14);
    return bg + l * lerp(float3(0.1, 0.28, 0.28), float3(0.35, 0.75, 0.65), major);
})"},
{L"hexpulse", L"Hex Pulse", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 q = p * 7, r = float2(1, 1.7320508), h = r * 0.5; float2 a = q - r * floor(q / r) - h, b = (q - h) - r * floor((q - h) / r) - h;
    float2 g = dot(a, a) < dot(b, b) ? a : b; float2 id = q - g; g = abs(g); float d = 0.5 - max(dot(g, float2(0.5, 0.8660254)), g.x);
    float wave = 0.5 + 0.5 * sin(length(id) * 0.8 - t * 0.6 + hash(floor(id * 3)) * 1.5); float e = smoothstep(0.06, 0.02, d);
    float3 k = lerp(float3(0.05, 0.3, 0.7), float3(0.5, 0.15, 0.8), 0.5 + 0.5 * sin(id.x * 0.3 + t * 0.1));
    return float3(0.015, 0.02, 0.045) + k * (e * wave * 0.9 + pow(wave, 5) * 0.28 * smoothstep(0, 0.4, d));
})"},
{L"cells", L"Living Cells", R"(
float3 wall(float2 uv, float2 p, float t) {
    float2 q = p * 3, i = floor(q), f = frac(q); float a = 9, b = 9; float id = 0;
    [unroll] for (int y = -1; y <= 1; y++) [unroll] for (int x = -1; x <= 1; x++) {
        float2 o = float2(x, y); float2 h = hash2(i + o); float d = length(o + 0.5 + 0.4 * sin(t * 0.25 + 6.28 * h) - f);
        if (d < a) { b = a; a = d; id = h.x; } else if (d < b) b = d;
    }
    float e = smoothstep(0.02, 0.14, b - a); float3 k = pal(id * 0.35 + 0.5, 0.5, 0.35, 1, float3(0, 0.1, 0.25));
    return lerp(float3(0.02, 0.03, 0.05), k * (1.05 - a * 0.8), e) * 0.8;
})"},
{L"midnight", L"Midnight (still)", R"(
float3 wall(float2 uv, float2 p, float t) {
    return lerp(float3(0.012, 0.016, 0.035), float3(0.06, 0.08, 0.17), exp(-length(p - float2(0.6, -0.9)) * 0.9)) + float3(0.1, 0.05, 0.14) * exp(-length(p + float2(1.2, -0.8)) * 1.6);
})"},
};
inline constexpr int kShaderCount = sizeof(kShaders) / sizeof(kShaders[0]);
