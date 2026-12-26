#include <windows.h>
#include "radio.h"
#include <asyncinfo.h>
#include <inspectable.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

// The compiler's headers lack Windows' radio interfaces, so the parts used here are spelled out. The order of the functions is what counts.
namespace {
enum RadioState : int { kOn = 1, kOff = 2 };
constexpr int kAllowed = 1;
constexpr IID kRadioStatics{0x5fb6a12e, 0x67cb, 0x46ae, {0xaa, 0xe9, 0x65, 0x91, 0x9f, 0x86, 0xef, 0xf4}};
constexpr IID kAsyncInfo{0x00000036, 0x0000, 0x0000, {0xC0, 0, 0, 0, 0, 0, 0, 0x46}};

template <class T> struct Operation : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE put_Completed(void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Completed(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetResults(T*) = 0;
};
struct Device : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE SetStateAsync(int, Operation<int>**) = 0;
    virtual HRESULT STDMETHODCALLTYPE add_StateChanged(void*, INT64*) = 0;
    virtual HRESULT STDMETHODCALLTYPE remove_StateChanged(INT64) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_State(int*) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Name(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Kind(int*) = 0;
};
struct Devices : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetAt(unsigned, Device**) = 0;
    virtual HRESULT STDMETHODCALLTYPE get_Size(unsigned*) = 0;
};
struct Statics : IInspectable {
    virtual HRESULT STDMETHODCALLTYPE GetRadiosAsync(Operation<Devices*>**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceSelector(void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE FromIdAsync(void*, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE RequestAccessAsync(Operation<int>**) = 0;
};

template <class T> bool finish(Operation<T>* operation, T* result) {
    ComPtr<IAsyncInfo> info;
    if (!operation || FAILED(operation->QueryInterface(kAsyncInfo, (void**)info.GetAddressOf()))) return false;
    AsyncStatus status = (AsyncStatus)0;
    for (int i = 0; i < 1000 && SUCCEEDED(info->get_Status(&status)) && (int)status == 0; i++) Sleep(10);
    return (int)status == 1 && SUCCEEDED(operation->GetResults(result));
}
}

bool switchRadio(Radio kind, bool on) {
    HMODULE library = LoadLibraryW(L"combase.dll");
    auto find = [&](const char* name) { return (void*)GetProcAddress(library, name); };
    auto start = (HRESULT(WINAPI*)(int))find("RoInitialize");
    auto factory = (HRESULT(WINAPI*)(void*, REFIID, void**))find("RoGetActivationFactory");
    auto text = (HRESULT(WINAPI*)(const wchar_t*, UINT32, void**))find("WindowsCreateString");
    if (!start || !factory || !text || FAILED(start(1))) return false;
    static const wchar_t name[] = L"Windows.Devices.Radios.Radio";
    void* handle = nullptr;
    ComPtr<Statics> statics;
    ComPtr<Operation<int>> access, change;
    ComPtr<Operation<Devices*>> search;
    ComPtr<Devices> devices;
    int allowed = 0;
    unsigned count = 0;
    if (FAILED(text(name, ARRAYSIZE(name) - 1, &handle)) || FAILED(factory(handle, kRadioStatics, (void**)statics.GetAddressOf()))) return false;
    if (FAILED(statics->RequestAccessAsync(access.GetAddressOf())) || !finish(access.Get(), &allowed) || allowed != kAllowed) return false;
    if (FAILED(statics->GetRadiosAsync(search.GetAddressOf())) || !finish(search.Get(), devices.GetAddressOf()) || !devices || FAILED(devices->get_Size(&count))) return false;
    bool done = false;
    for (unsigned i = 0; i < count; i++) {
        ComPtr<Device> device;
        int type = 0, result = 0;
        if (FAILED(devices->GetAt(i, device.GetAddressOf())) || FAILED(device->get_Kind(&type)) || type != (int)kind) continue;
        change.Reset();
        done |= SUCCEEDED(device->SetStateAsync(on ? kOn : kOff, change.GetAddressOf())) && finish(change.Get(), &result) && result == kAllowed;
    }
    return done;
}
