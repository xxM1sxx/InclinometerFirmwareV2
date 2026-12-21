#include "wt61.hpp"

#include "modules/wt61/wt61_commands.hpp"
#include "modules/wt61/wt61_protocol.hpp"

#include <algorithm>
#include <utility>

namespace wt61 {

Sensor::Sensor(Config config) : config_(std::move(config)) {}

Sensor::~Sensor() {
    close();
}

void Sensor::resetState() {
    rollingBuffer_.clear();
    latestAcceleration_.reset();
    latestAngularVelocity_.reset();
    latestAngle_.reset();
    latestSample_.reset();
}

void Sensor::open() {
    close();  // no stale port/state from a previous session
    serialPort_.openPort(config_.device, config_.baudRate);
    try {
        // TODO: no 'save' command (FF AA 00) on purpose; needs manual WT61 confirmation first.
        modules::wt61::applyStartupCommands(serialPort_, config_);
    } catch (...) {
        close();
        throw;
    }
}

void Sensor::close() {
    serialPort_.closePort();
    resetState();
}

bool Sensor::isOpen() const noexcept {
    return serialPort_.isOpen();
}

const Config& Sensor::config() const noexcept {
    return config_;
}

std::optional<Sample> Sensor::readSample() {
    const auto chunk = serialPort_.readSome(config_.chunkSize, config_.timeoutMs);
    if (chunk.empty()) {
        return std::nullopt;
    }

    rollingBuffer_.insert(rollingBuffer_.end(), chunk.begin(), chunk.end());
    const auto frames = modules::wt61::extractValidFrames(rollingBuffer_);

    std::optional<Sample> newestSample;
    for (const auto& frame : frames) {
        updateFromFrame(frame);
        const auto sample = makeSampleIfComplete();
        if (sample.has_value()) {
            newestSample = sample;
        }
    }

    return newestSample;
}

std::optional<Sample> Sensor::latestSample() const {
    return latestSample_;
}

std::optional<double> Sensor::readValue(Parameter parameter) {
    const auto sample = readSample();
    if (!sample.has_value()) {
        return std::nullopt;
    }

    return valueFromSample(*sample, parameter);
}

std::optional<double> Sensor::latestValue(Parameter parameter) const {
    if (!latestSample_.has_value()) {
        return std::nullopt;
    }

    return valueFromSample(*latestSample_, parameter);
}

std::optional<double> Sensor::readRollDeg() {
    return readValue(Parameter::RollDeg);
}

std::optional<double> Sensor::readPitchDeg() {
    return readValue(Parameter::PitchDeg);
}

std::optional<double> Sensor::readYawDeg() {
    return readValue(Parameter::YawDeg);
}

std::optional<double> Sensor::readInclineDeg() {
    return readValue(Parameter::InclineDeg);
}

std::optional<double> Sensor::readHeadingDeg() {
    return readValue(Parameter::HeadingDeg);
}

std::optional<double> Sensor::readTemperatureC() {
    return readValue(Parameter::TemperatureC);
}

std::optional<double> Sensor::readAccelerationXG() {
    return readValue(Parameter::AxG);
}

std::optional<double> Sensor::readAccelerationYG() {
    return readValue(Parameter::AyG);
}

std::optional<double> Sensor::readAccelerationZG() {
    return readValue(Parameter::AzG);
}

std::optional<double> Sensor::readGyroXDegPerSec() {
    return readValue(Parameter::WxDegPerSec);
}

std::optional<double> Sensor::readGyroYDegPerSec() {
    return readValue(Parameter::WyDegPerSec);
}

std::optional<double> Sensor::readGyroZDegPerSec() {
    return readValue(Parameter::WzDegPerSec);
}

std::optional<double> Sensor::latestRollDeg() const {
    return latestValue(Parameter::RollDeg);
}

std::optional<double> Sensor::latestPitchDeg() const {
    return latestValue(Parameter::PitchDeg);
}

std::optional<double> Sensor::latestYawDeg() const {
    return latestValue(Parameter::YawDeg);
}

std::optional<double> Sensor::latestInclineDeg() const {
    return latestValue(Parameter::InclineDeg);
}

std::optional<double> Sensor::latestHeadingDeg() const {
    return latestValue(Parameter::HeadingDeg);
}

std::optional<double> Sensor::latestTemperatureC() const {
    return latestValue(Parameter::TemperatureC);
}

std::optional<double> Sensor::latestAccelerationXG() const {
    return latestValue(Parameter::AxG);
}

std::optional<double> Sensor::latestAccelerationYG() const {
    return latestValue(Parameter::AyG);
}

std::optional<double> Sensor::latestAccelerationZG() const {
    return latestValue(Parameter::AzG);
}

std::optional<double> Sensor::latestGyroXDegPerSec() const {
    return latestValue(Parameter::WxDegPerSec);
}

std::optional<double> Sensor::latestGyroYDegPerSec() const {
    return latestValue(Parameter::WyDegPerSec);
}

std::optional<double> Sensor::latestGyroZDegPerSec() const {
    return latestValue(Parameter::WzDegPerSec);
}

void Sensor::sendCommand(Command command) {
    modules::wt61::sendCommand(serialPort_, commandByte(command));
}

void Sensor::zeroZAxis() {
    sendCommand(Command::ZAxisZero);
}

void Sensor::calibrateAcceleration() {
    sendCommand(Command::AccelerationCalibration);
}

void Sensor::setHorizontalInstallation() {
    sendCommand(Command::HorizontalInstallation);
}

void Sensor::setVerticalInstallation() {
    sendCommand(Command::VerticalInstallation);
}

void Sensor::updateFromFrame(const modules::wt61::Frame& frame) {
    switch (frame.type()) {
        case 0x51:
            latestAcceleration_ = modules::wt61::parseAccelerationFrame(frame);
            accelerationAt_ = std::chrono::steady_clock::now();
            break;
        case 0x52:
            latestAngularVelocity_ = modules::wt61::parseAngularVelocityFrame(frame);
            angularVelocityAt_ = std::chrono::steady_clock::now();
            break;
        case 0x53:
            latestAngle_ = modules::wt61::parseAngleFrame(frame);
            angleAt_ = std::chrono::steady_clock::now();
            break;
        default:
            break;
    }
}

std::optional<Sample> Sensor::makeSampleIfComplete() {
    if (!latestAcceleration_.has_value() ||
        !latestAngularVelocity_.has_value() ||
        !latestAngle_.has_value()) {
        return std::nullopt;
    }

    Sample sample;
    sample.acceleration = *latestAcceleration_;
    sample.angularVelocity = *latestAngularVelocity_;
    sample.angle = *latestAngle_;
    sample.inclineDeg = modules::wt61::calculateInclineDeg(sample.angle);
    sample.headingDeg = modules::wt61::calculateCompassHeadingDeg(sample.angle);
    // oldest of the three: the sample is only as fresh as its stalest frame type
    sample.updatedAt = std::min({accelerationAt_, angularVelocityAt_, angleAt_});
    latestSample_ = sample;

    return sample;
}

std::uint8_t Sensor::commandByte(Command command) {
    switch (command) {
        case Command::ZAxisZero:
            return 0x52;
        case Command::AccelerationCalibration:
            return 0x67;
        case Command::HorizontalInstallation:
            return 0x65;
        case Command::VerticalInstallation:
            return 0x66;
        default:
            return 0x00;
    }
}

double Sensor::valueFromSample(const Sample& sample, Parameter parameter) {
    switch (parameter) {
        case Parameter::RollDeg:
            return sample.angle.rollDeg;
        case Parameter::PitchDeg:
            return sample.angle.pitchDeg;
        case Parameter::YawDeg:
            return sample.angle.yawDeg;
        case Parameter::InclineDeg:
            return sample.inclineDeg;
        case Parameter::HeadingDeg:
            return sample.headingDeg;
        case Parameter::TemperatureC:
            return sample.acceleration.temperatureC;
        case Parameter::AxG:
            return sample.acceleration.axG;
        case Parameter::AyG:
            return sample.acceleration.ayG;
        case Parameter::AzG:
            return sample.acceleration.azG;
        case Parameter::WxDegPerSec:
            return sample.angularVelocity.wxDegPerSec;
        case Parameter::WyDegPerSec:
            return sample.angularVelocity.wyDegPerSec;
        case Parameter::WzDegPerSec:
            return sample.angularVelocity.wzDegPerSec;
        default:
            return 0.0;
    }
}

}  // namespace wt61
