#pragma once

#include <pulp/midi/device.hpp>

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>

namespace librarian::microkorg {

struct Profile {
    std::uint8_t request;
    std::uint8_t dump;
    std::size_t unpacked_size;

    constexpr std::size_t packed_size() const {
        return unpacked_size + (unpacked_size + 6) / 7;
    }
};

inline constexpr Profile edit{0x10, 0x40, 254};
inline constexpr Profile bank{0x1C, 0x4C, 254 * 128};

inline std::optional<Profile> profile(std::string_view name) {
    if (name == "edit")
        return edit;
    if (name == "bank")
        return bank;
    return std::nullopt;
}

inline bool has_header(std::span<const std::uint8_t> frame) {
    return frame.size() >= 6 && frame[0] == 0xF0 && frame[1] == 0x42 &&
           (frame[2] & 0xF0) == 0x30 && frame[3] == 0x58;
}

inline bool valid_dump(std::span<const std::uint8_t> frame, Profile expected) {
    if (frame.size() != expected.packed_size() + 6 || !has_header(frame) ||
        frame[4] != expected.dump || !pulp::midi::is_valid_sysex_message(frame))
        return false;
    const auto remainder = expected.unpacked_size % 7;
    if (remainder == 0)
        return true;
    const auto last_bitmap = frame[5 + 8 * (expected.unpacked_size / 7)];
    return last_bitmap < (1u << remainder);
}

inline std::array<std::uint8_t, 6> dump_request(Profile selected, std::uint8_t channel) {
    return {0xF0, 0x42, static_cast<std::uint8_t>(0x30 | channel), 0x58, selected.request, 0xF7};
}

} // namespace librarian::microkorg
