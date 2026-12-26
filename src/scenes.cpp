#include "scenes.h"
#include "layer.h"
#include <atomic>
#include <cmath>
#include <functional>
#include <thread>

namespace {
constexpr float kPi = 3.14159265f;

struct Rgb {
    float r = 0, g = 0, b = 0;
    Rgb operator+(Rgb o) const { return {r + o.r, g + o.g, b + o.b}; }
    Rgb operator*(float k) const { return {r * k, g * k, b * k}; }
    Rgb operator*(Rgb o) const { return {r * o.r, g * o.g, b * o.b}; }
};
struct Vec { float x, y, z; };

Rgb hex(unsigned v) {
    auto c = [](unsigned b) { return std::pow(b / 255.f, 2.2f); };
    return {c(v >> 16 & 255), c(v >> 8 & 255), c(v & 255)};
}
float mix(float a, float b, float t) { return a + (b - a) * t; }
Rgb mix(Rgb a, Rgb b, float t) { return a * (1 - t) + b * t; }
float sat(float x) { return std::clamp(x, 0.f, 1.f); }
float smooth(float a, float b, float x) { const float t = sat((x - a) / (b - a)); return t * t * (3 - 2 * t); }
float bump(float x, float width) { return std::exp(-x * x / (width * width)); }

float hash(int x, int y) {
    unsigned h = (unsigned)x * 374761393u + (unsigned)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return ((h ^ (h >> 16)) & 0xFFFFFF) / 16777215.f;
}
float noise(float x, float y) {
    const float fx = std::floor(x), fy = std::floor(y);
    const int ix = (int)fx, iy = (int)fy;
    float u = x - fx, v = y - fy;
    u = u * u * u * (u * (u * 6 - 15) + 10);
    v = v * v * v * (v * (v * 6 - 15) + 10);
    return mix(mix(hash(ix, iy), hash(ix + 1, iy), u), mix(hash(ix, iy + 1), hash(ix + 1, iy + 1), u), v);
}
float fbm(float x, float y, int octaves) {
    float sum = 0, weight = 0.5f;
    for (int i = 0; i < octaves; i++, weight *= 0.5f) {
        sum += weight * noise(x, y);
        const float nx = x * 1.6f + y * 1.2f + 17.3f;
        y = y * 1.6f - x * 1.2f + 9.1f;
        x = nx;
    }
    return sum;
}

// Colours and light at a time of day: night, dawn, day and dusk blend into one another.
struct Light {
    float day, glow, hour;
    explicit Light(float h) : day(smooth(5.5f, 8, h) * (1 - smooth(16.5f, 19, h))), glow(std::max(bump(h - 6.6f, 1.4f), bump(h - 18, 1.5f))), hour(h) {}
    Rgb pick(unsigned night, unsigned glowing, unsigned noon) const { return mix(mix(hex(night), hex(noon), day), hex(glowing), glow); }
};

float tone(float light) { return sat(std::pow(std::max(0.f, light), 1 / 2.2f)); }

using Shade = std::function<Rgb(float x, float y, int px, int py, float& front)>;
using Mask = std::vector<unsigned char>;

struct Studio {
    int width, height;
    float aspect;
    Light light;
    bool exact = false;  // for scenes with details smaller than two pixels

    Painting paint(const Shade& shade, float grain = 0.012f) const {
        Painting out{width, height, std::vector<unsigned char>((size_t)width * height * 4), std::vector<unsigned char>((size_t)width * height)};
        // Every second pixel is painted first. Between them, smooth areas are blended and only the detailed ones are painted in full.
        struct Dot { float c[3], front; };
        const auto dot = [&](int x, int y) {
            float front = 0;
            const Rgb c = shade((x + 0.5f) / height, (y + 0.5f) / height, x, y, front);
            return Dot{{tone(c.b), tone(c.g), tone(c.r)}, sat(front)};
        };
        const auto put = [&](int x, int y, const Dot& d) {
            const size_t at = (size_t)y * width + x;
            const float speck = (hash(x + 911, y * 3 + 77) + hash(x * 7 + 13, y + 401) - 1) * grain;
            for (int i = 0; i < 3; i++) out.pixels[at * 4 + i] = (unsigned char)(sat(d.c[i] + speck) * 255 + 0.5f);
            out.pixels[at * 4 + 3] = 255;
            out.foreground[at] = (unsigned char)(d.front * 255);
        };
        constexpr int kBand = 16;
        std::atomic<int> next = 0;
        auto work = [&] {
            const int across = width / 2 + 1;
            std::vector<Dot> upper(across), lower(across);
            const auto fill = [&](std::vector<Dot>& row, int y) { for (int i = 0; i < across; i++) row[i] = dot(i * 2, y); };
            for (int band; (band = next++) * kBand < height;) {
                fill(upper, band * kBand);
                for (int y = band * kBand; y < std::min(height, (band + 1) * kBand); y += 2) {
                    fill(lower, y + 2);
                    for (int i = 0; i + 1 < across; i++) {
                        const Dot &a = upper[i], &b = upper[i + 1], &c = lower[i], &d = lower[i + 1];
                        const int x = i * 2;
                        float spread = std::max({a.front, b.front, c.front, d.front}) - std::min({a.front, b.front, c.front, d.front});
                        for (int k = 0; k < 3; k++) spread = std::max(spread, std::max({a.c[k], b.c[k], c.c[k], d.c[k]}) - std::min({a.c[k], b.c[k], c.c[k], d.c[k]}));
                        const bool plain = !exact && spread < 0.012f;
                        const auto blend = [](const Dot& p, const Dot& q) { return Dot{{(p.c[0] + q.c[0]) / 2, (p.c[1] + q.c[1]) / 2, (p.c[2] + q.c[2]) / 2}, (p.front + q.front) / 2}; };
                        put(x, y, a);
                        if (x + 1 < width) put(x + 1, y, plain ? blend(a, b) : dot(x + 1, y));
                        if (y + 1 >= height) continue;
                        put(x, y + 1, plain ? blend(a, c) : dot(x, y + 1));
                        if (x + 1 < width) put(x + 1, y + 1, plain ? blend(blend(a, b), blend(c, d)) : dot(x + 1, y + 1));
                    }
                    if (width % 2) for (int row = y; row < std::min(height, y + 2); row++) put(width - 1, row, dot(width - 1, row));
                    std::swap(upper, lower);
                }
            }
        };
        std::vector<std::thread> crew;
        for (unsigned i = 1; i < std::clamp(std::thread::hardware_concurrency(), 1u, 8u); i++) crew.emplace_back(work);
        work();
        for (auto& t : crew) t.join();
        return out;
    }

    // Draws smooth silhouettes with y running from 0 to 1 and returns how covered each pixel is.
    Mask silhouette(const std::function<void(Gdiplus::Graphics&, Gdiplus::Brush&)>& draw) const {
        Gdiplus::Bitmap image(width, height, PixelFormat32bppRGB);
        {
            Gdiplus::Graphics g(&image);
            g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias8x8);
            g.SetPixelOffsetMode(Gdiplus::PixelOffsetModeHalf);
            g.ScaleTransform((float)height, (float)height);
            Gdiplus::SolidBrush brush(Gdiplus::Color(255, 255, 255, 255));
            draw(g, brush);
        }
        Mask mask((size_t)width * height);
        Gdiplus::BitmapData data;
        Gdiplus::Rect all(0, 0, width, height);
        if (image.LockBits(&all, Gdiplus::ImageLockModeRead, PixelFormat32bppRGB, &data) == Gdiplus::Ok) {
            for (int y = 0; y < height; y++) for (int x = 0; x < width; x++) mask[(size_t)y * width + x] = ((unsigned char*)data.Scan0)[(size_t)y * data.Stride + x * 4];
            image.UnlockBits(&data);
        }
        return mask;
    }
    float at(const Mask& m, int x, int y) const { return x < 0 || y < 0 || x >= width || y >= height ? 0 : m[(size_t)y * width + x] / 255.f; }
};

using Points = std::vector<Gdiplus::PointF>;
void curve(Gdiplus::Graphics& g, Gdiplus::Brush& b, const Points& p, float tension = 0.4f) { g.FillClosedCurve(&b, p.data(), (int)p.size(), Gdiplus::FillModeWinding, tension); }
void shape(Gdiplus::Graphics& g, Gdiplus::Brush& b, const Points& p) { g.FillPolygon(&b, p.data(), (int)p.size(), Gdiplus::FillModeWinding); }
void stroke(Gdiplus::Graphics& g, const Points& p, float width, float tension = 0.4f) {
    Gdiplus::Pen pen(Gdiplus::Color(255, 255, 255, 255), width);
    pen.SetStartCap(Gdiplus::LineCapRound);
    pen.SetEndCap(Gdiplus::LineCapRound);
    g.DrawCurve(&pen, p.data(), (int)p.size(), tension);
}
void birds(Gdiplus::Graphics& g, float x, float y, float size, int count, int seed) {
    for (int i = 0; i < count; i++) {
        const float bx = x + (hash(i, seed) - 0.5f) * size * 22, by = y + (hash(i, seed + 1) - 0.5f) * size * 9, s = size * (0.5f + hash(i, seed + 2)), lift = 0.25f + 0.5f * hash(i, seed + 3);
        stroke(g, {{bx - s, by - s * lift}, {bx - s * 0.4f, by - s * lift * 0.9f}, {bx, by}, {bx + s * 0.4f, by - s * lift * 0.9f}, {bx + s, by - s * lift * 0.8f}}, s * 0.13f);
    }
}

float ridge(float x, float scale, float seed) {
    const float n = fbm(x * scale + seed, seed * 1.7f, 6);
    const float sharp = 1 - std::abs(2 * noise(x * scale * 0.9f + seed * 3, seed) - 1);
    return n * 0.7f + sharp * 0.3f;
}
// Sharp, eroded mountain tops.
float peaks(float x, float seed) {
    float sum = 0, weight = 0.55f, scale = 1;
    for (int i = 0; i < 7; i++, weight *= 0.47f, scale *= 2.07f) sum += weight * std::pow(1 - std::abs(2 * noise(x * scale + seed * 7, seed + i) - 1), 1.35f);
    return sum;
}
// Height of a line of conifers standing on a ridge.
float conifers(float x, float density, int seed) {
    float top = 0;
    const float at = x * density;
    for (int i = -1; i <= 1; i++) {
        const int tree = (int)std::floor(at) + i;
        const float centre = tree + 0.25f + 0.5f * hash(tree, seed), tall = 0.35f + 0.65f * hash(tree, seed + 5), d = std::abs(at - centre) / (0.62f * tall);
        if (d < 1) top = std::max(top, tall * (1 - d) * (0.86f + 0.14f * std::cos(d * 26)));
    }
    return top / density;
}

Painting ronin(const Studio& s) {
    const float cx = s.aspect * 0.5f, ground = 0.865f, night = 1 - std::max(s.light.day, s.light.glow * 0.55f);
    const Mask figure = s.silhouette([&](auto& g, auto& b) {
        const float x = cx - 0.015f, y = ground + 0.012f, k = 0.62f;
        auto p = [&](float px, float py) { return Gdiplus::PointF(x + px * k, y - py * k); };
        // Cloak, blown to the right
        curve(g, b, {p(-.060f, .735f), p(-.118f, .660f), p(-.128f, .520f), p(-.112f, .390f), p(-.138f, .230f), p(-.150f, .080f), p(-.085f, .105f), p(-.030f, .060f), p(.045f, .115f), p(.120f, .075f), p(.215f, .150f), p(.330f, .135f), p(.258f, .240f), p(.375f, .300f), p(.236f, .350f), p(.150f, .440f), p(.128f, .580f), p(.092f, .690f), p(.040f, .745f)}, 0.35f);
        // Torn edge of the cloak
        for (int i = 0; i < 26; i++) {
            const float a = i / 25.f, sx = mix(.13f, .30f, a), sy = mix(.46f, .14f, a), len = 0.06f + 0.15f * hash(i, 5), rise = 0.05f * (hash(i, 6) - 0.25f), w = 0.006f + 0.012f * hash(i, 7);
            curve(g, b, {p(sx - .05f, sy + w), p(sx + len * .5f, sy + rise + w * .4f), p(sx + len, sy + rise * 2.2f), p(sx + len * .5f, sy + rise - w * .6f), p(sx - .05f, sy - w)}, 0.5f);
        }
        // Legs and sandals
        curve(g, b, {p(-.095f, .16f), p(-.108f, .03f), p(-.150f, .004f), p(-.062f, .0f), p(-.040f, .15f)}, .3f);
        curve(g, b, {p(.020f, .16f), p(.044f, .03f), p(.012f, .0f), p(.112f, .0f), p(.090f, .15f)}, .3f);
        // Head, straw hat and its cords
        curve(g, b, {p(-.045f, .75f), p(-.052f, .83f), p(.0f, .87f), p(.044f, .83f), p(.040f, .75f), p(.0f, .72f)});
        curve(g, b, {p(-.205f, .782f), p(-.100f, .858f), p(-.012f, .925f), p(.012f, .925f), p(.090f, .858f), p(.190f, .792f), p(.100f, .802f), p(.0f, .806f), p(-.110f, .796f)}, .12f);
        stroke(g, {p(.03f, .79f), p(.09f, .72f), p(.17f, .70f), p(.23f, .73f)}, .0035f * k);
        stroke(g, {p(.03f, .79f), p(.08f, .69f), p(.16f, .655f), p(.24f, .67f)}, .0028f * k);
        // Long sword held low, and the shorter one at the belt
        stroke(g, {p(-.10f, .43f), p(-.27f, .285f), p(-.43f, .175f), p(-.585f, .098f)}, .0105f * k, .5f);
        stroke(g, {p(-.10f, .43f), p(-.035f, .485f)}, .021f * k);
        stroke(g, {p(-.128f, .438f), p(-.098f, .392f)}, .010f * k);
        stroke(g, {p(.07f, .455f), p(.22f, .400f), p(.41f, .352f)}, .014f * k, .5f);
        birds(g, cx + 0.44f, 0.27f, 0.014f, 9, 31);
        // Grass
        for (int i = 0; i < 260; i++) {
            const float gx = hash(i, 91) * s.aspect, h = (0.012f + 0.045f * hash(i, 92) * hash(i, 95)), lean = h * (0.3f + 0.9f * hash(i, 93)), base = ground + 0.02f + 0.02f * hash(i, 94);
            stroke(g, {{gx, base}, {gx + lean * .35f, base - h * .6f}, {gx + lean, base - h}}, 0.0014f);
        }
    });
    const Rgb paper = mix(mix(hex(0xF1E8DA), hex(0xE9C9A6), s.light.glow * 0.8f), hex(0x0D0D10), smooth(0.35f, 0.9f, night));
    const Rgb ink = mix(hex(0x141317), hex(0x020203), night), red = mix(hex(0xD3202A), hex(0xB0121C), night);
    const float sy = 0.40f - 0.03f * s.light.day, sx = cx + 0.02f, radius = 0.285f;
    return s.paint([=, &s](float x, float y, int px, int py, float& front) {
        const float fibre = fbm(x * 90, y * 22, 3) - 0.44f, wash = fbm(x * 2.2f + 4, y * 2.6f, 5) - 0.47f;
        Rgb c = paper * (1 + fibre * 0.10f + wash * mix(0.22f, 0.9f, night));
        // A brushed sun: solid at the top, dry and streaked below
        const float dx = x - sx, dy = y - sy, d = std::sqrt(dx * dx + dy * dy), edge = radius + (fbm(std::atan2(dy, dx) * 3 + 9, 2, 4) - 0.47f) * 0.022f;
        const float dry = smooth(0.42f, 0.62f, fbm(x * 5, y * 75, 4)) * smooth(-0.05f, 0.28f, dy + wash * 0.25f);
        c = mix(c, red * (1 + wash * 0.5f - fibre * 0.12f), smooth(edge + 0.0022f, edge - 0.0022f, d) * (1 - dry * 0.85f));
        c = c + red * (0.10f * night * std::exp(-std::max(0.f, d - radius) * 9));
        // Ink-wash hills
        for (int i = 0; i < 3; i++) {
            const float top = 0.80f - 0.05f * i - 0.16f * (ridge(x, 1.5f + i * 0.5f, 11.f + i * 7) - 0.45f), depth = y - (top + 0.055f * i);
            if (depth > 0) c = mix(c, ink, (0.17f + 0.13f * i) * std::exp(-depth * 11) * smooth(0, 0.004f, depth));
        }
        const float mist = smooth(0.62f, 0.86f, y) * smooth(0.25f, 0.7f, fbm(x * 2.4f, y * 7 + 3, 5));
        c = mix(c, paper, mist * 0.45f);
        const float land = ground + 0.018f * (fbm(x * 4, 3, 4) - 0.45f) + 0.012f;
        c = mix(c, ink, smooth(land - 0.002f, land + 0.014f, y + (fbm(x * 60, y * 60, 3) - 0.45f) * 0.02f));
        // Flecks torn from the cloak by the wind
        const float cell = 30, gx = x * cell, gy = (y + (x - cx) * 0.12f) * cell, chance = smooth(0.08f, 0.2f, x - cx) * smooth(0.95f, 0.3f, x - cx) * bump(y - 0.60f + (x - cx) * 0.12f, 0.17f);
        for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
            const int ix = (int)std::floor(gx) + i, iy = (int)std::floor(gy) + j;
            if (hash(ix, iy + 700) > chance * 0.42f) continue;
            const float ox = gx - ix - 0.2f - 0.6f * hash(ix + 5, iy), oy = gy - iy - 0.2f - 0.6f * hash(ix, iy + 9), r = 0.03f + 0.17f * hash(ix + 3, iy + 3) * hash(ix, iy + 4);
            c = mix(c, ink, smooth(r * 1.15f, r * 0.85f, std::sqrt(ox * ox * 0.45f + oy * oy * 1.6f + ox * oy * 0.7f)));
        }
        const float body = s.at(figure, px, py);
        // A thin rim of red light keeps the figure readable at night
        const int reach = std::max(1, s.height / 540);
        const float rim = sat(body - s.at(figure, px + reach, py - reach)) * night * smooth(radius * 1.25f, radius * 0.7f, d);
        c = mix(c, ink, body) + red * (rim * 0.8f);
        front = body;
        return c;
    }, 0.02f);
}

Painting torii(const Studio& s) {
    const float cx = s.aspect * 0.5f, water = 0.70f;
    const Mask gate = s.silhouette([&](auto& g, auto& b) {
        auto p = [&](float x, float y) { return Gdiplus::PointF(cx + x, water - y); };
        for (float side : {-1.f, 1.f}) {
            shape(g, b, {p(side * .172f, .36f), p(side * .148f, .36f), p(side * .158f, -.004f), p(side * .190f, -.004f)});
            shape(g, b, {p(side * .197f, .012f), p(side * .150f, .012f), p(side * .148f, -.006f), p(side * .199f, -.006f)});
        }
        shape(g, b, {p(-.225f, .305f), p(.225f, .305f), p(.225f, .280f), p(-.225f, .280f)});
        shape(g, b, {p(-.016f, .36f), p(.016f, .36f), p(.016f, .30f), p(-.016f, .30f)});
        curve(g, b, {p(-.300f, .425f), p(-.15f, .397f), p(0, .390f), p(.15f, .397f), p(.300f, .425f), p(.284f, .378f), p(.15f, .357f), p(0, .351f), p(-.15f, .357f), p(-.284f, .378f)}, .3f);
        birds(g, cx + 0.42f, 0.24f, 0.011f, 7, 12);
    });
    const Rgb high = s.light.pick(0x070A14, 0x2B2140, 0x5E8290), low = s.light.pick(0x1B2A3D, 0xE98A5C, 0xDCE6E2), disc = s.light.pick(0xDDE6F0, 0xFF6A3C, 0xFFF3DC), gateColour = s.light.pick(0x7A1512, 0xB3261A, 0xC8321F);
    const float my = 0.36f, mr = 0.135f;
    auto sky = [=, &s](float x, float y) {
        Rgb c = mix(high, low, std::pow(sat(y / water), 1.7f));
        const float d = std::hypot(x - cx, y - my);
        c = c + disc * (0.20f * std::exp(-d * 4.5f) * (1 - 0.6f * s.light.day));
        const float face = 0.86f + 0.22f * (fbm(x * 11 + 3, y * 11, 5) - 0.45f) * 2;
        c = mix(c, disc * face, smooth(mr + 0.0018f, mr - 0.0018f, d));
        if (s.light.day < 0.5f && d > mr) {
            const int ix = (int)(x * 420), iy = (int)(y * 420);
            if (hash(ix, iy) > 0.9982f) c = c + hex(0xCFE0FF) * (0.55f * hash(iy, ix) * (1 - s.light.day * 2) * (1 - s.light.glow) * smooth(0.6f, 0.1f, y));
        }
        for (int i = 0; i < 4; i++) {
            const float top = water - 0.20f + i * 0.045f - 0.20f * (ridge(x, 1.1f + 0.4f * i, 31.f + i * 5) - 0.5f) * (1 - 0.14f * i);
            const float land = smooth(top - 0.0015f, top + 0.0015f, y);
            c = mix(c, mix(mix(low, high, 0.42f + 0.16f * i), low, 0.75f * smooth(top, water + 0.02f, y)), land * 0.92f);
        }
        const float haze = bump(y - water + 0.015f, 0.055f) * (0.45f + fbm(x * 2.2f, y * 9, 4));
        return mix(c, low * 1.1f, sat(haze * 0.6f));
    };
    return s.paint([=, &s](float x, float y, int px, int py, float& front) {
        Rgb c;
        if (y < water) {
            c = sky(x, y);
            front = s.at(gate, px, py);
            c = mix(c, gateColour * (0.62f + 0.38f * smooth(water, water - 0.42f, y)) * (0.92f + 0.16f * fbm(x * 40, y * 8, 3)), front);
        } else {
            const float depth = (y - water) / (1 - water), swell = 1 / (depth * 0.9f + 0.035f);
            const float wave = (fbm(x * 3.5f * swell * 0.35f + 40, swell * 5, 4) - 0.46f), slip = wave * (0.012f + 0.085f * depth);
            const float ry = std::clamp(2 * water - y * 1.0f - slip * 0.8f, 0.f, water - 0.001f), rx = x + slip * 0.55f;
            c = sky(rx, ry);
            const float g = s.at(gate, (int)(rx * s.height), (int)(ry * s.height));
            c = mix(c, gateColour * 0.45f, g * 0.86f);
            c = mix(c * mix(0.80f, 0.42f, depth), high * 0.5f, 0.25f * depth);
            c = c + disc * (0.35f * bump(x - cx, 0.07f + depth * 0.10f) * smooth(0.10f, 0.22f, wave) * (1 - depth * 0.6f));
        }
        const float vignette = 1 - 0.38f * smooth(0.45f, 1.15f, std::hypot((x - cx) / s.aspect * 1.9f, (y - 0.5f) * 1.25f));
        return c * vignette;
    });
}

Painting ridgeline(const Studio& s) {
    const Rgb high = s.light.pick(0x05070F, 0x35305E, 0x3E78A8), low = s.light.pick(0x16233A, 0xFF9A62, 0xD9E8EC), close = s.light.pick(0x020306, 0x0E0A16, 0x0F2027), star = s.light.pick(0xEAF1FF, 0xFFD9A8, 0xFFFDF2);
    // The sun crosses from left to right between six and eighteen; the moon takes the night.
    const float h = s.light.hour, passage = h >= 6 && h < 18 ? (h - 6) / 12 : std::fmod(h + 6, 24.f) / 12;
    const float sx = s.aspect * mix(0.14f, 0.86f, passage), sy = 0.62f - 0.51f * std::min(1.f, 1.7f * std::sin(passage * kPi)); // passes over the clock, not through it
    const bool moon = h < 6 || h >= 18;
    const float dusky = s.light.glow;
    return s.paint([=, &s](float x, float y, int, int, float& front) {
        Rgb c = mix(high, low, std::pow(sat(y / 0.74f), 1.45f));
        const float d = std::hypot(x - sx, y - sy);
        if (s.light.day < 0.6f) {
            const float band = bump((y - 0.30f) + (x - s.aspect * 0.5f) * 0.42f, 0.16f) * fbm(x * 4, y * 4 + 8, 6);
            c = c + hex(0x6F84B8) * (0.17f * band * band * 2 * (1 - s.light.day) * (1 - dusky));
            const int ix = (int)(x * 520), iy = (int)(y * 520);
            if (hash(ix, iy) > 0.9975f - band * 0.004f) c = c + hex(0xDCE8FF) * (std::pow(hash(iy + 3, ix), 4.f) * 0.9f * (1 - s.light.day) * (1 - dusky * 0.8f));
        }
        const float r = moon ? 0.030f : 0.036f;
        c = c + star * ((moon ? 0.13f : 0.55f) * std::exp(-d * (moon ? 9.f : 5.f))) + star * (1.4f * smooth(r + 0.0015f, r - 0.0015f, d) * (moon ? 0.62f + 0.4f * fbm(x * 60, y * 60, 3) : 1));
        const float cloud = smooth(0.50f, 0.78f, fbm(x * 1.5f + 3, y * 6.5f, 6)) * smooth(0.02f, 0.3f, y) * smooth(0.66f, 0.45f, y);
        c = mix(c, mix(low, star, 0.25f) * (0.75f + 0.4f * std::exp(-d * 3)), cloud * 0.42f);
        constexpr int layers = 7;
        for (int i = 0; i < layers; i++) {
            const float t = i / (layers - 1.f);
            auto crest = [=](float q) {
                const float base = mix(0.56f, 0.93f, std::pow(t, 0.85f));
                return i < 3 ? base - mix(0.30f, 0.17f, t * 3) * (peaks(q * mix(1.5f, 1.9f, t * 3) + 4 + i * 5.3f, 2.f + i) - 0.42f) : base - 0.13f * (ridge(q, mix(1.3f, 2.4f, t), 3.f + i * 9.7f) - 0.45f);
            };
            float top = crest(x);
            if (i >= 3) top -= conifers(x, mix(120, 26, (t - 0.5f) * 2), 40 + i) * (0.55f + 0.25f * t);
            const float body = smooth(top - 0.0011f, top + 0.0011f, y);
            if (body <= 0) continue;
            const float mist = std::exp(-(y - top) * mix(9, 5, t));
            Rgb rock = mix(mix(low, high, 0.45f), close, std::pow(t, 0.7f));
            if (i < 3) {
                const float below = y - top, gully = fbm(x * 9 + below * 7, below * 5 + i, 5) + 0.35f * fbm(x * 46, below * 30, 3), facing = smooth(0.44f, 0.72f, gully);
                const float snow = smooth(0.17f - 0.04f * i, 0.0f, below + (gully - 0.6f) * 0.13f);
                rock = rock * (0.80f + 0.42f * facing);
                rock = mix(rock, mix(low, star, 0.5f) * (0.62f + 0.5f * facing), snow * 0.55f);
            }
            rock = mix(mix(low, star, 0.10f) * mix(0.95f, 0.30f, t), rock, sat(0.30f + 0.70f * mist + 0.35f * t));
            rock = rock + star * (0.20f * std::exp(-std::abs(x - sx) * 3.4f) * std::exp(-(y - top) * 22) * (1 - t) * (moon ? 0.35f : 1.f));
            c = mix(c, rock, body);
            front = std::max(front, body);
        }
        return c;
    });
}

Painting eclipse(const Studio& s) {
    const float cx = s.aspect * 0.5f, cy = 0.47f, r = 0.245f;
    const Rgb warm = s.light.pick(0xBFD4FF, 0xFF9A52, 0xFFE3BD), deep = s.light.pick(0x16264E, 0x5A1810, 0x4A2F14);
    // The bright bead travels round the rim once every twelve hours, like an hour hand.
    const float hand = (std::fmod(s.light.hour, 12.f) / 12) * 2 * kPi - kPi / 2, bx = cx + std::cos(hand) * r, by = cy + std::sin(hand) * r;
    return s.paint([=](float x, float y, int px, int py, float&) {
        const float dx = x - cx, dy = y - cy, d = std::hypot(dx, dy), a = std::atan2(dy, dx), out = std::max(0.f, d - r);
        const float ca = std::cos(a), sa = std::sin(a);
        const float streams = std::pow(fbm(ca * 3.2f + 7, sa * 3.2f + 3 + out * 0.8f, 5) * 1.5f, 2.6f), hair = fbm(ca * 26 + 5, sa * 26 + out * 3, 4);
        Rgb c = mix(hex(0x020204), deep * 0.35f, 0.5f * std::exp(-d * 1.2f));
        const float corona = std::exp(-out * mix(16, 4.2f, sat(streams))) * (0.35f + 0.9f * hair) * (0.35f + streams);
        c = c + mix(deep, warm, std::exp(-out * 7)) * (corona * 0.95f);
        c = c + warm * (1.7f * std::exp(-out * 95) + 0.35f * std::exp(-out * 28));
        const int ix = px / 2, iy = py / 2;
        if (hash(ix, iy) > 0.9991f) c = c + hex(0xDDE6FF) * (0.5f * hash(iy, ix) * smooth(0.02f, 0.4f, out));
        const float disc = smooth(r + 0.0012f, r - 0.0012f, d);
        const Rgb face = deep * (0.05f + 0.10f * fbm(x * 9, y * 9, 5) * smooth(0, r, d)) + warm * (0.20f * std::exp(-(r - std::min(d, r)) * 60));
        c = mix(c, face, disc);
        const float bd = std::hypot(x - bx, y - by), ray = bump(dx * std::sin(hand) - dy * std::cos(hand), 0.0028f) * smooth(0, 0.1f, dx * std::cos(hand) + dy * std::sin(hand));
        const float cross = std::exp(-std::abs(dx * std::cos(hand) + dy * std::sin(hand) - r) * 620);
        c = c + warm * (2.6f * std::exp(-bd * 58) + 0.40f * std::exp(-bd * 11) + 0.35f * ray * std::exp(-bd * 7) + 0.9f * cross * std::exp(-bd * 13));
        return c;
    });
}

Painting singularity(const Studio& s) {
    const Rgb hot = s.light.pick(0xE6EDFF, 0xFFD2A0, 0xFFF0D8), cool = s.light.pick(0x3D5BA8, 0xD2451C, 0xC77A35);
    const float turn = s.light.hour * 0.35f;
    return s.paint([=, &s](float x, float y, int, int, float&) {
        // Light bends round the hole: each pixel's ray is followed through curved space.
        const float u = (x - s.aspect * 0.5f) * 1.06f, v = (0.56f - y) * 1.06f, tilt = 0.135f, roll = -0.20f;
        const float ru = u * std::cos(roll) - v * std::sin(roll), rv = u * std::sin(roll) + v * std::cos(roll);
        Vec p{0, 17 * std::sin(tilt), -17 * std::cos(tilt)}, f{0, -std::sin(tilt), std::cos(tilt)}, up{0, std::cos(tilt), std::sin(tilt)};
        Vec dir{ru * 1.05f, f.y + up.y * rv * 1.05f, f.z + up.z * rv * 1.05f};
        const float n = 1 / std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z);
        dir = {dir.x * n, dir.y * n, dir.z * n};
        const Vec m{p.y * dir.z - p.z * dir.y, p.z * dir.x - p.x * dir.z, p.x * dir.y - p.y * dir.x};
        const float h2 = m.x * m.x + m.y * m.y + m.z * m.z;
        Rgb c;
        float clear = 1, closest = 99;
        bool fell = false;
        for (int i = 0; i < 260; i++) {
            const float r2 = p.x * p.x + p.y * p.y + p.z * p.z, r = std::sqrt(r2);
            closest = std::min(closest, r);
            if (r < 1.0f) { fell = true; break; }
            if (r > 24 && p.x * dir.x + p.y * dir.y + p.z * dir.z > 0) break;
            const float step = std::clamp(r * 0.075f, 0.035f, 1.0f), pull = -1.5f * h2 / (r2 * r2 * r) * step;
            const Vec old = p;
            dir = {dir.x + p.x * pull, dir.y + p.y * pull, dir.z + p.z * pull};
            p = {p.x + dir.x * step, p.y + dir.y * step, p.z + dir.z * step};
            if (old.y * p.y < 0) {
                const float t = old.y / (old.y - p.y), hx = mix(old.x, p.x, t), hz = mix(old.z, p.z, t), rd = std::hypot(hx, hz);
                if (rd > 2.4f && rd < 9.5f) {
                    const float angle = std::atan2(hz, hx) + turn + 5.5f / std::sqrt(rd), rings = fbm(rd * 5.5f, 3, 4), swirl = fbm(rd * 2.4f + std::cos(angle) * 2.2f, std::sin(angle) * 2.2f + 7, 5);
                    const float density = smooth(2.4f, 2.9f, rd) * smooth(9.5f, 4.2f, rd) * (0.25f + 1.5f * rings * swirl * 1.7f);
                    const float beam = std::pow(1 / (1 + 0.52f * hx / rd / std::sqrt(rd / 3)), 3.f), heat = std::pow(2.7f / rd, 1.9f);
                    c = c + mix(cool, hot, sat(heat * 1.15f * beam)) * (clear * density * heat * beam * 2.1f);
                    clear *= 1 - sat(density * 0.82f);
                }
            }
        }
        if (!fell) {
            const float ax = std::atan2(dir.x, dir.z) * 210, ay = std::asin(std::clamp(dir.y / std::sqrt(dir.x * dir.x + dir.y * dir.y + dir.z * dir.z), -1.f, 1.f)) * 210;
            const float star = hash((int)std::floor(ax), (int)std::floor(ay));
            const float fx = ax - std::floor(ax) - 0.5f, fy = ay - std::floor(ay) - 0.5f;
            if (star > 0.985f) c = c + hex(0xDCE6FF) * (clear * (star - 0.985f) * 60 * std::exp(-(fx * fx + fy * fy) * 26));
            c = c + hot * (0.55f * clear * std::exp(-std::abs(closest - 1.5f) * 16));
        }
        const float d = std::hypot(u, v);
        return c + cool * (0.022f * std::exp(-d * 2.2f)) + hex(0x030407);
    });
}

Painting silk(const Studio& s) {
    const Rgb dark = s.light.pick(0x050509, 0x120609, 0x0C0F16), body = s.light.pick(0x2A3350, 0x8E2A2E, 0x51617A), shine = s.light.pick(0xAEBBE6, 0xFFB08A, 0xF4F6FA);
    const float drift = s.light.hour * 0.055f;
    auto fold = [=](float x, float y) {
        const float wx = fbm(x * 0.75f + drift, y * 0.95f + 2, 3), wy = fbm(x * 0.9f + 5, y * 0.6f - drift + 1, 3);
        const float along = x * 0.62f + y * 0.95f + (wx - 0.44f) * 2.0f;
        return 0.5f * std::sin(along * 6.2f + wy * 5.0f) + 0.23f * std::sin(along * 13.1f + wx * 9 + 1) + 0.055f * std::sin(along * 31 + wy * 15);
    };
    return s.paint([=, &s](float x, float y, int, int, float&) {
        const float e = 0.0016f, h = fold(x, y), gx = (fold(x + e, y) - h) / e, gy = (fold(x, y + e) - h) / e, k = 0.17f;
        const float n = 1 / std::sqrt(1 + (gx * gx + gy * gy) * k * k), nx = -gx * k * n, ny = -gy * k * n;
        const float diffuse = sat(nx * -0.50f + ny * -0.62f + n * 0.42f), sheen = std::pow(sat(nx * -0.27f + ny * -0.40f + n * 0.875f), 30.f), edge = std::pow(1 - n, 2.2f);
        Rgb c = mix(dark, body, std::pow(diffuse, 1.5f) * (0.45f + 0.65f * smooth(-0.7f, 0.7f, h)));
        c = c + shine * (sheen * 0.34f * smooth(-0.35f, 0.6f, h)) + body * (edge * 0.20f);
        return c * (1 - 0.55f * smooth(0.35f, 1.2f, std::hypot((x / s.aspect - 0.62f) * 1.7f, y - 0.42f)));
    }, 0.014f);
}

Painting blossom(const Studio& s) {
    const float cx = s.aspect * 0.60f;
    std::vector<Vec> buds;
    const Mask wood = s.silhouette([&](auto& g, auto& b) {
        struct Twig { float x, y, angle, length, width; int depth, seed; };
        std::vector<Twig> todo{{s.aspect + 0.03f, 0.60f, kPi + 0.32f, 0.40f, 0.034f, 0, 3}, {s.aspect + 0.02f, 0.20f, kPi - 0.12f, 0.24f, 0.016f, 1, 8}};
        while (!todo.empty()) {
            const Twig t = todo.back();
            todo.pop_back();
            Points left, right;
            float x = t.x, y = t.y, angle = t.angle;
            constexpr int steps = 9;
            for (int i = 0; i <= steps; i++) {
                const float w = t.width * mix(1, 0.52f, i / (float)steps) * (0.85f + 0.3f * hash(i, t.seed));
                left.push_back({x + std::sin(angle) * w / 2, y - std::cos(angle) * w / 2});
                right.push_back({x - std::sin(angle) * w / 2, y + std::cos(angle) * w / 2});
                if (i == steps) break;
                angle += (hash(i + 20, t.seed) - 0.5f) * 0.48f;
                x += std::cos(angle) * t.length / steps;
                y += std::sin(angle) * t.length / steps;
                if (t.depth >= 2 && hash(i, t.seed + 70) > 0.80f) buds.push_back({x + (hash(i, t.seed + 1) - 0.5f) * 0.03f, y + (hash(i, t.seed + 2) - 0.5f) * 0.03f, 0.011f + 0.012f * hash(i, t.seed + 4)});
                if (t.depth < 4 && i > 1 && hash(i, t.seed + 40) > 0.66f + 0.05f * t.depth) {
                    const float side = hash(i, t.seed + 41) > 0.5f ? 1.f : -1.f;
                    todo.push_back({x, y, angle + side * (0.45f + 0.5f * hash(i, t.seed + 42)), t.length * (0.50f + 0.25f * hash(i, t.seed + 43)), w * 0.62f, t.depth + 1, t.seed * 31 + i * 7 + 1});
                }
            }
            if (t.depth < 3) todo.push_back({x, y, angle, t.length * 0.74f, t.width * 0.52f, t.depth + 1, t.seed * 17 + 5});
            else for (int k = 0; k < 3; k++) buds.push_back({x + (hash(k, t.seed) - 0.5f) * 0.030f, y + (hash(k, t.seed + 9) - 0.5f) * 0.030f, 0.012f + 0.008f * hash(k, t.seed + 5)});
            left.insert(left.end(), right.rbegin(), right.rend());
            curve(g, b, left, 0.2f);
        }
    });
    auto flower = [&](auto& g, auto& b, float x, float y, float r, float spin) {
        for (int k = 0; k < 5; k++) {
            const float a = spin + k * 2 * kPi / 5, c = std::cos(a), n = std::sin(a);
            auto p = [&](float out, float side) { return Gdiplus::PointF(x + (c * out - n * side) * r, y + (n * out + c * side) * r); };
            curve(g, b, {p(0.08f, 0), p(0.55f, -0.36f), p(0.96f, -0.20f), p(0.86f, 0), p(0.96f, 0.20f), p(0.55f, 0.36f)}, 0.5f);
        }
    };
    const Mask petals = s.silhouette([&](auto& g, auto& b) {
        for (size_t i = 0; i < buds.size(); i++) {
            const BYTE v = (BYTE)(130 + 125 * hash((int)i, 3)), core = (BYTE)(v / 2);
            Gdiplus::SolidBrush full(Gdiplus::Color(255, v, v, v)), heart(Gdiplus::Color(255, core, core, core));
            flower(g, full, buds[i].x, buds[i].y, buds[i].z, hash((int)i, 4) * 6);
            const float dot = buds[i].z * 0.17f;
            g.FillEllipse(&heart, buds[i].x - dot, buds[i].y - dot, dot * 2, dot * 2);
        }
        // Loose petals in the air
        for (int i = 0; i < 46; i++) {
            const float x = hash(i, 201) * s.aspect * 0.95f, y = 0.25f + 0.74f * hash(i, 202), r = 0.004f + 0.008f * hash(i, 203), a = hash(i, 204) * 6;
            const BYTE v = (BYTE)(90 + 150 * hash(i, 205));
            Gdiplus::SolidBrush tone(Gdiplus::Color(255, v, v, v));
            curve(g, tone, {{x, y}, {x + std::cos(a) * r - std::sin(a) * r * .45f, y + std::sin(a) * r * .8f + std::cos(a) * r * .45f}, {x + std::cos(a) * r * 1.9f, y + std::sin(a) * r * 1.6f}, {x + std::cos(a) * r + std::sin(a) * r * .45f, y + std::sin(a) * r * .8f - std::cos(a) * r * .45f}}, 0.5f);
        }
        (void)b;
    });
    const Rgb high = s.light.pick(0x06070E, 0x1F1430, 0xC9D3D6), low = s.light.pick(0x141A2C, 0x9A3A55, 0xF2EBE4), moon = s.light.pick(0xF2E9D8, 0xFFC9A0, 0xFFFFFF), bark = s.light.pick(0x020204, 0x07040A, 0x1C1416), pink = s.light.pick(0xE58CA6, 0xFF9DB0, 0xE0607E);
    const float my = 0.44f, mr = 0.30f;
    return s.paint([=, &s](float x, float y, int px, int py, float& front) {
        const float d = std::hypot(x - cx, y - my);
        Rgb c = mix(high, low, std::pow(y, 1.4f)) * (0.88f + 0.28f * fbm(x * 1.6f, y * 2.4f + 2, 5));
        c = c + moon * (0.13f * std::exp(-std::max(0.f, d - mr) * 5));
        const float seas = smooth(0.40f, 0.62f, fbm(x * 5.5f + 2, y * 5.5f + 6, 6)), pits = fbm(x * 30, y * 30, 4);
        c = mix(c, moon * (0.93f - 0.30f * seas + 0.10f * (pits - 0.46f)) * (1 - 0.35f * std::pow(sat(d / mr), 5.f)), smooth(mr + 0.0016f, mr - 0.0016f, d));
        const float veil = smooth(0.46f, 0.78f, fbm(x * 1.3f + 8, y * 5.5f, 6)) * smooth(0.35f, 0.75f, y);
        c = mix(c, low * 1.15f, veil * 0.6f);
        const float w = s.at(wood, px, py), p = s.at(petals, px, py);
        c = mix(c, bark * (0.8f + 0.9f * fbm(x * 70, y * 20, 3)), w);
        const float cover = smooth(0.05f, 0.4f, p);
        c = mix(c, pink * (0.30f + 0.95f * p), cover);
        front = std::max(w, cover);
        return c;
    });
}

Painting city(const Studio& s) {
    const float shore = 0.735f, dark = 1 - s.light.day;
    const Rgb high = s.light.pick(0x05060F, 0x2A1B4D, 0x5D7F9C), low = s.light.pick(0x2B1540, 0xFF7550, 0xDFE5E6), orb = s.light.pick(0xFF5A6E, 0xFFB25E, 0xFFF6E0);
    const float ox = s.aspect * 0.5f, oy = 0.42f, orbSize = 0.215f;
    const Rgb lamps[] = {hex(0xFFC47A), hex(0xFF8A5C), hex(0x67D6FF), hex(0xFF5AA0), hex(0xFFE9C4)};
    auto scene = [=, &s](float x, float y, float* front) {
        Rgb c = mix(high, low, std::pow(sat(y / shore), 1.9f));
        const float d = std::hypot(x - ox, y - oy);
        // Slatted sun, thinning towards the horizon
        const float slit = (y - oy) / orbSize, bars = slit > -0.05f ? smooth(slit * 0.62f - 0.06f, slit * 0.62f + 0.02f, std::abs(std::fmod(slit * 6.5f + 10, 1.f) - 0.5f) * 2) : 1.f;
        c = c + orb * (0.30f * std::exp(-d * 4) * (0.4f + 0.6f * dark));
        c = mix(c, mix(orb, low * 1.6f, sat(slit * 0.5f + 0.3f)), smooth(orbSize + 0.0015f, orbSize - 0.0015f, d) * bars);
        for (int layer = 0; layer < 4; layer++) {
            const float wide = 0.062f - 0.007f * layer, at = x / wide + layer * 13.7f;
            const int block = (int)std::floor(at);
            const float in = at - block, centre = std::abs(x / s.aspect - 0.5f) * 2;
            float tall = (0.10f + 0.30f * std::pow(hash(block, layer + 50), 1.5f)) * mix(1.06f, 0.70f, layer / 3.f) * (0.72f + 0.42f * centre);
            const float inset = 0.06f + 0.12f * hash(block, layer + 60);
            if (in < inset || in > 1 - inset * 0.6f) tall *= 0.45f;
            const float kind = hash(block, layer + 70);
            if (kind > 0.72f) tall += 0.05f * sat(1 - std::abs(in - 0.5f) * 4);
            if (kind > 0.80f && std::abs(in - 0.5f) < 0.018f) tall += 0.055f;
            const float top = shore - tall, body = smooth(top - 0.0008f, top + 0.0008f, y);
            if (body <= 0 || y > shore) continue;
            const float t = layer / 3.f;
            Rgb wall = mix(mix(low, high, 0.45f) * 0.62f, hex(0x040409), 0.30f + 0.62f * t);
            wall = mix(wall, low * 0.8f, 0.30f * (1 - t) * smooth(top, shore, y));
            const float cols = 9 + 4 * hash(block, layer), wx = in * cols, wy = (y - top) / 0.0088f;
            const int ix = (int)std::floor(wx), iy = (int)std::floor(wy);
            const float lit = hash(ix + block * 37 + layer * 1000, iy), fx = wx - ix, fy = wy - iy, busy = hash(block, layer + 80);
            if (iy > 0 && lit < (0.05f + 0.34f * dark) * (0.35f + busy) && fx > 0.24f && fx < 0.78f && fy > 0.24f && fy < 0.74f)
                wall = wall + lamps[(int)(hash(block, iy / 6 + layer) * 4.99f)] * ((0.16f + 0.60f * dark) * (0.25f + 0.75f * hash(iy, ix + block)) * (0.45f + 0.55f * t));
            c = mix(c, wall, body);
            if (front && layer >= 1) *front = std::max(*front, body);
        }
        const float haze = bump(y - shore, 0.075f) * (0.5f + 0.5f * fbm(x * 3, y * 8, 3));
        return c + mix(low, orb, 0.4f) * (haze * 0.20f);
    };
    return s.paint([=, &s](float x, float y, int, int, float& front) {
        Rgb c;
        if (y < shore) c = scene(x, y, &front);
        else {
            const float depth = (y - shore) / (1 - shore), swell = 1 / (depth + 0.05f), ripple = fbm(x * 9 * swell * 0.22f + 11, swell * 7, 4) - 0.46f;
            c = scene(x + ripple * (0.012f + 0.05f * depth), std::clamp(shore - (y - shore) * 1.35f - ripple * (0.03f + 0.16f * depth), 0.f, shore - 0.001f), nullptr);
            c = c * mix(0.78f, 0.22f, depth) + orb * (0.10f * bump(x - ox, 0.16f) * smooth(0.02f, 0.2f, ripple));
        }
        return c * (1 - 0.30f * smooth(0.5f, 1.2f, std::hypot((x / s.aspect - 0.5f) * 2, (y - 0.5f) * 1.2f)));
    });
}

Painting contours(const Studio& s) {
    const Rgb base = s.light.pick(0x07080B, 0x140A0C, 0x0E1512), line = s.light.pick(0xC9A66B, 0xF08A5A, 0x9FC9AE), warm = s.light.pick(0x1D1A17, 0x3A1712, 0x1C2F28);
    const float drift = s.light.hour * 0.02f;
    auto level = [=](float x, float y) { return fbm(x * 1.05f + 3 + drift + 0.5f * fbm(x * 1.6f, y * 1.6f, 3), y * 1.05f + 8, 4); };
    return s.paint([=, &s](float x, float y, int, int, float&) {
        const float e = 1.f / s.height, h = level(x, y), gx = (level(x + e, y) - h) / e, gy = (level(x, y + e) - h) / e, slope = std::hypot(gx, gy) + 1e-4f;
        constexpr float bands = 34;
        const float f = h * bands, off = std::abs(f - std::round(f)) / bands / slope;
        const int band = (int)std::round(f);
        const bool major = band % 5 == 0;
        const float width = major ? 0.00165f : 0.00070f, ink = smooth(width + 0.0009f, width - 0.0003f, off);
        // Paper-cut relief: every step throws a soft shadow on the one below
        const float step = f - std::floor(f), shadow = 0.62f + 0.38f * smooth(0, 0.55f, step), lit = sat(0.5f + (gx * -0.5f + gy * -0.8f) * 0.55f);
        Rgb c = mix(base, warm, smooth(0.28f, 0.68f, h) * 0.9f + 0.1f) * shadow * (0.65f + 0.7f * lit);
        c = mix(c, line * (0.35f + 0.75f * lit), ink * (major ? 0.95f : 0.42f) * smooth(0.18f, 0.55f, h + 0.12f));
        return c * (1 - 0.45f * smooth(0.4f, 1.1f, std::hypot(x / s.aspect - 0.5f, (y - 0.5f) * 0.9f) * 1.5f));
    }, 0.014f);
}

Painting dunes(const Studio& s) {
    const Rgb high = s.light.pick(0x04060C, 0x2C1E3F, 0x4F86A8), low = s.light.pick(0x1A2740, 0xF39A66, 0xE7DCC4), lit = s.light.pick(0x9DB2D8, 0xFFA461, 0xF2C48A), shade = s.light.pick(0x05070E, 0x2A1020, 0x7A4A32), orb = s.light.pick(0xF2F5FF, 0xFFD39A, 0xFFFBEA);
    const float ox = s.aspect * 0.71f, oy = 0.25f;
    return s.paint([=, &s](float x, float y, int, int, float& front) {
        Rgb c = mix(high, low, std::pow(sat(y / 0.62f), 1.6f));
        const float d = std::hypot(x - ox, y - oy);
        const int ix = (int)(x * 480), iy = (int)(y * 480);
        if (hash(ix, iy) > 0.998f) c = c + hex(0xDCE8FF) * (std::pow(hash(iy, ix), 3.f) * 0.8f * (1 - s.light.day) * (1 - s.light.glow));
        c = c + orb * (0.24f * std::exp(-d * 5.5f)) + orb * (0.95f * smooth(0.0568f, 0.0540f, d) * (0.85f + 0.3f * fbm(x * 40, y * 40, 3)));
        constexpr int rows = 6;
        for (int i = 0; i < rows; i++) {
            const float t = i / (rows - 1.f), scale = mix(1.5f, 0.62f, t), seed = 5.f + i * 11.3f;
            auto crest = [=](float q) {
                const float n = noise(q * scale + seed, seed), m = noise(q * scale * 2.1f + seed, seed + 4);
                return mix(0.55f, 0.97f, std::pow(t, 0.9f)) - mix(0.11f, 0.36f, t) * (std::pow(n, 1.5f) + 0.22f * m - 0.32f);
            };
            const float top = crest(x), body = smooth(top - 0.0010f, top + 0.0010f, y);
            if (body <= 0) continue;
            const float e = 0.006f, lean = (crest(x + e) - crest(x - e)) / (2 * e), depth = y - top;
            // One face catches the light, the other falls into shadow along a wandering edge
            const float spine = noise(x * scale * 1.7f + depth * 3.2f + seed, seed + 9) - 0.5f + lean * 1.25f;
            const float face = smooth(-0.13f, 0.15f, spine + depth * 0.55f);
            const float wave = fbm(x * 3, y * 6 + seed, 3), ripples = std::sin((y * mix(330, 105, t) + std::sin(x * 5 + seed) * 4 + wave * 26 + x * 24));
            Rgb sand = mix(shade, lit, face * mix(0.55f, 0.82f, t) * std::exp(-depth * mix(3.5f, 1.4f, t)));
            sand = sand * (1 + ripples * 0.085f * smooth(0.25f, 0.8f, t) * (0.35f + face)) + lit * (0.32f * std::exp(-depth * 210) * face);
            sand = mix(sand, low, (1 - t) * 0.55f);
            c = mix(c, sand, body);
            if (i >= 1) front = std::max(front, body);
        }
        return c;
    }, 0.016f);
}

// A conifer with drooping, uneven branches.
void pine(Gdiplus::Graphics& g, Gdiplus::Brush& b, float x, float base, float h, int seed) {
    Points left, right;
    const int tiers = 11;
    for (int i = 0; i <= tiers; i++) {
        const float t = i / (float)tiers, y = base - h * (1 - t * 0.93f), w = h * 0.20f * std::pow(t, 0.85f);
        left.push_back({x - w * 0.35f, y - h * 0.018f});
        left.push_back({x - w * (0.75f + 0.45f * hash(i, seed)), y + h * 0.030f});
        right.push_back({x + w * 0.35f, y - h * 0.018f});
        right.push_back({x + w * (0.75f + 0.45f * hash(i, seed + 7)), y + h * 0.030f});
    }
    left.insert(left.begin(), {x, base - h * 1.04f});
    left.insert(left.end(), right.rbegin(), right.rend());
    shape(g, b, left);
    shape(g, b, {{x - h * 0.012f, base - h * 0.1f}, {x + h * 0.012f, base - h * 0.1f}, {x + h * 0.016f, base + h * 0.05f}, {x - h * 0.016f, base + h * 0.05f}});
}

Rgb stars(float x, float y, float fineness, float rarity) {
    const int ix = (int)(x * fineness), iy = (int)(y * fineness);
    if (hash(ix, iy) < rarity) return {};
    return mix(hex(0xBFD2FF), hex(0xFFE9CF), hash(ix + 9, iy)) * (std::pow(hash(iy + 3, ix), 4.f) * 1.1f);
}

Painting aurora(const Studio& s) {
    const float water = 0.76f;
    const Mask trees = s.silhouette([&](auto& g, auto& b) {
        for (int i = 0; i < 64; i++) {
            const float x = s.aspect * (i + hash(i, 3)) / 64, off = std::abs(x / s.aspect - 0.5f) * 2, h = (0.05f + 0.21f * std::pow(off, 1.8f)) * (0.65f + 0.5f * hash(i, 5));
            pine(g, b, x, water + 0.004f, h, i);
        }
        shape(g, b, {{0, water - 0.02f}, {s.aspect * 0.2f, water - 0.006f}, {s.aspect * 0.5f, water - 0.002f}, {s.aspect * 0.8f, water - 0.006f}, {s.aspect, water - 0.02f}, {s.aspect, water + 0.004f}, {0, water + 0.004f}});
    });
    const Rgb high = s.light.pick(0x03060F, 0x1E1B3C, 0x2F6A8E), low = s.light.pick(0x0B2230, 0xD98A6E, 0xCFE4E6), green = s.light.pick(0x3DF5A6, 0x7DF0C0, 0xBFF5DC), violet = s.light.pick(0x8A4DFF, 0xE070C8, 0xB9D4F5);
    const float strength = mix(1.f, 0.16f, s.light.day) * (1 - 0.45f * s.light.glow);
    auto sky = [=, &s](float x, float y) {
        Rgb c = mix(high, low, std::pow(sat(y / water), 2.2f)) + stars(x, y, 520, 0.9972f) * (1 - s.light.day) * (1 - s.light.glow * 0.8f);
        for (int i = 0; i < 3; i++) {
            const float bend = fbm(x * 1.1f + i * 5.1f, 2.f + i, 4) - 0.46f, base = 0.60f - 0.13f * i + bend * 0.62f + 0.05f * std::sin(x * 3.1f + i * 2), up = base - y;
            const float fold = x * 2.2f + bend * 9, rays = 0.35f + 1.1f * fbm(fold * 9, i * 3.f + up * 0.5f, 3) * noise(fold * 26, 4.f + i), body = smooth(-0.050f, 0.030f, up) * std::exp(-std::max(0.f, up) * (5.4f - i * 0.6f));
            c = c + mix(green, violet, smooth(0.06f, 0.34f, up)) * (body * rays * strength * (0.72f - 0.16f * i) * (0.35f + 0.9f * noise(x * 1.7f + i * 4, 8)));
        }
        return c;
    };
    return s.paint([=, &s](float x, float y, int px, int py, float& front) {
        if (y < water) {
            const float body = s.at(trees, px, py);
            front = body;
            return mix(sky(x, y), hex(0x010305) + low * 0.03f, body);
        }
        const float depth = (y - water) / (1 - water), wave = (fbm(x * 9, y * 90 / (0.4f + depth), 3) - 0.44f), rx = x + wave * 0.030f * (0.3f + depth), ry = 2 * water - y + wave * 0.05f * (0.2f + depth);
        // The tall sky is squeezed into the short lake
        Rgb c = mix(sky(rx, std::max(0.f, ry - (y - water) * 1.4f)), hex(0x010305), s.at(trees, (int)(rx * s.height), (int)(ry * s.height)) * 0.92f) * mix(0.72f, 0.38f, depth);
        return c + low * (0.05f * std::exp(-depth * 40));
    });
}

Painting rings(const Studio& s) {
    const float cx = s.aspect * 0.70f, cy = 0.60f, r = 0.335f, tilt = -0.36f, flat = 0.235f;
    const Rgb pale = s.light.pick(0xE9D9BE, 0xFFC79A, 0xF6EBD8), band = s.light.pick(0x9A7450, 0xA8502F, 0xC09468), space = s.light.pick(0x04050B, 0x140A16, 0x0B1626), haze = s.light.pick(0x23305C, 0x7A2F3C, 0x2E6A8A);
    // The sunlight moves round the planet through the day.
    const float turn = s.light.hour / 24 * 2 * kPi, lx = -std::cos(turn * 0.5f - 0.3f) * 0.8f, ly = -0.42f, lz = std::sqrt(std::max(0.05f, 1 - lx * lx - ly * ly));
    return s.paint([=](float x, float y, int, int, float& front) {
        Rgb c = space + haze * (0.34f * std::pow(fbm(x * 1.3f + 2, y * 1.6f + 5, 6), 2.4f) * 2) + stars(x, y, 560, 0.9965f);
        const float dx = x - cx, dy = y - cy, u = dx * std::cos(tilt) + dy * std::sin(tilt), v = -dx * std::sin(tilt) + dy * std::cos(tilt), d = std::hypot(dx, dy) / r;
        const float disc = smooth(1.002f, 0.997f, d), q = std::hypot(u, v / flat) / r;
        // Rings: many fine bands with two clear gaps
        const float grain = 0.35f + 0.65f * noise(q * 95, 3) * (0.5f + noise(q * 31, 8)), gaps = 1 - 0.92f * bump(q - 1.93f, 0.026f) - 0.55f * bump(q - 1.47f, 0.012f);
        const float ring = smooth(1.24f, 1.30f, q) * smooth(2.30f, 2.24f, q) * std::max(0.f, gaps) * mix(0.35f, 0.95f, smooth(1.3f, 1.6f, q)) * std::min(1.f, grain * 1.4f);
        const float behind = u * lx + v * ly, off = std::abs(-u * ly + v / flat * lx) / r;
        const float shade = 1 - 0.93f * smooth(1.02f, 0.94f, off) * smooth(0, 0.1f, -behind);
        const Rgb ringColour = mix(band, pale, noise(q * 17, 5)) * (0.78f * shade);
        if (disc > 0) {
            const float nx = dx / r, ny = dy / r, nz = std::sqrt(std::max(0.f, 1 - nx * nx - ny * ny)), sun = sat((nx * lx + ny * ly + nz * lz) * 1.15f + 0.04f);
            const float latitude = v / r + 0.24f * nz, swirl = fbm(u / r * 2.2f, latitude * 9, 5) - 0.46f, stripes = 0.5f + 0.5f * std::sin(latitude * 19 + swirl * 3.4f) * (0.55f + 0.6f * noise(latitude * 8, 2));
            Rgb ball = mix(band, pale, sat(stripes)) * (std::pow(sun, 0.85f) * 1.02f);
            const float over = std::abs(std::hypot(u, (v - 0.13f * r) / flat) / r - 1.75f);
            ball = ball * (1 - 0.55f * smooth(0.50f, 0.42f, over) * smooth(-0.02f, 0.05f, v / r));
            ball = ball + haze * (0.5f * std::pow(1 - nz, 3.f) * (0.2f + sun));
            c = mix(c, ball, disc);
            front = disc;
        } else c = c + pale * (0.05f * std::exp(-(d - 1) * 9));
        if (ring > 0 && (v > 0 || disc < 1)) {
            const float seen = v > 0 ? ring : ring * (1 - disc);
            c = mix(c, ringColour, seen);
            front = std::max(front, seen);
        }
        const float mx = x - cx + 0.62f, my = y - 0.80f, md = std::hypot(mx, my) / 0.021f;
        if (md < 1.05f) {
            const float mz = std::sqrt(std::max(0.f, 1 - md * md)), lit = sat(mx / 0.021f * lx + my / 0.021f * ly + mz * lz);
            c = mix(c, pale * (0.75f * lit * (0.7f + 0.5f * fbm(x * 90, y * 90, 3))), smooth(1.05f, 0.97f, md));
        }
        return c;
    });
}

Painting beacon(const Studio& s) {
    const float tx = s.aspect * 0.74f, sea = 0.70f, lamp = 0.300f;
    const Mask tower = s.silhouette([&](auto& g, auto& b) {
        auto p = [&](float x, float y) { return Gdiplus::PointF(tx + x, y); };
        curve(g, b, {p(-.34f, 1.05f), p(-.27f, .86f), p(-.21f, .79f), p(-.14f, .745f), p(-.07f, .712f), p(.04f, .700f), p(.14f, .708f), p(.25f, .69f), p(.36f, .66f), p(.62f, .64f), p(.70f, 1.05f)}, .25f);
        shape(g, b, {p(-.030f, .345f), p(.030f, .345f), p(.046f, .715f), p(-.046f, .715f)});
        shape(g, b, {p(-.045f, .345f), p(.045f, .345f), p(.045f, .334f), p(-.045f, .334f)});
        for (float x : {-.042f, -.021f, .0f, .021f, .042f}) stroke(g, {p(x, .335f), p(x, .315f)}, .0016f);
        stroke(g, {p(-.043f, .315f), p(.043f, .315f)}, .0018f);
        for (float x : {-.023f, -.008f, .008f, .023f}) stroke(g, {p(x, .335f), p(x, .272f)}, .0024f);
        curve(g, b, {p(-.031f, .274f), p(-.018f, .250f), p(0, .238f), p(.018f, .250f), p(.031f, .274f)}, .3f);
        stroke(g, {p(0, .24f), p(0, .215f)}, .0025f);
        shape(g, b, {p(.075f, .705f), p(.075f, .655f), p(.108f, .628f), p(.141f, .655f), p(.141f, .705f)});
        shape(g, b, {p(.124f, .645f), p(.124f, .615f), p(.132f, .615f), p(.132f, .652f)});
    });
    const Rgb high = s.light.pick(0x04070F, 0x2A2348, 0x4F8FB5), low = s.light.pick(0x1C3245, 0xF08F62, 0xDDEBEC), light = hex(0xFFE2A8), close = s.light.pick(0x020407, 0x120C18, 0x1E3038);
    const float dark = 1 - s.light.day, hand = -0.20f + 0.16f * std::sin(s.light.hour * 1.7f);
    return s.paint([=, &s](float x, float y, int px, int py, float& front) {
        const float drift = fbm(x * 1.4f, y * 5 + 3, 6);
        auto air = [&](float ax, float ay) {
            Rgb c = mix(high, low, std::pow(sat(ay / sea), 1.8f)) + stars(ax, ay, 500, 0.9975f) * dark * (1 - s.light.glow) * smooth(0.6f, 0.4f, drift);
            return mix(c, mix(low, high, 0.35f), smooth(0.45f, 0.75f, drift) * 0.45f * smooth(0.05f, 0.5f, ay));
        };
        Rgb c = air(x, y);
        if (y > sea) {
            const float depth = (y - sea) / (1 - sea), wave = fbm(x * 5 / (0.12f + depth), 7 / (0.10f + depth), 5) - 0.46f;
            c = mix(air(x, sea - depth * 0.45f), close, 0.45f + 0.35f * depth) * (1 + wave * 1.5f);
            c = c + low * (0.30f * smooth(0.16f, 0.32f, wave) * (1 - depth * 0.5f)) + light * (0.28f * dark * bump(x - tx + 0.05f, 0.05f + depth * 0.16f) * smooth(0.02f, 0.22f, wave));
        }
        // Two beams through the sea air
        const float dx = x - tx, dy = y - lamp, d = std::hypot(dx, dy);
        for (float side : {-1.f, 1.f}) {
            const float along = side * (dx * std::cos(hand) + dy * std::sin(hand)), across = std::abs(-dx * std::sin(hand) + dy * std::cos(hand));
            if (along > 0) c = c + light * (dark * 0.62f * std::exp(-along * 1.15f) * std::exp(-std::pow(across / (0.006f + along * 0.085f), 2.f)) * (0.55f + 0.9f * fbm(x * 4 + 3, y * 9, 5)));
        }
        const float body = s.at(tower, px, py);
        c = c + light * ((0.10f + 0.5f * dark) * std::exp(-d * 9));
        const float windows = bump(dx - 0.095f, 0.008f) * bump(y - 0.678f, 0.009f) + bump(dx, 0.0045f) * (bump(y - 0.46f, 0.007f) + bump(y - 0.58f, 0.007f));
        const float stripes = smooth(0.05f, 0.03f, std::abs(dx)) * smooth(0.36f, 0.37f, y) * smooth(0.70f, 0.69f, y) * (std::sin(y * 52) > 0 ? 1.f : 0.f);
        c = mix(c, close + mix(low, hex(0xB4322A), 0.75f) * (0.22f * stripes * smooth(-0.04f, 0.03f, -dx)) + light * (windows * 1.4f * dark), body);
        c = c + light * ((0.35f + 1.8f * dark) * std::exp(-d * d * 7000));
        front = body;
        return c;
    });
}

Painting rain(const Studio& s) {
    const Rgb lamps[] = {hex(0xFF8A3C), hex(0xFF4D5E), hex(0x3CC8FF), hex(0xFFD27A), hex(0x7C6BFF), hex(0x38E0B0)};
    const Rgb high = s.light.pick(0x05070E, 0x2A1830, 0x55707E), low = s.light.pick(0x141B2B, 0x8C4A3C, 0x9FB4B8);
    const float glow = mix(1, 0.34f, s.light.day);
    // The blurred street outside
    auto lights = [=](float x, float y) {
        Rgb c = mix(high, low, smooth(0, 0.8f, y)) * (0.7f + 0.6f * fbm(x * 2, y * 2 + 5, 4));
        for (int layer = 0; layer < 3; layer++) {
            const float cell = 2.6f + layer * 1.7f, gx = x * cell + layer * 3.7f, gy = y * cell + layer * 1.3f;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
                const int ix = (int)std::floor(gx) + i, iy = (int)std::floor(gy) + j, seed = layer * 50;
                const float py = (iy + hash(ix, iy + seed + 1)) / cell, chance = 0.75f * bump(py - 0.62f, 0.34f);
                if (hash(ix + seed, iy) > chance) continue;
                const float d = std::hypot(gx - ix - hash(ix + seed, iy + 4), gy - iy - hash(ix, iy + seed + 1)), r = 0.24f + 0.22f * hash(ix, iy + seed + 2);
                c = c + lamps[(int)(hash(ix + 3, iy + seed) * 5.99f)] * (glow * (0.13f + 0.38f * hash(ix + 8, iy)) * smooth(r + 0.05f, r - 0.05f, d) * (0.65f + 0.5f * smooth(r * 0.5f, r, d)));
            }
        }
        return c;
    };
    // It is out of focus, so a small copy of it is enough and much quicker to look things up in
    const int gw = std::max(2, s.width / 7), gh = std::max(2, s.height / 7);
    std::vector<Rgb> small((size_t)gw * gh);
    for (int y = 0; y < gh; y++) for (int x = 0; x < gw; x++) small[(size_t)y * gw + x] = lights((x + 0.5f) * s.aspect / gw, (y + 0.5f) / gh);
    auto street = [&, gw, gh](float x, float y) {
        const float u = std::clamp(x / s.aspect * gw - 0.5f, 0.f, gw - 1.001f), v = std::clamp(y * gh - 0.5f, 0.f, gh - 1.001f);
        const int ix = (int)u, iy = (int)v;
        const Rgb* at = &small[(size_t)iy * gw + ix];
        return mix(mix(at[0], at[1], u - ix), mix(at[gw], at[gw + 1], u - ix), v - iy);
    };
    return s.paint([=](float x, float y, int, int, float&) {
        Rgb c = street(x, y) * 0.80f + low * 0.035f;
        // Drops on the glass: each bends the street upside down
        for (int layer = 0; layer < 4; layer++) {
            const float cell = layer == 0 ? 7.f : layer == 1 ? 15.f : layer == 2 ? 31.f : 58.f, gx = x * cell + layer * 7.3f + 0.9f * noise(y * 3, 7), gy = y * cell * 0.86f + layer * 2.9f;
            for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
                const int ix = (int)std::floor(gx) + i, iy = (int)std::floor(gy) + j;
                if (hash(ix + layer * 31, iy + 5) > (layer == 0 ? 0.20f : layer == 1 ? 0.28f : layer == 2 ? 0.34f : 0.26f)) continue;
                const float r = 0.10f + 0.26f * std::pow(hash(ix, iy + layer * 9), 1.6f), ox = gx - ix - hash(ix * 3 + 7, iy * 5 + layer), oy = gy - iy - hash(ix * 5 + layer, iy * 3 + 8);
                const float wobble = (noise(gx * 3, gy * 3) - 0.5f) * 0.05f, d = std::hypot(ox * (1 + 0.25f * smooth(0, -r, oy)), oy * 0.84f) + wobble;
                // The trail a heavy drop leaves behind
                if (layer < 2 && oy < 0 && oy > -1.0f) c = mix(c, street(x + ox * 0.08f, y) * 1.08f + low * 0.02f, 0.55f * smooth(r * 0.55f, r * 0.35f, std::abs(ox + (noise(gy * 4, (float)ix) - 0.5f) * 0.08f)) * smooth(-1.0f, -0.2f, oy));
                if (d > r) continue;
                const float k = d / r, bend = 0.10f + 0.30f * k * k, size = r / cell;
                Rgb drop = street(x - ox / r * bend, y - oy / r * bend * 1.2f) * 1.45f;
                drop = drop * (1 - 0.62f * smooth(0.62f, 1, k) * smooth(0.4f, -0.8f, oy / r)) + low * (0.35f * smooth(0.7f, 1, k) * smooth(0, 1, oy / r));
                const float hx = ox + r * 0.34f, hy = oy + r * 0.42f;
                drop = drop + hex(0xFFFFFF) * (0.75f * smooth(r * 0.20f, r * 0.10f, std::hypot(hx, hy * 1.3f)) * sat(size * 160));
                c = mix(c, drop, smooth(1, 0.90f, k));
            }
        }
        return c * (1 - 0.35f * smooth(0.4f, 1.0f, std::hypot(x / 1.9f - 0.47f, y - 0.5f)));
    });
}

Painting tide(const Studio& s) {
    const float ox = s.aspect * 0.5f, horizon = 0.56f, oy = 0.335f, r = 0.088f;
    const Rgb high = s.light.pick(0x030611, 0x33285A, 0x3F86B8), low = s.light.pick(0x1D3556, 0xFF9466, 0xE2EEF0), orb = s.light.pick(0xF4F1E4, 0xFFC27A, 0xFFFDF0), deep = s.light.pick(0x02050B, 0x170F26, 0x0C3A52);
    auto sky = [=, &s](float x, float y) {
        const float d = std::hypot(x - ox, y - oy);
        Rgb c = mix(high, low, std::pow(sat(y / horizon), 1.9f)) + stars(x, y, 540, 0.9973f) * (1 - s.light.day) * (1 - s.light.glow);
        c = c + orb * (0.30f * std::exp(-d * 5));
        const float cloud = smooth(0.46f, 0.74f, fbm(x * 1.25f + 7, y * 7.5f + 1, 7)) * smooth(0.0f, 0.25f, y);
        const float edge = fbm(x * 1.25f + 7.02f, y * 7.5f + 0.7f, 5);
        const Rgb face = s.light.day > 0.5f ? hex(0xE9EEF0) : orb;
        c = c + orb * (1.05f * smooth(r + 0.0012f, r - 0.0012f, d) * (0.72f + 0.4f * fbm(x * 17, y * 17, 5)));
        return mix(c, mix(high, low, 0.55f) + orb * (0.55f * std::exp(-d * 6)) * smooth(0.3f, 0.6f, edge) + face * (0.22f * s.light.day), cloud * 0.80f);
    };
    return s.paint([=](float x, float y, int, int, float&) {
        if (y < horizon) return sky(x, y);
        const float depth = y - horizon + 0.004f, z = 0.09f / depth, wx = (x - ox) * z * 8, wz = z * 11;
        auto height = [&](float a, float b) { return fbm(a * 0.8f, b, 5) + 0.35f * std::sin(b * 1.7f + noise(a * 0.3f, b * 0.2f) * 5); };
        const float e = 0.05f + 0.02f * z, here = height(wx, wz), nx = (height(wx + e, wz) - here) / e, nz = (height(wx, wz + e) - here) / e, calm = std::exp(-z * 0.25f);
        const float ry = std::clamp(horizon - depth * 0.62f + nz * 0.10f * calm, 0.02f, horizon - 0.002f), rx = x + nx * 0.10f * calm;
        const float slope = sat(0.42f + nz * 0.30f);
        Rgb c = mix(deep * (0.8f + 0.7f * here), sky(rx, ry) * 0.85f, mix(0.80f, 0.20f + 0.45f * slope, sat(depth * 3.2f)));
        const float path = bump(x - ox + nx * 0.02f, 0.035f + depth * 0.36f), glint = smooth(0.30f, 0.85f, nz * 0.55f + 0.42f + 0.35f * (noise(wx * 5, wz * 6) - 0.5f));
        c = c + orb * (path * glint * 0.95f * std::exp(-depth * 1.5f));
        return mix(c, low, 0.55f * std::exp(-depth * 60));
    });
}

Painting nebula(const Studio& s) {
    const Rgb a = s.light.pick(0x1B3FA8, 0x8A2A6A, 0x1F8FB0), b = s.light.pick(0xD0467E, 0xFF7A3C, 0xF0C070), hot = s.light.pick(0xFFD9C0, 0xFFE9B8, 0xF4FFFF);
    return s.paint([=, &s](float x, float y, int, int, float&) {
        const float u = x * 1.25f, v = y * 1.25f, wx = fbm(u + 1, v + 4, 6), wy = fbm(u + 6.2f, v + 1.7f, 6), qx = fbm(u + 3.2f * wx, v + 3.2f * wy + 2, 7), dust = fbm(u * 1.6f + 2.4f * wy + 9, v * 1.6f + 2.0f * wx, 7);
        const float cx = (x / s.aspect - 0.58f) * 1.5f, cy = y - 0.48f, core = std::exp(-(cx * cx + cy * cy + cx * cy * 0.8f) * 3.2f);
        const float gas = smooth(0.30f, 0.78f, qx) * (0.30f + 0.72f * core);
        Rgb c = hex(0x03040A) + a * (gas * 0.62f * smooth(0.25f, 0.7f, wx + 0.12f)) + b * (std::pow(gas, 1.6f) * 0.80f * smooth(0.36f, 0.62f, wy)) + hot * (0.42f * std::pow(sat(gas * core * 1.05f), 3.f) * smooth(0.30f, 0.75f, fbm(u * 5 + 3 * wx, v * 5 + 3 * wy, 5)));
        c = c * (1 - 0.86f * smooth(0.46f, 0.66f, dust) * smooth(0.05f, 0.4f, gas + 0.15f));
        c = c + stars(x, y, 640, 0.9945f) * 0.9f;
        // A few bright stars with the cross-shaped flare of a telescope
        const float cell = 3.4f, gx = x * cell, gy = y * cell;
        for (int j = -1; j <= 1; j++) for (int i = -1; i <= 1; i++) {
            const int ix = (int)std::floor(gx) + i, iy = (int)std::floor(gy) + j;
            if (hash(ix + 61, iy + 17) > 0.42f) continue;
            const float dx = (gx - ix - hash(ix, iy + 3)) / cell, dy = (gy - iy - hash(ix + 4, iy)) / cell, d = std::hypot(dx, dy), size = 0.3f + 0.9f * std::pow(hash(ix + 2, iy + 2), 3.f);
            const float flare = std::exp(-std::abs(dx) * 900) * std::exp(-std::abs(dy) * 62 / size) + std::exp(-std::abs(dy) * 900) * std::exp(-std::abs(dx) * 62 / size);
            c = c + mix(hex(0xCFE0FF), hot, hash(ix, iy)) * (size * (1.5f * std::exp(-d * d * 260000 / size) + 0.55f * flare + 0.06f * std::exp(-d * 55)));
        }
        return c;
    });
}

Painting stag(const Studio& s) {
    const float cx = s.aspect * 0.5f, hill = 0.80f;
    const Mask front = s.silhouette([&](auto& g, auto& b) {
        const float x0 = cx + 0.02f, k = 0.235f, y0 = hill + 0.002f;
        auto p = [&](float x, float y) { return Gdiplus::PointF(x0 + x * k, y0 - y * k); };
        // Body, neck and head
        curve(g, b, {p(-.44f, .60f), p(-.30f, .68f), p(-.05f, .655f), p(.16f, .69f), p(.27f, .82f), p(.335f, .96f), p(.40f, 1.015f), p(.47f, .985f), p(.575f, .905f), p(.565f, .875f), p(.47f, .872f), p(.425f, .80f), p(.385f, .62f), p(.30f, .46f), p(.10f, .405f), p(-.16f, .42f), p(-.32f, .40f), p(-.44f, .45f)}, .35f);
        curve(g, b, {p(-.44f, .60f), p(-.50f, .55f), p(-.485f, .47f), p(-.44f, .50f)}, .4f);
        curve(g, b, {p(.385f, .985f), p(.31f, 1.03f), p(.285f, 1.01f), p(.36f, .95f)}, .4f);
        // Legs
        shape(g, b, {p(-.44f, .54f), p(-.27f, .46f), p(-.335f, .27f), p(-.365f, .0f), p(-.405f, .0f), p(-.39f, .27f)});
        shape(g, b, {p(-.36f, .50f), p(-.20f, .46f), p(-.255f, .26f), p(-.235f, .0f), p(-.275f, .0f), p(-.31f, .26f)});
        shape(g, b, {p(.13f, .46f), p(.27f, .50f), p(.215f, .24f), p(.205f, .0f), p(.165f, .0f), p(.165f, .25f)});
        shape(g, b, {p(.22f, .50f), p(.36f, .56f), p(.305f, .26f), p(.33f, .0f), p(.29f, .0f), p(.255f, .26f)});
        // Antlers
        for (float side : {0.f, 1.f}) {
            const float o = side * .075f, l = 1 - side * .10f;
            stroke(g, {p(.37f + o * .3f, 1.0f), p(.30f + o, 1.14f * l + .02f), p(.24f + o * 2, 1.30f * l), p(.30f + o * 2.4f, 1.47f * l)}, .021f * k);
            stroke(g, {p(.325f + o, 1.10f), p(.42f + o, 1.19f), p(.45f + o, 1.29f)}, .016f * k);
            stroke(g, {p(.255f + o * 1.8f, 1.25f * l), p(.36f + o * 2, 1.33f * l), p(.40f + o * 2, 1.43f * l)}, .015f * k);
            stroke(g, {p(.25f + o * 1.9f, 1.28f * l), p(.17f + o * 1.6f, 1.37f * l), p(.17f + o * 1.6f, 1.45f * l)}, .014f * k);
        }
        Points ground{{-0.1f, 1.1f}};
        for (int i = 0; i <= 60; i++) { const float x = s.aspect * i / 60; ground.push_back({x, hill + 0.55f * std::pow(std::abs(x - x0) / s.aspect, 2.f) + 0.012f * (noise(x * 9, 2) - 0.5f)}); }
        ground.push_back({s.aspect + 0.1f, 1.1f});
        shape(g, b, ground);
        for (int i = 0; i < 420; i++) {
            const float x = hash(i, 21) * s.aspect, y = hill + 0.55f * std::pow(std::abs(x - x0) / s.aspect, 2.f) + 0.008f, h = 0.008f + 0.022f * hash(i, 22);
            stroke(g, {{x, y}, {x + h * (hash(i, 23) - 0.4f), y - h}}, 0.0013f);
        }
        for (int i = 0; i < 16; i++) {
            const bool left = i % 2;
            const float a = hash(i, 71) * 0.24f, x = left ? a * s.aspect : s.aspect * (1 - a), y = hill + 0.55f * std::pow(std::abs(x - x0) / s.aspect, 2.f);
            pine(g, b, x, y + 0.02f, (0.62f - a * 1.4f) * (0.75f + 0.4f * hash(i, 72)), i + 40);
        }
    });
    const Rgb high = s.light.pick(0x06121B, 0x3B2A48, 0x6FA0A6), low = s.light.pick(0x2C5563, 0xFFB27A, 0xF1F3E4), close = s.light.pick(0x010406, 0x150B12, 0x10221F), sun = s.light.pick(0xDCEFFF, 0xFFD59A, 0xFFFBE2);
    return s.paint([=, &s](float x, float y, int px, int py, float& cover) {
        const float ox = cx + 0.04f, oy = 0.52f, d = std::hypot(x - ox, y - oy);
        Rgb c = mix(high, low, std::pow(sat(y / 0.75f), 1.3f)) + sun * (0.30f * std::exp(-d * 4)) + sun * (0.75f * smooth(0.1712f, 0.1688f, d) * (0.75f + 0.35f * fbm(x * 9, y * 9, 5)));
        for (int i = 0; i < 5; i++) {
            const float t = i / 4.f, top = mix(0.60f, 0.80f, t) - 0.10f * (ridge(x, 1.6f, 21.f + i * 6) - 0.45f) - conifers(x + i * 3.1f, mix(34, 13, t), 60 + i) * mix(2.0f, 2.3f, t) * (0.4f + 0.9f * std::pow(std::abs(x - ox) / s.aspect * 2, 1.1f));
            const float body = smooth(top - 0.0015f, top + 0.0015f, y), mist = smooth(-0.02f, 0.26f, y - top);
            c = mix(c, mix(mix(low, high, 0.35f + 0.15f * t), close, 0.14f + 0.50f * t) + low * (0.32f * mist), body * 0.92f);
        }
        // Light falling between the trees
        const float angle = std::atan2(x - ox, std::max(0.05f, y - oy + 0.55f)), rays = smooth(0.46f, 0.72f, fbm(angle * 11 + 4, 3, 4));
        c = c + sun * (0.10f * rays * smooth(0.1f, 0.6f, y) * std::exp(-std::abs(x - ox) * 1.3f));
        c = mix(c, low, 0.34f * smooth(0.55f, 0.82f, y) * smooth(0.36f, 0.66f, fbm(x * 1.8f, y * 7, 5)));
        cover = s.at(front, px, py);
        return mix(c, close, cover);
    });
}

Painting lanterns(const Studio& s) {
    struct Lantern { float x, y, size, lean, heat; };
    std::vector<Lantern> all;
    for (int i = 0; i < 74; i++) {
        const float nearby = std::pow(hash(i, 201), 3.2f);
        all.push_back({s.aspect * (0.02f + 0.96f * hash(i, 202)), 0.70f - 0.74f * std::pow(hash(i, 203), 0.8f) + nearby * 0.06f, 0.0065f + 0.040f * nearby, (hash(i, 204) - 0.5f) * 0.35f, 0.7f + 0.3f * hash(i, 205)});
    }
    std::ranges::sort(all, {}, &Lantern::size);
    const float water = 0.795f;
    const Rgb high = s.light.pick(0x050914, 0x2B2450, 0x5A86A8), low = s.light.pick(0x25304F, 0xE58A6A, 0xE4E4DA), close = s.light.pick(0x03050A, 0x150E20, 0x23343C), fire = hex(0xFF9A3C), core = hex(0xFFE2A0);
    const float glow = mix(1, 0.55f, s.light.day);
    auto view = [=, &s](float x, float y, float& front) {
        Rgb c = mix(high, low, std::pow(sat(y / water), 2.f)) + stars(x, y, 520, 0.9976f) * (1 - s.light.day) * (1 - s.light.glow);
        for (int i = 0; i < 3; i++) {
            const float top = 0.70f + 0.028f * i - 0.20f * (ridge(x, 1.3f + i * 0.4f, 31.f + i * 5) - 0.42f), body = smooth(top - 0.0012f, top + 0.0012f, y);
            c = mix(c, mix(mix(low, high, 0.5f), close, 0.35f + 0.28f * i) + fire * (0.03f * glow), body);
        }
        for (const auto& l : all) {
            const float dx = x - l.x, dy = y - l.y, reach = l.size * 9;
            if (std::abs(dx) > reach || std::abs(dy) > reach) continue;
            const float u = (dx + dy * l.lean) / l.size, v = dy / l.size, d = std::hypot(u, v);
            c = c + fire * (0.26f * glow * l.heat * std::exp(-d * 0.95f) * smooth(9, 5, d));
            // Paper balloon: wide shoulders, narrow open base with the flame showing through
            const float half = 0.80f * std::pow(sat((v + 1.25f) * 2.6f), 0.5f) * (1 - 0.20f * sat((v + 0.4f) / 1.5f)), body = smooth(half + 0.05f, half - 0.05f, std::abs(u)) * smooth(-1.27f, -1.17f, v) * smooth(1.06f, 0.98f, v);
            if (body <= 0) continue;
            const float flame = std::exp(-std::pow(std::hypot(u * 1.15f, v - 0.72f), 2.f) * 1.25f), fold = 0.90f + 0.10f * std::cos(u * 9);
            c = mix(c, (fire * (0.42f + 0.40f * flame) + core * (0.95f * flame)) * (fold * l.heat), body);
            if (l.size > 0.016f) front = std::max(front, body);
        }
        return c;
    };
    return s.paint([=](float x, float y, int, int, float& front) {
        if (y < water) return view(x, y, front);
        const float depth = (y - water) / (1 - water), wave = fbm(x * 7 / (0.3f + depth), 9 / (0.12f + depth), 4) - 0.45f;
        float unused = 0;
        return mix(view(x + wave * 0.05f * depth, std::max(0.f, water - (y - water) * 1.5f + wave * 0.10f), unused) * 0.66f, close, 0.25f + 0.25f * depth);
    });
}

Painting monolith(const Studio& s) {
    const float cx = s.aspect * 0.5f, ground = 0.76f, half = 0.062f, top = 0.17f;
    const Mask person = s.silhouette([&](auto& g, auto& b) {
        const float x = cx - 0.30f, y = ground + 0.062f, k = 0.060f;
        auto p = [&](float px, float py) { return Gdiplus::PointF(x + px * k, y - py * k); };
        g.FillEllipse(&b, x - .075f * k, y - 1.02f * k, .15f * k, .17f * k);
        curve(g, b, {p(-.10f, .84f), p(.10f, .84f), p(.17f, .60f), p(.15f, .36f), p(.10f, .38f), p(-.10f, .38f), p(-.15f, .36f), p(-.17f, .60f)}, .3f);
        shape(g, b, {p(-.10f, .42f), p(-.01f, .42f), p(-.03f, .0f), p(-.10f, .0f)});
        shape(g, b, {p(.01f, .42f), p(.10f, .42f), p(.10f, .0f), p(.03f, .0f)});
    });
    const Rgb high = s.light.pick(0x07080F, 0x4A2338, 0x86B4C4), low = s.light.pick(0x3A2F4A, 0xFF9B5E, 0xF6EFE2), orb = s.light.pick(0xE8E4F2, 0xFFE0A6, 0xFFFDF4), sand = s.light.pick(0x15121E, 0x7A3A34, 0xD9CDBB);
    const float lean = (s.light.hour - 12) / 12;
    return s.paint([=, &s](float x, float y, int px, int py, float& front) {
        const float d = std::hypot(x - cx, y - 0.47f);
        Rgb c;
        if (y < ground) {
            c = mix(high, low, std::pow(sat(y / ground), 1.5f)) + stars(x, y, 520, 0.9976f) * (1 - s.light.day) * (1 - s.light.glow);
            c = c + orb * (0.34f * std::exp(-d * 3.2f)) + orb * (0.42f * smooth(0.3315f, 0.3285f, d));
            const float hills = ground - 0.045f * std::pow(ridge(x, 1.8f, 41), 1.4f) * smooth(0.1f, 0.7f, std::abs(x - cx));
            c = mix(c, mix(low, sand, 0.55f), smooth(hills - 0.001f, hills + 0.001f, y));
        } else {
            const float depth = y - ground, z = 0.05f / (depth + 0.012f), ripple = std::sin((depth + fbm(x * 2 * z, z * 6, 4) * 0.05f) * 260 * z + fbm(x * 5, y * 9, 3) * 7);
            c = mix(low, sand, smooth(0, 0.10f, depth)) * (0.94f + 0.05f * ripple) * (1 - 0.35f * depth / (1 - ground));
            c = c + orb * (0.16f * bump(x - cx, 0.10f + depth * 1.2f));
            // The long shadow turns with the hour
            const float centre = cx + lean * depth * 1.5f, wide = half * (1 + depth * 1.2f);
            c = c * (1 - 0.70f * smooth(wide + 0.004f + depth * 0.05f, wide - 0.004f - depth * 0.05f, std::abs(x - centre)) * std::exp(-depth * 3));
        }
        const float slab = smooth(half + 0.0008f, half - 0.0008f, std::abs(x - cx)) * smooth(top - 0.0008f, top + 0.0008f, y) * smooth(ground + 0.0148f, ground + 0.0132f, y);
        const float sheen = 0.020f + 0.05f * smooth(half * 0.2f, half, x - cx) + 0.03f * (y - top);
        c = mix(c, hex(0x020204) + low * sheen + orb * (0.35f * std::exp(-std::max(0.f, half - std::abs(x - cx)) * 900)), slab);
        const float body = s.at(person, px, py);
        c = mix(c, hex(0x030306), body);
        front = std::max(slab, body);
        return c;
    });
}

Painting fuji(const Studio& s) {
    const float cx = s.aspect * 0.5f, water = 0.765f;
    const Rgb high = s.light.pick(0x070D20, 0x4B3A78, 0x4E93C4), low = s.light.pick(0x2A3E63, 0xFFA98A, 0xF3E9E1), snow = s.light.pick(0xAFC2E6, 0xFFD3C2, 0xFFFFFF), stone = s.light.pick(0x101A30, 0x54345C, 0x4A6E8E), close = s.light.pick(0x04070F, 0x1C1024, 0x17323A), orb = s.light.pick(0xF3F5FF, 0xFF5A48, 0xFF6A54);
    const Mask shore = s.silhouette([&](auto& g, auto& b) {
        for (int i = 0; i < 90; i++) {
            const float x = s.aspect * (i + hash(i, 13)) / 90, off = std::abs(x / s.aspect - 0.5f) * 2;
            pine(g, b, x, water + 0.004f, (0.022f + 0.085f * std::pow(off, 2.2f)) * (0.7f + 0.5f * hash(i, 15)), i + 300);
        }
        shape(g, b, {{0, water - 0.022f}, {s.aspect * .5f, water - 0.006f}, {s.aspect, water - 0.022f}, {s.aspect, water + 0.003f}, {0, water + 0.003f}});
    });
    auto view = [=, &s](float x, float y, float& front) {
        const float ox = cx + 0.33f, oy = 0.235f, d = std::hypot(x - ox, y - oy);
        Rgb c = mix(high, low, std::pow(sat(y / 0.70f), 1.35f)) + stars(x, y, 520, 0.9975f) * (1 - s.light.day) * (1 - s.light.glow);
        c = c + orb * (0.16f * std::exp(-d * 5)) ;
        c = mix(c, orb, smooth(0.0915f, 0.0890f, d) * 0.95f);
        const float cloud = smooth(0.52f, 0.72f, fbm(x * 0.9f + 3, y * 11 + 2, 6)) * bump(y - 0.36f, 0.20f);
        c = mix(c, mix(low, snow, 0.5f), cloud * 0.45f);
        // The cone: steep at the top, easing out to the plain
        const float a = std::abs(x - cx), rough = (fbm(x * 9, 4, 5) - 0.46f), top = 0.275f + 0.0045f * (noise(x * 60, 1) - 0.5f) + 0.52f * (1 - std::exp(-std::max(0.f, a - 0.055f) * 1.75f)) + rough * 0.028f * sat(a * 6);
        const float body = smooth(top - 0.0013f, top + 0.0013f, y);
        if (body > 0) {
            const float below = y - 0.275f, run = (x - cx) / (0.06f + below * 1.25f), gully = fbm(run * 11 + 5, below * 2.2f, 5), fine = fbm(run * 34, below * 6 + 2, 4);
            const float line = 0.115f + 0.20f * (gully - 0.42f) + 0.10f * std::pow(std::abs(std::sin(run * 13 + gully * 5)), 2.f), white = smooth(line + 0.018f, line - 0.018f, below + (fine - 0.45f) * 0.05f);
            const float facing = sat(0.62f + run * 0.34f + (gully - 0.46f) * 1.5f);
            Rgb rock = mix(stone * (0.60f + 0.75f * facing), snow * (0.48f + 0.55f * facing), white);
            rock = mix(rock, low, smooth(0.18f, 0.50f, below) * 0.62f);
            c = mix(c, rock, body);
            front = body;
        }
        const float mist = smooth(0.58f, 0.74f, y) * smooth(0.34f, 0.62f, fbm(x * 1.5f, y * 14, 5));
        c = mix(c, mix(low, snow, 0.25f), mist * 0.7f);
        const float woods = s.at(shore, (int)(x * s.height), (int)(y * s.height));
        front = std::max(front, woods);
        return mix(c, close, woods);
    };
    return s.paint([=](float x, float y, int, int, float& front) {
        if (y < water) return view(x, y, front);
        const float depth = (y - water) / (1 - water), wave = fbm(x * 6, y * 70 / (0.35f + depth), 4) - 0.45f;
        float unused = 0;
        const Rgb c = view(x + wave * 0.030f * depth, 2 * water - y - (y - water) * 0.9f + wave * 0.045f * depth, unused);
        return mix(c * 0.80f, close, 0.12f + 0.38f * depth) + low * (0.10f * std::exp(-depth * 60));
    });
}

Painting facets(const Studio& s) {
    const Rgb a = s.light.pick(0x070B1E, 0x3A1038, 0x0F5E78), b = s.light.pick(0x3B2BD0, 0xF0503C, 0x3FC0B8), c2 = s.light.pick(0xF23D8E, 0xFFC14D, 0xF7F0C8);
    return s.paint([=, &s](float x, float y, int, int, float&) {
        // Each point belongs to its nearest crystal; the gap to the next one is the cut edge
        const float cell = 5.2f, gx = x * cell, gy = y * cell;
        float best = 9, second = 9, bx = 0, by = 0, nx = 0, ny = 0;
        int id = 0;
        for (int j = -2; j <= 2; j++) for (int i = -2; i <= 2; i++) {
            const int ix = (int)std::floor(gx) + i, iy = (int)std::floor(gy) + j;
            const float px = ix + hash(ix, iy + 40), py = iy + hash(ix + 40, iy), d = std::hypot(gx - px, gy - py);
            if (d < best) { second = best; nx = bx; ny = by; best = d; bx = px; by = py; id = ix * 57 + iy; }
            else if (d < second) { second = d; nx = px; ny = py; }
        }
        const float u = bx / cell / s.aspect, v = by / cell, flow = sat(fbm(u * 2.6f + 1, v * 2.1f + 3, 4) * 1.5f - 0.25f + 0.30f * (u - v));
        const float ax = hash(id, 3) - 0.5f, ay = hash(id, 4) - 0.5f, tilt = ((gx - bx) * ax + (gy - by) * ay) * 1.5f;
        // Straight distance to the shared edge
        const float ex = nx - bx, ey = ny - by, edge = ((bx + nx) / 2 - gx) * ex / std::hypot(ex, ey) + ((by + ny) / 2 - gy) * ey / std::hypot(ex, ey);
        Rgb c = mix(mix(a, b, smooth(0.15f, 0.62f, flow)), c2, smooth(0.62f, 1.0f, flow)) * (0.62f + 0.55f * hash(id, 9) + tilt);
        const float lit = sat(0.5f + (ex * 0.6f + ey * 0.8f) * 0.7f);
        c = c + mix(b, c2, flow) * (0.42f * (1 - lit) * smooth(0.055f, 0.0f, edge));
        c = c * (1 - 0.55f * lit * smooth(0.06f, 0.0f, edge));
        return c * (1 - 0.45f * smooth(0.45f, 1.05f, std::hypot(x / s.aspect - 0.5f, y - 0.5f) * 1.5f));
    });
}

using Painter = Painting (*)(const Studio&);
struct Entry { Scene scene; Painter painter; };
const Entry kScenes[] = {
    {{L"ronin", L"Ronin", 0.30f, 0.055f, 0.40f, 0.27f, 1}, ronin},
    {{L"singularity", L"Singularity", 0.30f, 0.075f, 0.40f, 0.20f, 0}, singularity},
    {{L"ridgeline", L"Ridgeline", 0.20f, 0.14f, 0.60f, 0.36f, 2}, ridgeline},
    {{L"torii", L"Torii", 0.05f, 0.09f, 0.32f, 0.24f, 1}, torii},
    {{L"eclipse", L"Eclipse", 0.38f, 0.35f, 0.24f, 0.24f, 0}, eclipse},
    {{L"city", L"Neon Bay", 0.18f, 0.16f, 0.64f, 0.38f, 2}, city},
    {{L"blossom", L"Blossom", 0.05f, 0.14f, 0.34f, 0.26f, 1}, blossom},
    {{L"aurora", L"Aurora", 0.30f, 0.12f, 0.40f, 0.24f, 0}, aurora},
    {{L"fuji", L"Fuji", 0.04f, 0.11f, 0.32f, 0.24f, 1}, fuji},
    {{L"rings", L"Rings", 0.05f, 0.12f, 0.56f, 0.36f, 2}, rings},
    {{L"stag", L"Stag", 0.32f, 0.07f, 0.36f, 0.24f, 1}, stag},
    {{L"lanterns", L"Lanterns", 0.22f, 0.16f, 0.56f, 0.34f, 2}, lanterns},
    {{L"beacon", L"Beacon", 0.06f, 0.12f, 0.36f, 0.26f, 1}, beacon},
    {{L"monolith", L"Monolith", 0.03f, 0.28f, 0.27f, 0.24f, 0}, monolith},
    {{L"tide", L"Tide", 0.05f, 0.10f, 0.30f, 0.22f, 0}, tide},
    {{L"rain", L"Rain", 0.03f, 0.64f, 0.34f, 0.24f, 0}, rain},
    {{L"nebula", L"Nebula", 0.05f, 0.62f, 0.34f, 0.24f, 0}, nebula},
    {{L"facets", L"Facets", 0.06f, 0.36f, 0.34f, 0.26f, 0}, facets},
    {{L"dunes", L"Dunes", 0.08f, 0.18f, 0.52f, 0.36f, 2}, dunes},
    {{L"silk", L"Silk", 0.06f, 0.62f, 0.34f, 0.24f, 0}, silk},
    {{L"contours", L"Contours", 0.30f, 0.36f, 0.40f, 0.26f, 0}, contours},
};
}

const std::vector<Scene>& scenes() {
    static const std::vector<Scene> all = [] {
        std::vector<Scene> list;
        for (const auto& e : kScenes) list.push_back(e.scene);
        return list;
    }();
    return all;
}

const Scene* findScene(const std::wstring& id) {
    for (const auto& s : scenes()) if (id == std::wstring(L"scene:") + s.id) return &s;
    return nullptr;
}

Painting paintScene(const Scene& scene, int width, int height, float hour) {
    for (const auto& e : kScenes) if (!wcscmp(e.scene.id, scene.id)) return e.painter(Studio{width, height, (float)width / height, Light(hour), e.painter == city});
    return {};
}
