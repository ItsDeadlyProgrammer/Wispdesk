#include "look.h"
#include <cmath>
#include <cstdio>
#include <cwchar>

using namespace Gdiplus;

namespace {
std::wstring lookPath() { return dataDirectory() + L"\\look.txt"; }
std::wstring maskPath() { return dataDirectory() + L"\\clock-mask.bin"; }

std::vector<BYTE> readFile(const std::wstring& path) {
    std::vector<BYTE> data;
    HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
    if (file == INVALID_HANDLE_VALUE) return data;
    DWORD read = 0;
    data.resize(GetFileSize(file, nullptr));
    ReadFile(file, data.data(), (DWORD)data.size(), &read, nullptr);
    data.resize(read);
    CloseHandle(file);
    return data;
}

void writeFile(const std::wstring& path, const void* data, size_t size) {
    HANDLE file = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(file, data, (DWORD)size, &written, nullptr);
    CloseHandle(file);
}
}

const Look& currentLook(bool reload) {
    static Look look;
    static bool loaded = false;
    if (loaded && !reload) return look;
    loaded = true;
    look = {};
    auto data = readFile(lookPath());
    data.push_back(0);
    unsigned tint, accent;
    int bright, depth, style;
    float l, t, r, b;
    if (sscanf((char*)data.data(), "%x %x %d %d %d %f %f %f %f", &tint, &accent, &bright, &depth, &style, &l, &t, &r, &b) == 9 && r <= 1 && b <= 1) look = {tint, accent, bright != 0, depth != 0, style, {l, t, r - l, b - t}};
    return look;
}

void saveLook(const Look& k, const std::vector<BYTE>& mask) {
    char text[160];
    const int length = snprintf(text, sizeof(text), "%lx %lx %d %d %d %.5f %.5f %.5f %.5f\n", k.tint, k.accent, k.brightClock, k.depth, k.clockStyle, k.clock.X, k.clock.Y, k.clock.GetRight(), k.clock.GetBottom());
    writeFile(maskPath(), mask.data(), mask.size());
    writeFile(lookPath(), text, length);
}

void storeLook(const std::wstring& painting) {
    CopyFileW(maskPath().c_str(), (painting + L".mask").c_str(), FALSE);
    CopyFileW(lookPath().c_str(), (painting + L".look").c_str(), FALSE);
}

bool recallLook(const std::wstring& painting) {
    return CopyFileW((painting + L".mask").c_str(), maskPath().c_str(), FALSE) && CopyFileW((painting + L".look").c_str(), lookPath().c_str(), FALSE);
}

void addMask(std::vector<BYTE>& masks, int width, int height, const std::vector<BYTE>& mask) {
    const int size[] = {width, height};
    masks.insert(masks.end(), (const BYTE*)size, (const BYTE*)(size + 2));
    masks.insert(masks.end(), mask.begin(), mask.end());
}

std::vector<BYTE> clockMask(int width, int height) {
    const auto all = readFile(maskPath());
    for (size_t at = 0; at + 8 <= all.size();) {
        int size[2];
        memcpy(size, &all[at], 8);
        at += 8;
        if (size[0] <= 0 || size[1] <= 0 || (size_t)size[0] * size[1] > all.size() - at) break;
        const size_t length = (size_t)size[0] * size[1];
        if (size[0] == width && size[1] == height) return {all.begin() + at, all.begin() + at + length};
        at += length;
    }
    return {};
}

RECT clockArea(const Look& look, SIZE screen) {
    return {(LONG)(look.clock.X * screen.cx), (LONG)(look.clock.Y * screen.cy), (LONG)(look.clock.GetRight() * screen.cx), (LONG)(look.clock.GetBottom() * screen.cy)};
}

Look analyse(Bitmap& picture, SIZE screen, const RectF* area) {
    constexpr int w = 192, h = 108;
    Bitmap small(w, h, PixelFormat32bppRGB);
    {
        Graphics g(&small);
        g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
        const float pw = (float)picture.GetWidth(), ph = (float)picture.GetHeight(), scale = std::max(screen.cx / pw, screen.cy / ph), cw = screen.cx / scale, ch = screen.cy / scale;
        g.DrawImage(&picture, RectF(0, 0, w, h), (pw - cw) / 2, (ph - ch) / 2, cw, ch, UnitPixel);
    }
    static float luma[h][w];
    float sum[3]{}, hue[24][4]{};
    BitmapData data;
    Rect all(0, 0, w, h);
    if (small.LockBits(&all, ImageLockModeRead, PixelFormat32bppRGB, &data) != Ok) return {};
    for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
        const BYTE* p = (BYTE*)data.Scan0 + y * data.Stride + x * 4;
        const float r = p[2] / 255.f, g = p[1] / 255.f, b = p[0] / 255.f, high = std::max({r, g, b}), low = std::min({r, g, b}), chroma = high - low;
        luma[y][x] = 0.30f * r + 0.59f * g + 0.11f * b;
        sum[0] += r; sum[1] += g; sum[2] += b;
        if (chroma < 0.08f) continue;
        float at = high == r ? (g - b) / chroma : high == g ? 2 + (b - r) / chroma : 4 + (r - g) / chroma;
        if (at < 0) at += 6;
        const float weight = chroma * chroma * high;
        float* bin = hue[(int)(at * 4) % 24];
        bin[0] += r * weight; bin[1] += g * weight; bin[2] += b * weight; bin[3] += weight;
    }
    small.UnlockBits(&data);

    Look look;
    int best = 0;
    for (int i = 1; i < 24; i++) if (hue[i][3] > hue[best][3]) best = i;
    auto pack = [](float r, float g, float b) { auto c = [](float v) { return (BYTE)(std::clamp(v, 0.f, 1.f) * 255); }; return RGB(c(r), c(g), c(b)); };
    const float total = sum[0] + sum[1] + sum[2] + 0.001f, dark = 0.24f;
    look.tint = pack(0.035f + sum[0] / total * dark, 0.035f + sum[1] / total * dark, 0.04f + sum[2] / total * dark);
    if (hue[best][3] > 4) {
        // Bright enough to read on dark glass, whatever the picture
        float c[3];
        for (int i = 0; i < 3; i++) c[i] = hue[best][i] / hue[best][3];
        const float lift = 0.95f / std::max({c[0], c[1], c[2]});
        for (float& v : c) v = v * lift * 0.88f + 0.10f;
        look.accent = pack(c[0], c[1], c[2]);
    } else look.accent = RGB(226, 228, 236);

    const RectF spots[] = {{0.34f, 0.10f, 0.32f, 0.24f}, {0.05f, 0.10f, 0.32f, 0.24f}, {0.63f, 0.10f, 0.32f, 0.24f}, {0.04f, 0.70f, 0.28f, 0.22f}, {0.68f, 0.70f, 0.28f, 0.22f}, {0.04f, 0.36f, 0.30f, 0.24f}, {0.66f, 0.36f, 0.30f, 0.24f}};
    float calmest = 1e9f;
    RectF chosen;
    // Tries white and dark figures in each place. What counts is how much of the text would be hard to read, then how busy it is.
    auto examine = [&](const RectF& a, float handicap) {
        const int x0 = (int)(a.X * w), x1 = (int)(a.GetRight() * w), y0 = (int)(a.Y * h), y1 = (int)(a.GetBottom() * h);
        float mean = 0, square = 0, detail = 0, lost[2]{};
        for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) {
            const float v = luma[y][x];
            mean += v;
            square += v * v;
            detail += std::abs(v - luma[y][x + 1]) + std::abs(v - luma[y + 1][x]);
            lost[0] += std::max(0.f, v - 0.50f);
            lost[1] += std::max(0.f, 0.55f - v);
        }
        const float count = (float)((x1 - x0) * (y1 - y0)), spread = std::sqrt(std::max(0.f, square / count - mean * mean / count / count));
        for (int dark = 0; dark < 2; dark++) {
            const float cost = lost[dark] / count * 4 + detail / count * 4 + spread + handicap + dark * 0.02f;
            if (cost < calmest) { calmest = cost; look.brightClock = !dark; chosen = a; }
        }
    };
    if (area) examine(*area, 0);
    else for (int i = 0; i < 7; i++) examine(spots[i], i > 2 ? 0.02f : 0);
    look.clock = chosen;
    return look;
}
