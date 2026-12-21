#include "modules/wt61/wt61_commands.hpp"

#include "platform/serial/serial_port.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <sstream>
#include <thread>

namespace modules::wt61 {
namespace {

std::string trim(const std::string& text) {
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }

    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }

    return text.substr(begin, end - begin);
}

std::string toLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

}  // namespace

std::vector<std::uint8_t> buildCommand(std::uint8_t command) {
    return {kCommandHeader1, kCommandHeader2, command};
}

void sendCommand(platform::serial::SerialPort& serialPort, std::uint8_t command) {
    serialPort.writeBytes(buildCommand(command));
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void applyStartupCommands(platform::serial::SerialPort& serialPort, const app::AppConfig& config) {
    if (config.sendZAxisZeroOnStart) {
        sendCommand(serialPort, 0x52);
    }

    if (config.sendAccelerationCalibrationOnStart) {
        sendCommand(serialPort, 0x67);
    }

    switch (config.installationMode) {
        case app::InstallationMode::Horizontal:
            sendCommand(serialPort, 0x65);
            break;
        case app::InstallationMode::Vertical:
            sendCommand(serialPort, 0x66);
            break;
        case app::InstallationMode::None:
        default:
            break;
    }
}

std::string interactiveCommandHelp() {
    std::ostringstream oss;
    oss << "Perintah keyboard: "
        << "help, z, acc, horizontal, vertical, quit";
    return oss.str();
}

InteractiveCommand parseInteractiveCommand(const std::string& commandLine) {
    const std::string command = toLower(trim(commandLine));
    InteractiveCommand parsed;
    parsed.normalizedText = command;

    if (command.empty()) {
        parsed.type = CommandType::Empty;
        return parsed;
    }

    if (command == "help" || command == "?") {
        parsed.type = CommandType::Help;
        parsed.displayName = "help";
        return parsed;
    }

    if (command == "z" || command == "zero" || command == "zeroz") {
        parsed.type = CommandType::ZAxisZero;
        parsed.sendsToSensor = true;
        parsed.sensorCommand = 0x52;
        parsed.displayName = "Z-axis zero";
        return parsed;
    }

    if (command == "acc" || command == "acccal" || command == "calacc") {
        parsed.type = CommandType::AccelerationCalibration;
        parsed.sendsToSensor = true;
        parsed.sensorCommand = 0x67;
        parsed.displayName = "acceleration calibration";
        return parsed;
    }

    if (command == "horizontal" || command == "h") {
        parsed.type = CommandType::HorizontalInstallation;
        parsed.sendsToSensor = true;
        parsed.sensorCommand = 0x65;
        parsed.displayName = "horizontal installation";
        return parsed;
    }

    if (command == "vertical" || command == "v") {
        parsed.type = CommandType::VerticalInstallation;
        parsed.sendsToSensor = true;
        parsed.sensorCommand = 0x66;
        parsed.displayName = "vertical installation";
        return parsed;
    }

    if (command == "quit" || command == "exit") {
        parsed.type = CommandType::Quit;
        parsed.requestStop = true;
        parsed.displayName = "quit";
        return parsed;
    }

    parsed.type = CommandType::Unknown;
    return parsed;
}

}  // namespace modules::wt61
