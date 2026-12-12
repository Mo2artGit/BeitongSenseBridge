#include "hidhide.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <winioctl.h>
#include <setupapi.h>
#include <cfgmgr32.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cwchar>

namespace bsb {
namespace {

constexpr DWORD hidhide_ioctl(unsigned index) noexcept {
    return CTL_CODE(32769, 2048 + index, METHOD_BUFFERED, FILE_READ_DATA);
}

struct DriverHandle {
    HANDLE value = CreateFileW(
        L"\\\\.\\HidHide",
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    ~DriverHandle() {
        if (value != INVALID_HANDLE_VALUE) CloseHandle(value);
    }
};

bool read_flag(HANDLE driver, unsigned index, BYTE& flag) noexcept {
    DWORD bytes = 0;
    return DeviceIoControl(driver, hidhide_ioctl(index), nullptr, 0,
                           &flag, 1, &bytes, nullptr) && bytes == 1;
}

bool write_flag(HANDLE driver, unsigned index, BYTE flag) noexcept {
    DWORD bytes = 0;
    return DeviceIoControl(driver, hidhide_ioctl(index), &flag, 1,
                           nullptr, 0, &bytes, nullptr) != 0;
}

bool read_list(HANDLE driver, unsigned index, std::vector<std::wstring>& list) {
    list.clear();
    DWORD size = 0;
    if (!DeviceIoControl(driver, hidhide_ioctl(index), nullptr, 0, nullptr, 0, &size, nullptr) ||
        size == 0 || size > 1024 * 1024 || (size % sizeof(wchar_t)) != 0) {
        return false;
    }
    std::vector<wchar_t> buf(size / sizeof(wchar_t) + 1, 0);
    DWORD bytes = 0;
    if (!DeviceIoControl(driver, hidhide_ioctl(index), nullptr, 0,
                         buf.data(), size, &bytes, nullptr) ||
        bytes > size || (bytes % sizeof(wchar_t)) != 0) {
        return false;
    }
    for (const wchar_t* p = buf.data(); *p; p += std::wcslen(p) + 1) {
        list.emplace_back(p);
    }
    return true;
}

bool write_list(HANDLE driver, unsigned index, const std::vector<std::wstring>& list) {
    std::vector<wchar_t> buf;
    for (const auto& item : list) {
        buf.insert(buf.end(), item.begin(), item.end());
        buf.push_back(L'\0');
    }
    if (buf.empty()) buf.push_back(L'\0');
    buf.push_back(L'\0');
    DWORD bytes = 0;
    return DeviceIoControl(driver, hidhide_ioctl(index), buf.data(),
                           static_cast<DWORD>(buf.size() * sizeof(wchar_t)),
                           nullptr, 0, &bytes, nullptr) != 0;
}

bool contains_ci(const std::vector<std::wstring>& list, const std::wstring& value) noexcept {
    return std::any_of(list.begin(), list.end(), [&](const std::wstring& item) {
        return _wcsicmp(item.c_str(), value.c_str()) == 0;
    });
}

} // namespace

bool is_hidhide_installed() noexcept {
    // Verify the HidHide control device actually exists (ERROR_FILE_NOT_FOUND means
    // uninstalled or pending reboot; ERROR_ACCESS_DENIED/SHARING_VIOLATION means installed).
    HANDLE h = CreateFileW(
        L"\\\\.\\HidHide",
        GENERIC_READ,
        FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
        nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h != INVALID_HANDLE_VALUE) {
        CloseHandle(h);
        return true;
    }
    const DWORD err = GetLastError();
    return err != ERROR_FILE_NOT_FOUND && err != ERROR_PATH_NOT_FOUND;
}

std::vector<std::wstring> find_kunpeng_gamepad_nodes(
    const std::string& control_path, std::uint16_t product) {
    const HDEVINFO set = SetupDiCreateDeviceInfoList(nullptr, nullptr);
    if (set == INVALID_HANDLE_VALUE) return {};

    SP_DEVICE_INTERFACE_DATA iface{};
    iface.cbSize = sizeof(iface);
    SP_DEVINFO_DATA control{};
    control.cbSize = sizeof(control);
    DWORD required = 0;
    bool resolved = false;

    if (SetupDiOpenDeviceInterfaceA(set, control_path.c_str(), 0, &iface)) {
        SetupDiGetDeviceInterfaceDetailA(set, &iface, nullptr, 0, &required, nullptr);
        if (required >= sizeof(SP_DEVICE_INTERFACE_DETAIL_DATA_A)) {
            std::vector<char> storage(required);
            auto* detail = reinterpret_cast<SP_DEVICE_INTERFACE_DETAIL_DATA_A*>(storage.data());
            detail->cbSize = sizeof(*detail);
            resolved = SetupDiGetDeviceInterfaceDetailA(
                set, &iface, detail, required, nullptr, &control) != 0;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
    if (!resolved) return {};

    wchar_t xusb_prefix[48]{};
    std::swprintf(xusb_prefix, std::size(xusb_prefix),
                  L"USB\\VID_20BC&PID_%04X&MI_00\\", static_cast<unsigned>(product));

    const auto read_id = [](DEVINST node) -> std::wstring {
        wchar_t id[MAX_DEVICE_ID_LEN]{};
        if (CM_Get_Device_IDW(node, id, static_cast<ULONG>(std::size(id)), 0) == CR_SUCCESS) {
            return std::wstring(id);
        }
        return {};
    };

    DEVINST usb_iface = 0;
    DEVINST composite = 0;
    DEVINST sibling = 0;
    if (CM_Get_Parent(&usb_iface, control.DevInst, 0) != CR_SUCCESS ||
        CM_Get_Parent(&composite, usb_iface, 0) != CR_SUCCESS ||
        CM_Get_Child(&sibling, composite, 0) != CR_SUCCESS) {
        return {};
    }

    do {
        auto id = read_id(sibling);
        wchar_t service[32]{};
        ULONG bytes = sizeof(service);
        if (_wcsnicmp(id.c_str(), xusb_prefix, std::wcslen(xusb_prefix)) != 0 ||
            CM_Get_DevNode_Registry_PropertyW(sibling, CM_DRP_SERVICE, nullptr,
                                              service, &bytes, 0) != CR_SUCCESS ||
            _wcsicmp(service, L"xusb22") != 0) {
            continue;
        }

        std::vector<std::wstring> nodes;
        nodes.push_back(std::move(id));

        DEVINST child = 0;
        if (CM_Get_Child(&child, sibling, 0) == CR_SUCCESS) {
            do {
                auto cid = read_id(child);
                if (!cid.empty()) nodes.push_back(std::move(cid));
                DEVINST col = 0;
                if (CM_Get_Child(&col, child, 0) == CR_SUCCESS) {
                    do {
                        auto col_id = read_id(col);
                        if (!col_id.empty()) nodes.push_back(std::move(col_id));
                    } while (CM_Get_Sibling(&col, col, 0) == CR_SUCCESS);
                }
            } while (CM_Get_Sibling(&child, child, 0) == CR_SUCCESS);
        }
        return nodes;
    } while (CM_Get_Sibling(&sibling, sibling, 0) == CR_SUCCESS);

    return {};
}

bool HidHideIsolation::restore_on(void* raw_driver) noexcept {
    HANDLE driver = static_cast<HANDLE>(raw_driver);
    if (!added_targets_.empty() || enabled_cloak_) {
        std::vector<std::wstring> devices;
        if (!read_list(driver, 2, devices)) return false;
        devices.erase(
            std::remove_if(devices.begin(), devices.end(), [&](const std::wstring& item) {
                return contains_ci(added_targets_, item);
            }),
            devices.end());
        if (!added_targets_.empty() && !write_list(driver, 3, devices)) return false;
        added_targets_.clear();
        if (enabled_cloak_ && devices.empty() && !write_flag(driver, 5, 0)) return false;
        enabled_cloak_ = false;
    }
    if (added_application_) {
        std::vector<std::wstring> apps;
        if (!read_list(driver, 0, apps)) return false;
        apps.erase(
            std::remove_if(apps.begin(), apps.end(), [&](const std::wstring& item) {
                return _wcsicmp(item.c_str(), application_.c_str()) == 0;
            }),
            apps.end());
        if (!write_list(driver, 1, apps)) return false;
        added_application_ = false;
    }
    return true;
}

bool HidHideIsolation::activate(const std::wstring& executable_path,
                                const std::vector<std::wstring>& targets,
                                std::string& error) {
    DriverHandle driver;
    if (driver.value == INVALID_HANDLE_VALUE) {
        const DWORD err = GetLastError();
        if (err == ERROR_FILE_NOT_FOUND || err == ERROR_PATH_NOT_FOUND) {
            error = "HidHide driver is not installed.";
        } else {
            char buf[96];
            std::snprintf(buf, sizeof(buf),
                          "HidHide control handle unavailable (Win32 error %lu). Close HidHide Client if open.",
                          static_cast<unsigned long>(err));
            error = buf;
        }
        return false;
    }

    application_.clear();
    {
        HANDLE f = CreateFileW(executable_path.c_str(), 0,
                               FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                               nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (f != INVALID_HANDLE_VALUE) {
            std::array<wchar_t, 2048> nt_path{};
            const DWORD n = GetFinalPathNameByHandleW(
                f, nt_path.data(), static_cast<DWORD>(nt_path.size()), VOLUME_NAME_NT);
            CloseHandle(f);
            if (n > 0 && n < nt_path.size()) {
                application_.assign(nt_path.data(), n);
            }
        }
    }
    if (application_.empty()) {
        std::array<wchar_t, 1024> dos_device{};
        if (executable_path.size() < 3 || executable_path[1] != L':' ||
            !QueryDosDeviceW(executable_path.substr(0, 2).c_str(),
                             dos_device.data(), static_cast<DWORD>(dos_device.size()))) {
            error = "Cannot resolve executable NT device path for HidHide.";
            return false;
        }
        application_ = std::wstring(dos_device.data()) + executable_path.substr(2);
    }

    BYTE active = 0;
    BYTE inverse = 0;
    std::vector<std::wstring> apps;
    std::vector<std::wstring> devices;
    if (!read_flag(driver.value, 4, active) || !read_flag(driver.value, 6, inverse) ||
        !read_list(driver.value, 0, apps) || !read_list(driver.value, 2, devices)) {
        error = "Cannot read HidHide configuration.";
        return false;
    }

    if (inverse) {
        error = "HidHide is in inverse-cloaking mode, which is incompatible with auto-isolation.";
        return false;
    }

    if (!contains_ci(apps, application_)) {
        apps.push_back(application_);
        if (!write_list(driver.value, 1, apps)) {
            error = "Cannot whitelist BeitongSenseBridge in HidHide.";
            return false;
        }
        added_application_ = true;
    }

    std::vector<std::wstring> newly_added;
    for (const auto& target : targets) {
        if (contains_ci(devices, target)) continue;
        devices.push_back(target);
        newly_added.push_back(target);
    }
    if (!newly_added.empty()) {
        if (!write_list(driver.value, 3, devices)) {
            restore_on(driver.value);
            error = "Cannot add Kunpeng gamepad nodes to HidHide.";
            return false;
        }
        added_targets_.insert(added_targets_.end(), newly_added.begin(), newly_added.end());
    }

    if (!active) {
        if (!write_flag(driver.value, 5, 1)) {
            restore_on(driver.value);
            error = "Cannot enable HidHide cloaking.";
            return false;
        }
        enabled_cloak_ = true;
    }

    error.clear();
    return true;
}

bool HidHideIsolation::restore() noexcept {
    if (!added_application_ && added_targets_.empty() && !enabled_cloak_) {
        return true;
    }
    for (unsigned attempt = 0; attempt < 6; ++attempt) {
        DriverHandle driver;
        if (driver.value != INVALID_HANDLE_VALUE && restore_on(driver.value)) {
            return true;
        }
        Sleep(100);
    }
    return false;
}

} // namespace bsb
