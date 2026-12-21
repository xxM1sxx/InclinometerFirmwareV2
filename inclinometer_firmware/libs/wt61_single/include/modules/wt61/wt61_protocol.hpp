#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace modules::wt61 {

inline constexpr uint8_t kFrameHeader = 0x55;
inline constexpr std::size_t kFrameSize = 11;

struct Frame {
    std::array<uint8_t, kFrameSize> bytes{};

    uint8_t type() const noexcept;
    uint8_t checksum() const noexcept;
    bool checksumValid() const noexcept;
};

bool isKnownPacketType(uint8_t type) noexcept;
std::string packetTypeName(uint8_t type);
std::vector<Frame> extractValidFrames(std::vector<uint8_t>& buffer);

}  // namespace modules::wt61
