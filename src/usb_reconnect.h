#pragma once

#include <cstdint>
#include <string>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

namespace bsb {

[[nodiscard]] bool is_process_elevated() noexcept;

// Cycles ONLY the exact verified Beitong composite USB port corresponding to xusb_id.
// Requires Administrator privileges.
[[nodiscard]] DWORD cycle_kunpeng_usb_port(const std::wstring& xusb_id, std::uint16_t product) noexcept;

// If already elevated, calls cycle_kunpeng_usb_port directly; otherwise spawns
// `executable_path --cycle-usb <product> "<xusb_id>"` via ShellExecuteExW("runas").
[[nodiscard]] DWORD request_kunpeng_usb_reconnect(const std::wstring& executable_path,
                                                  const std::wstring& xusb_id,
                                                  std::uint16_t product) noexcept;

} // namespace bsb
