#pragma once

#include "modules/wt61/wt61_protocol.hpp"

#include <cstdint>
#include <string>

namespace modules::wt61 {

struct AccelerationData {
    double axG = 0.0;
    double ayG = 0.0;
    double azG = 0.0;
    double temperatureC = 0.0;
};

struct AngularVelocityData {
    double wxDegPerSec = 0.0;
    double wyDegPerSec = 0.0;
    double wzDegPerSec = 0.0;
    double auxiliaryValue = 0.0;
};

struct AngleData {
    double rollDeg = 0.0;
    double pitchDeg = 0.0;
    double yawDeg = 0.0;
    std::uint16_t version = 0;
};

AccelerationData parseAccelerationFrame(const Frame& frame);
AngularVelocityData parseAngularVelocityFrame(const Frame& frame);
AngleData parseAngleFrame(const Frame& frame);
double calculateInclineDeg(const AngleData& data);
double calculateCompassHeadingDeg(const AngleData& data);
std::string describeFrame(const Frame& frame);
std::string describeSelectedData(const AngleData& angleData,
                                 const AccelerationData& accelerationData,
                                 const AngularVelocityData& angularVelocityData);

}  // namespace modules::wt61
