#pragma once

#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace bsb {

// Preserves the user's Windows default audio playback device so attaching the
// virtual DualSense USB Audio interface never steals speaker/headphone output.
class AudioEndpointProtection {
public:
    bool capture() noexcept;
    void protect_after_attach(unsigned timeout_ms = 2000) noexcept;

private:
    std::array<std::wstring, 3> saved_defaults_{};
    std::vector<std::wstring> baseline_ids_;
    bool captured_ = false;
};

} // namespace bsb
