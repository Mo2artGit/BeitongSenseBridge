#include "kunpeng_device.h"

#include <setupapi.h>
#include <cfgmgr32.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <cwchar>

extern "C" {
typedef struct _BSB_HIDD_ATTRIBUTES {
    ULONG Size;
    USHORT VendorID;
    USHORT ProductID;
    USHORT VersionNumber;
} BSB_HIDD_ATTRIBUTES;

typedef struct _BSB_HIDP_CAPS {
    USHORT Usage;
    USHORT UsagePage;
    USHORT InputReportByteLength;
    USHORT OutputReportByteLength;
    USHORT FeatureReportByteLength;
    USHORT Reserved[17];
    USHORT NumberLinkCollectionNodes;
    USHORT NumberInputButtonCaps;
    USHORT NumberInputValueCaps;
    USHORT NumberInputDataIndices;
    USHORT NumberOutputButtonCaps;
    USHORT NumberOutputValueCaps;
    USHORT NumberOutputDataIndices;
    USHORT NumberFeatureButtonCaps;
    USHORT NumberFeatureValueCaps;
    USHORT NumberFeatureDataIndices;
} BSB_HIDP_CAPS;

typedef void* BSB_PHIDP_PREPARSED_DATA;

void __stdcall HidD_GetHidGuid(LPGUID);
BOOLEAN __stdcall HidD_GetAttributes(HANDLE, BSB_HIDD_ATTRIBUTES*);
BOOLEAN __stdcall HidD_GetPreparsedData(HANDLE, BSB_PHIDP_PREPARSED_DATA*);
BOOLEAN __stdcall HidD_FreePreparsedData(BSB_PHIDP_PREPARSED_DATA);
LONG __stdcall HidP_GetCaps(BSB_PHIDP_PREPARSED_DATA, BSB_HIDP_CAPS*);
BOOLEAN __stdcall HidD_SetOutputReport(HANDLE, PVOID, ULONG);
}

namespace bsb {
namespace {

struct ProbeResult {
    HANDLE handle = INVALID_HANDLE_VALUE;
    const char* status = "open";
    std::size_t output_len = 0;
};

ProbeResult probe_control_interface(const char* path, std::uint16_t product) noexcept {
    ProbeResult result;
    constexpr DWORD share = FILE_SHARE_READ | FILE_SHARE_WRITE;
    HANDLE h = CreateFileA(path, GENERIC_WRITE | GENERIC_READ, share, nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        h = CreateFileA(path, GENERIC_WRITE, share, nullptr, OPEN_EXISTING, 0, nullptr);
    }
    if (h == INVALID_HANDLE_VALUE) {
        return result;
    }

    BSB_HIDD_ATTRIBUTES attrs{};
    attrs.Size = sizeof(attrs);
    BSB_PHIDP_PREPARSED_DATA parsed = nullptr;
    BSB_HIDP_CAPS caps{};
    result.status = "metadata";

    if (HidD_GetAttributes(h, &attrs) && HidD_GetPreparsedData(h, &parsed)) {
        const LONG status = HidP_GetCaps(parsed, &caps);
        HidD_FreePreparsedData(parsed);
        if (status != 0x00110000L) {
            result.status = "caps";
        } else if (attrs.VendorID != kBetopVendorId || attrs.ProductID != product ||
                   caps.UsagePage != kKunpengUsagePage || caps.Usage != kKunpengUsage) {
            result.status = "interface";
        } else if (caps.OutputReportByteLength < kKunpengReportLen ||
                   caps.OutputReportByteLength > 128) {
            result.status = "length";
        } else {
            result.status = "ready";
            result.handle = h;
            result.output_len = caps.OutputReportByteLength;
            return result;
        }
    }

    CloseHandle(h);
    return result;
}

const char* detect_transport(DEVINST instance) noexcept {
    constexpr DEVPROPKEY kBusReportedDesc{
        {0x540b947e, 0x8b40, 0x45bc, {0xa8, 0xa2, 0x6a, 0x0b, 0x89, 0x4c, 0xbd, 0xa2}}, 4
    };
    for (unsigned depth = 0; depth < 5; ++depth) {
        wchar_t text[256]{};
        DEVPROPTYPE type = 0;
        ULONG size = sizeof(text);
        if (CM_Get_DevNode_PropertyW(instance, &kBusReportedDesc, &type,
                                     reinterpret_cast<BYTE*>(text), &size, 0) == CR_SUCCESS &&
            type == DEVPROP_TYPE_STRING) {
            _wcslwr(text);
            if (std::wcsstr(text, L"dongle") || std::wcsstr(text, L"receiver")) {
                return "receiver";
            }
        }
        if (CM_Get_Device_IDW(instance, text, static_cast<ULONG>(std::size(text)), 0) == CR_SUCCESS &&
            (_wcsnicmp(text, L"BTHENUM", 7) == 0 || _wcsnicmp(text, L"BTHLE", 5) == 0)) {
            return "bluetooth";
        }
        DEVINST parent = 0;
        if (CM_Get_Parent(&parent, instance, 0) != CR_SUCCESS) break;
        instance = parent;
    }
    return "usb";
}

struct XInputCapEx {
    XINPUT_CAPABILITIES standard;
    WORD vendor;
    WORD product;
    WORD version;
    WORD reserved;
    DWORD extra;
};
static_assert(offsetof(XInputCapEx, vendor) == 20);

} // namespace

bool is_kp70c_product(std::uint16_t pid) noexcept {
    switch (pid) {
    case 0x5173: case 0x5174:
    case 0x518A: case 0x518B: case 0x518C: case 0x518D:
    case 0x519B: case 0x519C: case 0x519D: case 0x519E:
        return true;
    default:
        return false;
    }
}

bool supports_force_trigger(std::uint16_t pid) noexcept {
    switch (pid) {
    case 0x512F: case 0x5130:
    case 0x515F: case 0x5160:
    case 0x516D: case 0x516E:
        return true;
    default:
        return is_kp70c_product(pid);
    }
}

const char* kunpeng_model_name(std::uint16_t pid) noexcept {
    if (is_kp70c_product(pid)) return "Kunpeng 70 (6D/C)";
    if (supports_force_trigger(pid)) return "Kunpeng 70";
    return "Beitong Controller";
}

XInputPadIdentity query_xinput_identity(DWORD slot) noexcept {
    using QueryFn = DWORD(WINAPI*)(DWORD, DWORD, DWORD, XInputCapEx*);
    static QueryFn fn = []() noexcept -> QueryFn {
        HMODULE mod = GetModuleHandleW(L"xinput1_4.dll");
        if (!mod) mod = LoadLibraryW(L"xinput1_4.dll");
        if (!mod) return nullptr;
        return reinterpret_cast<QueryFn>(
            reinterpret_cast<void*>(GetProcAddress(mod, MAKEINTRESOURCEA(108))));
    }();
    if (!fn) return {};
    XInputCapEx info{};
    if (fn(1, slot, 0, &info) != ERROR_SUCCESS) return {};
    return {info.vendor, info.product};
}

std::vector<KunpengCandidate> enumerate_kunpeng_devices() {
    std::vector<KunpengCandidate> results;
    GUID hid_guid{};
    HidD_GetHidGuid(&hid_guid);

    const HDEVINFO set = SetupDiGetClassDevsA(
        &hid_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return results;

    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    for (DWORD i = 0; SetupDiEnumDeviceInterfaces(set, nullptr, &hid_guid, i, &iface); ++i) {
        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailA(set, &iface, nullptr, 0, &required, nullptr);
        if (required < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A)) continue;

        std::vector<char> storage(required);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A*>(storage.data());
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA node{};
        node.cbSize = sizeof(node);
        if (!SetupDiGetDeviceInterfaceDetailA(set, &iface, detail, required, nullptr, &node)) {
            continue;
        }

        std::string path(detail->DevicePath);
        std::string lower = path;
        for (char& ch : lower) {
            ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
        }

        const std::size_t pos = lower.find("vid_20bc&pid_");
        if (pos == std::string::npos || lower.size() < pos + 17) continue;
        const auto pid = static_cast<std::uint16_t>(
            std::strtoul(lower.substr(pos + 13, 4).c_str(), nullptr, 16));
        if (!supports_force_trigger(pid)) continue;

        bool is_control_hwid = false;
        char hwids[1024]{};
        if (SetupDiGetDeviceRegistryPropertyA(
                set, &node, SPDRP_HARDWAREID, nullptr,
                reinterpret_cast<BYTE*>(hwids), sizeof(hwids) - 2, nullptr)) {
            for (const char* p = hwids; *p; p += std::strlen(p) + 1) {
                if (_stricmp(p, "HID_DEVICE_UP:00FF_U:0003") == 0) {
                    is_control_hwid = true;
                    break;
                }
            }
        }
        const bool likely_control = is_control_hwid || lower.find("&mi_01&col01") != std::string::npos;

        const ProbeResult probe = probe_control_interface(path.c_str(), pid);
        if (probe.handle != INVALID_HANDLE_VALUE) {
            CloseHandle(probe.handle);
        } else if (!likely_control) {
            continue;
        }

        KunpengCandidate candidate;
        candidate.product = pid;
        candidate.path = std::move(path);
        candidate.transport = detect_transport(node.DevInst);
        candidate.access = probe.status;
        candidate.has_shoulders = is_kp70c_product(pid);
        results.push_back(std::move(candidate));
    }

    SetupDiDestroyDeviceInfoList(set);
    return results;
}

KunpengController::~KunpengController() {
    close();
}

bool KunpengController::open(const std::string& path, std::uint16_t product) noexcept {
    close();
    const ProbeResult probe = probe_control_interface(path.c_str(), product);
    if (probe.handle == INVALID_HANDLE_VALUE) return false;
    handle_ = probe.handle;
    product_ = product;
    output_len_ = probe.output_len;
    std::memset(tx_buf_, 0, sizeof(tx_buf_));
    return true;
}

void KunpengController::close() noexcept {
    if (handle_ != INVALID_HANDLE_VALUE) {
        CloseHandle(handle_);
        handle_ = INVALID_HANDLE_VALUE;
    }
    product_ = 0;
    output_len_ = kKunpengReportLen;
}

bool KunpengController::send_raw(const std::uint8_t report[kKunpengReportLen]) noexcept {
    if (handle_ == INVALID_HANDLE_VALUE) return false;
    std::memset(tx_buf_, 0, output_len_);
    std::memcpy(tx_buf_, report, kKunpengReportLen);
    const auto len = static_cast<DWORD>(output_len_);
    DWORD written = 0;
    if (WriteFile(handle_, tx_buf_, len, &written, nullptr) && written == len) {
        return true;
    }
    return HidD_SetOutputReport(handle_, tx_buf_, len) != 0;
}

bool KunpengController::trigger_clear(unsigned side) noexcept {
    std::uint8_t p[kKunpengReportLen]{};
    p[0] = 0x02;
    p[1] = 0x56;
    p[2] = static_cast<std::uint8_t>(side & 1u);
    return send_raw(p);
}

bool KunpengController::trigger_race(unsigned side, unsigned start, unsigned force) noexcept {
    if (force == 0) return trigger_clear(side);
    std::uint8_t p[kKunpengReportLen]{};
    p[0] = 0x02;
    p[1] = 0x56;
    p[2] = static_cast<std::uint8_t>(side & 1u);
    p[3] = 0x01;
    p[4] = static_cast<std::uint8_t>(std::min<unsigned>(start, 192u));
    p[5] = static_cast<std::uint8_t>(std::clamp<unsigned>(force, 1u, 0x50u));
    return send_raw(p);
}

bool KunpengController::trigger_gun(unsigned side, unsigned start, unsigned force, unsigned frequency) noexcept {
    if (force == 0 || frequency == 0) return trigger_clear(side);
    std::uint8_t p[kKunpengReportLen]{};
    p[0] = 0x02;
    p[1] = 0x56;
    p[2] = static_cast<std::uint8_t>(side & 1u);
    p[3] = 0x02;
    p[4] = static_cast<std::uint8_t>(std::min<unsigned>(start, 192u));
    p[5] = p[6] = static_cast<std::uint8_t>(std::clamp<unsigned>(force, 1u, 0x50u));
    p[7] = static_cast<std::uint8_t>(std::clamp<unsigned>(frequency, 1u, 0x3Fu));
    return send_raw(p);
}

bool KunpengController::trigger_shot(unsigned side, unsigned start, unsigned force, unsigned range) noexcept {
    if (force == 0) return trigger_clear(side);
    std::uint8_t p[kKunpengReportLen]{};
    p[0] = 0x02;
    p[1] = 0x56;
    p[2] = static_cast<std::uint8_t>(side & 1u);
    p[3] = 0x03;
    p[4] = static_cast<std::uint8_t>(std::min<unsigned>(start, 192u));
    p[5] = static_cast<std::uint8_t>(std::clamp<unsigned>(force, 1u, 0x50u));
    p[6] = static_cast<std::uint8_t>(std::min<unsigned>(range, 255u));
    return send_raw(p);
}

bool KunpengController::shoulder_level(unsigned side, std::uint8_t level) noexcept {
    std::uint8_t p[kKunpengReportLen]{};
    p[0] = 0x02;
    p[1] = 0x76;
    p[2] = 0x01;
    p[3] = static_cast<std::uint8_t>(4u + (side & 1u));
    p[4] = level;
    return send_raw(p);
}

void KunpengController::reset_all() noexcept {
    if (!is_open()) return;
    for (unsigned side = 0; side < 2; ++side) {
        trigger_clear(side);
        if (has_shoulders()) {
            if (!shoulder_level(side, 0)) {
                Sleep(20);
                shoulder_level(side, 0);
            }
        }
    }
}

} // namespace bsb
