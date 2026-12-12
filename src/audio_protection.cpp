#include "audio_protection.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <devicetopology.h>
#include <propkey.h>
#include <functiondiscoverykeys_devpkey.h>

#include <algorithm>
#include <cwctype>

namespace bsb {
namespace {

constexpr CLSID kPolicyConfigClient = {
    0x870af99c, 0x171d, 0x4f9e, {0xaf, 0x0d, 0xe6, 0x3d, 0xf4, 0x0c, 0x2b, 0xc9}
};
constexpr IID kPolicyConfigInterface = {
    0xf8679f50, 0x850a, 0x41cf, {0x9c, 0x72, 0x43, 0x0f, 0x29, 0x02, 0x90, 0xc8}
};

struct IPolicyConfig : IUnknown {
    virtual HRESULT STDMETHODCALLTYPE GetMixFormat(LPCWSTR, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetDeviceFormat(LPCWSTR, BOOL, void**) = 0;
    virtual HRESULT STDMETHODCALLTYPE ResetDeviceFormat(LPCWSTR) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDeviceFormat(LPCWSTR, void*, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetProcessingPeriod(LPCWSTR, BOOL, std::int64_t*, std::int64_t*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetProcessingPeriod(LPCWSTR, std::int64_t*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetShareMode(LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetShareMode(LPCWSTR, void*) = 0;
    virtual HRESULT STDMETHODCALLTYPE GetPropertyValue(LPCWSTR, const PROPERTYKEY&, PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetPropertyValue(LPCWSTR, const PROPERTYKEY&, const PROPVARIANT*) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetDefaultEndpoint(LPCWSTR, ERole) = 0;
    virtual HRESULT STDMETHODCALLTYPE SetEndpointVisibility(LPCWSTR, BOOL) = 0;
};

template <typename T>
struct ComPtr {
    T* p = nullptr;
    ~ComPtr() { if (p) p->Release(); }
    T** put() noexcept { return &p; }
    T* operator->() const noexcept { return p; }
    explicit operator bool() const noexcept { return p != nullptr; }
};

struct ComScope {
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    ~ComScope() {
        if (hr == S_OK || hr == S_FALSE) CoUninitialize();
    }
    bool ok() const noexcept { return SUCCEEDED(hr) || hr == RPC_E_CHANGED_MODE; }
};

constexpr ERole kRoles[3] = {eConsole, eMultimedia, eCommunications};

std::wstring to_upper(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(std::towupper(c));
    return s;
}

bool contains_ci(const std::vector<std::wstring>& list, const std::wstring& val) noexcept {
    for (const auto& item : list) {
        if (_wcsicmp(item.c_str(), val.c_str()) == 0) return true;
    }
    return false;
}

std::wstring get_endpoint_id(IMMDevice* dev) {
    LPWSTR raw = nullptr;
    if (FAILED(dev->GetId(&raw)) || !raw) return {};
    std::wstring id(raw);
    CoTaskMemFree(raw);
    return id;
}

std::wstring get_default_id(IMMDeviceEnumerator* en, ERole role) {
    ComPtr<IMMDevice> dev;
    if (FAILED(en->GetDefaultAudioEndpoint(eRender, role, dev.put())) || !dev) return {};
    return get_endpoint_id(dev.p);
}

std::wstring read_string_prop(IMMDevice* dev, const PROPERTYKEY& key) {
    ComPtr<IPropertyStore> props;
    if (FAILED(dev->OpenPropertyStore(STGM_READ, props.put())) || !props) return {};
    PROPVARIANT pv;
    PropVariantInit(&pv);
    std::wstring text;
    if (SUCCEEDED(props->GetValue(key, &pv))) {
        if (pv.vt == VT_LPWSTR && pv.pwszVal) text = pv.pwszVal;
        else if (pv.vt == VT_BSTR && pv.bstrVal) text = pv.bstrVal;
    }
    PropVariantClear(&pv);
    return text;
}

std::wstring get_controller_instance_id(IMMDevice* endpoint, IMMDeviceEnumerator* en) {
    ComPtr<IDeviceTopology> topo;
    if (FAILED(endpoint->Activate(__uuidof(IDeviceTopology), CLSCTX_INPROC_SERVER, nullptr,
                                  reinterpret_cast<void**>(topo.put()))) || !topo) {
        return {};
    }
    ComPtr<IConnector> conn;
    if (FAILED(topo->GetConnector(0, conn.put())) || !conn) return {};
    LPWSTR peer_id = nullptr;
    if (FAILED(conn->GetDeviceIdConnectedTo(&peer_id)) || !peer_id) return {};
    ComPtr<IMMDevice> ctrl;
    const HRESULT hr = en->GetDevice(peer_id, ctrl.put());
    CoTaskMemFree(peer_id);
    if (FAILED(hr) || !ctrl) return {};
    return read_string_prop(ctrl.p, PKEY_Device_InstanceId);
}

bool is_virtual_dualsense_audio(IMMDevice* dev, IMMDeviceEnumerator* en) {
    const auto inst = to_upper(get_controller_instance_id(dev, en));
    if (inst.find(L"VID_054C&PID_0CE6&MI_00") != std::wstring::npos) return true;
    const auto name = to_upper(read_string_prop(dev, PKEY_Device_FriendlyName));
    return name == L"WIRELESS CONTROLLER";
}

} // namespace

bool AudioEndpointProtection::capture() noexcept {
    captured_ = false;
    baseline_ids_.clear();
    for (auto& d : saved_defaults_) d.clear();

    ComScope com;
    if (!com.ok()) return false;

    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(en.put()))) || !en) {
        return false;
    }

    bool any_default = false;
    for (std::size_t i = 0; i < 3; ++i) {
        saved_defaults_[i] = get_default_id(en.p, kRoles[i]);
        if (!saved_defaults_[i].empty()) any_default = true;
    }
    if (!any_default) return false;

    ComPtr<IMMDeviceCollection> col;
    if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, col.put())) && col) {
        UINT count = 0;
        if (SUCCEEDED(col->GetCount(&count))) {
            for (UINT i = 0; i < count; ++i) {
                ComPtr<IMMDevice> dev;
                if (SUCCEEDED(col->Item(i, dev.put())) && dev) {
                    auto id = get_endpoint_id(dev.p);
                    if (!id.empty()) baseline_ids_.push_back(std::move(id));
                }
            }
        }
    }

    captured_ = true;
    return true;
}

void AudioEndpointProtection::protect_after_attach(unsigned timeout_ms) noexcept {
    if (!captured_) return;

    ComScope com;
    if (!com.ok()) return;

    ComPtr<IMMDeviceEnumerator> en;
    if (FAILED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_INPROC_SERVER,
                                __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(en.put()))) || !en) {
        return;
    }

    const ULONGLONG deadline = GetTickCount64() + timeout_ms;
    ULONGLONG observed_at = 0;
    ULONGLONG restored_at = 0;

    while (true) {
        const ULONGLONG now = GetTickCount64();
        if (now > deadline && (!observed_at || now >= observed_at + 500)) break;

        std::vector<std::wstring> ds_candidates;
        ComPtr<IMMDeviceCollection> col;
        if (SUCCEEDED(en->EnumAudioEndpoints(eRender, DEVICE_STATE_ACTIVE, col.put())) && col) {
            UINT count = 0;
            if (SUCCEEDED(col->GetCount(&count))) {
                for (UINT i = 0; i < count; ++i) {
                    ComPtr<IMMDevice> dev;
                    if (FAILED(col->Item(i, dev.put())) || !dev) continue;
                    auto id = get_endpoint_id(dev.p);
                    if (id.empty() || contains_ci(baseline_ids_, id)) continue;
                    if (is_virtual_dualsense_audio(dev.p, en.p)) {
                        ds_candidates.push_back(std::move(id));
                    }
                }
            }
        }

        if (!ds_candidates.empty() && observed_at == 0) {
            observed_at = now;
        }

        bool redirected = false;
        if (!ds_candidates.empty()) {
            for (const ERole role : kRoles) {
                const auto cur = get_default_id(en.p, role);
                if (!cur.empty() && contains_ci(ds_candidates, cur)) {
                    redirected = true;
                    break;
                }
            }
        }

        if (redirected) {
            ComPtr<IPolicyConfig> policy;
            if (SUCCEEDED(CoCreateInstance(kPolicyConfigClient, nullptr, CLSCTX_INPROC_SERVER,
                                           kPolicyConfigInterface,
                                           reinterpret_cast<void**>(policy.put()))) && policy) {
                for (std::size_t i = 0; i < 3; ++i) {
                    if (!saved_defaults_[i].empty()) {
                        policy->SetDefaultEndpoint(saved_defaults_[i].c_str(), kRoles[i]);
                    }
                }
            }
            restored_at = now;
        }

        if (observed_at && !restored_at && now >= observed_at + 500) break;
        if (restored_at && now >= restored_at + 250) break;

        Sleep(25);
    }
}

} // namespace bsb
