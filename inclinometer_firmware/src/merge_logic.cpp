#include "inclinometer/merge_logic.hpp"

#include <cmath>
#include <mutex>

namespace inclinometer {

bool isOk(SensorStatus status) {
    return status == SensorStatus::Ok;
}

namespace {

// Merge one channel; false = no usable sensor (caller holds last good value).
bool mergeChannel(SensorStatus st1, float d1, SensorStatus st2, float d2,
                  float factor, bool circular, float& out) {
    // A non-finite value counts as a failed sensor.
    const bool ok1 = isOk(st1) && std::isfinite(d1);
    const bool ok2 = isOk(st2) && std::isfinite(d2);
    if (!ok1 && !ok2) {
        return false;
    }
    float w1 = 1.0F;
    float w2 = 0.0F;
    if (ok1 && ok2) {
        w1 = std::isfinite(factor) ? std::fmin(std::fmax(factor, 0.0F), 1.0F) : 0.5F;
        w2 = 1.0F - w1;
    } else if (!ok1) {
        w1 = 0.0F;
        w2 = 1.0F;
    }
    if (!circular) {
        out = (w1 * (ok1 ? d1 : 0.0F)) + (w2 * (ok2 ? d2 : 0.0F));
        return true;
    }
    // Average on the circle so 359 and 1 give 0, not 180.
    constexpr float kDeg2Rad = 3.14159265358979F / 180.0F;
    const float x = (w1 * (ok1 ? std::cos(d1 * kDeg2Rad) : 0.0F)) +
                    (w2 * (ok2 ? std::cos(d2 * kDeg2Rad) : 0.0F));
    const float y = (w1 * (ok1 ? std::sin(d1 * kDeg2Rad) : 0.0F)) +
                    (w2 * (ok2 ? std::sin(d2 * kDeg2Rad) : 0.0F));
    float deg = std::atan2(y, x) / kDeg2Rad;
    if (deg < 0.0F) {
        deg += 360.0F;
    }
    out = deg;
    return true;
}

}  // namespace

float calculateDataSensor(SensorStatus statusSensor1,
                          float dataSensor1,
                          SensorStatus statusSensor2,
                          float dataSensor2,
                          float normalFactor) {
    float out = 0.0F;
    return mergeChannel(statusSensor1, dataSensor1, statusSensor2, dataSensor2,
                        normalFactor, false, out)
               ? out
               : 0.0F;
}

ResumeAngles calculateResumeAngles(const SensorState& sensor1,
                                   const SensorState& sensor2,
                                   const MergeConfig& config) {
    // Last good merged values: held when both sensors fail (0 before the first valid one).
    static std::mutex mtx;
    static ResumeAngles last;
    std::lock_guard<std::mutex> lock(mtx);

    const float f = config.dataSensorFactorContribution;
    const auto merge = [&](float SensorAngles::*field, float& dst, bool circular) {
        float v = 0.0F;
        if (mergeChannel(sensor1.status, sensor1.angles.*field,
                         sensor2.status, sensor2.angles.*field, f, circular, v)) {
            dst = v;
        }
    };
    merge(&SensorAngles::pitchDeg, last.pitchDeg, false);
    merge(&SensorAngles::rollDeg, last.rollDeg, false);
    merge(&SensorAngles::inclineDeg, last.inclineDeg, false);
    merge(&SensorAngles::headingDeg, last.headingDeg, true);
    merge(&SensorAngles::temperatureC, last.temperatureC, false);
    return last;
}

ZoneStatus determineResumeZone(float dataSensor,
                               float thresholdDanger,
                               float thresholdWarningPercent) {
    // Non-finite angle or invalid threshold is treated as Danger (fail-safe, explicit).
    if (!std::isfinite(dataSensor) || !std::isfinite(thresholdDanger) || thresholdDanger <= 0.0F) {
        return ZoneStatus::Danger;
    }
    if (!std::isfinite(thresholdWarningPercent)) {
        thresholdWarningPercent = 0.0F;  // no warning band, only Safe/Danger
    }
    thresholdWarningPercent = std::fmin(std::fmax(thresholdWarningPercent, 0.0F), 100.0F);
    const float absoluteValue = std::fabs(dataSensor);
    const float warningLimit = thresholdDanger * (thresholdWarningPercent / 100.0F);

    if (absoluteValue <= warningLimit) {
        return ZoneStatus::Safe;
    }

    if (absoluteValue <= thresholdDanger) {
        return ZoneStatus::Warning;
    }

    return ZoneStatus::Danger;
}

ZoneStatus detectDangerZone(ZoneStatus pitchZone,
                            ZoneStatus rollZone,
                            ZoneStatus inclineZone) {
    const auto pitchValue = static_cast<std::uint8_t>(pitchZone);
    const auto rollValue = static_cast<std::uint8_t>(rollZone);
    const auto inclineValue = static_cast<std::uint8_t>(inclineZone);

    if (pitchValue >= rollValue && pitchValue >= inclineValue) {
        return pitchZone;
    }

    if (rollValue >= pitchValue && rollValue >= inclineValue) {
        return rollZone;
    }

    return inclineZone;
}

ZoneResume evaluateResumeZones(const ResumeAngles& resume,
                               const ThresholdConfig& threshold) {
    ZoneResume zones;
    zones.pitch = determineResumeZone(resume.pitchDeg,
                                      threshold.pitchDangerDeg,
                                      threshold.warningPercent);
    zones.roll = determineResumeZone(resume.rollDeg,
                                     threshold.rollDangerDeg,
                                     threshold.warningPercent);
    zones.incline = determineResumeZone(resume.inclineDeg,
                                        threshold.inclineDangerDeg,
                                        threshold.warningPercent);
    zones.event = detectDangerZone(zones.pitch, zones.roll, zones.incline);
    return zones;
}

const char* toString(SensorStatus status) {
    return isOk(status) ? "OK" : "ERROR";
}

const char* toString(ZoneStatus status) {
    switch (status) {
        case ZoneStatus::Safe:
            return "SAFE";
        case ZoneStatus::Warning:
            return "WARNING";
        case ZoneStatus::Danger:
            return "DANGER";
    }

    return "SAFE";
}

}  // namespace inclinometer
