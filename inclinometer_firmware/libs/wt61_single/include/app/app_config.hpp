#pragma once

#include <cstddef>
#include <string>

namespace app {

enum class InstallationMode {
    None,
    Horizontal,
    Vertical
};

struct AppConfig {
    std::string device = "/dev/ttyUSB0";
    int baudRate = 9600;
    std::size_t chunkSize = 32;
    int timeoutMs = 100;
    int outputIntervalMs = 1000;
    bool sendZAxisZeroOnStart = false;
    bool sendAccelerationCalibrationOnStart = false;
    InstallationMode installationMode = InstallationMode::None;
    bool printHex = false;
    bool printBinary = false;
    bool printAscii = false;
    bool printFrameRaw = false;
    bool printParsed = true;
    std::size_t maxChunks = 0;
};

}  // namespace app
