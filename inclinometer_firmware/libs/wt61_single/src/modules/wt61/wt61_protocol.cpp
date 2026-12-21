#include "modules/wt61/wt61_protocol.hpp"

#include <algorithm>

namespace modules::wt61 {

uint8_t Frame::type() const noexcept {
    return bytes[1];
}

uint8_t Frame::checksum() const noexcept {
    uint16_t sum = 0;
    for (std::size_t i = 0; i < kFrameSize - 1; ++i) {
        sum += bytes[i];
    }
    return static_cast<uint8_t>(sum & 0xFF);
}

bool Frame::checksumValid() const noexcept {
    return checksum() == bytes[kFrameSize - 1];
}

bool isKnownPacketType(uint8_t type) noexcept {
    switch (type) {
        case 0x50:
        case 0x51:
        case 0x52:
        case 0x53:
        case 0x54:
        case 0x55:
        case 0x56:
        case 0x57:
        case 0x58:
        case 0x59:
        case 0x5A:
            return true;
        default:
            return false;
    }
}

std::string packetTypeName(uint8_t type) {
    switch (type) {
        case 0x50: return "RTC";
        case 0x51: return "Acceleration";
        case 0x52: return "AngularVelocity";
        case 0x53: return "Angle";
        case 0x54: return "Magnetometer";
        case 0x55: return "PortStatus";
        case 0x56: return "Altimeter";
        case 0x57: return "GPSCoordinates";
        case 0x58: return "GPSGroundSpeed";
        case 0x59: return "Quaternion";
        case 0x5A: return "GPSAccuracy";
        default:   return "Unknown";
    }
}

std::vector<Frame> extractValidFrames(std::vector<uint8_t>& buffer) {
    std::vector<Frame> frames;
    std::size_t cursor = 0;

    while (buffer.size() >= cursor + kFrameSize) {
        if (buffer[cursor] != kFrameHeader) {
            ++cursor;
            continue;
        }

        if (!isKnownPacketType(buffer[cursor + 1])) {
            ++cursor;
            continue;
        }

        Frame frame;
        std::copy_n(buffer.begin() + static_cast<std::ptrdiff_t>(cursor),
                    kFrameSize,
                    frame.bytes.begin());

        if (frame.checksumValid()) {
            frames.push_back(frame);
            cursor += kFrameSize;
            continue;
        }

        ++cursor;
    }

    if (cursor > 0) {
        buffer.erase(buffer.begin(), buffer.begin() + static_cast<std::ptrdiff_t>(cursor));
    }

    return frames;
}

}  // namespace modules::wt61
