#pragma once
#include "app.h"
#include <d3d11.h>
#include <dxgi1_3.h>
#include <mfapi.h>
#include <mfmediaengine.h>
#include <wincodec.h>
#include <wrl/client.h>
#include <memory>

using Microsoft::WRL::ComPtr;

// Shown when a wallpaper file is missing, damaged or needs a codec Windows does not have.
inline constexpr wchar_t kFallback[] = L"shader:aurora";

inline constexpr UINT WM_APP_VIDEO_READY = WM_APP + 10;
inline constexpr UINT WM_APP_VIDEO_FAILED = WM_APP + 11;

struct Gpu {
    ComPtr<ID3D11Device> device;
    ComPtr<ID3D11DeviceContext> context;
    ComPtr<IDXGIFactory2> factory;
    ComPtr<ID3D11VertexShader> vertexShader;
    ComPtr<ID3D11PixelShader> blitShader;
    ComPtr<ID3D11BlendState> blend;
    ComPtr<ID3D11SamplerState> sampler;
    ComPtr<ID3D11Buffer> constants;
    ComPtr<IMFDXGIDeviceManager> videoManager;

    bool create();
    bool startVideo();
    void release();
    bool lost() const;
    ComPtr<ID3D11PixelShader> compile(const std::string& body, std::string* error = nullptr);
    void draw(ID3D11RenderTargetView* target, ID3D11PixelShader* shader, UINT width, UINT height, const float (&values)[4],
              const D3D11_VIEWPORT* viewport = nullptr);
    bool snapshot(ID3D11PixelShader* shader, UINT width, UINT height, float time, std::vector<DWORD>& pixels);
};

enum class SourceKind { None, Shader, Image, Gif, Video };
SourceKind kindOf(const std::wstring& source);
std::wstring displayName(const std::wstring& source);
std::string readShaderFile(const std::wstring& path);

// One monitor's wallpaper window and whatever is playing in it.
class Surface {
public:
    Surface(Gpu& gpu, const MonitorInfo& monitor, const DesktopHost& host, HINSTANCE instance);
    ~Surface();
    Surface(const Surface&) = delete;

    bool play(const std::wstring& source, const Config& config);
    void applySettings(const Config& config);
    void setOverlay(const Overlay* overlay);
    void setPaused(bool paused);
    // Draws a frame if one is due and returns the milliseconds until the next one, or INFINITE.
    DWORD tick(double now, int fps);
    void onVideoReady();

    const MonitorInfo& monitor() const { return monitor_; }
    const std::wstring& source() const { return source_; }
    HWND window() const { return window_; }

private:
    bool prepareTarget();
    bool resize(UINT width, UINT height);
    bool usesScene() const { return overlayView_ && (kind_ == SourceKind::Shader || kind_ == SourceKind::Video); }
    void compose();
    bool loadImage(const std::wstring& path);
    bool loadGif(const std::wstring& path);
    bool loadVideo(const std::wstring& path);
    void unload();
    void stopVideo();
    bool nextGifFrame();
    void drawPicture(UINT width, UINT height);

    Gpu& gpu_;
    MonitorInfo monitor_;
    HWND window_ = nullptr;
    ComPtr<IDXGISwapChain1> swap_;
    ComPtr<ID3D11RenderTargetView> target_;
    UINT width_ = 0, height_ = 0;

    std::wstring source_;
    SourceKind kind_ = SourceKind::None;
    Config config_;
    bool paused_ = false, dirty_ = false, overlayChanged_ = false;
    double pausedAt_ = 0, lastTick_ = 0, nextFrame_ = 0, time_ = 0;

    ComPtr<ID3D11PixelShader> shader_;
    ComPtr<ID3D11Texture2D> picture_;
    ComPtr<ID3D11ShaderResourceView> pictureView_;
    ComPtr<IWICBitmapDecoder> gif_;
    std::vector<DWORD> canvas_, saved_;
    UINT gifWidth_ = 0, gifHeight_ = 0, gifFrames_ = 0, gifIndex_ = 0, gifDisposal_ = 0;
    RECT gifRect_{};
    double gifDelay_ = 0.1;

    // With an overlay, frames are drawn here first so the text can be refreshed and stays sharp at any quality.
    ComPtr<ID3D11Texture2D> scene_;
    ComPtr<ID3D11RenderTargetView> sceneTarget_;
    ComPtr<ID3D11ShaderResourceView> sceneView_;
    ComPtr<ID3D11ShaderResourceView> overlayView_;
    SIZE overlaySize_{};
    POINT overlayPosition_{};

    ComPtr<IMFMediaEngine> video_;
    bool videoReady_ = false;
    double resumeAt_ = 0;
};
