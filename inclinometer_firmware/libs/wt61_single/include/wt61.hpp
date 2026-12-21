#pragma once

#include "app/app_config.hpp"
#include "modules/wt61/wt61_parser.hpp"
#include "platform/serial/serial_port.hpp"

#include <chrono>
#include <cstdint>
#include <optional>
#include <vector>

namespace wt61 {

using Config = app::AppConfig;
using InstallationMode = app::InstallationMode;
using AccelerationData = modules::wt61::AccelerationData;
using AngularVelocityData = modules::wt61::AngularVelocityData;
using AngleData = modules::wt61::AngleData;

enum class Command {
    ZAxisZero,
    AccelerationCalibration,
    HorizontalInstallation,
    VerticalInstallation
};

enum class Parameter {
    RollDeg,
    PitchDeg,
    YawDeg,
    InclineDeg,
    HeadingDeg,
    TemperatureC,
    AxG,
    AyG,
    AzG,
    WxDegPerSec,
    WyDegPerSec,
    WzDegPerSec
};

struct Sample {
    AccelerationData acceleration;
    AngularVelocityData angularVelocity;
    AngleData angle;
    double inclineDeg = 0.0;
    double headingDeg = 0.0;
    std::chrono::steady_clock::time_point updatedAt{};
};

class Sensor {
public:
    explicit Sensor(Config config = {});
    ~Sensor();

    Sensor(const Sensor&) = delete;
    Sensor& operator=(const Sensor&) = delete;

    void open();
    void close();
    bool isOpen() const noexcept;

    const Config& config() const noexcept;

    std::optional<Sample> readSample();
    std::optional<Sample> latestSample() const;
    std::optional<double> readValue(Parameter parameter);
    std::optional<double> latestValue(Parameter parameter) const;

    std::optional<double> readRollDeg();
    std::optional<double> readPitchDeg();
    std::optional<double> readYawDeg();
    std::optional<double> readInclineDeg();
    std::optional<double> readHeadingDeg();
    std::optional<double> readTemperatureC();
    std::optional<double> readAccelerationXG();
    std::optional<double> readAccelerationYG();
    std::optional<double> readAccelerationZG();
    std::optional<double> readGyroXDegPerSec();
    std::optional<double> readGyroYDegPerSec();
    std::optional<double> readGyroZDegPerSec();

    std::optional<double> latestRollDeg() const;
    std::optional<double> latestPitchDeg() const;
    std::optional<double> latestYawDeg() const;
    std::optional<double> latestInclineDeg() const;
    std::optional<double> latestHeadingDeg() const;
    std::optional<double> latestTemperatureC() const;
    std::optional<double> latestAccelerationXG() const;
    std::optional<double> latestAccelerationYG() const;
    std::optional<double> latestAccelerationZG() const;
    std::optional<double> latestGyroXDegPerSec() const;
    std::optional<double> latestGyroYDegPerSec() const;
    std::optional<double> latestGyroZDegPerSec() const;

    void sendCommand(Command command);
    void zeroZAxis();
    void calibrateAcceleration();
    void setHorizontalInstallation();
    void setVerticalInstallation();

private:
    Config config_;
    platform::serial::SerialPort serialPort_;
    std::vector<std::uint8_t> rollingBuffer_;
    std::optional<AccelerationData> latestAcceleration_;
    std::optional<AngularVelocityData> latestAngularVelocity_;
    std::optional<AngleData> latestAngle_;
    std::optional<Sample> latestSample_;
    // per-frame-type arrival times so a stalled frame type cannot look fresh (FR4)
    std::chrono::steady_clock::time_point accelerationAt_{};
    std::chrono::steady_clock::time_point angularVelocityAt_{};
    std::chrono::steady_clock::time_point angleAt_{};

    void resetState();

    void updateFromFrame(const modules::wt61::Frame& frame);
    std::optional<Sample> makeSampleIfComplete();
    static std::uint8_t commandByte(Command command);
    static double valueFromSample(const Sample& sample, Parameter parameter);
};

}  // namespace wt61
