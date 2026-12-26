#pragma once
#include "app.h"

struct Picture {
    const wchar_t* genre;
    const wchar_t* title;
    const wchar_t* author;
    const wchar_t* licence;
    const wchar_t* path;
};

inline constexpr wchar_t kOnlinePrefix[] = L"commons:";

const std::vector<Picture>& catalogue();
const Picture* findPicture(const std::wstring& id);
bool isPictureFile(const std::wstring& path);

// Resource number of the small preview built into the program.
int previewResource(const Picture& picture);
// Sets a picture ("scene:...", "commons:..." or a file path) as the Windows wallpaper. Returns an empty string, or what went wrong.
std::wstring usePicture(const std::wstring& id);
std::wstring useNextPicture();
std::wstring picturePage(const Picture& picture);
void restoreOriginalPicture();
