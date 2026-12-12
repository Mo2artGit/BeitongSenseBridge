#pragma once

#include <cstdint>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <xinput.h>

namespace bsb {

inline constexpr std::uint16_t kBetopVendorId = 0x20BC;
inline constexpr std::uint16_t kKunpengUsagePage = 0x00FF;
inline constexpr std::uint16_t kKunpengUsage = 0x0003;
inline constexpr std::size_t kKunpengReportLen = 64;

[[nodiscard]] bool is_kp70c_product(std::uint16_t pid) noexcept;
[[nodiscard]] bool supports_force_trigger(std::uint16_t pid) noexcept;
[[nodiscard]] const char* kunpeng_model_name(std::uint16_t pid) noexcept;

struct KunpengCandidate {
    std::uint16_t product = 0;
    std::string path;
    const char* transport = "usb";
    const char* access = "unknown";
    bool has_shoulders = false;
};

struct XInputPadIdentity {
    std::uint16_t vendor = 0;
    std::uint16_t product = 0;
};

[[nodiscard]] XInputPadIdentity query_xinput_identity(DWORD slot) noexcept;
[[nodiscard]] std::vector<KunpengCandidate> enumerate_kunpeng_devices();

class KunpengController {
public:
    KunpengController() = default;
    ~KunpengController();

    KunpengController(const KunpengController&) = delete;
    KunpengController& operator=(const KunpengController&) = delete;

    bool open(const std::string& path, std::uint16_t product) noexcept;
    void close() noexcept;

    [[nodiscard]] bool is_open() const noexcept { return handle_ != INVALID_HANDLE_VALUE; }
    [[nodiscard]] std::uint16_t product_id() const noexcept { return product_; }
    [[nodiscard]] bool has_shoulders() const noexcept { return is_kp70c_product(product_); }

    bool send_raw(const std::uint8_t report[kKunpengReportLen]) noexcept;

    // 02 56 <side> <mode> ...
    // side: 0 = left (LT), 1 = right (RT)
    bool trigger_clear(unsigned side) noexcept;
    bool trigger_race(unsigned side, unsigned start, unsigned force) noexcept;
    bool trigger_gun(unsigned side, unsigned start, unsigned force, unsigned frequency) noexcept;
    bool trigger_shot(unsigned side, unsigned start, unsigned force, unsigned range) noexcept;

    // 02 76 01 <4+side> <level>  (KP70C 6D shoulder linear motors)
    bool shoulder_level(unsigned side, std::uint8_t level) noexcept;

    void reset_all() noexcept;

private:
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    std::uint16_t product_ = 0;
    std::size_t output_len_ = kKunpengReportLen;
    std::uint8_t tx_buf_[128]{};
};

} // namespace bsb
