#pragma once
#include "layer.h"

// Loading icons pulls large parts of the Windows shell into memory. A helper process does it once and leaves the pixels on disk.
struct SavedIcon {
    std::wstring name;
    std::unique_ptr<Gdiplus::Bitmap> image;
    bool found = false, old = false;
};
SavedIcon savedIcon(const std::wstring& item, int size);
void storeIcon(const std::wstring& item, int size, const std::wstring& name, Gdiplus::Bitmap* image);
void requestIcons(const std::vector<std::wstring>& items, int size);
int saveIcons(int count, wchar_t** arguments);
