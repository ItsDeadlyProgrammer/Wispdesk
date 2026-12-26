#include "clock.h"
#include "look.h"
#include "pictures.h"
#include "resource.h"
#include "scenes.h"
#include "ui.h"
#include <windowsx.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <wrl/client.h>
#include <cmath>
#include <map>

using namespace Gdiplus;
using Microsoft::WRL::ComPtr;

namespace {
constexpr wchar_t kMine[] = L"My pictures", kAllPhotos[] = L"All photos";
constexpr float kRail = 190, kMargin = 28, kGap = 18, kTop = 104, kFooter = 46, kCardWidth = 236, kCaption = 34;
enum Page { kScenes, kPhotos, kLibrary, kDesktop, kPageCount };
struct PageInfo { wchar_t symbol; const wchar_t* name; const wchar_t* about; };
constexpr PageInfo kPages[] = {
    {0xE706, L"Scenes", L"Painted live at your screen's exact size, and lit by the time of day. Move across one to see its whole day."},
    {0xE91B, L"Photos", L"Award-winning photographs from Wikimedia Commons, downloaded when you choose one."},
    {0xE8B7, L"My pictures", L"Your own files. The clock and colours adapt to them too."},
    {0xE713, L"Desktop", L"Choose how your desktop looks and behaves."}};

struct Hit { RectF area; int kind, value; };
enum Kind { kNav, kCard, kRemoveCard, kChip, kToggle, kChoice, kButton };
enum Button { kAdd, kAbout, kRestore, kQuit, kPins };

class Studio {
public:
    int run(HINSTANCE instance);

private:
    static LRESULT CALLBACK proc(HWND, UINT, WPARAM, LPARAM);
    LRESULT handle(UINT, WPARAM, LPARAM);
    void paint();
    void draw(Graphics& g, float w, float h);
    void drawCards(Graphics& g, float w, float h);
    void drawDesktop(Graphics& g, float w);
    void button(Graphics& g, const RectF& area, const std::wstring& text, int id, bool strong = false);
    void collect();
    Bitmap* thumbnail(size_t index);
    std::unique_ptr<Bitmap> sceneAt(const Scene& scene, float hour) const;
    void click(const Hit& hit);
    void use(size_t index);
    void open(Page page);
    void commit(bool reload = true);
    void addFiles(const std::vector<std::wstring>& paths);
    void browse();
    void say(const std::wstring& text) { status_ = text; InvalidateRect(window_, nullptr, FALSE); }
    const Hit* hitAt(float x, float y) const;
    void describeCurrent();

    HWND window_ = nullptr;
    float scale_ = 1, scroll_ = 0, content_ = 0, mouseX_ = -1, mouseY_ = -1;
    bool tracking_ = false;
    Page page_ = kScenes;
    Config config_;
    std::wstring genre_ = kAllPhotos, status_;
    std::vector<std::wstring> ids_;
    std::map<std::wstring, std::unique_ptr<Bitmap>> thumbs_;
    std::vector<Hit> hits_;
    int columns_ = 3, focus_ = -1;
};

std::unique_ptr<Bitmap> fitted(Bitmap& source, int width, int height) {
    if (source.GetLastStatus() != Ok) return nullptr;
    const float w = (float)source.GetWidth(), h = (float)source.GetHeight(), k = std::max(width / w, height / h);
    auto tile = std::make_unique<Bitmap>(width, height, PixelFormat32bppRGB);
    Graphics g(tile.get());
    g.SetInterpolationMode(InterpolationModeHighQualityBicubic);
    g.SetPixelOffsetMode(PixelOffsetModeHalf);
    g.DrawImage(&source, RectF(0, 0, (float)width, (float)height), (w - width / k) / 2, (h - height / k) / 2, width / k, height / k, UnitPixel);
    return tile;
}

std::unique_ptr<Bitmap> Studio::sceneAt(const Scene& scene, float hour) const {
    const int w = (int)(kCardWidth * scale_), h = w * 9 / 16;
    Painting p = paintScene(scene, w, h, hour);
    Bitmap view(w, h, w * 4, PixelFormat32bppRGB, p.pixels.data());
    auto copy = std::make_unique<Bitmap>(w, h, PixelFormat32bppRGB);
    Graphics(copy.get()).DrawImage(&view, 0, 0, w, h);
    return copy;
}

Bitmap* Studio::thumbnail(size_t index) {
    const std::wstring& id = ids_[index];
    auto found = thumbs_.find(id);
    if (found != thumbs_.end()) return found->second.get();
    const int w = (int)(kCardWidth * scale_), h = w * 9 / 16;
    std::unique_ptr<Bitmap> made;
    if (const Scene* scene = findScene(id)) {
        SYSTEMTIME now;
        GetLocalTime(&now);
        made = sceneAt(*scene, now.wHour + now.wMinute / 60.f);
    } else if (const Picture* picture = findPicture(id)) {
        if (HRSRC resource = FindResourceW(nullptr, MAKEINTRESOURCEW(previewResource(*picture)), RT_RCDATA)) {
            ComPtr<IStream> stream;
            stream.Attach(SHCreateMemStream((const BYTE*)LockResource(LoadResource(nullptr, resource)), SizeofResource(nullptr, resource)));
            Bitmap source(stream.Get());
            made = fitted(source, w, h);
        }
    } else {
        Bitmap source(id.c_str());
        made = fitted(source, w, h);
    }
    return (thumbs_[id] = std::move(made)).get();
}

void Studio::collect() {
    ids_.clear();
    if (page_ == kScenes) for (const auto& s : scenes()) ids_.push_back(std::wstring(L"scene:") + s.id);
    if (page_ == kPhotos) for (const auto& p : catalogue()) if (genre_ == kAllPhotos || genre_ == p.genre) ids_.push_back(std::wstring(kOnlinePrefix) + p.path);
    if (page_ == kLibrary) ids_ = config_.library;
}

void Studio::open(Page page) {
    page_ = page;
    scroll_ = 0;
    focus_ = -1;
    collect();
    InvalidateRect(window_, nullptr, FALSE);
}

void Studio::describeCurrent() {
    config_.load();
    if (const Scene* s = findScene(config_.picture)) say(std::wstring(L"Now showing: ") + s->title);
    else if (const Picture* p = findPicture(config_.picture)) say(std::wstring(p->title) + L", by " + p->author + L" (" + p->licence + L", Wikimedia Commons)");
    else say(L"");
}

void Studio::button(Graphics& g, const RectF& a, const std::wstring& text, int id, bool strong) {
    const Theme t = currentTheme();
    const bool hover = a.Contains(mouseX_, mouseY_);
    fillRound(g, a, a.Height / 2, strong ? t.accent : hover ? Color(46, 255, 255, 255) : Color(24, 255, 255, 255));
    drawText(g, text, a, 13, strong ? Color(255, 18, 18, 22) : t.text, true, StringAlignmentCenter);
    hits_.push_back({a, kButton, id});
}

void Studio::drawCards(Graphics& g, float w, float h) {
    const Theme t = currentTheme();
    float top = kTop;
    if (page_ == kPhotos) {
        std::vector<std::wstring> genres{kAllPhotos};
        for (const auto& p : catalogue()) if (std::ranges::find(genres, p.genre) == genres.end()) genres.push_back(p.genre);
        float x = kRail + kMargin;
        for (size_t i = 0; i < genres.size(); i++) {
            const float width = textWidth(genres[i], 12.5f, true) + 22;
            if (x + width > w - kMargin) { x = kRail + kMargin; top += 34; }
            const RectF chip(x, top - 6, width, 27);
            const bool on = genres[i] == genre_, hover = chip.Contains(mouseX_, mouseY_);
            fillRound(g, chip, 13.5f, on ? t.accent : Color(hover ? 44 : 22, 255, 255, 255));
            drawText(g, genres[i], chip, 12.5f, on ? Color(255, 18, 18, 22) : t.text, true, StringAlignmentCenter);
            hits_.push_back({chip, kChip, (int)i});
            x += width + 7;
        }
        top += 38;
    }
    const float room = w - kRail - 2 * kMargin;
    columns_ = std::max(1, (int)((room + kGap) / (kCardWidth * 0.92f + kGap)));
    const float cw = (room - (columns_ - 1) * kGap) / columns_, ch = cw * 9 / 16, row = ch + kCaption + 8;
    content_ = std::max(0.f, ((ids_.size() + columns_ - 1) / columns_) * row - (h - top - kFooter));
    scroll_ = std::clamp(scroll_, 0.f, content_);
    const RectF window(kRail, top - 5, w - kRail, h - top - kFooter + 5);
    g.SetClip(window);
    for (size_t i = 0; i < ids_.size(); i++) {
        const float x = kRail + kMargin + (i % columns_) * (cw + kGap), y = top + (i / columns_) * row - scroll_;
        if (y + row < top || y > h) continue;
        const RectF card(x, y, cw, ch);
        const bool visible = mouseY_ > window.Y && mouseY_ < window.GetBottom(), hover = visible && card.Contains(mouseX_, mouseY_), current = ids_[i] == config_.picture;
        const Scene* scene = findScene(ids_[i]);
        float hour = -1;
        std::unique_ptr<Bitmap> scrub;
        Bitmap* image = nullptr;
        if (scene && hover) {
            hour = std::clamp((mouseX_ - x) / cw, 0.f, 0.9999f) * 24;
            scrub = sceneAt(*scene, hour);
            image = scrub.get();
        } else image = thumbnail(i);
        if (current || hover || (int)i == focus_) fillRound(g, {x - 3.5f, y - 3.5f, cw + 7, ch + 7}, 15, current ? t.accent : Color(90, 255, 255, 255));
        if (image) {
            TextureBrush skin(image, WrapModeClamp);
            skin.TranslateTransform(x, y);
            skin.ScaleTransform(cw / image->GetWidth(), ch / image->GetHeight());
            GraphicsPath path;
            constexpr float d = 24;
            path.AddArc(x, y, d, d, 180, 90);
            path.AddArc(x + cw - d, y, d, d, 270, 90);
            path.AddArc(x + cw - d, y + ch - d, d, d, 0, 90);
            path.AddArc(x, y + ch - d, d, d, 90, 90);
            path.CloseFigure();
            g.FillPath(&skin, &path);
        } else {
            fillRound(g, card, 12, t.card);
            drawText(g, L"No preview", card, 12, t.dim, false, StringAlignmentCenter);
        }
        std::wstring name;
        if (scene) name = scene->title;
        else if (const Picture* p = findPicture(ids_[i])) name = p->title;
        else name = itemName(ids_[i]);
        drawText(g, name, {x + 2, y + ch + 7, cw - 60, 20}, 13, current ? t.accent : t.text, true);
        if (hour >= 0) {
            wchar_t clock[16];
            swprintf(clock, 16, L"%02d:%02d", (int)hour, (int)(std::fmod(hour, 1.f) * 6) * 10);
            drawText(g, clock, {x + cw - 62, y + ch + 7, 60, 20}, 12, t.dim, false, StringAlignmentFar);
            fillRound(g, {x + 12, y + ch - 12, cw - 24, 3}, 1.5f, Color(90, 255, 255, 255));
            fillRound(g, {mouseX_ - 4, y + ch - 14.5f, 8, 8}, 4, Color(255, 255, 255, 255));
        }
        if (page_ == kLibrary && hover) {
            const RectF cross(x + cw - 34, y + 8, 26, 26);
            fillRound(g, cross, 13, Color(190, 15, 15, 18));
            drawSymbol(g, 0xE711, cross, 11, t.text);
            hits_.push_back({cross, kRemoveCard, (int)i});
        }
        if (visible || focus_ >= 0) hits_.push_back({card, kCard, (int)i});
    }
    g.ResetClip();
    if (content_ > 0) {
        const float track = h - top - kFooter - 8, size = std::max(36.f, track * track / (track + content_));
        fillRound(g, {w - 10, top + (track - size) * scroll_ / content_, 4, size}, 2, Color(80, 255, 255, 255));
    }
    if (page_ == kLibrary) {
        button(g, {w - kMargin - 140, 34, 140, 34}, L"Add pictures", kAdd, true);
        if (ids_.empty()) drawText(g, L"Nothing here yet. Add pictures, or drop them on this window.", {kRail, h / 2 - 20, w - kRail, 40}, 15, t.dim, false, StringAlignmentCenter);
    }
}

void Studio::drawDesktop(Graphics& g, float w) {
    const Theme t = currentTheme();
    const struct { const wchar_t *name, *about; bool on; } toggles[] = {
        {L"Hide the Windows taskbar", L"The small arrow in the bar brings it back briefly.", config_.hideTaskbar},
        {L"Wispdesk keys", L"For the Windows key and the volume keys.", config_.ownKeys},
        {L"Follow the time of day", L"Scenes repaint every 10 minutes as the light changes.", config_.followTime},
        {L"Clock in the wallpaper", L"Sits behind mountains, buildings and figures.", config_.clock},
        {L"Bar at the top", L"System menu, search, load, battery, controls and clock.", config_.menuBar},
        {L"Dock at the bottom", L"Drag icons to move them, or up to remove them.", config_.showDock},
        {L"Tuck the dock away", L"Hides behind large windows until you touch the edge.", config_.dockAutoHide},
        {L"Window keys", L"Ctrl+Alt with arrows, Enter or C to arrange windows.", config_.snapKeys},
        {L"Start with Windows", L"Ready as soon as you sign in.", startsWithWindows()}};
    const float x0 = kRail + kMargin, wide = (w - kRail - 2 * kMargin - kGap) / 2;
    float y = kTop - 4;
    for (int i = 0; i < 9; i++) {
        const RectF row(x0 + (i % 2) * (wide + kGap), y + (i / 2) * 68, wide, 58);
        const bool hover = row.Contains(mouseX_, mouseY_);
        fillRound(g, row, 13, Color(hover ? 30 : 17, 255, 255, 255));
        drawText(g, toggles[i].name, {row.X + 15, row.Y + 9, wide - 80, 20}, 13.5f, t.text, true);
        drawText(g, toggles[i].about, {row.X + 15, row.Y + 30, wide - 82, 18}, 11.5f, t.dim);
        const RectF track(row.GetRight() - 54, row.Y + 18, 40, 22);
        fillRound(g, track, 11, toggles[i].on ? t.accent : Color(50, 255, 255, 255));
        fillRound(g, {track.X + (toggles[i].on ? 20.5f : 2.5f), track.Y + 2.5f, 17, 17}, 8.5f, toggles[i].on ? Color(255, 18, 18, 22) : t.text);
        hits_.push_back({row, kToggle, i});
    }
    y += 5 * 68 + 14;
    auto choices = [&](const wchar_t* title, const std::vector<const wchar_t*>& names, int selected, int base) {
        drawText(g, title, {x0, y, 210, 32}, 13.5f, t.text, true);
        float x = x0 + 190;
        for (size_t i = 0; i < names.size(); i++) {
            const float width = textWidth(names[i], 12.5f, true) + 26;
            const RectF chip(x, y + 2, width, 28);
            const bool on = (int)i == selected;
            fillRound(g, chip, 14, on ? t.accent : Color(chip.Contains(mouseX_, mouseY_) ? 44 : 22, 255, 255, 255));
            drawText(g, names[i], chip, 12.5f, on ? Color(255, 18, 18, 22) : t.text, true, StringAlignmentCenter);
            hits_.push_back({chip, kChoice, base + (int)i});
            x += width + 7;
        }
        y += 42;
    };
    choices(L"Clock style", {L"Match the picture", L"Thin", L"Editorial", L"Monument"}, config_.clockStyle + 1, 0);
    const int every[] = {0, 30, 60, 1440, 10080};
    choices(L"Change picture", {L"Never", L"30 minutes", L"Hour", L"Day", L"Week"}, (int)(std::ranges::find(every, config_.shuffleMinutes) - every), 10);
    y += 6;
    button(g, {x0, y, 190, 34}, L"Restore my old wallpaper", kRestore);
    button(g, {x0 + 202, y, 190, 34}, L"Copy taskbar apps to dock", kPins);
    button(g, {x0 + 404, y, 130, 34}, L"Quit Wispdesk", kQuit);
}

void Studio::draw(Graphics& g, float w, float h) {
    const Theme t = currentTheme();
    hits_.clear();
    g.Clear(Color(255, t.panel.GetR(), t.panel.GetG(), t.panel.GetB()));
    SolidBrush rail(Color(60, 0, 0, 0));
    g.FillRectangle(&rail, 0.f, 0.f, kRail, h);
    SolidBrush accent(t.accent), hole(Color(255, (BYTE)(t.panel.GetR() * 3 / 4), (BYTE)(t.panel.GetG() * 3 / 4), (BYTE)(t.panel.GetB() * 3 / 4)));
    g.FillEllipse(&accent, 24.f, 30.f, 26.f, 26.f);
    g.FillEllipse(&hole, 32.5f, 28.f, 22.f, 22.f);
    drawText(g, L"Wispdesk", {60, 28, 120, 30}, 17, t.text, true);
    for (int i = 0; i < kPageCount; i++) {
        const RectF tab(12, 88 + i * 44.f, kRail - 24, 38);
        const bool on = i == page_;
        if (on || tab.Contains(mouseX_, mouseY_)) fillRound(g, tab, 11, Color(on ? 34 : 16, 255, 255, 255));
        drawSymbol(g, kPages[i].symbol, {tab.X + 10, tab.Y, 26, tab.Height}, 15, on ? t.accent : t.dim);
        drawText(g, kPages[i].name, {tab.X + 44, tab.Y, 120, tab.Height}, 13.5f, on ? t.text : t.dim, true);
        hits_.push_back({tab, kNav, i});
    }
    SYSTEMTIME now;
    GetLocalTime(&now);
    // The day at a glance: where the light is right now
    const float hour = now.wHour + now.wMinute / 60.f, dayX = 24, dayW = kRail - 48, dayY = h - 40;
    LinearGradientBrush sky(PointF(dayX, 0), PointF(dayX + dayW, 0), Color(255, 28, 36, 62), Color(255, 28, 36, 62));
    const Color shades[] = {Color(255, 28, 36, 62), Color(255, 240, 146, 96), Color(255, 150, 196, 222), Color(255, 240, 128, 86), Color(255, 28, 36, 62)};
    const REAL stops[] = {0, 0.27f, 0.5f, 0.75f, 1};
    sky.SetInterpolationColors(shades, stops, 5);
    g.FillRectangle(&sky, dayX, dayY, dayW, 4.f);
    fillRound(g, {dayX + dayW * hour / 24 - 5, dayY - 3, 10, 10}, 5, t.text);
    drawText(g, L"Light right now", {dayX, dayY - 26, dayW, 16}, 11, t.dim);

    drawText(g, kPages[page_].name, {kRail + kMargin, 26, 400, 34}, 25, t.text, true);
    drawText(g, kPages[page_].about, {kRail + kMargin, 62, w - kRail - 2 * kMargin, 20}, 12.5f, t.dim);
    if (page_ == kDesktop) drawDesktop(g, w);
    else drawCards(g, w, h);
    const Picture* photo = findPicture(config_.picture);
    drawText(g, status_, {kRail + kMargin, h - 36, w - kRail - 2 * kMargin - (photo ? 170 : 0), 24}, 12, t.dim);
    if (photo && page_ != kDesktop) button(g, {w - kMargin - 156, h - 38, 156, 28}, L"Photographer's page", kAbout);
}

void Studio::paint() {
    PAINTSTRUCT ps;
    HDC screen = BeginPaint(window_, &ps);
    RECT r;
    GetClientRect(window_, &r);
    if (r.right > 0 && r.bottom > 0) {
        Bitmap frame(r.right, r.bottom, PixelFormat32bppRGB);
        {
            Graphics g(&frame);
            g.SetSmoothingMode(SmoothingModeAntiAlias);
            g.SetPixelOffsetMode(PixelOffsetModeHalf);
            g.SetInterpolationMode(InterpolationModeHighQualityBilinear);
            g.SetTextRenderingHint(TextRenderingHintAntiAlias);
            g.ScaleTransform(scale_, scale_);
            draw(g, r.right / scale_, r.bottom / scale_);
        }
        Graphics(screen).DrawImage(&frame, 0, 0, r.right, r.bottom);
    }
    EndPaint(window_, &ps);
}

const Hit* Studio::hitAt(float x, float y) const {
    for (const auto& h : hits_) if (h.area.Contains(x, y)) return &h;
    return nullptr;
}

void Studio::commit(bool reload) {
    config_.save();
    if (HWND shell = FindWindowW(kRuntimeClass, nullptr); shell && reload) PostMessageW(shell, kReloadMessage, 0, 0);
    InvalidateRect(window_, nullptr, FALSE);
}

void Studio::use(size_t index) {
    if (index >= ids_.size()) return;
    say(findPicture(ids_[index]) ? L"Getting the full-quality picture..." : L"Painting...");
    launchSelf(L"--use \"" + ids_[index] + L"\"");
}

void Studio::click(const Hit& hit) {
    config_.load();
    const int v = hit.value;
    if (hit.kind == kNav) open((Page)v);
    if (hit.kind == kCard) use(v);
    if (hit.kind == kRemoveCard) {
        config_.library.erase(config_.library.begin() + v);
        commit(false);
        collect();
        say(L"Removed from the list. The file itself was not deleted.");
    }
    if (hit.kind == kChip) {
        std::vector<std::wstring> genres{kAllPhotos};
        for (const auto& p : catalogue()) if (std::ranges::find(genres, p.genre) == genres.end()) genres.push_back(p.genre);
        genre_ = genres[v];
        open(kPhotos);
    }
    if (hit.kind == kToggle) {
        bool* values[] = {&config_.hideTaskbar, &config_.ownKeys, &config_.followTime, &config_.clock, &config_.menuBar, &config_.showDock, &config_.dockAutoHide, &config_.snapKeys};
        if (v == 8) setStartsWithWindows(!startsWithWindows());
        else *values[v] = !*values[v];
        commit();
    }
    if (hit.kind == kChoice) {
        const int every[] = {0, 30, 60, 1440, 10080};
        if (v < 10) config_.clockStyle = v - 1;
        else {
            config_.shuffleMinutes = every[v - 10];
            // Shuffle within whatever is on show now
            const Picture* p = findPicture(config_.picture);
            config_.genre = p ? kAllPhotos : findScene(config_.picture) ? L"Scenes" : kMine;
        }
        commit();
    }
    if (hit.kind == kButton) {
        if (v == kAdd) browse();
        if (v == kAbout) if (const Picture* p = findPicture(config_.picture)) openItem(picturePage(*p));
        if (v == kRestore) {
            restoreOriginalPicture();
            config_.load();
            if (HWND shell = FindWindowW(kRuntimeClass, nullptr)) PostMessageW(shell, kReloadMessage, 0, 0);
            currentLook(true);
            say(L"Your old wallpaper is back.");
        }
        if (v == kPins) {
            config_.load();
            config_.adoptTaskbarPins();
            Config::saveDock(config_.dock);
            commit();
            say(L"The dock now has every app pinned to your Windows taskbar.");
        }
        if (v == kQuit) {
            launchSelf(L"--exit");
            DestroyWindow(window_);
        }
    }
}

void Studio::addFiles(const std::vector<std::wstring>& paths) {
    config_.load();
    int added = 0;
    for (const auto& path : paths) if (isPictureFile(path) && std::ranges::find(config_.library, path) == config_.library.end()) {
        config_.library.insert(config_.library.begin(), path);
        added++;
    }
    commit(false);
    open(kLibrary);
    say(added ? L"Added " + std::to_wstring(added) + (added == 1 ? L" picture." : L" pictures.") : L"Nothing added. Wispdesk uses JPG, PNG, BMP, TIFF, WebP, HEIC and AVIF pictures.");
}

void Studio::browse() {
    ComPtr<IFileOpenDialog> dialog;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog)))) return;
    const COMDLG_FILTERSPEC filters[] = {{L"Pictures", L"*.jpg;*.jpeg;*.png;*.bmp;*.tif;*.tiff;*.webp;*.heic;*.avif;*.jxr"}};
    dialog->SetFileTypes(1, filters);
    dialog->SetOptions(FOS_ALLOWMULTISELECT | FOS_FILEMUSTEXIST | FOS_FORCEFILESYSTEM);
    ComPtr<IShellItemArray> items;
    if (FAILED(dialog->Show(window_)) || FAILED(dialog->GetResults(&items))) return;
    DWORD count = 0;
    items->GetCount(&count);
    std::vector<std::wstring> paths;
    for (DWORD i = 0; i < count; i++) {
        ComPtr<IShellItem> entry;
        PWSTR path = nullptr;
        if (SUCCEEDED(items->GetItemAt(i, &entry)) && SUCCEEDED(entry->GetDisplayName(SIGDN_FILESYSPATH, &path))) paths.push_back(path);
        CoTaskMemFree(path);
    }
    addFiles(paths);
}

LRESULT Studio::handle(UINT message, WPARAM w, LPARAM l) {
    switch (message) {
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: paint(); return 0;
    case WM_SIZE: InvalidateRect(window_, nullptr, FALSE); return 0;
    case WM_DPICHANGED: {
        scale_ = HIWORD(w) / 96.f;
        thumbs_.clear();
        const RECT& r = *(RECT*)l;
        SetWindowPos(window_, nullptr, r.left, r.top, r.right - r.left, r.bottom - r.top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_GETMINMAXINFO: ((MINMAXINFO*)l)->ptMinTrackSize = {(LONG)(860 * scale_), (LONG)(660 * scale_)}; return 0;
    case WM_MOUSEMOVE: {
        const float x = GET_X_LPARAM(l) / scale_, y = GET_Y_LPARAM(l) / scale_;
        if (x == mouseX_ && y == mouseY_) return 0;
        mouseX_ = x;
        mouseY_ = y;
        if (!tracking_) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window_, 0};
            tracking_ = TrackMouseEvent(&track);
        }
        SetCursor(LoadCursorW(nullptr, hitAt(x, y) ? IDC_HAND : IDC_ARROW));
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    }
    case WM_MOUSELEAVE:
        tracking_ = false;
        mouseX_ = mouseY_ = -1;
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    case WM_MOUSEWHEEL:
        scroll_ = std::clamp(scroll_ - GET_WHEEL_DELTA_WPARAM(w) * 0.9f, 0.f, content_);
        InvalidateRect(window_, nullptr, FALSE);
        return 0;
    case WM_LBUTTONUP:
        focus_ = -1;
        if (const Hit* found = hitAt(GET_X_LPARAM(l) / scale_, GET_Y_LPARAM(l) / scale_)) {
            const Hit hit = *found;
            click(hit);
        }
        return 0;
    case WM_KEYDOWN: {
        if (w == VK_TAB) open((Page)((page_ + (GetKeyState(VK_SHIFT) < 0 ? kPageCount - 1 : 1)) % kPageCount));
        if (page_ == kDesktop || ids_.empty()) return 0;
        const int step = w == VK_RIGHT ? 1 : w == VK_LEFT ? -1 : w == VK_DOWN ? columns_ : w == VK_UP ? -columns_ : 0;
        if (step) {
            focus_ = focus_ < 0 ? 0 : std::clamp(focus_ + step, 0, (int)ids_.size() - 1);
            RECT r;
            GetClientRect(window_, &r);
            const float cw = (r.right / scale_ - kRail - 2 * kMargin - (columns_ - 1) * kGap) / columns_, row = cw * 9 / 16 + kCaption + 8, at = (focus_ / columns_) * row, view = r.bottom / scale_ - kTop - 80 - kFooter;
            scroll_ = std::clamp(std::clamp(scroll_, at + row - view, at), 0.f, content_);
            InvalidateRect(window_, nullptr, FALSE);
        }
        if (w == VK_RETURN && focus_ >= 0) use(focus_);
        return 0;
    }
    case WM_COPYDATA: {
        const auto* data = (COPYDATASTRUCT*)l;
        if (data->dwData != kPictureResult || data->cbData < sizeof(wchar_t)) return FALSE;
        const std::wstring problem((const wchar_t*)data->lpData, data->cbData / sizeof(wchar_t) - 1);
        currentLook(true);
        darkTitleBar(window_);
        if (problem.empty()) describeCurrent();
        else say(problem);
        return TRUE;
    }
    case WM_DROPFILES: {
        std::vector<std::wstring> paths;
        const UINT count = DragQueryFileW((HDROP)w, 0xFFFFFFFF, nullptr, 0);
        for (UINT i = 0; i < count; i++) {
            std::wstring path(DragQueryFileW((HDROP)w, i, nullptr, 0), L'\0');
            DragQueryFileW((HDROP)w, i, path.data(), (UINT)path.size() + 1);
            paths.push_back(path);
        }
        DragFinish((HDROP)w);
        addFiles(paths);
        return 0;
    }
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcW(window_, message, w, l);
}

LRESULT CALLBACK Studio::proc(HWND window, UINT message, WPARAM w, LPARAM l) {
    if (message == WM_NCCREATE) {
        auto* self = (Studio*)((CREATESTRUCTW*)l)->lpCreateParams;
        self->window_ = window;
        SetWindowLongPtrW(window, GWLP_USERDATA, (LONG_PTR)self);
    }
    auto* self = (Studio*)GetWindowLongPtrW(window, GWLP_USERDATA);
    return self ? self->handle(message, w, l) : DefWindowProcW(window, message, w, l);
}

int Studio::run(HINSTANCE instance) {
    if (HWND open = FindWindowW(kSettingsClass, nullptr)) {
        if (IsIconic(open)) ShowWindow(open, SW_RESTORE);
        SetForegroundWindow(open);
        return 0;
    }
    scale_ = GetDpiForSystem() / 96.f;
    if (!FindWindowW(kRuntimeClass, nullptr)) launchSelf(L"--background");
    WNDCLASSEXW c{sizeof(c)};
    c.lpfnWndProc = proc;
    c.hInstance = instance;
    c.hIcon = LoadIconW(instance, MAKEINTRESOURCEW(IDI_APP));
    c.lpszClassName = kSettingsClass;
    RegisterClassExW(&c);
    RECT work;
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int width = std::min<int>((int)(1040 * scale_), work.right - work.left), height = std::min<int>((int)(740 * scale_), work.bottom - work.top);
    CreateWindowExW(WS_EX_ACCEPTFILES, kSettingsClass, L"Wispdesk", WS_OVERLAPPEDWINDOW, (work.left + work.right - width) / 2, (work.top + work.bottom - height) / 2, width, height, nullptr, nullptr, instance, this);
    describeCurrent();
    open(findPicture(config_.picture) ? kPhotos : kScenes);
    darkTitleBar(window_);
    ShowWindow(window_, SW_SHOW);
    MSG message;
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }
    return 0;
}
}

int showSettings(HINSTANCE instance) { return Studio().run(instance); }
