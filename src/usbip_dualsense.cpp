#include "usbip_dualsense.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace bsb {
namespace {

#ifndef CREATE_WAITABLE_TIMER_HIGH_RESOLUTION
#define CREATE_WAITABLE_TIMER_HIGH_RESOLUTION 0x00000002
#endif

constexpr std::uint16_t kDualSenseVid = 0x054C;
constexpr std::uint16_t kDualSensePid = 0x0CE6;
constexpr std::uint16_t kUsbipVersion = 0x0111;
constexpr std::uint16_t kOpReqDevlist = 0x8005;
constexpr std::uint16_t kOpRepDevlist = 0x0005;
constexpr std::uint16_t kOpReqImport  = 0x8003;
constexpr std::uint16_t kOpRepImport  = 0x0003;

constexpr std::uint32_t kCmdSubmit = 0x00000001u;
constexpr std::uint32_t kCmdUnlink = 0x00000002u;
constexpr std::uint32_t kRetSubmit = 0x00000003u;
constexpr std::uint32_t kRetUnlink = 0x00000004u;
constexpr std::uint32_t kDirOut    = 0u;
constexpr std::uint32_t kDirIn     = 1u;
constexpr std::uint32_t kNonIsoPackets = 0xFFFFFFFFu;
constexpr std::int32_t  kErrConnReset  = -104;

constexpr std::uintptr_t kInvalidSock = ~static_cast<std::uintptr_t>(0);

// Exact 273-byte standard wired DualSense (PID 0x0CE6) USB HID report descriptor.
constexpr std::uint8_t kDualSenseHidReportDesc[273] = {
    0x05, 0x01, 0x09, 0x05, 0xa1, 0x01, 0x85, 0x01,
    0x09, 0x30, 0x09, 0x31, 0x09, 0x32, 0x09, 0x35,
    0x09, 0x33, 0x09, 0x34, 0x15, 0x00, 0x26, 0xff,
    0x00, 0x75, 0x08, 0x95, 0x06, 0x81, 0x02, 0x06,
    0x00, 0xff, 0x09, 0x20, 0x95, 0x01, 0x81, 0x02,
    0x05, 0x01, 0x09, 0x39, 0x15, 0x00, 0x25, 0x07,
    0x35, 0x00, 0x46, 0x3b, 0x01, 0x65, 0x14, 0x75,
    0x04, 0x95, 0x01, 0x81, 0x42, 0x65, 0x00, 0x05,
    0x09, 0x19, 0x01, 0x29, 0x0f, 0x15, 0x00, 0x25,
    0x01, 0x75, 0x01, 0x95, 0x0f, 0x81, 0x02, 0x06,
    0x00, 0xff, 0x09, 0x21, 0x95, 0x0d, 0x81, 0x02,
    0x06, 0x00, 0xff, 0x09, 0x22, 0x15, 0x00, 0x26,
    0xff, 0x00, 0x75, 0x08, 0x95, 0x34, 0x81, 0x02,
    0x85, 0x02, 0x09, 0x23, 0x95, 0x2f, 0x91, 0x02,
    0x85, 0x05, 0x09, 0x33, 0x95, 0x28, 0xb1, 0x02,
    0x85, 0x08, 0x09, 0x34, 0x95, 0x2f, 0xb1, 0x02,
    0x85, 0x09, 0x09, 0x24, 0x95, 0x13, 0xb1, 0x02,
    0x85, 0x0a, 0x09, 0x25, 0x95, 0x1a, 0xb1, 0x02,
    0x85, 0x20, 0x09, 0x26, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0x21, 0x09, 0x27, 0x95, 0x04, 0xb1, 0x02,
    0x85, 0x22, 0x09, 0x40, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0x80, 0x09, 0x28, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0x81, 0x09, 0x29, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0x82, 0x09, 0x2a, 0x95, 0x09, 0xb1, 0x02,
    0x85, 0x83, 0x09, 0x2b, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0x84, 0x09, 0x2c, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0x85, 0x09, 0x2d, 0x95, 0x02, 0xb1, 0x02,
    0x85, 0xa0, 0x09, 0x2e, 0x95, 0x01, 0xb1, 0x02,
    0x85, 0xe0, 0x09, 0x2f, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0xf0, 0x09, 0x30, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0xf1, 0x09, 0x31, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0xf2, 0x09, 0x32, 0x95, 0x0f, 0xb1, 0x02,
    0x85, 0xf4, 0x09, 0x35, 0x95, 0x3f, 0xb1, 0x02,
    0x85, 0xf5, 0x09, 0x36, 0x95, 0x03, 0xb1, 0x02,
    0xc0,
};

constexpr std::uint8_t kDeviceDescriptor[18] = {
    18, 0x01,
    0x00, 0x02, // bcdUSB 2.00
    0x00, 0x00, 0x00, // class/subclass/protocol
    0x40, // bMaxPacketSize0 = 64
    static_cast<std::uint8_t>(kDualSenseVid & 0xFFu),
    static_cast<std::uint8_t>(kDualSenseVid >> 8),
    static_cast<std::uint8_t>(kDualSensePid & 0xFFu),
    static_cast<std::uint8_t>(kDualSensePid >> 8),
    0x00, 0x01, // bcdDevice 1.00
    0x01, // iManufacturer
    0x02, // iProduct
    0x00, // iSerialNumber
    0x01, // bNumConfigurations
};

constexpr std::uint8_t kHidDescriptor[9] = {
    9, 0x21,
    0x11, 0x01, // bcdHID 1.11
    0x00,       // bCountryCode
    0x01,       // bNumDescriptors
    0x22,       // bDescriptorType = Report
    static_cast<std::uint8_t>(sizeof(kDualSenseHidReportDesc) & 0xFFu),
    static_cast<std::uint8_t>(sizeof(kDualSenseHidReportDesc) >> 8),
};

// Verbatim firmware feature report 0x20 from a wired DualSense running firmware 0x0630.
constexpr std::uint8_t kFirmwareFeatureReport[64] = {
    0x20, 0x4A, 0x75, 0x6C, 0x20, 0x20, 0x34, 0x20,
    0x32, 0x30, 0x32, 0x35, 0x31, 0x30, 0x3A, 0x31,
    0x30, 0x3A, 0x33, 0x32, 0x03, 0x00, 0x04, 0x00,
    0x10, 0x13, 0x00, 0x00, 0x2A, 0x00, 0x10, 0x01,
    0x01, 0xC8, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x30, 0x06, 0x00, 0x00,
    0x3C, 0x00, 0x01, 0x00, 0x0A, 0x00, 0x02, 0x00,
    0x06, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00,
};

constexpr GUID kUsbipVhciGuid = {
    0xB4030C06u, 0xDC5Fu, 0x4FCCu,
    {0x87, 0xEB, 0xE5, 0x51, 0x5A, 0x09, 0x35, 0xC0}
};

constexpr DWORD kIoctlPluginHardware =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x800, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA);
constexpr DWORD kIoctlPlugoutHardware =
    CTL_CODE(FILE_DEVICE_UNKNOWN, 0x801, METHOD_BUFFERED, FILE_READ_DATA | FILE_WRITE_DATA);

// Endianness helpers
inline std::uint16_t read_be16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>((static_cast<std::uint16_t>(p[0]) << 8) | p[1]);
}
inline std::uint32_t read_be32(const std::uint8_t* p) noexcept {
    return (static_cast<std::uint32_t>(p[0]) << 24) |
           (static_cast<std::uint32_t>(p[1]) << 16) |
           (static_cast<std::uint32_t>(p[2]) << 8) |
           static_cast<std::uint32_t>(p[3]);
}
inline std::uint16_t read_le16(const std::uint8_t* p) noexcept {
    return static_cast<std::uint16_t>(p[0] | (static_cast<std::uint16_t>(p[1]) << 8));
}
inline std::uint32_t read_le32(const std::uint8_t* p) noexcept {
    return static_cast<std::uint32_t>(p[0]) |
           (static_cast<std::uint32_t>(p[1]) << 8) |
           (static_cast<std::uint32_t>(p[2]) << 16) |
           (static_cast<std::uint32_t>(p[3]) << 24);
}
inline void put_be16(std::uint8_t* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v >> 8);
    p[1] = static_cast<std::uint8_t>(v & 0xFFu);
}
inline void put_be32(std::uint8_t* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[3] = static_cast<std::uint8_t>(v & 0xFFu);
}
inline void put_le16(std::uint8_t* p, std::uint16_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>(v >> 8);
}
inline void put_le32(std::uint8_t* p, std::uint32_t v) noexcept {
    p[0] = static_cast<std::uint8_t>(v & 0xFFu);
    p[1] = static_cast<std::uint8_t>((v >> 8) & 0xFFu);
    p[2] = static_cast<std::uint8_t>((v >> 16) & 0xFFu);
    p[3] = static_cast<std::uint8_t>((v >> 24) & 0xFFu);
}

bool ensure_winsock() noexcept {
    struct WsaInit {
        bool ok = false;
        WsaInit() noexcept {
            WSADATA data{};
            ok = (WSAStartup(MAKEWORD(2, 2), &data) == 0);
        }
        ~WsaInit() {
            if (ok) WSACleanup();
        }
    };
    static WsaInit init;
    return init.ok;
}

bool recv_exact(SOCKET s, std::uint8_t* dst, std::size_t len) noexcept {
    std::size_t got = 0;
    while (got < len) {
        const int chunk = static_cast<int>(std::min<std::size_t>(len - got, 65536));
        const int n = recv(s, reinterpret_cast<char*>(dst + got), chunk, 0);
        if (n <= 0) return false;
        got += static_cast<std::size_t>(n);
    }
    return true;
}

bool send_all(SOCKET s, const std::uint8_t* src, std::size_t len) noexcept {
    std::size_t sent = 0;
    while (sent < len) {
        const int chunk = static_cast<int>(std::min<std::size_t>(len - sent, 65536));
        const int n = send(s, reinterpret_cast<const char*>(src + sent), chunk, 0);
        if (n <= 0) return false;
        sent += static_cast<std::size_t>(n);
    }
    return true;
}

std::wstring find_vhci_device_path() {
    const HDEVINFO set = SetupDiGetClassDevsW(
        &kUsbipVhciGuid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return {};

    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    std::wstring path;
    if (SetupDiEnumDeviceInterfaces(set, nullptr, &kUsbipVhciGuid, 0, &iface)) {
        DWORD required = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &required, nullptr);
        if (required >= sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) {
            std::vector<BYTE> buf(required);
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buf.data());
            detail->cbSize = sizeof(*detail);
            if (SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, required, nullptr, nullptr)) {
                path.assign(detail->DevicePath);
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return path;
}

void append_bytes(std::vector<std::uint8_t>& out, const std::uint8_t* data, std::size_t len) {
    out.insert(out.end(), data, data + len);
}

void append_class_desc(std::vector<std::uint8_t>& out, std::uint8_t desc_type,
                       std::initializer_list<std::uint8_t> payload) {
    out.push_back(static_cast<std::uint8_t>(2 + payload.size()));
    out.push_back(desc_type);
    out.insert(out.end(), payload.begin(), payload.end());
}

void append_iface(std::vector<std::uint8_t>& out,
                  std::uint8_t num, std::uint8_t alt, std::uint8_t num_eps,
                  std::uint8_t cls, std::uint8_t sub, std::uint8_t proto) {
    const std::uint8_t d[9] = {9, 0x04, num, alt, num_eps, cls, sub, proto, 0};
    append_bytes(out, d, sizeof(d));
}

void append_ep(std::vector<std::uint8_t>& out,
               std::uint8_t addr, std::uint8_t attrs, std::uint16_t max_pkt,
               std::uint8_t interval, bool uac1_extra = false) {
    out.push_back(uac1_extra ? 9 : 7);
    out.push_back(0x05);
    out.push_back(addr);
    out.push_back(attrs);
    out.push_back(static_cast<std::uint8_t>(max_pkt & 0xFFu));
    out.push_back(static_cast<std::uint8_t>(max_pkt >> 8));
    out.push_back(interval);
    if (uac1_extra) {
        out.push_back(0);
        out.push_back(0);
    }
}

void append_utf16_string_desc(std::vector<std::uint8_t>& out, const char* ascii) {
    const std::size_t n = std::strlen(ascii);
    out.clear();
    out.reserve(2 + n * 2);
    out.push_back(static_cast<std::uint8_t>(2 + n * 2));
    out.push_back(0x03);
    for (std::size_t i = 0; i < n; ++i) {
        out.push_back(static_cast<std::uint8_t>(ascii[i]));
        out.push_back(0x00);
    }
}

void write_exported_device_header(std::vector<std::uint8_t>& out, bool include_audio, bool devlist) {
    const std::size_t start = out.size();
    const std::uint8_t num_ifaces = include_audio ? 4 : 1;
    out.resize(start + 312 + (devlist ? num_ifaces * 4 : 0), 0);
    std::uint8_t* p = out.data() + start;

    constexpr char kPath[] = "/sys/devices/pci0000:00/0000:00:08.1/0000:00:04:00.3/usb1/1-1";
    constexpr char kBusId[] = "1-1";
    std::memcpy(p, kPath, sizeof(kPath) - 1);
    std::memcpy(p + 256, kBusId, sizeof(kBusId) - 1);
    put_be32(p + 288, 1u); // busnum
    put_be32(p + 292, 1u); // devnum
    put_be32(p + 296, 2u); // USB_SPEED_FULL
    put_be16(p + 300, kDualSenseVid);
    put_be16(p + 302, kDualSensePid);
    put_be16(p + 304, 0x0100u); // bcdDevice
    p[306] = 0x00; // bDeviceClass
    p[307] = 0x00; // bDeviceSubClass
    p[308] = 0x00; // bDeviceProtocol
    p[309] = 0x01; // bConfigurationValue
    p[310] = 0x01; // bNumConfigurations
    p[311] = num_ifaces;

    if (devlist) {
        std::uint8_t* q = p + 312;
        if (include_audio) {
            q[0] = 1; q[1] = 1; q[2] = 0; q[3] = 0; q += 4;
            q[0] = 1; q[1] = 2; q[2] = 0; q[3] = 0; q += 4;
            q[0] = 1; q[1] = 2; q[2] = 0; q[3] = 0; q += 4;
        }
        q[0] = 3; q[1] = 0; q[2] = 0; q[3] = 0;
    }
}

void write_ret_submit_header(std::uint8_t hdr[48],
                             std::uint32_t seqnum,
                             std::int32_t status,
                             std::uint32_t actual_len,
                             std::uint32_t start_frame,
                             std::uint32_t num_packets) noexcept {
    std::memset(hdr, 0, 48);
    put_be32(hdr + 0, kRetSubmit);
    put_be32(hdr + 4, seqnum);
    put_be32(hdr + 20, static_cast<std::uint32_t>(status));
    put_be32(hdr + 24, actual_len);
    put_be32(hdr + 28, start_frame);
    put_be32(hdr + 32, num_packets);
}

inline std::uint16_t abs_s16(std::int16_t v) noexcept {
    if (v == -32768) return 32768u;
    return static_cast<std::uint16_t>(v < 0 ? -v : v);
}

bool looks_like_speaker_only(std::uint64_t front_avg, std::uint64_t haptic_avg,
                             std::uint16_t front_peak, std::uint16_t haptic_peak) noexcept {
    if (front_avg <= 256 || front_peak <= 1000) return false;
    if (haptic_avg <= 48 && haptic_peak <= 256) return true;
    return haptic_avg * 8 <= front_avg &&
           static_cast<std::uint64_t>(haptic_peak) * 8 <= static_cast<std::uint64_t>(front_peak) &&
           haptic_peak < 1200;
}

bool trigger_effect_zones(const std::array<std::uint8_t, 11>& effect,
                          std::uint8_t& first, std::uint8_t& second) noexcept {
    if (effect[0] != 0x21 && effect[0] != 0x25 && effect[0] != 0x26) return false;
    const std::uint16_t mask = static_cast<std::uint16_t>(effect[1]) |
                               static_cast<std::uint16_t>(static_cast<std::uint16_t>(effect[2]) << 8);
    first = 0;
    second = 0;
    unsigned found = 0;
    for (std::uint8_t zone = 0; zone < 10; ++zone) {
        if ((mask & (1u << zone)) == 0) continue;
        if (found == 0) first = zone;
        second = zone;
        ++found;
    }
    if (effect[0] == 0x25) return found >= 2;
    return found >= 1;
}

} // namespace

bool is_usbip_driver_installed() noexcept {
    // Check the live VHCI device interface rather than only the Services registry key,
    // which can linger after uninstall or before a pending reboot.
    return !find_vhci_device_path().empty();
}

bool is_usbip_service_registered() noexcept {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, L"SYSTEM\\CurrentControlSet\\Services\\usbip2_ude",
                      0, KEY_READ, &key) == ERROR_SUCCESS) {
        RegCloseKey(key);
        return true;
    }
    return false;
}

bool is_virtual_dualsense_present() noexcept {
    const HDEVINFO set = SetupDiGetClassDevsW(
        nullptr, L"USB", nullptr, DIGCF_PRESENT | DIGCF_ALLCLASSES);
    if (set == INVALID_HANDLE_VALUE) return false;

    SP_DEVINFO_DATA node{};
    node.cbSize = sizeof(node);
    bool found = false;
    constexpr wchar_t kPrefix[] = L"USB\\VID_054C&PID_0CE6\\";

    for (DWORD i = 0; !found && SetupDiEnumDeviceInfo(set, i, &node); ++i) {
        wchar_t id[MAX_DEVICE_ID_LEN]{};
        if (CM_Get_Device_IDW(node.DevInst, id, static_cast<ULONG>(std::size(id)), 0) != CR_SUCCESS ||
            _wcsnicmp(id, kPrefix, std::size(kPrefix) - 1) != 0) {
            continue;
        }
        DEVINST ancestor = node.DevInst;
        while (CM_Get_Parent(&ancestor, ancestor, 0) == CR_SUCCESS) {
            wchar_t service[128]{};
            ULONG bytes = sizeof(service);
            if (CM_Get_DevNode_Registry_PropertyW(ancestor, CM_DRP_SERVICE, nullptr,
                                                  service, &bytes, 0) == CR_SUCCESS &&
                _wcsicmp(service, L"usbip2_ude") == 0) {
                found = true;
                break;
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    return found;
}

bool parse_dualsense_output_report(
    const std::uint8_t* data, std::size_t len, DualSenseHidFeedback& out) noexcept {
    if (!data) return false;
    if (len >= 33 && data[0] == 0x02) {
        data += 1;
        len -= 1;
    } else if (len >= 78 && data[0] == 0x31) {
        data += 3;
        len -= 3;
    } else {
        return false;
    }
    if (len < 32) return false;

    out = DualSenseHidFeedback{};
    out.enable_bits1 = data[0];
    out.enable_bits2 = data[1];
    out.rumble_right = data[2];
    out.rumble_left = data[3];
    std::memcpy(out.right_trigger.data(), data + 10, 11);
    std::memcpy(out.left_trigger.data(), data + 21, 11);
    if (len >= 36) out.host_timestamp = read_le32(data + 32);
    if (len >= 39) out.enable_bits3 = data[38];
    return true;
}

void synthesize_trigger_feedback_status(
    const std::array<std::uint8_t, 11>& effect,
    std::uint8_t position,
    std::uint8_t& out_feedback,
    std::uint8_t& out_effect_nibble) noexcept {
    constexpr std::uint8_t kNeutral = 0x09;
    const auto zone = static_cast<std::uint8_t>((static_cast<unsigned>(position) * 10u) / 256u);
    std::uint8_t start = 0;
    std::uint8_t end = 0;

    switch (effect[0]) {
    case 0x21: // Feedback
        if (!trigger_effect_zones(effect, start, end)) {
            out_feedback = kNeutral;
            out_effect_nibble = 0;
            return;
        }
        out_feedback = static_cast<std::uint8_t>(((zone >= start) ? 0x10u : 0x00u) | start);
        out_effect_nibble = 1;
        return;
    case 0x25: // Weapon
        if (!trigger_effect_zones(effect, start, end)) {
            out_feedback = kNeutral;
            out_effect_nibble = 0;
            return;
        }
        out_effect_nibble = 2;
        if (zone < start) out_feedback = start;
        else if (zone < end) out_feedback = static_cast<std::uint8_t>(0x10u | zone);
        else out_feedback = 0x29;
        return;
    case 0x26: // Vibration
        if (!trigger_effect_zones(effect, start, end)) {
            out_feedback = kNeutral;
            out_effect_nibble = 0;
            return;
        }
        out_feedback = static_cast<std::uint8_t>(((zone >= start) ? 0x10u : 0x00u) | start);
        out_effect_nibble = 3;
        return;
    default:
        out_feedback = kNeutral;
        out_effect_nibble = 0;
        return;
    }
}

std::vector<std::uint8_t> build_dualsense_config_descriptor(bool include_audio) {
    std::vector<std::uint8_t> out;
    out.reserve(include_audio ? 256 : 48);

    const std::uint8_t num_ifaces = include_audio ? 4 : 1;
    const std::uint8_t cfg_hdr[9] = {
        9, 0x02, 0x00, 0x00, // wTotalLength patched below
        num_ifaces, 0x01, 0x00, 0xC0, 0xFA
    };
    append_bytes(out, cfg_hdr, sizeof(cfg_hdr));

    if (include_audio) {
        // Interface 0: Audio Control
        append_iface(out, 0, 0, 0, 0x01, 0x01, 0x00);
        append_class_desc(out, 0x24, {0x01, 0x00, 0x01, 0x49, 0x00, 0x02, 0x01, 0x02});
        append_class_desc(out, 0x24, {0x02, 0x01, 0x01, 0x01, 0x06, 0x04, 0x33, 0x00, 0x00, 0x00});
        append_class_desc(out, 0x24, {0x06, 0x02, 0x01, 0x01, 0x03, 0x00, 0x00, 0x00, 0x00, 0x00});
        append_class_desc(out, 0x24, {0x03, 0x03, 0x01, 0x03, 0x04, 0x02, 0x00});
        append_class_desc(out, 0x24, {0x02, 0x04, 0x02, 0x04, 0x03, 0x01, 0x00, 0x00, 0x00, 0x00});
        append_class_desc(out, 0x24, {0x06, 0x05, 0x04, 0x01, 0x03, 0x00, 0x00});
        append_class_desc(out, 0x24, {0x03, 0x06, 0x01, 0x01, 0x01, 0x05, 0x00});

        // Interface 1: Audio Streaming OUT (4-ch 48kHz 16-bit: L/R speaker + L/R haptic)
        append_iface(out, 1, 0, 0, 0x01, 0x02, 0x00);
        append_iface(out, 1, 1, 1, 0x01, 0x02, 0x00);
        append_class_desc(out, 0x24, {0x01, 0x01, 0x01, 0x01, 0x00});
        append_class_desc(out, 0x24, {0x02, 0x01, 0x04, 0x02, 0x10, 0x01, 0x80, 0xBB, 0x00});
        append_ep(out, 0x01, 0x09, 392, 1, true);
        append_class_desc(out, 0x25, {0x01, 0x01, 0x00, 0x00, 0x00});

        // Interface 2: Audio Streaming IN (2-ch 48kHz 16-bit mic)
        append_iface(out, 2, 0, 0, 0x01, 0x02, 0x00);
        append_iface(out, 2, 1, 1, 0x01, 0x02, 0x00);
        append_class_desc(out, 0x24, {0x01, 0x06, 0x01, 0x01, 0x00});
        append_class_desc(out, 0x24, {0x02, 0x01, 0x02, 0x02, 0x10, 0x01, 0x80, 0xBB, 0x00});
        append_ep(out, 0x82, 0x05, 196, 1, true);
        append_class_desc(out, 0x25, {0x01, 0x00, 0x00, 0x00, 0x00});
    }

    // HID Gamepad Interface (3 when composite with audio, 0 when HID-only)
    const std::uint8_t hid_iface = include_audio ? 3 : 0;
    append_iface(out, hid_iface, 0, 2, 0x03, 0x00, 0x00);
    append_bytes(out, kHidDescriptor, sizeof(kHidDescriptor));
    append_ep(out, 0x84, 0x03, 64, 4, false);
    append_ep(out, 0x03, 0x03, 64, 4, false);

    put_le16(out.data() + 2, static_cast<std::uint16_t>(out.size()));
    return out;
}

const std::uint8_t* dualsense_hid_report_descriptor(std::size_t& size) noexcept {
    size = sizeof(kDualSenseHidReportDesc);
    return kDualSenseHidReportDesc;
}

NativeUsbipDualSense::~NativeUsbipDualSense() {
    stop();
}

bool NativeUsbipDualSense::start(bool enable_audio_haptics,
                                 HidFeedbackCallback on_hid,
                                 AudioWaveformCallback on_audio,
                                 std::string& error) {
    stop();
    if (!ensure_winsock()) {
        error = "Winsock initialization failed.";
        return false;
    }

    include_audio_ = enable_audio_haptics;
    config_descriptor_ = build_dualsense_config_descriptor(include_audio_);
    on_hid_ = std::move(on_hid);
    on_audio_ = std::move(on_audio);
    {
        std::lock_guard lock(state_mutex_);
        input_ = DualSenseInput{};
        input_version_ = 0;
        last_sent_input_version_ = 0;
        last_input_sent_at_ = {};
        right_trigger_effect_.fill(0);
        left_trigger_effect_.fill(0);
        host_timestamp_ = 0;
        subcommand_[0] = subcommand_[1] = 0;
        std::memset(interface_alt_, 0, sizeof(interface_alt_));
        seq_counter_ = 0;
        usb_timestamp_ = 0;
        decimate_left_ = decimate_right_ = 0;
        decimate_frames_ = 0;
        audio_front_sum_ = audio_haptic_sum_ = 0;
        audio_front_peak_ = audio_haptic_peak_ = 0;
        audio_window_frames_ = 0;
        wave_samples_ = 0;
    }
    stat_inputs_.store(0, std::memory_order_relaxed);
    stat_outputs_.store(0, std::memory_order_relaxed);
    stat_triggers_.store(0, std::memory_order_relaxed);
    stat_audio_.store(0, std::memory_order_relaxed);

    SOCKET ls = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (ls == INVALID_SOCKET) {
        error = "Failed to create loopback TCP socket.";
        return false;
    }

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    addr.sin_port = 0; // ephemeral port

    if (bind(ls, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
        listen(ls, 2) != 0) {
        closesocket(ls);
        error = "Failed to bind loopback USB/IP listener.";
        return false;
    }

    int addr_len = sizeof(addr);
    if (getsockname(ls, reinterpret_cast<sockaddr*>(&addr), &addr_len) != 0) {
        closesocket(ls);
        error = "Failed to query loopback USB/IP listener port.";
        return false;
    }
    const std::uint16_t port = ntohs(addr.sin_port);

    listen_sock_ = static_cast<std::uintptr_t>(ls);
    input_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    stop_requested_.store(false, std::memory_order_release);
    running_.store(true, std::memory_order_release);

    server_thread_ = std::thread(&NativeUsbipDualSense::server_loop, this);
    if (include_audio_) {
        iso_thread_ = std::thread(&NativeUsbipDualSense::iso_pacing_loop, this);
    }

    if (!attach_vhci(port, error)) {
        stop();
        return false;
    }

    error.clear();
    return true;
}

void NativeUsbipDualSense::stop() noexcept {
    stop_requested_.store(true, std::memory_order_release);
    running_.store(false, std::memory_order_release);

    detach_vhci();

    if (listen_sock_ != kInvalidSock) {
        closesocket(static_cast<SOCKET>(listen_sock_));
        listen_sock_ = kInvalidSock;
    }
    {
        std::lock_guard lock(sock_write_mutex_);
        if (client_sock_ != kInvalidSock) {
            shutdown(static_cast<SOCKET>(client_sock_), SD_BOTH);
            closesocket(static_cast<SOCKET>(client_sock_));
            client_sock_ = kInvalidSock;
        }
    }
    {
        std::lock_guard lock(iso_mutex_);
        iso_queue_.clear();
    }
    iso_cv_.notify_all();
    if (input_event_) SetEvent(static_cast<HANDLE>(input_event_));

    if (iso_thread_.joinable()) iso_thread_.join();
    if (server_thread_.joinable()) server_thread_.join();

    if (input_event_) {
        CloseHandle(static_cast<HANDLE>(input_event_));
        input_event_ = nullptr;
    }

    on_hid_ = {};
    on_audio_ = {};
}

void NativeUsbipDualSense::set_input(const DualSenseInput& input) noexcept {
    bool changed = false;
    {
        std::lock_guard lock(state_mutex_);
        if (std::memcmp(&input_, &input, sizeof(DualSenseInput)) != 0) {
            input_ = input;
            ++input_version_;
            changed = true;
        }
    }
    if (changed && input_event_) {
        SetEvent(static_cast<HANDLE>(input_event_));
    }
}

VirtualDualSenseStats NativeUsbipDualSense::stats() const noexcept {
    return {
        stat_inputs_.load(std::memory_order_relaxed),
        stat_outputs_.load(std::memory_order_relaxed),
        stat_triggers_.load(std::memory_order_relaxed),
        stat_audio_.load(std::memory_order_relaxed),
    };
}

bool NativeUsbipDualSense::attach_vhci(std::uint16_t port, std::string& error) noexcept {
    const std::wstring dev_path = find_vhci_device_path();
    if (dev_path.empty()) {
        error = "usbip-win2 driver (usbip2_ude) not found. Please install usbip-win2.";
        return false;
    }

    HANDLE h = CreateFileW(dev_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        char buf[128];
        std::snprintf(buf, sizeof(buf),
                      "Failed to open usbip-win2 VHCI device (Win32 error %lu).",
                      static_cast<unsigned long>(GetLastError()));
        error = buf;
        return false;
    }

    char service[32]{};
    std::snprintf(service, sizeof(service), "%u", static_cast<unsigned>(port));

    // Support all known usbip-win2 PLUGIN_HARDWARE ABI layouts:
    //   1) v0.9.8.1:  size=1124, port@4, location_hash@8, busid@12, service@44, host@76, serial@1104, wsk_events@1120
    //   2) v0.9.8.0:  size=1120, port@4, busid@8, service@40, host@72, serial@1100, wsk_events@1116
    //   3) master26:  size=1120, port@4, location_hash@8, busid@12, service@44, host@76, serial@1101, wsk_events@1117
    //   4) pre-0.9.8: size=1116, port@4, busid@8, service@40, host@72, serial@1100
    //   5) legacy:    size=1100, port@4, busid@8, service@40, host@72
    struct AbiLayout {
        std::uint32_t total_size;
        std::size_t busid_off;
    };
    constexpr AbiLayout kLayouts[] = {
        {1124u, 12u},
        {1120u,  8u},
        {1120u, 12u},
        {1116u,  8u},
        {1100u,  8u},
    };

    DWORD last_err = ERROR_GEN_FAILURE;
    int attached_port = 0;
    alignas(8) std::uint8_t buf[1136]{};

    for (const auto& abi : kLayouts) {
        std::memset(buf, 0, sizeof(buf));
        std::memcpy(buf, &abi.total_size, sizeof(std::uint32_t));
        std::memcpy(buf + abi.busid_off, "1-1", 3);
        std::memcpy(buf + abi.busid_off + 32, service, std::strlen(service));
        std::memcpy(buf + abi.busid_off + 64, "127.0.0.1", 9);

        DWORD bytes = 0;
        if (DeviceIoControl(h, kIoctlPluginHardware,
                            buf, abi.total_size, buf, abi.total_size,
                            &bytes, nullptr)) {
            std::int32_t port_out = 0;
            std::memcpy(&port_out, buf + 4, sizeof(port_out));
            if (port_out > 0) {
                attached_port = static_cast<int>(port_out);
                break;
            }
            last_err = ERROR_INVALID_DATA;
        } else {
            last_err = GetLastError();
        }
    }

    CloseHandle(h);
    if (attached_port <= 0) {
        char msg[160];
        std::snprintf(msg, sizeof(msg),
                      "Failed to attach virtual DualSense via usbip-win2 (Win32 error %lu).",
                      static_cast<unsigned long>(last_err));
        error = msg;
        return false;
    }

    attached_vhci_port_ = attached_port;
    return true;
}

void NativeUsbipDualSense::detach_vhci() noexcept {
    if (attached_vhci_port_ <= 0) return;
    const int port_to_detach = attached_vhci_port_;
    attached_vhci_port_ = 0;

    const std::wstring dev_path = find_vhci_device_path();
    if (dev_path.empty()) return;

    HANDLE h = CreateFileW(dev_path.c_str(), GENERIC_READ | GENERIC_WRITE,
                           FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return;

    struct PlugoutIoctl {
        ULONG size;
        int port;
    } req{sizeof(PlugoutIoctl), port_to_detach};
    DWORD bytes = 0;
    DeviceIoControl(h, kIoctlPlugoutHardware, &req, sizeof(req), &req, sizeof(req), &bytes, nullptr);
    CloseHandle(h);
}

bool NativeUsbipDualSense::send_locked(std::uintptr_t sock,
                                       const std::uint8_t* data, std::size_t len) noexcept {
    std::lock_guard lock(sock_write_mutex_);
    if (client_sock_ != sock || sock == kInvalidSock) return false;
    return send_all(static_cast<SOCKET>(sock), data, len);
}

void NativeUsbipDualSense::server_loop() noexcept {
    while (!stop_requested_.load(std::memory_order_acquire)) {
        const SOCKET ls = static_cast<SOCKET>(listen_sock_);
        if (listen_sock_ == kInvalidSock) break;

        sockaddr_in peer{};
        int peer_len = sizeof(peer);
        SOCKET c = accept(ls, reinterpret_cast<sockaddr*>(&peer), &peer_len);
        if (c == INVALID_SOCKET) {
            break;
        }
        if (ntohl(peer.sin_addr.s_addr) != INADDR_LOOPBACK) {
            closesocket(c);
            continue;
        }
        const int one = 1;
        setsockopt(c, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));

        handle_connection(static_cast<std::uintptr_t>(c));
    }
}

void NativeUsbipDualSense::handle_connection(std::uintptr_t sock_id) noexcept {
    const int prev_prio = GetThreadPriority(GetCurrentThread());
    SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_ABOVE_NORMAL);
    HANDLE hi_timer = CreateWaitableTimerExW(
        nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const SOCKET s = static_cast<SOCKET>(sock_id);
    {
        std::lock_guard lock(sock_write_mutex_);
        client_sock_ = sock_id;
    }

    auto cleanup = [&]() noexcept {
        if (hi_timer) {
            CloseHandle(hi_timer);
            hi_timer = nullptr;
        }
        SetThreadPriority(GetCurrentThread(), prev_prio);
        {
            std::lock_guard lock(iso_mutex_);
            iso_queue_.clear();
        }
        std::lock_guard lock(sock_write_mutex_);
        if (client_sock_ == sock_id) {
            client_sock_ = kInvalidSock;
        }
        shutdown(s, SD_BOTH);
        closesocket(s);
    };

    std::uint8_t mgmt[8]{};
    if (!recv_exact(s, mgmt, sizeof(mgmt))) {
        cleanup();
        return;
    }
    const std::uint16_t ver = read_be16(mgmt);
    const std::uint16_t op = read_be16(mgmt + 2);
    if (ver != kUsbipVersion) {
        cleanup();
        return;
    }

    if (op == kOpReqDevlist) {
        std::vector<std::uint8_t> reply(12, 0);
        put_be16(reply.data() + 0, kUsbipVersion);
        put_be16(reply.data() + 2, kOpRepDevlist);
        put_be32(reply.data() + 4, 0u);
        put_be32(reply.data() + 8, 1u);
        write_exported_device_header(reply, include_audio_, true);
        send_locked(sock_id, reply.data(), reply.size());
        cleanup();
        return;
    }

    if (op != kOpReqImport) {
        cleanup();
        return;
    }

    std::uint8_t busid_req[32]{};
    if (!recv_exact(s, busid_req, sizeof(busid_req))) {
        cleanup();
        return;
    }
    if (std::strncmp(reinterpret_cast<const char*>(busid_req), "1-1", 32) != 0) {
        std::uint8_t err_rep[8]{};
        put_be16(err_rep + 0, kUsbipVersion);
        put_be16(err_rep + 2, kOpRepImport);
        put_be32(err_rep + 4, 1u);
        send_locked(sock_id, err_rep, sizeof(err_rep));
        cleanup();
        return;
    }

    {
        std::vector<std::uint8_t> reply(8, 0);
        put_be16(reply.data() + 0, kUsbipVersion);
        put_be16(reply.data() + 2, kOpRepImport);
        put_be32(reply.data() + 4, 0u);
        write_exported_device_header(reply, include_audio_, false);
        if (!send_locked(sock_id, reply.data(), reply.size())) {
            cleanup();
            return;
        }
    }

    // Reusable scratch buffers to keep steady-state URB loop allocation-free.
    std::vector<std::uint8_t> out_payload;
    std::vector<std::uint8_t> iso_raw;
    std::vector<std::uint8_t> resp_payload;
    std::vector<std::uint8_t> wire_buf;
    out_payload.reserve(4096);
    iso_raw.reserve(1024);
    resp_payload.reserve(4096);
    wire_buf.reserve(4096);

    while (!stop_requested_.load(std::memory_order_acquire)) {
        std::uint8_t hdr[48]{};
        if (!recv_exact(s, hdr, sizeof(hdr))) break;

        const std::uint32_t cmd = read_be32(hdr + 0);
        const std::uint32_t seq = read_be32(hdr + 4);
        const std::uint32_t dir = read_be32(hdr + 12);
        const std::uint32_t ep  = read_be32(hdr + 16);

        if (cmd == kCmdUnlink) {
            const std::uint32_t unlink_seq = read_be32(hdr + 20);
            {
                std::lock_guard lock(iso_mutex_);
                for (auto it = iso_queue_.begin(); it != iso_queue_.end(); ++it) {
                    if (it->seqnum == unlink_seq) {
                        iso_queue_.erase(it);
                        break;
                    }
                }
            }
            std::uint8_t ret[48]{};
            put_be32(ret + 0, kRetUnlink);
            put_be32(ret + 4, seq);
            put_be32(ret + 20, static_cast<std::uint32_t>(kErrConnReset));
            if (!send_locked(sock_id, ret, sizeof(ret))) break;
            continue;
        }

        if (cmd != kCmdSubmit) break;

        const std::uint32_t xfer_len    = read_be32(hdr + 24);
        const std::uint32_t start_frame = read_be32(hdr + 28);
        const std::uint32_t num_packets = read_be32(hdr + 32);
        const bool is_iso = (num_packets != 0 && num_packets != kNonIsoPackets);

        out_payload.clear();
        if (dir == kDirOut && xfer_len > 0) {
            if (xfer_len > 1024u * 1024u) break;
            out_payload.resize(xfer_len);
            if (!recv_exact(s, out_payload.data(), xfer_len)) break;
        }

        iso_raw.clear();
        if (is_iso) {
            if (num_packets > 4096u) break;
            const std::size_t iso_bytes = static_cast<std::size_t>(num_packets) * 16u;
            iso_raw.resize(iso_bytes);
            if (!recv_exact(s, iso_raw.data(), iso_bytes)) break;
        }

        resp_payload.clear();

        if (ep == 0) {
            handle_ep0(hdr + 40, out_payload.data(), out_payload.size(), resp_payload);
            const std::uint32_t actual_len =
                (dir == kDirOut) ? static_cast<std::uint32_t>(out_payload.size())
                                 : static_cast<std::uint32_t>(resp_payload.size());
            wire_buf.resize(48 + resp_payload.size());
            write_ret_submit_header(wire_buf.data(), seq, 0, actual_len, start_frame, 0);
            if (!resp_payload.empty()) {
                std::memcpy(wire_buf.data() + 48, resp_payload.data(), resp_payload.size());
            }
            if (!send_locked(sock_id, wire_buf.data(), wire_buf.size())) break;
        } else if (is_iso) {
            if (dir == kDirOut && ep == 1) {
                if (include_audio_ && !out_payload.empty()) {
                    consume_audio_iso_out(out_payload.data(), out_payload.size());
                }
                // Build completed ISO packet descriptors
                for (std::uint32_t i = 0; i < num_packets; ++i) {
                    std::uint8_t* pkt = iso_raw.data() + static_cast<std::size_t>(i) * 16u;
                    const std::uint32_t off = read_be32(pkt + 0);
                    const std::uint32_t len = read_be32(pkt + 4);
                    std::uint32_t act = len;
                    if (off + len > out_payload.size()) {
                        act = (off < out_payload.size())
                                  ? static_cast<std::uint32_t>(out_payload.size() - off)
                                  : 0u;
                    }
                    put_be32(pkt + 8, act);
                    put_be32(pkt + 12, 0u);
                }

                PendingIsoReply item;
                item.seqnum = seq;
                item.wire_bytes.resize(48 + iso_raw.size());
                write_ret_submit_header(item.wire_bytes.data(), seq, 0,
                                        static_cast<std::uint32_t>(out_payload.size()),
                                        start_frame, num_packets);
                std::memcpy(item.wire_bytes.data() + 48, iso_raw.data(), iso_raw.size());

                const auto now = std::chrono::steady_clock::now();
                const auto dur = std::chrono::milliseconds(std::max<std::uint32_t>(num_packets, 1u));
                {
                    std::lock_guard lock(iso_mutex_);
                    auto start_at = next_iso_deadline_;
                    if (start_at.time_since_epoch().count() == 0 || (now - start_at) > dur) {
                        start_at = now;
                    }
                    next_iso_deadline_ = start_at + dur;
                    item.due = next_iso_deadline_;
                    iso_queue_.push_back(std::move(item));
                }
                iso_cv_.notify_one();
            } else {
                // ISO IN (mic endpoint 0x82): return silence matching requested packet lengths
                std::uint32_t total_in = 0;
                for (std::uint32_t i = 0; i < num_packets; ++i) {
                    std::uint8_t* pkt = iso_raw.data() + static_cast<std::size_t>(i) * 16u;
                    const std::uint32_t len = read_be32(pkt + 4);
                    total_in += len;
                    put_be32(pkt + 8, len);
                    put_be32(pkt + 12, 0u);
                }
                if (total_in == 0) total_in = 196u * num_packets;
                wire_buf.assign(48 + total_in + iso_raw.size(), 0);
                write_ret_submit_header(wire_buf.data(), seq, 0, total_in, start_frame, num_packets);
                std::memcpy(wire_buf.data() + 48 + total_in, iso_raw.data(), iso_raw.size());
                if (!send_locked(sock_id, wire_buf.data(), wire_buf.size())) break;
            }
        } else if (dir == kDirIn && ep == 4) {
            // Immediate wakeup (<0.1 ms) on state change via input_event_ (min 500 us spacing),
            // or paced 4 ms (250 Hz) when idle via high-resolution waitable timer.
            {
                std::unique_lock lock(state_mutex_);
                const auto now = std::chrono::steady_clock::now();
                if (last_input_sent_at_.time_since_epoch().count() != 0) {
                    const auto min_next = last_input_sent_at_ + std::chrono::microseconds(500);
                    const auto idle_next = last_input_sent_at_ + std::chrono::milliseconds(4);
                    if (input_version_ == last_sent_input_version_ && now < idle_next && hi_timer && input_event_) {
                        const auto rem_us = std::chrono::duration_cast<std::chrono::microseconds>(idle_next - now).count();
                        lock.unlock();
                        LARGE_INTEGER due{};
                        due.QuadPart = -(rem_us * 10LL);
                        SetWaitableTimer(hi_timer, &due, 0, nullptr, nullptr, FALSE);
                        const HANDLE hs[2] = {hi_timer, static_cast<HANDLE>(input_event_)};
                        WaitForMultipleObjects(2, hs, FALSE, 8);
                        lock.lock();
                    } else if (now < min_next && hi_timer) {
                        const auto rem_us = std::chrono::duration_cast<std::chrono::microseconds>(min_next - now).count();
                        lock.unlock();
                        LARGE_INTEGER due{};
                        due.QuadPart = -(rem_us * 10LL);
                        SetWaitableTimer(hi_timer, &due, 0, nullptr, nullptr, FALSE);
                        WaitForSingleObject(hi_timer, 2);
                        lock.lock();
                    }
                }
                last_sent_input_version_ = input_version_;
                last_input_sent_at_ = std::chrono::steady_clock::now();
            }
            if (stop_requested_.load(std::memory_order_acquire)) break;
            std::uint8_t pkt[48 + 64]{};
            write_ret_submit_header(pkt, seq, 0, 64, start_frame, 0);
            build_usb_input_report(pkt + 48);
            stat_inputs_.fetch_add(1, std::memory_order_relaxed);
            if (!send_locked(sock_id, pkt, sizeof(pkt))) break;
        } else if (dir == kDirOut && ep == 3) {
            handle_hid_output(out_payload.data(), out_payload.size());
            std::uint8_t ret[48]{};
            write_ret_submit_header(ret, seq, 0,
                                    static_cast<std::uint32_t>(out_payload.size()),
                                    start_frame, 0);
            if (!send_locked(sock_id, ret, sizeof(ret))) break;
        } else {
            std::uint8_t ret[48]{};
            write_ret_submit_header(ret, seq, 0,
                                    dir == kDirOut ? static_cast<std::uint32_t>(out_payload.size()) : 0u,
                                    start_frame, 0);
            if (!send_locked(sock_id, ret, sizeof(ret))) break;
        }
    }

    cleanup();
}

void NativeUsbipDualSense::iso_pacing_loop() noexcept {
    while (!stop_requested_.load(std::memory_order_acquire)) {
        PendingIsoReply ready;
        {
            std::unique_lock lock(iso_mutex_);
            iso_cv_.wait(lock, [&] {
                return stop_requested_.load(std::memory_order_acquire) || !iso_queue_.empty();
            });
            if (stop_requested_.load(std::memory_order_acquire)) break;

            const auto due = iso_queue_.front().due;
            const auto now = std::chrono::steady_clock::now();
            if (now < due) {
                iso_cv_.wait_until(lock, due, [&] {
                    return stop_requested_.load(std::memory_order_acquire) || iso_queue_.empty();
                });
                continue;
            }
            ready = std::move(iso_queue_.front());
            iso_queue_.pop_front();
        }
        const std::uintptr_t s = client_sock_;
        if (s != kInvalidSock && !ready.wire_bytes.empty()) {
            send_locked(s, ready.wire_bytes.data(), ready.wire_bytes.size());
        }
    }
}

void NativeUsbipDualSense::build_usb_input_report(std::uint8_t b[64]) noexcept {
    std::memset(b, 0, 64);

    DualSenseInput s{};
    std::array<std::uint8_t, 11> rt_fx{};
    std::array<std::uint8_t, 11> lt_fx{};
    std::uint32_t host_ts = 0;
    std::uint8_t seq = 0;
    std::uint32_t ts = 0;

    {
        std::lock_guard lock(state_mutex_);
        s = input_;
        rt_fx = right_trigger_effect_;
        lt_fx = left_trigger_effect_;
        host_ts = host_timestamp_;
        seq = ++seq_counter_;
        ts = ++usb_timestamp_;
    }

    b[0] = 0x01; // Report ID
    b[1] = s.lx;
    b[2] = s.ly;
    b[3] = s.rx;
    b[4] = s.ry;
    b[5] = s.l2;
    b[6] = s.r2;
    b[7] = seq;

    std::uint8_t hat = 0x08; // neutral
    const bool up    = (s.dpad & ds_dpad::kUp) != 0;
    const bool down  = (s.dpad & ds_dpad::kDown) != 0;
    const bool left  = (s.dpad & ds_dpad::kLeft) != 0;
    const bool right = (s.dpad & ds_dpad::kRight) != 0;
    if (up && right)        hat = 1;
    else if (up && left)    hat = 7;
    else if (down && right) hat = 3;
    else if (down && left)  hat = 5;
    else if (up)            hat = 0;
    else if (down)          hat = 4;
    else if (left)          hat = 6;
    else if (right)         hat = 2;

    b[8]  = static_cast<std::uint8_t>((hat & 0x0Fu) | (s.buttons & 0xF0u));
    b[9]  = static_cast<std::uint8_t>((s.buttons >> 8) & 0xFFu);
    b[10] = static_cast<std::uint8_t>((s.buttons >> 16) & 0xFFu);

    put_le16(b + 16, static_cast<std::uint16_t>(s.gyro_x));
    put_le16(b + 18, static_cast<std::uint16_t>(s.gyro_y));
    put_le16(b + 20, static_cast<std::uint16_t>(s.gyro_z));
    put_le16(b + 22, static_cast<std::uint16_t>(s.accel_x));
    put_le16(b + 24, static_cast<std::uint16_t>(s.accel_y));
    put_le16(b + 26, static_cast<std::uint16_t>(s.accel_z));
    put_le32(b + 28, ts);

    b[33] = 0x80; // touch 1 inactive
    b[37] = 0x80; // touch 2 inactive

    std::uint8_t rt_fb = 0x09, rt_eff = 0;
    std::uint8_t lt_fb = 0x09, lt_eff = 0;
    synthesize_trigger_feedback_status(rt_fx, s.r2, rt_fb, rt_eff);
    synthesize_trigger_feedback_status(lt_fx, s.l2, lt_fb, lt_eff);
    b[42] = rt_fb;
    b[43] = lt_fb;
    put_le32(b + 44, host_ts);
    b[48] = static_cast<std::uint8_t>(rt_eff | (lt_eff << 4));
    put_le32(b + 49, ts);
    b[53] = 0x2A; // Battery full (100%)
    b[54] = 0x08;
}

void NativeUsbipDualSense::handle_ep0(const std::uint8_t setup[8],
                                      const std::uint8_t* out_data, std::size_t out_len,
                                      std::vector<std::uint8_t>& resp) noexcept {
    resp.clear();
    const std::uint8_t bm = setup[0];
    const std::uint8_t breq = setup[1];
    const std::uint16_t wValue = read_le16(setup + 2);
    const std::uint16_t wIndex = read_le16(setup + 4);
    const std::uint16_t wLength = read_le16(setup + 6);

    auto clamp_resp = [&]() noexcept {
        if (resp.size() > wLength) resp.resize(wLength);
    };

    // Standard device/interface requests
    if (breq == 0x00 && (bm & 0x60u) == 0) { // GET_STATUS
        resp = {0x00, 0x00};
        clamp_resp();
        return;
    }
    if ((breq == 0x01 || breq == 0x03) && (bm & 0x60u) == 0) return; // CLEAR/SET_FEATURE
    if (breq == 0x05 && bm == 0x00) return; // SET_ADDRESS
    if (breq == 0x09 && bm == 0x00) return; // SET_CONFIGURATION
    if (breq == 0x08 && bm == 0x80) {       // GET_CONFIGURATION
        resp = {0x01};
        clamp_resp();
        return;
    }
    if (breq == 0x0A && bm == 0x81) {       // GET_INTERFACE
        const std::uint8_t idx = static_cast<std::uint8_t>(wIndex & 0xFFu);
        std::lock_guard lock(state_mutex_);
        resp = {idx < 4 ? interface_alt_[idx] : std::uint8_t{0}};
        clamp_resp();
        return;
    }
    if (breq == 0x0B && bm == 0x01) {       // SET_INTERFACE
        const std::uint8_t idx = static_cast<std::uint8_t>(wIndex & 0xFFu);
        const std::uint8_t alt = static_cast<std::uint8_t>(wValue & 0xFFu);
        std::lock_guard lock(state_mutex_);
        if (idx < 4) interface_alt_[idx] = alt;
        return;
    }

    // Standard GET_DESCRIPTOR (Device / Config / String)
    if (breq == 0x06 && bm == 0x80) {
        const std::uint8_t dtype = static_cast<std::uint8_t>(wValue >> 8);
        const std::uint8_t dindex = static_cast<std::uint8_t>(wValue & 0xFFu);
        if (dtype == 0x01) {
            append_bytes(resp, kDeviceDescriptor, sizeof(kDeviceDescriptor));
        } else if (dtype == 0x02) {
            resp = config_descriptor_;
        } else if (dtype == 0x03) {
            if (dindex == 0) resp = {0x04, 0x03, 0x09, 0x04};
            else if (dindex == 1) append_utf16_string_desc(resp, "Sony Interactive Entertainment");
            else if (dindex == 2) append_utf16_string_desc(resp, "DualSense Wireless Controller");
        }
        clamp_resp();
        return;
    }

    // Interface GET_DESCRIPTOR (HID / HID Report)
    if (breq == 0x06 && bm == 0x81) {
        const std::uint8_t dtype = static_cast<std::uint8_t>(wValue >> 8);
        if (dtype == 0x21) {
            append_bytes(resp, kHidDescriptor, sizeof(kHidDescriptor));
        } else if (dtype == 0x22) {
            append_bytes(resp, kDualSenseHidReportDesc, sizeof(kDualSenseHidReportDesc));
        }
        clamp_resp();
        return;
    }

    const std::uint8_t hid_iface = include_audio_ ? 3 : 0;
    const std::uint8_t target_iface = static_cast<std::uint8_t>(wIndex & 0xFFu);

    // HID class requests
    if (bm == 0xA1 && target_iface == hid_iface) {
        if (breq == 0x01) { // GET_REPORT
            const std::uint8_t rtype = static_cast<std::uint8_t>(wValue >> 8);
            const std::uint8_t rid = static_cast<std::uint8_t>(wValue & 0xFFu);
            if (rtype == 0x01 && rid == 0x01) {
                resp.resize(64);
                build_usb_input_report(resp.data());
            } else if (rtype == 0x03) {
                if (rid == 0x05) { // Calibration
                    resp.assign(41, 0);
                    resp[0] = 0x05;
                    constexpr std::int16_t kCal[17] = {
                        0, 0, 0,
                        8192, -8192, 8192, -8192, 8192, -8192,
                        500, 500,
                        8192, -8192, 8192, -8192, 8192, -8192
                    };
                    for (std::size_t i = 0; i < 17; ++i) {
                        put_le16(resp.data() + 1 + i * 2, static_cast<std::uint16_t>(kCal[i]));
                    }
                    resp[35] = 0x0B;
                } else if (rid == 0x09) { // Pairing / MAC
                    resp.assign(20, 0);
                    resp[0] = 0x09;
                    // MAC A5:FA:9C:CF:92:00 reversed
                    resp[1] = 0x00; resp[2] = 0x92; resp[3] = 0xCF;
                    resp[4] = 0x9C; resp[5] = 0xFA; resp[6] = 0xA5;
                    resp[7] = 0x08; resp[8] = 0x25; resp[10] = 0x1E;
                    resp[12] = 0xEE; resp[13] = 0x74; resp[14] = 0xD0; resp[15] = 0xBC;
                } else if (rid == 0x20) { // Firmware v0x0630
                    append_bytes(resp, kFirmwareFeatureReport, sizeof(kFirmwareFeatureReport));
                } else if (rid == 0x81) { // Command Response
                    resp.assign(64, 0);
                    resp[0] = 0x81;
                    std::uint8_t sub0 = 0;
                    {
                        std::lock_guard lock(state_mutex_);
                        sub0 = subcommand_[0];
                    }
                    if (sub0 == 0x01) {
                        constexpr char kSerial[] = "E55701GTD1190A500";
                        std::memcpy(resp.data() + 3, kSerial, sizeof(kSerial) - 1);
                    } else if (sub0 == 0x03) {
                        resp[1] = 0x01;
                        resp[4] = 0x01;
                    } else if (sub0 == 0x04) {
                        put_le16(resp.data() + 4, 3800u); // 3.8V
                        put_le16(resp.data() + 6, 2230u); // ~28C
                    } else {
                        resp[1] = 0x01;
                    }
                }
            }
            clamp_resp();
            return;
        }
        if (breq == 0x02) { resp = {0x00}; clamp_resp(); return; } // GET_IDLE
        if (breq == 0x03) { resp = {0x01}; clamp_resp(); return; } // GET_PROTOCOL
    }

    if (bm == 0x21 && target_iface == hid_iface) {
        if (breq == 0x09) { // SET_REPORT
            const std::uint8_t rtype = static_cast<std::uint8_t>(wValue >> 8);
            const std::uint8_t rid = static_cast<std::uint8_t>(wValue & 0xFFu);
            if (rtype == 0x03 && rid == 0x80 && out_len >= 3) {
                std::lock_guard lock(state_mutex_);
                subcommand_[0] = out_data[1];
                subcommand_[1] = out_data[2];
            } else if (rtype == 0x02 && rid == 0x02 && out_len >= 33) {
                handle_hid_output(out_data, out_len);
            }
        }
        return;
    }

    // USB Audio Class 1.0 control requests
    if (include_audio_ &&
        (bm == 0x21 || bm == 0x22 || bm == 0xA1 || bm == 0xA2) &&
        target_iface != hid_iface) {
        if (breq == 0x01) return; // SET_CUR
        resp.assign(wLength, 0);
        const std::uint8_t ctrl = static_cast<std::uint8_t>(wValue >> 8);
        if (ctrl == 0x02 && resp.size() >= 2) {
            if (breq == 0x82) put_le16(resp.data(), 0xD000u);
            if (breq == 0x84) put_le16(resp.data(), 0x0100u);
        }
        if (ctrl == 0x01 && resp.size() >= 3) {
            resp[0] = 0x80; resp[1] = 0xBB; resp[2] = 0x00; // 48000 Hz
        }
        clamp_resp();
    }
}

void NativeUsbipDualSense::handle_hid_output(const std::uint8_t* data, std::size_t len) noexcept {
    DualSenseHidFeedback fb{};
    if (!parse_dualsense_output_report(data, len, fb)) return;

    stat_outputs_.fetch_add(1, std::memory_order_relaxed);
    if (fb.has_left_trigger() || fb.has_right_trigger()) {
        stat_triggers_.fetch_add(1, std::memory_order_relaxed);
    }

    {
        std::lock_guard lock(state_mutex_);
        if (fb.has_right_trigger()) right_trigger_effect_ = fb.right_trigger;
        if (fb.has_left_trigger())  left_trigger_effect_ = fb.left_trigger;
        host_timestamp_ = fb.host_timestamp;
    }

    if (on_hid_) on_hid_(fb);
}

void NativeUsbipDualSense::consume_audio_iso_out(const std::uint8_t* data, std::size_t len) noexcept {
    if (!on_audio_ || len < 8) return;

    for (std::size_t i = 0; i + 7 < len; i += 8) {
        const auto fl = abs_s16(static_cast<std::int16_t>(read_le16(data + i + 0)));
        const auto fr = abs_s16(static_cast<std::int16_t>(read_le16(data + i + 2)));
        const auto hl_s = static_cast<std::int16_t>(read_le16(data + i + 4));
        const auto hr_s = static_cast<std::int16_t>(read_le16(data + i + 6));
        const auto hl = abs_s16(hl_s);
        const auto hr = abs_s16(hr_s);

        audio_front_sum_ += static_cast<std::uint64_t>(fl) + static_cast<std::uint64_t>(fr);
        audio_haptic_sum_ += static_cast<std::uint64_t>(hl) + static_cast<std::uint64_t>(hr);
        audio_front_peak_ = std::max(audio_front_peak_, std::max(fl, fr));
        audio_haptic_peak_ = std::max(audio_haptic_peak_, std::max(hl, hr));
        ++audio_window_frames_;

        decimate_left_ += hl_s;
        decimate_right_ += hr_s;
        ++decimate_frames_;

        if (decimate_frames_ == 48) {
            wave_accum_.left[wave_samples_] = static_cast<std::int16_t>(decimate_left_ / 48);
            wave_accum_.right[wave_samples_] = static_cast<std::int16_t>(decimate_right_ / 48);
            ++wave_samples_;
            decimate_left_ = 0;
            decimate_right_ = 0;
            decimate_frames_ = 0;

            if (wave_samples_ == 8) {
                const std::uint64_t front_avg = audio_front_sum_ / (static_cast<std::uint64_t>(audio_window_frames_) * 2u);
                const std::uint64_t haptic_avg = audio_haptic_sum_ / (static_cast<std::uint64_t>(audio_window_frames_) * 2u);
                if (!looks_like_speaker_only(front_avg, haptic_avg, audio_front_peak_, audio_haptic_peak_)) {
                    stat_audio_.fetch_add(1, std::memory_order_relaxed);
                    on_audio_(wave_accum_);
                }
                wave_samples_ = 0;
                audio_front_sum_ = 0;
                audio_haptic_sum_ = 0;
                audio_front_peak_ = 0;
                audio_haptic_peak_ = 0;
                audio_window_frames_ = 0;
            }
        }
    }
}

} // namespace bsb
