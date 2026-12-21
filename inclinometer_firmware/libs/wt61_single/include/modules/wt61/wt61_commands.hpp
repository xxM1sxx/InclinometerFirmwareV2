#pragma once

#include "app/app_config.hpp"

#include <string>
#include <cstdint>
#include <vector>

namespace platform::serial {
class SerialPort;
}

namespace modules::wt61 {

inline constexpr std::uint8_t kCommandHeader1 = 0xFF;
inline constexpr std::uint8_t kCommandHeader2 = 0xAA;

enum class CommandType {
    Empty,
    Help,
    ZAxisZero,
    AccelerationCalibration,
    HorizontalInstallation,
    VerticalInstallation,
    Quit,
    Unknown
};

struct InteractiveCommand {
    CommandType type = CommandType::Unknown;
    std::string normalizedText;
    bool requestStop = false;
    bool sendsToSensor = false;
    std::uint8_t sensorCommand = 0x00;
    std::string displayName;
};

std::vector<std::uint8_t> buildCommand(std::uint8_t command);
void sendCommand(platform::serial::SerialPort& serialPort, std::uint8_t command);
void applyStartupCommands(platform::serial::SerialPort& serialPort, const app::AppConfig& config);
std::string interactiveCommandHelp();
InteractiveCommand parseInteractiveCommand(const std::string& commandLine);

}  // namespace modules::wt61
