#pragma once

#include <cstdint>

namespace inclinometer {

enum class SensorStatus : std::uint8_t {
    Error = 0,
    Ok = 1
};

enum class ZoneStatus : std::uint8_t {
    Safe = 0,
    Warning = 1,
    Danger = 2
};

struct SensorAngles {
    float pitchDeg = 0.0F;
    float rollDeg = 0.0F;
    float inclineDeg = 0.0F;
    float headingDeg = 0.0F;
    float temperatureC = 0.0F;
};

struct SensorState {
    SensorStatus status = SensorStatus::Error;
    SensorAngles angles;
};

struct MergeConfig {
    float dataSensorFactorContribution = 0.5F;
};

struct ThresholdConfig {
    float pitchDangerDeg = 10.0F;
    float rollDangerDeg = 10.0F;
    float inclineDangerDeg = 10.0F;
    float warningPercent = 80.0F;
};

struct ThresholdTravelingConfig {
    float pitchDangerDeg = 15.0F;
    float rollDangerDeg = 15.0F;
    float inclineDangerDeg = 15.0F;
    float warningPercent = 80.0F;
};

struct ResumeAngles {
    float pitchDeg = 0.0F;
    float rollDeg = 0.0F;
    float inclineDeg = 0.0F;
    float headingDeg = 0.0F;
    float temperatureC = 0.0F;
};

struct ZoneResume {
    ZoneStatus pitch = ZoneStatus::Safe;
    ZoneStatus roll = ZoneStatus::Safe;
    ZoneStatus incline = ZoneStatus::Safe;
    ZoneStatus event = ZoneStatus::Safe;
};

bool isOk(SensorStatus status);

float calculateDataSensor(SensorStatus statusSensor1,
                          float dataSensor1,
                          SensorStatus statusSensor2,
                          float dataSensor2,
                          float normalFactor);

ResumeAngles calculateResumeAngles(const SensorState& sensor1,
                                   const SensorState& sensor2,
                                   const MergeConfig& config);

ZoneStatus determineResumeZone(float dataSensor,
                               float thresholdDanger,
                               float thresholdWarningPercent);

ZoneStatus detectDangerZone(ZoneStatus pitchZone,
                            ZoneStatus rollZone,
                            ZoneStatus inclineZone);

ZoneResume evaluateResumeZones(const ResumeAngles& resume,
                               const ThresholdConfig& threshold);

const char* toString(SensorStatus status);
const char* toString(ZoneStatus status);

}  // namespace inclinometer
