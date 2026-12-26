// A custom wallpaper: add this file in Wispdesk's settings, or drop it on the window.
// uv is 0..1 from the bottom left. p is centred and aspect-corrected (y from -1 to 1). t is seconds.
// Helpers you can call: hash, hash2, noise, fbm, rot, pal, stars.
float3 wall(float2 uv, float2 p, float t) {
    float v = 0;
    [unroll] for (int i = 0; i < 3; i++) {
        float2 centre = float2(sin(t * 0.1 + i * 2.1), cos(t * 0.13 + i * 1.7)) * 0.8;
        v += sin(length(p - centre) * 18 - t * 1.2) / 3;
    }
    return lerp(float3(0.02, 0.05, 0.12), float3(0.1, 0.55, 0.7), smoothstep(-0.4, 1, v));
}
