#include <windows.h>
#include "network.h"
#include <bluetoothapis.h>
#include <cfgmgr32.h>
#include <netlistmgr.h>
#include <wlanapi.h>
#include <wrl/client.h>

using Microsoft::WRL::ComPtr;

namespace {
// Loaded by hand, because some PCs come without Wi-Fi or Bluetooth support.
template <class F> F load(HMODULE library, const char* name) { return library ? (F)(void*)GetProcAddress(library, name) : nullptr; }

ComPtr<INetworkListManager> networks() {
    ComPtr<INetworkListManager> list;
    CoCreateInstance(CLSID_NetworkListManager, nullptr, CLSCTX_ALL, IID_PPV_ARGS(&list));
    return list;
}

// Windows can keep the Wi-Fi name from apps when location access is off. Its own name for the network is nearly always the same.
std::wstring networkName() {
    std::wstring name;
    ComPtr<IEnumNetworks> all;
    ComPtr<INetwork> network;
    ULONG found = 0;
    auto list = networks();
    if (!list || FAILED(list->GetNetworks(NLM_ENUM_NETWORK_CONNECTED, &all)) || all->Next(1, &network, &found) != S_OK) return name;
    BSTR text = nullptr;
    if (SUCCEEDED(network->GetName(&text)) && text) name = text;
    SysFreeString(text);
    return name;
}
}

Wifi readWifi(bool radio) {
    static HMODULE library = LoadLibraryW(L"wlanapi.dll");
    static auto open = load<decltype(&WlanOpenHandle)>(library, "WlanOpenHandle");
    static auto close = load<decltype(&WlanCloseHandle)>(library, "WlanCloseHandle");
    static auto interfaces = load<decltype(&WlanEnumInterfaces)>(library, "WlanEnumInterfaces");
    static auto query = load<decltype(&WlanQueryInterface)>(library, "WlanQueryInterface");
    static auto release = load<decltype(&WlanFreeMemory)>(library, "WlanFreeMemory");
    static HANDLE session = nullptr;
    Wifi wifi;
    if (!open || !close || !interfaces || !query || !release) return wifi;
    DWORD version;
    if (!session && open(2, nullptr, &version, &session) != ERROR_SUCCESS) return session = nullptr, wifi;
    WLAN_INTERFACE_INFO_LIST* list = nullptr;
    if (interfaces(session, nullptr, &list) != ERROR_SUCCESS) {
        // The Wi-Fi service restarted; start afresh next time.
        close(session, nullptr);
        session = nullptr;
        return wifi;
    }
    for (DWORD i = 0; i < list->dwNumberOfItems && !wifi.connected; i++) {
        const auto& card = list->InterfaceInfo[i];
        DWORD size = 0;
        void* data = nullptr;
        wifi.present = true;
        if (radio && card.isState != wlan_interface_state_connected && query(session, &card.InterfaceGuid, wlan_intf_opcode_radio_state, nullptr, &size, &data, nullptr) == ERROR_SUCCESS) {
            const auto* state = (WLAN_RADIO_STATE*)data;
            for (DWORD p = 0; p < state->dwNumberOfPhys; p++) if (state->PhyRadioState[p].dot11SoftwareRadioState == dot11_radio_state_on && state->PhyRadioState[p].dot11HardwareRadioState == dot11_radio_state_on) wifi.on = true;
            release(data);
        }
        if (card.isState != wlan_interface_state_connected) continue;
        wifi.on = wifi.connected = true;
        if (query(session, &card.InterfaceGuid, wlan_intf_opcode_current_connection, nullptr, &size, &data, nullptr) == ERROR_SUCCESS) {
            const auto& link = ((WLAN_CONNECTION_ATTRIBUTES*)data)->wlanAssociationAttributes;
            wifi.signal = link.wlanSignalQuality;
            wchar_t name[64];
            wifi.name.assign(name, MultiByteToWideChar(CP_UTF8, 0, (const char*)link.dot11Ssid.ucSSID, link.dot11Ssid.uSSIDLength, name, 64));
            release(data);
        } else {
            wifi.signal = 100;
            wifi.name = networkName();
        }
    }
    release(list);
#ifdef WISPDESK_TEST
    if (wifi.connected) wifi.name = L"Home";  // keeps the real name out of recordings
#endif
    return wifi;
}

bool internetReachable() {
    VARIANT_BOOL reachable = VARIANT_TRUE;
    if (auto list = networks()) list->IsConnectedToInternet(&reachable);
    return reachable != VARIANT_FALSE;
}

Bluetooth readBluetooth() {
    Bluetooth state;
    // Asks for hardware of the Bluetooth class, which is there even while Bluetooth is switched off. An empty list has length 1.
    ULONG length = 0;
    state.present = CM_Get_Device_ID_List_SizeW(&length, L"{e0cbf06c-cd8b-4647-bb8a-263b43f0f974}", CM_GETIDLIST_FILTER_CLASS | CM_GETIDLIST_FILTER_PRESENT) == CR_SUCCESS && length > 1;
    HMODULE library = LoadLibraryW(L"bluetoothapis.dll");
    auto firstRadio = load<decltype(&BluetoothFindFirstRadio)>(library, "BluetoothFindFirstRadio");
    auto closeRadio = load<decltype(&BluetoothFindRadioClose)>(library, "BluetoothFindRadioClose");
    auto firstDevice = load<decltype(&BluetoothFindFirstDevice)>(library, "BluetoothFindFirstDevice");
    auto nextDevice = load<decltype(&BluetoothFindNextDevice)>(library, "BluetoothFindNextDevice");
    auto closeDevice = load<decltype(&BluetoothFindDeviceClose)>(library, "BluetoothFindDeviceClose");
    if (firstRadio && closeRadio && firstDevice && nextDevice && closeDevice) {
        // Windows only lists the adapter while Bluetooth is switched on.
        BLUETOOTH_FIND_RADIO_PARAMS radios{sizeof(radios)};
        HANDLE radio = nullptr;
        if (auto search = firstRadio(&radios, &radio)) {
            state.on = true;
            CloseHandle(radio);
            closeRadio(search);
            BLUETOOTH_DEVICE_SEARCH_PARAMS wanted{};
            wanted.dwSize = sizeof(wanted);
            wanted.fReturnConnected = TRUE;
            BLUETOOTH_DEVICE_INFO device{};
            device.dwSize = sizeof(device);
            if (auto devices = firstDevice(&wanted, &device)) {
                do {
                    if (!device.fConnected) continue;
                    state.devices++;
                    state.device = device.szName;
                } while (nextDevice(devices, &device));
                closeDevice(devices);
            }
        }
    }
    if (library) FreeLibrary(library);
#ifdef WISPDESK_TEST
    if (state.devices) state.device = L"Headphones";
#endif
    return state;
}
