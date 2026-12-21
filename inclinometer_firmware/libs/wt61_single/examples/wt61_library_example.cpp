#include "wt61.hpp"

#include <algorithm>
#include <chrono>
#include <cctype>
#include <exception>
#include <iomanip>
#include <iostream>
#include <memory>
#include <optional>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include <sys/select.h>
#include <unistd.h>

namespace {

struct SensorEntry {
    std::string name;
    wt61::Config config;
    std::unique_ptr<wt61::Sensor> sensor;
};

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

std::vector<std::string> splitWords(const std::string& line) {
    std::istringstream iss(line);
    std::vector<std::string> words;
    std::string word;
    while (iss >> word) {
        words.push_back(toLower(word));
    }
    return words;
}

void printHelp() {
    std::cout
        << "Command:\n"
        << "  help                 tampilkan bantuan\n"
        << "  quit                 keluar\n"
        << "  all                  tampilkan snapshot terakhir semua sensor\n"
        << "  z [idx|all]          kirim zero Z-axis / yaw\n"
        << "  acc [idx|all]        kirim kalibrasi acceleration\n"
        << "  h [idx|all]          set horizontal installation\n"
        << "  v [idx|all]          set vertical installation\n"
        << "\n"
        << "Contoh:\n"
        << "  z                   command ke sensor 0\n"
        << "  acc 1               command ke sensor 1\n"
        << "  h all               command ke semua sensor\n"
        << '\n';
}

void printSample(const SensorEntry& entry, const wt61::Sample& sample) {
    std::cout << std::fixed << std::setprecision(3)
              << "[" << entry.name << "] "
              << "roll=" << sample.angle.rollDeg << " deg "
              << "pitch=" << sample.angle.pitchDeg << " deg "
              << "yaw=" << sample.angle.yawDeg << " deg "
              << "incline=" << sample.inclineDeg << " deg "
              << "heading=" << sample.headingDeg << " deg "
              << "temp=" << sample.acceleration.temperatureC << " C "
              << "accel=(" << sample.acceleration.axG << ", "
              << sample.acceleration.ayG << ", "
              << sample.acceleration.azG << ") g "
              << "gyro=(" << sample.angularVelocity.wxDegPerSec << ", "
              << sample.angularVelocity.wyDegPerSec << ", "
              << sample.angularVelocity.wzDegPerSec << ") deg/s"
              << '\n';
}

bool stdinHasLine() {
    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(STDIN_FILENO, &readSet);

    timeval timeout{};
    timeout.tv_sec = 0;
    timeout.tv_usec = 0;

    const int ready = ::select(STDIN_FILENO + 1, &readSet, nullptr, nullptr, &timeout);
    return ready > 0 && FD_ISSET(STDIN_FILENO, &readSet);
}

std::vector<std::size_t> targetSensors(const std::vector<SensorEntry>& sensors,
                                       const std::vector<std::string>& words) {
    if (words.size() < 2 || words[1] == "0") {
        return {0};
    }

    if (words[1] == "all") {
        std::vector<std::size_t> targets;
        for (std::size_t i = 0; i < sensors.size(); ++i) {
            targets.push_back(i);
        }
        return targets;
    }

    try {
        const std::size_t target = static_cast<std::size_t>(std::stoul(words[1]));
        if (target < sensors.size()) {
            return {target};
        }
    } catch (...) {
    }

    std::cout << "Target sensor tidak valid. Pakai index 0.." << sensors.size() - 1
              << " atau all.\n";
    return {};
}

void sendCommandToTargets(std::vector<SensorEntry>& sensors,
                          const std::vector<std::string>& words,
                          wt61::Command command,
                          const std::string& label) {
    const auto targets = targetSensors(sensors, words);
    for (std::size_t target : targets) {
        sensors[target].sensor->sendCommand(command);
        std::cout << "Command " << label << " dikirim ke " << sensors[target].name << '\n';
    }
}

bool handleCommand(std::vector<SensorEntry>& sensors, const std::string& line) {
    const std::vector<std::string> words = splitWords(trim(line));
    if (words.empty()) {
        return true;
    }

    const std::string& command = words[0];

    if (command == "help" || command == "?") {
        printHelp();
        return true;
    }

    if (command == "quit" || command == "exit") {
        return false;
    }

    if (command == "all") {
        for (const auto& entry : sensors) {
            const auto sample = entry.sensor->latestSample();
            if (sample.has_value()) {
                printSample(entry, *sample);
            } else {
                std::cout << "[" << entry.name << "] belum ada sample lengkap\n";
            }
        }
        return true;
    }

    if (command == "z" || command == "zero" || command == "zeroz") {
        sendCommandToTargets(sensors, words, wt61::Command::ZAxisZero, "zero Z-axis");
        return true;
    }

    if (command == "acc" || command == "acccal" || command == "calacc") {
        sendCommandToTargets(sensors, words, wt61::Command::AccelerationCalibration, "acceleration calibration");
        return true;
    }

    if (command == "h" || command == "horizontal") {
        sendCommandToTargets(sensors, words, wt61::Command::HorizontalInstallation, "horizontal installation");
        return true;
    }

    if (command == "v" || command == "vertical") {
        sendCommandToTargets(sensors, words, wt61::Command::VerticalInstallation, "vertical installation");
        return true;
    }

    std::cout << "Command tidak dikenal. Ketik help.\n";
    return true;
}

std::vector<SensorEntry> createSensors(int argc, char* argv[]) {
    std::vector<SensorEntry> sensors;

    if (argc <= 1) {
        wt61::Config config;
        config.device = "/dev/ttyUSB0";
        sensors.push_back({"sensor0", config, nullptr});
        return sensors;
    }

    for (int i = 1; i < argc; ++i) {
        wt61::Config config;
        config.device = argv[i];
        sensors.push_back({"sensor" + std::to_string(i - 1), config, nullptr});
    }

    return sensors;
}

}  // namespace

int main(int argc, char* argv[]) {
    std::vector<SensorEntry> sensors = createSensors(argc, argv);

    try {
        for (auto& entry : sensors) {
            entry.config.baudRate = 9600;
            entry.config.chunkSize = 32;
            entry.config.timeoutMs = 50;
            entry.sensor = std::make_unique<wt61::Sensor>(entry.config);
            entry.sensor->open();
            std::cout << entry.name << " opened: " << entry.config.device << '\n';
        }

        std::cout << "\nWT61 example aktif. Ketik help untuk daftar command.\n\n";
        printHelp();

        auto lastPrint = std::chrono::steady_clock::now();
        bool running = true;

        while (running) {
            for (auto& entry : sensors) {
                entry.sensor->readSample();
            }

            const auto now = std::chrono::steady_clock::now();
            const auto elapsedMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - lastPrint).count();

            if (elapsedMs >= 1000) {
                for (const auto& entry : sensors) {
                    const auto sample = entry.sensor->latestSample();
                    if (sample.has_value()) {
                        printSample(entry, *sample);
                    }
                }
                lastPrint = now;
            }

            if (stdinHasLine()) {
                std::string line;
                if (std::getline(std::cin, line)) {
                    running = handleCommand(sensors, line);
                } else {
                    running = false;
                }
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
    } catch (const std::exception& ex) {
        std::cerr << "ERROR: " << ex.what() << '\n';
        return 1;
    }

    return 0;
}
