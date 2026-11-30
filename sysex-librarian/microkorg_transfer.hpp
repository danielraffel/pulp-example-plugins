#pragma once

#include "microkorg.hpp"

#include <atomic>
#include <chrono>
#include <optional>
#include <string_view>
#include <vector>

namespace librarian::microkorg {

struct Transfer {
    std::string_view input_id;
    std::string_view output_id;
    Profile profile;
    std::uint8_t channel;
    std::chrono::milliseconds timeout;
    bool payload_only;
};

std::optional<std::vector<std::uint8_t>> backup(const Transfer&, const std::atomic<bool>& cancelled);
int restore(const Transfer&, std::vector<std::uint8_t> frame, const std::atomic<bool>& cancelled);

} // namespace librarian::microkorg
