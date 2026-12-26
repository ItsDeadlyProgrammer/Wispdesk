#include <initguid.h>
#include "engine.h"
#include "shaders.h"
#include <d3dcompiler.h>
#include <propvarutil.h>
#include <shlwapi.h>
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwctype>
#include <iterator>

namespace {
constexpr double kReleaseVideoAfterSeconds = 20;

const char* kBlit = R"(
Texture2D picture : register(t0); SamplerState smp : register(s0);
cbuffer Frame : register(b0) { float2 origin; float2 size; };
float4 ps(float4 pos : SV_Position) : SV_Target { return (picture.Sample(smp, (pos.xy - origin) / size)); }
)";

using CompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

// The shader compiler costs several MB, so it is only loaded while compiling.
struct Compiler {
    HMODULE library = LoadLibraryExW(L"d3dcompiler_47.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    CompileFn function = library ? (CompileFn)(void*)GetProcAddress(library, "D3DCompile") : nullptr;
    ~Compiler() { if (library) FreeLibrary(library); }

    std::vector<BYTE> run(const std::string& source, const char* entry, const char* profile, std::string* error) {
        ComPtr<ID3DBlob> code, messages;
        if (!function || FAILED(function(source.data(), source.size(), nullptr, nullptr, nullptr, entry, profile, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &messages))) {
            if (error) *error = messages ? (const char*)messages->GetBufferPointer() : "d3dcompiler_47.dll is unavailable";
            return {};
        }
        auto* bytes = (const BYTE*)code->GetBufferPointer();
        return {bytes, bytes + code->GetBufferSize()};
    }
};

class VideoEvents : public IMFMediaEngineNotify {
public:
    explicit VideoEvents(HWND window) : window_(window) {}
    STDMETHODIMP QueryInterface(REFIID id, void** out) override {
        if (id != __uuidof(IMFMediaEngineNotify) && id != __uuidof(IUnknown)) { *out = nullptr; return E_NOINTERFACE; }
        *out = this;
        AddRef();
        return S_OK;
    }
    STDMETHODIMP_(ULONG) AddRef() override { return InterlockedIncrement(&references_); }
    STDMETHODIMP_(ULONG) Release() override {
        ULONG left = InterlockedDecrement(&references_);
        if (!left) delete this;
        return left;
    }
    STDMETHODIMP EventNotify(DWORD event, DWORD_PTR, DWORD) override {
        if (event == MF_MEDIA_ENGINE_EVENT_LOADEDMETADATA) PostMessageW(window_, WM_APP_VIDEO_READY, 0, 0);
        if (event == MF_MEDIA_ENGINE_EVENT_ERROR) PostMessageW(window_, WM_APP_VIDEO_FAILED, 0, 0);
        return S_OK;
    }

private:
    virtual ~VideoEvents() = default;
    HWND window_;
    LONG references_ = 1;
};

ComPtr<IWICImagingFactory> wic() {
    ComPtr<IWICImagingFactory> factory;
    CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory));
    return factory;
}

UINT metadata(IWICMetadataQueryReader* reader, const wchar_t* name, UINT fallback) {
    PROPVARIANT value;
    PropVariantInit(&value);
    UINT result = fallback;
    if (reader && SUCCEEDED(reader->GetMetadataByName(name, &value))) {
        if (value.vt == VT_UI1) result = value.bVal;
        if (value.vt == VT_UI2) result = value.uiVal;
    }
    PropVariantClear(&value);
    return result;
}
}

bool Gpu::create() {
    release();
    if (FAILED(CreateDXGIFactory1(IID_PPV_ARGS(&factory)))) return false;
    const UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;

    // Prefer the integrated GPU: on laptops this keeps the discrete one asleep.
    ComPtr<IDXGIAdapter1> best, adapter;
    SIZE_T least = ~SIZE_T(0);
    for (UINT i = 0; factory->EnumAdapters1(i, adapter.ReleaseAndGetAddressOf()) == S_OK; i++) {
        DXGI_ADAPTER_DESC1 desc;
        adapter->GetDesc1(&desc);
        if ((desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) || desc.DedicatedVideoMemory >= least) continue;
        least = desc.DedicatedVideoMemory;
        best = adapter;
    }
    if (!best || FAILED(D3D11CreateDevice(best.Get(), D3D_DRIVER_TYPE_UNKNOWN, nullptr, flags, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context)) &&
            FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_WARP, nullptr, D3D11_CREATE_DEVICE_BGRA_SUPPORT, nullptr, 0, D3D11_SDK_VERSION, &device, nullptr, &context))) return false;
    }

    // Swap chains must come from the factory that owns the chosen adapter.
    ComPtr<IDXGIDevice1> dxgi;
    ComPtr<IDXGIAdapter> owner;
    device.As(&dxgi);
    dxgi->SetMaximumFrameLatency(1);
    dxgi->GetAdapter(&owner);
    owner->GetParent(IID_PPV_ARGS(factory.ReleaseAndGetAddressOf()));

    Compiler compiler;
    auto vertex = compiler.run(std::string(kShaderPrelude) + "float3 wall(float2 uv, float2 p, float t) { return 0; }" + kShaderMain, "vs", "vs_4_0", nullptr);
    auto blit = compiler.run(kBlit, "ps", "ps_4_0", nullptr);
    if (vertex.empty() || blit.empty()) return false;
    device->CreateVertexShader(vertex.data(), vertex.size(), nullptr, &vertexShader);
    device->CreatePixelShader(blit.data(), blit.size(), nullptr, &blitShader);
    D3D11_BUFFER_DESC buffer{16, D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER, 0, 0, 0};
    D3D11_SAMPLER_DESC sampling{};
    sampling.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampling.AddressU = sampling.AddressV = sampling.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampling.MaxLOD = D3D11_FLOAT32_MAX;
    D3D11_BLEND_DESC blending{};
    blending.RenderTarget[0] = {TRUE, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
    return SUCCEEDED(device->CreateBlendState(&blending, &blend)) && SUCCEEDED(device->CreateBuffer(&buffer, nullptr, &constants)) && SUCCEEDED(device->CreateSamplerState(&sampling, &sampler));
}

bool Gpu::startVideo() {
    if (videoManager) return true;
    ComPtr<ID3D10Multithread> threads;
    if (SUCCEEDED(device.As(&threads))) threads->SetMultithreadProtected(TRUE);
    UINT token;
    return SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE)) && SUCCEEDED(MFCreateDXGIDeviceManager(&token, &videoManager)) &&
           SUCCEEDED(videoManager->ResetDevice(device.Get(), token));
}

void Gpu::release() {
    const bool video = videoManager != nullptr;
    if (context) {
        context->ClearState();
        context->Flush();
    }
    *this = {};
    if (video) MFShutdown();
}

bool Gpu::lost() const { return !device || device->GetDeviceRemovedReason() != S_OK; }

ComPtr<ID3D11PixelShader> Gpu::compile(const std::string& body, std::string* error) {
    ComPtr<ID3D11PixelShader> shader;
    auto code = Compiler().run(std::string(kShaderPrelude) + "\n#line 1\n" + body + kShaderMain, "ps", "ps_4_0", error);
    if (!code.empty()) device->CreatePixelShader(code.data(), code.size(), nullptr, &shader);
    return shader;
}

void Gpu::draw(ID3D11RenderTargetView* target, ID3D11PixelShader* shader, UINT width, UINT height, const float (&values)[4], const D3D11_VIEWPORT* viewport) {
    D3D11_VIEWPORT full{0, 0, (float)width, (float)height, 0, 1};
    context->UpdateSubresource(constants.Get(), 0, nullptr, values, 0, 0);
    context->RSSetViewports(1, viewport ? viewport : &full);
    context->OMSetRenderTargets(1, &target, nullptr);
    context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    context->VSSetShader(vertexShader.Get(), nullptr, 0);
    context->PSSetShader(shader, nullptr, 0);
    context->PSSetConstantBuffers(0, 1, constants.GetAddressOf());
    context->PSSetSamplers(0, 1, sampler.GetAddressOf());
    context->Draw(3, 0);
}

bool Gpu::snapshot(ID3D11PixelShader* shader, UINT width, UINT height, float time, std::vector<DWORD>& pixels) {
    D3D11_TEXTURE2D_DESC desc{width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
    ComPtr<ID3D11Texture2D> texture, readable;
    ComPtr<ID3D11RenderTargetView> view;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &texture)) || FAILED(device->CreateRenderTargetView(texture.Get(), nullptr, &view))) return false;
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    if (FAILED(device->CreateTexture2D(&desc, nullptr, &readable))) return false;
    draw(view.Get(), shader, width, height, {(float)width, (float)height, time, 0});
    context->CopyResource(readable.Get(), texture.Get());
    D3D11_MAPPED_SUBRESOURCE mapped;
    if (FAILED(context->Map(readable.Get(), 0, D3D11_MAP_READ, 0, &mapped))) return false;
    pixels.resize((size_t)width * height);
    for (UINT y = 0; y < height; y++) memcpy(&pixels[(size_t)y * width], (BYTE*)mapped.pData + y * mapped.RowPitch, width * 4);
    context->Unmap(readable.Get(), 0);
    return true;
}

SourceKind kindOf(const std::wstring& source) {
    if (source.starts_with(L"shader:")) return SourceKind::Shader;
    std::wstring extension = PathFindExtensionW(source.c_str());
    std::ranges::transform(extension, extension.begin(), [](wchar_t c) { return (wchar_t)towlower(c); });
    if (extension == L".hlsl") return SourceKind::Shader;
    if (extension == L".gif") return SourceKind::Gif;
    for (auto e : {L".mp4", L".m4v", L".mov", L".mkv", L".webm", L".avi", L".wmv"}) if (extension == e) return SourceKind::Video;
    for (auto e : {L".jpg", L".jpeg", L".png", L".bmp", L".webp", L".tif", L".tiff", L".heic", L".avif", L".jxr"}) if (extension == e) return SourceKind::Image;
    return SourceKind::None;
}

std::wstring displayName(const std::wstring& source) {
    for (const auto& s : kShaders) if (source == std::wstring(L"shader:") + s.id) return s.name;
    std::wstring name = PathFindFileNameW(source.c_str());
    return name.substr(0, name.rfind(L'.'));
}

std::string readShaderFile(const std::wstring& path) {
    std::string text;
    if (FILE* file = _wfopen(path.c_str(), L"rb")) {
        char block[4096];
        while (size_t n = fread(block, 1, sizeof(block), file)) text.append(block, n);
        fclose(file);
    }
    return text;
}

Surface::Surface(Gpu& gpu, const MonitorInfo& monitor, const DesktopHost& host, HINSTANCE instance) : gpu_(gpu), monitor_(monitor) {
    static const ATOM windowClass = [instance] {
        WNDCLASSW c{};
        c.lpfnWndProc = [](HWND w, UINT m, WPARAM a, LPARAM b) -> LRESULT {
            auto* self = (Surface*)GetWindowLongPtrW(w, GWLP_USERDATA);
            if (self && m == WM_APP_VIDEO_READY) { self->onVideoReady(); return 0; }
            if (self && m == WM_APP_VIDEO_FAILED) { self->play(kFallback, Config(self->config_)); return 0; }
            if (m == WM_ERASEBKGND) return 1;
            return DefWindowProcW(w, m, a, b);
        };
        c.hInstance = instance;
        c.lpszClassName = L"WispdeskSurface";
        return RegisterClassW(&c);
    }();
    window_ = CreateWindowExW(WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW | WS_EX_TRANSPARENT | WS_EX_LAYERED, MAKEINTATOM(windowClass), kAppName, WS_POPUP,
                              0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    SetWindowLongPtrW(window_, GWLP_USERDATA, (LONG_PTR)this);
    SetLayeredWindowAttributes(window_, 0, 255, LWA_ALPHA);
    attachToDesktop(window_, host, monitor.rect);
}

Surface::~Surface() {
    unload();
    if (IsWindow(window_)) {
        SetWindowLongPtrW(window_, GWLP_USERDATA, 0);
        DestroyWindow(window_);
    }
}

// Sizes the back buffer, plus the intermediate scene texture when an overlay needs one.
bool Surface::prepareTarget() {
    const UINT fullWidth = monitor_.rect.right - monitor_.rect.left, fullHeight = monitor_.rect.bottom - monitor_.rect.top;
    UINT width = fullWidth, height = fullHeight;
    if (kind_ == SourceKind::Shader) {
        width = std::max(1u, width * config_.renderScale / 100);
        height = std::max(1u, height * config_.renderScale / 100);
    }
    if (!usesScene()) {
        scene_.Reset();
        sceneTarget_.Reset();
        sceneView_.Reset();
        return resize(width, height);
    }
    D3D11_TEXTURE2D_DESC desc{};
    if (scene_) scene_->GetDesc(&desc);
    if (desc.Width != width || desc.Height != height) {
        desc = {width, height, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE, 0, 0};
        if (FAILED(gpu_.device->CreateTexture2D(&desc, nullptr, scene_.ReleaseAndGetAddressOf())) ||
            FAILED(gpu_.device->CreateRenderTargetView(scene_.Get(), nullptr, sceneTarget_.ReleaseAndGetAddressOf())) ||
            FAILED(gpu_.device->CreateShaderResourceView(scene_.Get(), nullptr, sceneView_.ReleaseAndGetAddressOf()))) return false;
    }
    return resize(fullWidth, fullHeight);
}

void Surface::setOverlay(const Overlay* overlay) {
    const bool had = overlayView_ != nullptr;
    overlayView_.Reset();
    if (overlay && !overlay->pixels.empty()) {
        overlaySize_ = overlay->size;
        overlayPosition_ = overlay->position;
        ComPtr<ID3D11Texture2D> texture;
        D3D11_TEXTURE2D_DESC desc{(UINT)overlaySize_.cx, (UINT)overlaySize_.cy, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
        D3D11_SUBRESOURCE_DATA data{overlay->pixels.data(), (UINT)overlaySize_.cx * 4, 0};
        if (SUCCEEDED(gpu_.device->CreateTexture2D(&desc, &data, &texture))) gpu_.device->CreateShaderResourceView(texture.Get(), nullptr, &overlayView_);
    }
    if (kind_ == SourceKind::None) return;
    if (had != (overlayView_ != nullptr)) {
        prepareTarget();
        dirty_ = true;
    } else if (overlayView_) overlayChanged_ = true;
}

void Surface::compose() {
    ID3D11ShaderResourceView* none = nullptr;
    // The scene cannot be read while it is still bound as the render target.
    gpu_.context->OMSetRenderTargets(0, nullptr, nullptr);
    if (kind_ == SourceKind::Image) {
        D3D11_TEXTURE2D_DESC desc;
        picture_->GetDesc(&desc);
        drawPicture(desc.Width, desc.Height);
    } else if (kind_ == SourceKind::Gif) {
        drawPicture(gifWidth_, gifHeight_);
    } else if (usesScene()) {
        gpu_.context->PSSetShaderResources(0, 1, sceneView_.GetAddressOf());
        gpu_.draw(target_.Get(), gpu_.blitShader.Get(), width_, height_, {0, 0, (float)width_, (float)height_});
        gpu_.context->PSSetShaderResources(0, 1, &none);
    }
    if (overlayView_) {
        const float x = (float)overlayPosition_.x, y = (float)overlayPosition_.y, w = (float)overlaySize_.cx, h = (float)overlaySize_.cy;
        const D3D11_VIEWPORT area{x, y, w, h, 0, 1};
        gpu_.context->OMSetBlendState(gpu_.blend.Get(), nullptr, 0xFFFFFFFF);
        gpu_.context->PSSetShaderResources(0, 1, overlayView_.GetAddressOf());
        gpu_.draw(target_.Get(), gpu_.blitShader.Get(), width_, height_, {x, y, w, h}, &area);
        gpu_.context->PSSetShaderResources(0, 1, &none);
        gpu_.context->OMSetBlendState(nullptr, nullptr, 0xFFFFFFFF);
    }
    swap_->Present(0, 0);
    overlayChanged_ = false;
}

bool Surface::resize(UINT width, UINT height) {
    if (swap_ && width == width_ && height == height_) return true;
    target_.Reset();
    gpu_.context->ClearState();
    if (!swap_) {
        DXGI_SWAP_CHAIN_DESC1 desc{};
        desc.Width = width;
        desc.Height = height;
        desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        desc.SampleDesc.Count = 1;
        desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        desc.BufferCount = 2;
        desc.Scaling = DXGI_SCALING_STRETCH;
        desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        if (FAILED(gpu_.factory->CreateSwapChainForHwnd(gpu_.device.Get(), window_, &desc, nullptr, nullptr, &swap_))) {
            desc.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;
            desc.BufferCount = 1;
            if (FAILED(gpu_.factory->CreateSwapChainForHwnd(gpu_.device.Get(), window_, &desc, nullptr, nullptr, &swap_))) return false;
        }
        gpu_.factory->MakeWindowAssociation(window_, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    } else if (FAILED(swap_->ResizeBuffers(0, width, height, DXGI_FORMAT_UNKNOWN, 0))) {
        return false;
    }
    width_ = width;
    height_ = height;
    ComPtr<ID3D11Texture2D> back;
    return SUCCEEDED(swap_->GetBuffer(0, IID_PPV_ARGS(&back))) && SUCCEEDED(gpu_.device->CreateRenderTargetView(back.Get(), nullptr, &target_));
}

void Surface::stopVideo() {
    if (video_) video_->Shutdown();
    video_.Reset();
    videoReady_ = false;
}

void Surface::unload() {
    stopVideo();
    shader_.Reset();
    picture_.Reset();
    pictureView_.Reset();
    gif_.Reset();
    std::vector<DWORD>().swap(canvas_);
    std::vector<DWORD>().swap(saved_);
    resumeAt_ = time_ = 0;
    kind_ = SourceKind::None;
}

bool Surface::play(const std::wstring& source, const Config& config) {
    unload();
    source_ = source;
    config_ = config;
    dirty_ = true;
    nextFrame_ = 0;
    const SourceKind kind = kind_ = kindOf(source);
    bool loaded = false;
    if (kind == SourceKind::Shader) {
        const bool custom = !source.starts_with(L"shader:");
        std::string body = custom ? readShaderFile(source) : std::string();
        for (const auto& s : kShaders) if (!custom && source.substr(7) == s.id) body = s.body;
        if (!body.empty()) shader_ = gpu_.compile(body);
        loaded = shader_ && prepareTarget();
    } else if (kind != SourceKind::None && prepareTarget()) {
        if (kind == SourceKind::Image) loaded = loadImage(source);
        if (kind == SourceKind::Gif) loaded = loadGif(source);
        if (kind == SourceKind::Video) loaded = loadVideo(source);
    }
    if (!loaded) kind_ = SourceKind::None;
    return loaded;
}

void Surface::applySettings(const Config& config) {
    const bool scaleChanged = config.renderScale != config_.renderScale;
    config_ = config;
    dirty_ = true;
    if (kind_ == SourceKind::Shader && scaleChanged) {
        prepareTarget();
    }
    if (video_) {
        video_->SetMuted(config.volume == 0);
        video_->SetVolume(config.volume / 100.0);
        video_->SetPlaybackRate(config.speed / 100.0);
    }
}

void Surface::setPaused(bool paused) {
    if (paused == paused_) return;
    paused_ = paused;
    lastTick_ = 0;
    pausedAt_ = GetTickCount64() / 1000.0;
    if (paused) {
        if (video_ && !dirty_) video_->Pause();
    } else if (kind_ == SourceKind::Video) {
        if (video_) video_->Play();
        else loadVideo(source_);
    }
}

bool Surface::loadImage(const std::wstring& path) {
    auto factory = wic();
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    if (!factory || FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame))) return false;
    UINT w, h;
    frame->GetSize(&w, &h);
    // Decode at the size it will be shown, so an 8K photo does not hold 130 MB.
    const double scale = std::min(1.0, std::max((double)width_ / w, (double)height_ / h));
    const UINT sw = std::max(1u, (UINT)std::lround(w * scale)), sh = std::max(1u, (UINT)std::lround(h * scale));
    ComPtr<IWICBitmapScaler> scaler;
    ComPtr<IWICFormatConverter> converter;
    factory->CreateBitmapScaler(&scaler);
    factory->CreateFormatConverter(&converter);
    if (FAILED(scaler->Initialize(frame.Get(), sw, sh, WICBitmapInterpolationModeFant)) ||
        FAILED(converter->Initialize(scaler.Get(), GUID_WICPixelFormat32bppBGR, WICBitmapDitherTypeNone, nullptr, 0, WICBitmapPaletteTypeCustom))) return false;
    std::vector<DWORD> pixels((size_t)sw * sh);
    if (FAILED(converter->CopyPixels(nullptr, sw * 4, (UINT)pixels.size() * 4, (BYTE*)pixels.data()))) return false;
    D3D11_TEXTURE2D_DESC desc{sw, sh, 1, 1, DXGI_FORMAT_B8G8R8X8_UNORM, {1, 0}, D3D11_USAGE_IMMUTABLE, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    D3D11_SUBRESOURCE_DATA data{pixels.data(), sw * 4, 0};
    return SUCCEEDED(gpu_.device->CreateTexture2D(&desc, &data, &picture_)) && SUCCEEDED(gpu_.device->CreateShaderResourceView(picture_.Get(), nullptr, &pictureView_));
}

bool Surface::loadGif(const std::wstring& path) {
    auto factory = wic();
    if (!factory || FAILED(factory->CreateDecoderFromFilename(path.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &gif_))) return false;
    ComPtr<IWICMetadataQueryReader> info;
    ComPtr<IWICBitmapFrameDecode> first;
    if (FAILED(gif_->GetFrame(0, &first)) || FAILED(gif_->GetFrameCount(&gifFrames_))) return false;
    first->GetSize(&gifWidth_, &gifHeight_);
    gif_->GetMetadataQueryReader(&info);
    gifWidth_ = metadata(info.Get(), L"/logscrdesc/Width", gifWidth_);
    gifHeight_ = metadata(info.Get(), L"/logscrdesc/Height", gifHeight_);
    if (!gifWidth_ || !gifHeight_) return false;
    gifIndex_ = gifDisposal_ = 0;
    canvas_.assign((size_t)gifWidth_ * gifHeight_, 0);
    D3D11_TEXTURE2D_DESC desc{gifWidth_, gifHeight_, 1, 1, DXGI_FORMAT_B8G8R8X8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE, 0, 0};
    return SUCCEEDED(gpu_.device->CreateTexture2D(&desc, nullptr, &picture_)) && SUCCEEDED(gpu_.device->CreateShaderResourceView(picture_.Get(), nullptr, &pictureView_));
}

bool Surface::nextGifFrame() {
    if (gifIndex_ == 0) std::ranges::fill(canvas_, 0);
    else if (gifDisposal_ == 2) {
        for (LONG y = gifRect_.top; y < gifRect_.bottom; y++) std::fill_n(&canvas_[(size_t)y * gifWidth_ + gifRect_.left], gifRect_.right - gifRect_.left, 0);
    } else if (gifDisposal_ == 3 && !saved_.empty()) canvas_ = saved_;

    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICMetadataQueryReader> info;
    ComPtr<IWICBitmapSource> converted;
    if (FAILED(gif_->GetFrame(gifIndex_, &frame)) || FAILED(WICConvertBitmapSource(GUID_WICPixelFormat32bppBGRA, frame.Get(), &converted))) return false;
    frame->GetMetadataQueryReader(&info);
    UINT w, h;
    frame->GetSize(&w, &h);
    const UINT left = metadata(info.Get(), L"/imgdesc/Left", 0), top = metadata(info.Get(), L"/imgdesc/Top", 0);
    const UINT delay = metadata(info.Get(), L"/grctlext/Delay", 10);
    gifDisposal_ = metadata(info.Get(), L"/grctlext/Disposal", 0);
    gifDelay_ = delay < 2 ? 0.1 : delay / 100.0;
    if (gifDisposal_ == 3) saved_ = canvas_;

    std::vector<DWORD> pixels((size_t)w * h);
    if (FAILED(converted->CopyPixels(nullptr, w * 4, (UINT)pixels.size() * 4, (BYTE*)pixels.data()))) return false;
    const UINT right = std::min(left + w, gifWidth_), bottom = std::min(top + h, gifHeight_);
    for (UINT y = top; y < bottom; y++)
        for (UINT x = left; x < right; x++)
            if (DWORD pixel = pixels[(size_t)(y - top) * w + x - left]; pixel >> 24) canvas_[(size_t)y * gifWidth_ + x] = pixel;
    gifRect_ = {(LONG)std::min(left, right), (LONG)std::min(top, bottom), (LONG)right, (LONG)bottom};
    gifIndex_ = (gifIndex_ + 1) % gifFrames_;
    gpu_.context->UpdateSubresource(picture_.Get(), 0, nullptr, canvas_.data(), gifWidth_ * 4, 0);
    return true;
}

void Surface::drawPicture(UINT w, UINT h) {
    const double sx = (double)width_ / w, sy = (double)height_ / h;
    const double uniform = config_.fit == Fit::Fill ? std::max(sx, sy) : std::min(sx, sy);
    const float dw = (float)(w * (config_.fit == Fit::Stretch ? sx : uniform)), dh = (float)(h * (config_.fit == Fit::Stretch ? sy : uniform));
    const float x = (width_ - dw) / 2, y = (height_ - dh) / 2;
    const float black[4] = {0, 0, 0, 1};
    gpu_.context->ClearRenderTargetView(target_.Get(), black);
    gpu_.context->PSSetShaderResources(0, 1, pictureView_.GetAddressOf());
    D3D11_VIEWPORT area{std::max(0.f, x), std::max(0.f, y), std::min(dw, (float)width_), std::min(dh, (float)height_), 0, 1};
    gpu_.draw(target_.Get(), gpu_.blitShader.Get(), width_, height_, {x, y, dw, dh}, &area);
    ID3D11ShaderResourceView* none = nullptr;
    gpu_.context->PSSetShaderResources(0, 1, &none);
}

bool Surface::loadVideo(const std::wstring& path) {
    if (!gpu_.startVideo()) return false;
    ComPtr<IMFMediaEngineClassFactory> factory;
    ComPtr<IMFAttributes> attributes;
    if (FAILED(CoCreateInstance(CLSID_MFMediaEngineClassFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&factory))) ||
        FAILED(MFCreateAttributes(&attributes, 3))) return false;
    ComPtr<IMFMediaEngineNotify> events;
    events.Attach(new VideoEvents(window_));
    attributes->SetUnknown(MF_MEDIA_ENGINE_CALLBACK, events.Get());
    attributes->SetUnknown(MF_MEDIA_ENGINE_DXGI_MANAGER, gpu_.videoManager.Get());
    attributes->SetUINT32(MF_MEDIA_ENGINE_VIDEO_OUTPUT_FORMAT, DXGI_FORMAT_B8G8R8A8_UNORM);
    if (FAILED(factory->CreateInstance(0, attributes.Get(), &video_))) return false;
    video_->SetLoop(TRUE);
    video_->SetMuted(config_.volume == 0);
    video_->SetVolume(config_.volume / 100.0);
    BSTR url = SysAllocString(path.c_str());
    HRESULT result = video_->SetSource(url);
    SysFreeString(url);
    return SUCCEEDED(result);
}

void Surface::onVideoReady() {
    if (!video_) return;
    videoReady_ = true;
    video_->SetDefaultPlaybackRate(config_.speed / 100.0);
    video_->SetPlaybackRate(config_.speed / 100.0);
    if (resumeAt_ > 0) video_->SetCurrentTime(resumeAt_);
    if (!paused_ || dirty_) video_->Play();
    nextFrame_ = 0;
}

DWORD Surface::tick(double now, int fps) {
    if (kind_ == SourceKind::None || !target_) return INFINITE;
    if (overlayChanged_ && !dirty_) compose();
    if (kind_ == SourceKind::Video && !video_) return INFINITE;
    // Even a hidden wallpaper needs its first frame, or uncovering the desktop would show black.
    if (paused_ && !dirty_) {
        if (!video_) return INFINITE;
        const double left = pausedAt_ + kReleaseVideoAfterSeconds - GetTickCount64() / 1000.0;
        if (left > 0) return (DWORD)(left * 1000) + 1;
        // The last frame stays on screen; only the decoder goes away until the desktop is visible again.
        const double position = video_->GetCurrentTime();
        stopVideo();
        resumeAt_ = position;
        return INFINITE;
    }
    const bool still = kind_ == SourceKind::Image || source_ == L"shader:midnight";
    if (still && !dirty_) return INFINITE;
    if (now < nextFrame_) return (DWORD)std::ceil((nextFrame_ - now) * 1000);

    const double step = lastTick_ ? std::min(now - lastTick_, 0.25) : 0;
    lastTick_ = now;
    time_ = std::fmod(time_ + step * config_.speed / 100.0, 14400);
    double interval = 1.0 / fps;
    bool drawn = true;

    if (kind_ == SourceKind::Shader) {
        D3D11_TEXTURE2D_DESC desc{};
        if (usesScene()) scene_->GetDesc(&desc);
        else desc.Width = width_, desc.Height = height_;
        gpu_.draw(usesScene() ? sceneTarget_.Get() : target_.Get(), shader_.Get(), desc.Width, desc.Height, {(float)desc.Width, (float)desc.Height, (float)time_ + 40, 0});
    } else if (kind_ == SourceKind::Gif) {
        if (gifFrames_ > 1 || dirty_) nextGifFrame();
        interval = std::max(gifDelay_ * 100.0 / config_.speed, 1.0 / fps);
    } else if (kind_ == SourceKind::Video) {
        LONGLONG stamp;
        DWORD vw = 0, vh = 0;
        drawn = videoReady_ && video_ && video_->OnVideoStreamTick(&stamp) == S_OK && SUCCEEDED(video_->GetNativeVideoSize(&vw, &vh)) && vw && vh;
        if (drawn) {
            const double screen = (double)width_ / height_, clip = (double)vw / vh;
            MFVideoNormalizedRect source{0, 0, 1, 1};
            RECT area{0, 0, (LONG)width_, (LONG)height_};
            if (config_.fit == Fit::Fill) {
                const float cut = (float)(clip > screen ? (1 - screen / clip) / 2 : (1 - clip / screen) / 2);
                if (clip > screen) { source.left = cut; source.right = 1 - cut; } else { source.top = cut; source.bottom = 1 - cut; }
            } else if (config_.fit == Fit::Contain) {
                if (clip > screen) { LONG h = std::lround(width_ / clip); area.top = (height_ - h) / 2; area.bottom = area.top + h; }
                else { LONG w = std::lround(height_ * clip); area.left = (width_ - w) / 2; area.right = area.left + w; }
            }
            ComPtr<ID3D11Texture2D> back = scene_;
            MFARGB black{0, 0, 0, 255};
            if (!usesScene()) swap_->GetBuffer(0, IID_PPV_ARGS(back.ReleaseAndGetAddressOf()));
            drawn = SUCCEEDED(video_->TransferVideoFrame(back.Get(), &source, &area, &black));
        }
    }
    if (drawn) {
        compose();
        dirty_ = false;
        if (paused_ && video_) video_->Pause();
    }
    if (kind_ == SourceKind::Gif && gifFrames_ == 1) return INFINITE;
    nextFrame_ = std::max(nextFrame_ + interval, now);
    if (nextFrame_ - now < interval * 0.25) nextFrame_ = now + interval;
    return (DWORD)std::ceil((nextFrame_ - now) * 1000);
}
