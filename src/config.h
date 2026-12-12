#pragma once

#include <algorithm>
#include <cstdio>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace bsb {

struct AppConfig {
    bool auto_bridge = true;
    bool enable_triggers = true;
    bool enable_grips = true;
    bool enable_shoulders = true;
    bool enable_audio_haptics = true;
    int grip_gain_pct = 80;      // 0..200
    int shoulder_gain_pct = 65;  // 0..100
};

inline std::wstring get_executable_path() {
    wchar_t buf[MAX_PATH * 4]{};
    const DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    if (len == 0 || len >= std::size(buf)) return {};
    return std::wstring(buf, len);
}

inline std::wstring get_config_ini_path() {
    wchar_t appdata[MAX_PATH]{};
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    if (n > 0 && n < MAX_PATH) {
        std::wstring dir(appdata, n);
        dir += L"\\BeitongSenseBridge";
        CreateDirectoryW(dir.c_str(), nullptr);
        return dir + L"\\config.ini";
    }
    auto exe = get_executable_path();
    const auto slash = exe.find_last_of(L"\\/");
    if (slash != std::wstring::npos) exe.resize(slash + 1);
    return exe + L"BeitongSenseBridge.ini";
}

inline AppConfig load_config() {
    AppConfig cfg;
    const auto path = get_config_ini_path();
    const wchar_t* sec = L"Settings";
    cfg.auto_bridge          = GetPrivateProfileIntW(sec, L"AutoBridge", 1, path.c_str()) != 0;
    cfg.enable_triggers      = GetPrivateProfileIntW(sec, L"Triggers", 1, path.c_str()) != 0;
    cfg.enable_grips         = GetPrivateProfileIntW(sec, L"Grips", 1, path.c_str()) != 0;
    cfg.enable_shoulders     = GetPrivateProfileIntW(sec, L"Shoulders", 1, path.c_str()) != 0;
    cfg.enable_audio_haptics = GetPrivateProfileIntW(sec, L"AudioHaptics", 1, path.c_str()) != 0;
    cfg.grip_gain_pct        = std::clamp<int>(GetPrivateProfileIntW(sec, L"GripGain", 80, path.c_str()), 0, 200);
    cfg.shoulder_gain_pct    = std::clamp<int>(GetPrivateProfileIntW(sec, L"ShoulderGain", 65, path.c_str()), 0, 100);
    return cfg;
}

inline void save_config(const AppConfig& cfg) {
    const auto path = get_config_ini_path();
    const wchar_t* sec = L"Settings";
    auto write_int = [&](const wchar_t* key, int val) {
        wchar_t buf[16]{};
        std::swprintf(buf, std::size(buf), L"%d", val);
        WritePrivateProfileStringW(sec, key, buf, path.c_str());
    };
    write_int(L"AutoBridge", cfg.auto_bridge ? 1 : 0);
    write_int(L"Triggers", cfg.enable_triggers ? 1 : 0);
    write_int(L"Grips", cfg.enable_grips ? 1 : 0);
    write_int(L"Shoulders", cfg.enable_shoulders ? 1 : 0);
    write_int(L"AudioHaptics", cfg.enable_audio_haptics ? 1 : 0);
    write_int(L"GripGain", cfg.grip_gain_pct);
    write_int(L"ShoulderGain", cfg.shoulder_gain_pct);
}

inline bool is_autostart_enabled() noexcept {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_READ, &key) != ERROR_SUCCESS) {
        return false;
    }
    DWORD type = 0;
    DWORD size = 0;
    const bool exists = RegQueryValueExW(key, L"BeitongSenseBridge", nullptr, &type, nullptr, &size) == ERROR_SUCCESS &&
                        type == REG_SZ && size > sizeof(wchar_t);
    RegCloseKey(key);
    return exists;
}

inline bool set_autostart_enabled(bool enable) noexcept {
    HKEY key = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER,
                      L"Software\\Microsoft\\Windows\\CurrentVersion\\Run",
                      0, KEY_SET_VALUE, &key) != ERROR_SUCCESS) {
        return false;
    }
    LONG res = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = L"\"";
        cmd += get_executable_path();
        cmd += L"\"";
        res = RegSetValueExW(key, L"BeitongSenseBridge", 0, REG_SZ,
                             reinterpret_cast<const BYTE*>(cmd.c_str()),
                             static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        res = RegDeleteValueW(key, L"BeitongSenseBridge");
        if (res == ERROR_FILE_NOT_FOUND) res = ERROR_SUCCESS;
    }
    RegCloseKey(key);
    return res == ERROR_SUCCESS;
}

} // namespace bsb
