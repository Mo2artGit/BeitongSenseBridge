#include "usb_reconnect.h"

#include <setupapi.h>
#include <cfgmgr32.h>
#include <shellapi.h>
#include <winioctl.h>
#include <usbioctl.h>
#include <usbiodef.h>

#include <cstdio>
#include <cwchar>
#include <vector>

namespace bsb {
namespace {

DWORD restart_xusb_devnode(DEVINST xusb, const std::wstring& xusb_id) noexcept {
    // Disable and immediately re-enable ONLY the verified xusb22 (MI_00) interface.
    // This forces Windows/games to drop existing XInput/HID handles so HidHide takes
    // effect without cutting power to the 2.4G wireless receiver or MI_01 control HID.
    const CONFIGRET dis = CM_Disable_DevNode(xusb, 0);
    if (dis != CR_SUCCESS) {
        return ERROR_GEN_FAILURE;
    }

    // RAII guard ensures we NEVER leave the user's controller disabled.
    struct ReenableGuard {
        DEVINST node;
        bool done = false;
        ~ReenableGuard() {
            if (!done) CM_Enable_DevNode(node, 0);
        }
    } guard{xusb, false};

    // Wait briefly for the node to actually stop before re-enabling.
    const ULONGLONG dis_start = GetTickCount64();
    while (GetTickCount64() - dis_start < 3000) {
        ULONG status = 0;
        ULONG problem = 0;
        if (CM_Get_DevNode_Status(&status, &problem, xusb, 0) != CR_SUCCESS ||
            (status & DN_STARTED) == 0) {
            break;
        }
        Sleep(25);
    }
    Sleep(150);

    const CONFIGRET ena = CM_Enable_DevNode(xusb, 0);
    guard.done = true;
    if (ena != CR_SUCCESS) {
        return ERROR_GEN_FAILURE;
    }

    const ULONGLONG ena_start = GetTickCount64();
    while (GetTickCount64() - ena_start < 8000) {
        Sleep(50);
        DEVINST fresh = 0;
        ULONG status = 0;
        ULONG problem = 0;
        if (CM_Locate_DevNodeW(&fresh, const_cast<wchar_t*>(xusb_id.c_str()),
                               CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
            CM_Get_DevNode_Status(&status, &problem, fresh, 0) == CR_SUCCESS &&
            (status & DN_STARTED) && problem == 0) {
            return ERROR_SUCCESS;
        }
    }
    return ERROR_TIMEOUT;
}

DWORD cycle_hub_port_fallback(DEVINST composite, DEVINST hub,
                              const std::wstring& xusb_id,
                              std::uint16_t product) noexcept {
    wchar_t driver_key[512]{};
    ULONG length = sizeof(driver_key);
    if (CM_Get_DevNode_Registry_PropertyW(composite, CM_DRP_DRIVER, nullptr,
                                          driver_key, &length, 0) != CR_SUCCESS) {
        return ERROR_INVALID_DATA;
    }

    const GUID hub_guid = {0xf18a0e88, 0xc30c, 0x11d0,
                           {0x88, 0x15, 0x00, 0xa0, 0xc9, 0x06, 0xbe, 0xd8}};
    const HDEVINFO set = SetupDiGetClassDevsW(
        &hub_guid, nullptr, nullptr, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return GetLastError();

    HANDLE handle = INVALID_HANDLE_VALUE;
    DWORD open_error = ERROR_NOT_FOUND;
    for (DWORD i = 0;; ++i) {
        SP_DEVICE_INTERFACE_DATA iface{};
        iface.cbSize = sizeof(iface);
        if (!SetupDiEnumDeviceInterfaces(set, nullptr, &hub_guid, i, &iface)) break;

        DWORD size = 0;
        SetupDiGetDeviceInterfaceDetailW(set, &iface, nullptr, 0, &size, nullptr);
        if (size < sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_W)) continue;

        std::vector<BYTE> buffer(size);
        auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_W*>(buffer.data());
        detail->cbSize = sizeof(*detail);
        SP_DEVINFO_DATA node{};
        node.cbSize = sizeof(node);
        if (!SetupDiGetDeviceInterfaceDetailW(set, &iface, detail, size, nullptr, &node) ||
            node.DevInst != hub) {
            continue;
        }
        handle = CreateFileW(detail->DevicePath, GENERIC_READ | GENERIC_WRITE,
                             FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, 0, nullptr);
        if (handle == INVALID_HANDLE_VALUE) open_error = GetLastError();
        break;
    }
    SetupDiDestroyDeviceInfoList(set);
    if (handle == INVALID_HANDLE_VALUE) return open_error;

    struct HandleGuard {
        HANDLE h;
        ~HandleGuard() { CloseHandle(h); }
    } guard{handle};

    DWORD bytes = 0;
    USB_NODE_INFORMATION info{};
    info.NodeType = UsbHub;
    if (!DeviceIoControl(handle, IOCTL_USB_GET_NODE_INFORMATION,
                         &info, sizeof(info), &info, sizeof(info), &bytes, nullptr)) {
        return GetLastError();
    }

    const auto query_connection = [&](ULONG port, USB_NODE_CONNECTION_INFORMATION_EX& out) -> bool {
        alignas(USB_NODE_CONNECTION_INFORMATION_EX) BYTE buf[4096]{};
        auto* conn = reinterpret_cast<USB_NODE_CONNECTION_INFORMATION_EX*>(buf);
        conn->ConnectionIndex = port;
        if (!DeviceIoControl(handle, IOCTL_USB_GET_NODE_CONNECTION_INFORMATION_EX,
                             buf, sizeof(buf), buf, sizeof(buf), &bytes, nullptr)) {
            return false;
        }
        out = *conn;
        return true;
    };

    ULONG port = 0;
    USHORT old_address = 0;
    const ULONG num_ports = info.u.HubInformation.HubDescriptor.bNumberOfPorts;
    for (ULONG i = 1; i <= num_ports; ++i) {
        alignas(USB_NODE_CONNECTION_DRIVERKEY_NAME) BYTE buf[4096]{};
        auto* key = reinterpret_cast<USB_NODE_CONNECTION_DRIVERKEY_NAME*>(buf);
        key->ConnectionIndex = i;
        if (!DeviceIoControl(handle, IOCTL_USB_GET_NODE_CONNECTION_DRIVERKEY_NAME,
                             buf, sizeof(buf), buf, sizeof(buf), &bytes, nullptr) ||
            key->ActualLength > sizeof(buf) ||
            _wcsicmp(key->DriverKeyName, driver_key) != 0) {
            continue;
        }
        USB_NODE_CONNECTION_INFORMATION_EX current{};
        if (!query_connection(i, current) || current.ConnectionStatus != DeviceConnected ||
            current.DeviceIsHub || current.DeviceDescriptor.idVendor != 0x20BC ||
            current.DeviceDescriptor.idProduct != product) {
            return ERROR_INVALID_DATA;
        }
        port = i;
        old_address = current.DeviceAddress;
        break;
    }
    if (port == 0) return ERROR_NOT_FOUND;

    USB_CYCLE_PORT_PARAMS cycle{port, 0};
    if (!DeviceIoControl(handle, IOCTL_USB_HUB_CYCLE_PORT,
                         &cycle, sizeof(cycle), &cycle, sizeof(cycle), &bytes, nullptr)) {
        return GetLastError();
    }
    if (cycle.StatusReturned != 0) return ERROR_GEN_FAILURE;

    bool observed_removal = false;
    const ULONGLONG started = GetTickCount64();
    while (GetTickCount64() - started < 12000) {
        Sleep(25);
        USB_NODE_CONNECTION_INFORMATION_EX current{};
        if (!query_connection(port, current) || current.ConnectionStatus != DeviceConnected) {
            observed_removal = true;
            continue;
        }
        if (current.DeviceDescriptor.idVendor != 0x20BC ||
            current.DeviceDescriptor.idProduct != product) {
            continue;
        }
        DEVINST fresh = 0;
        ULONG status = 0;
        ULONG problem = 0;
        const bool node_ready =
            CM_Locate_DevNodeW(&fresh, const_cast<wchar_t*>(xusb_id.c_str()),
                               CM_LOCATE_DEVNODE_NORMAL) == CR_SUCCESS &&
            CM_Get_DevNode_Status(&status, &problem, fresh, 0) == CR_SUCCESS &&
            (status & DN_STARTED) && problem == 0;
        const ULONGLONG elapsed = GetTickCount64() - started;
        if (node_ready && (observed_removal || current.DeviceAddress != old_address || elapsed >= 2500)) {
            return ERROR_SUCCESS;
        }
    }
    return ERROR_TIMEOUT;
}

} // namespace

bool is_process_elevated() noexcept {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return false;
    }
    TOKEN_ELEVATION elev{};
    DWORD size = sizeof(elev);
    const bool ok = GetTokenInformation(token, TokenElevation, &elev, sizeof(elev), &size) != 0;
    CloseHandle(token);
    return ok && elev.TokenIsElevated != 0;
}

DWORD cycle_kunpeng_usb_port(const std::wstring& xusb_id, std::uint16_t product) noexcept {
    wchar_t prefix[64]{};
    std::swprintf(prefix, std::size(prefix),
                  L"USB\\VID_20BC&PID_%04X&MI_00\\", static_cast<unsigned>(product));
    if (_wcsnicmp(xusb_id.c_str(), prefix, std::wcslen(prefix)) != 0) {
        return ERROR_INVALID_PARAMETER;
    }

    DEVINST xusb = 0;
    DEVINST composite = 0;
    DEVINST hub = 0;
    if (CM_Locate_DevNodeW(&xusb, const_cast<wchar_t*>(xusb_id.c_str()),
                           CM_LOCATE_DEVNODE_NORMAL) != CR_SUCCESS ||
        CM_Get_Parent(&composite, xusb, 0) != CR_SUCCESS ||
        CM_Get_Parent(&hub, composite, 0) != CR_SUCCESS) {
        return ERROR_DEVICE_NOT_CONNECTED;
    }

    wchar_t service[64]{};
    wchar_t composite_id[MAX_DEVICE_ID_LEN]{};
    ULONG length = sizeof(service);
    if (CM_Get_DevNode_Registry_PropertyW(xusb, CM_DRP_SERVICE, nullptr,
                                          service, &length, 0) != CR_SUCCESS ||
        _wcsicmp(service, L"xusb22") != 0) {
        return ERROR_INVALID_DATA;
    }

    std::swprintf(prefix, std::size(prefix),
                  L"USB\\VID_20BC&PID_%04X\\", static_cast<unsigned>(product));
    if (CM_Get_Device_IDW(composite, composite_id,
                          static_cast<ULONG>(std::size(composite_id)), 0) != CR_SUCCESS ||
        _wcsnicmp(composite_id, prefix, std::wcslen(prefix)) != 0) {
        return ERROR_INVALID_DATA;
    }

    // Prefer clean PnP disable/enable of xusb22 (fast, works across all USB hubs
    // including VIA VL813, and keeps MI_01 HID control interface connected).
    if (restart_xusb_devnode(xusb, xusb_id) == ERROR_SUCCESS) {
        return ERROR_SUCCESS;
    }

    // Fallback to hardware USB port cycle if PnP disable was vetoed.
    return cycle_hub_port_fallback(composite, hub, xusb_id, product);
}

DWORD request_kunpeng_usb_reconnect(const std::wstring& executable_path,
                                    const std::wstring& xusb_id,
                                    std::uint16_t product) noexcept {
    if (is_process_elevated()) {
        return cycle_kunpeng_usb_port(xusb_id, product);
    }

    wchar_t prod_str[16]{};
    std::swprintf(prod_str, std::size(prod_str), L"%u", static_cast<unsigned>(product));
    std::wstring args = L"--cycle-usb ";
    args += prod_str;
    args += L" \"";
    args += xusb_id;
    args += L"\"";

    SHELLEXECUTEINFOW info{};
    info.cbSize = sizeof(info);
    info.fMask = SEE_MASK_NOCLOSEPROCESS | SEE_MASK_NOASYNC;
    info.lpVerb = L"runas";
    info.lpFile = executable_path.c_str();
    info.lpParameters = args.c_str();
    info.nShow = SW_HIDE;
    if (!ShellExecuteExW(&info)) return GetLastError();
    if (!info.hProcess) return ERROR_INVALID_HANDLE;

    WaitForSingleObject(info.hProcess, INFINITE);
    DWORD exit_code = ERROR_GEN_FAILURE;
    GetExitCodeProcess(info.hProcess, &exit_code);
    CloseHandle(info.hProcess);
    return exit_code;
}

} // namespace bsb
