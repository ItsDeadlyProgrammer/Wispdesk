#include <initguid.h>
#include <windows.h>
#include "audio.h"
#include <endpointvolume.h>
#include <mmdeviceapi.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
// Opened only while needed, so no audio session is held in memory.
ComPtr<IAudioEndpointVolume> speaker() {
    ComPtr<IMMDeviceEnumerator> devices;
    ComPtr<IMMDevice> device;
    ComPtr<IAudioEndpointVolume> volume;
    if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&devices))) && SUCCEEDED(devices->GetDefaultAudioEndpoint(eRender, eConsole, &device)))
        device->Activate(__uuidof(IAudioEndpointVolume), CLSCTX_INPROC_SERVER, nullptr, (void**)volume.GetAddressOf());
    return volume;
}
}

Volume readVolume() {
    Volume v;
    float level = 0;
    BOOL muted = FALSE;
    if (auto s = speaker(); s && SUCCEEDED(s->GetMasterVolumeLevelScalar(&level))) {
        v.level = (int)(level * 100 + 0.5f);
        s->GetMute(&muted);
        v.muted = muted;
    }
    return v;
}

void writeVolume(int level) {
    if (auto s = speaker()) {
        s->SetMasterVolumeLevelScalar(level / 100.f, nullptr);
        s->SetMute(level == 0, nullptr);
    }
}

void toggleMute() {
    BOOL muted = FALSE;
    if (auto s = speaker(); s && SUCCEEDED(s->GetMute(&muted))) s->SetMute(!muted, nullptr);
}
