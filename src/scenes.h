#pragma once
#include <string>
#include <vector>

// Original artwork, painted by code at the exact size of the screen and lit for the time of day.
struct Scene {
    const wchar_t* id;
    const wchar_t* title;
    // Where the clock sits, as fractions of the screen, and how it looks.
    float clockX, clockY, clockWidth, clockHeight;
    int clockStyle;
};

struct Painting {
    int width = 0, height = 0;
    std::vector<unsigned char> pixels;      // BGRX rows, top down
    std::vector<unsigned char> foreground;  // 255 where something stands in front of the clock
};

const std::vector<Scene>& scenes();
const Scene* findScene(const std::wstring& id);
Painting paintScene(const Scene& scene, int width, int height, float hour);
