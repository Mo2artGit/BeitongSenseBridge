#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace bsb {

[[nodiscard]] bool is_hidhide_installed() noexcept;

// Locate the Kunpeng XInput (MI_00 / xusb22) devnode and its child HID nodes
// that belong to the same USB composite parent as control_path.
[[nodiscard]] std::vector<std::wstring> find_kunpeng_gamepad_nodes(
    const std::string& control_path, std::uint16_t product);

class HidHideIsolation {
public:
    HidHideIsolation() = default;
    ~HidHideIsolation() { restore(); }

    HidHideIsolation(const HidHideIsolation&) = delete;
    HidHideIsolation& operator=(const HidHideIsolation&) = delete;

    bool activate(const std::wstring& executable_path,
                  const std::vector<std::wstring>& targets,
                  std::string& error);
    bool restore() noexcept;

private:
    bool restore_on(void* driver) noexcept;

    std::wstring application_;
    std::vector<std::wstring> added_targets_;
    bool added_application_ = false;
    bool enabled_cloak_ = false;
};

} // namespace bsb
