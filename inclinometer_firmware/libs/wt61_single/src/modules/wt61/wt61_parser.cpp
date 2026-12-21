#include "modules/wt61/wt61_parser.hpp"

#include <cmath>
#include <iomanip>
#include <sstream>
#include <stdexcept>

namespace modules::wt61 {
namespace {
constexpr double kPi = 3.14159265358979323846;

std::int16_t toSigned16(std::uint8_t low, std::uint8_t high) noexcept {
    const std::uint16_t combined =
        static_cast<std::uint16_t>(low) |
        (static_cast<std::uint16_t>(high) << 8);
    return static_cast<std::int16_t>(combined);
}

std::uint16_t toUnsigned16(std::uint8_t low, std::uint8_t high) noexcept {
    return static_cast<std::uint16_t>(low) |
           (static_cast<std::uint16_t>(high) << 8);
}

void ensureFrameType(const Frame& frame, std::uint8_t expectedType, const char* name) {
    if (frame.type() != expectedType) {
        throw std::invalid_argument(std::string("Frame bukan tipe ") + name);
    }
}

double degToRad(double degree) noexcept {
    return degree * kPi / 180.0;
}

}  // namespace

AccelerationData parseAccelerationFrame(const Frame& frame) {
    ensureFrameType(frame, 0x51, "Acceleration");

    AccelerationData data;
    data.axG = static_cast<double>(toSigned16(frame.bytes[2], frame.bytes[3])) / 32768.0 * 16.0;
    data.ayG = static_cast<double>(toSigned16(frame.bytes[4], frame.bytes[5])) / 32768.0 * 16.0;
    data.azG = static_cast<double>(toSigned16(frame.bytes[6], frame.bytes[7])) / 32768.0 * 16.0;
    data.temperatureC =
        static_cast<double>(toSigned16(frame.bytes[8], frame.bytes[9])) / 32768.0 * 96.38 + 36.53;

    return data;
}

AngularVelocityData parseAngularVelocityFrame(const Frame& frame) {
    ensureFrameType(frame, 0x52, "AngularVelocity");

    AngularVelocityData data;
    data.wxDegPerSec =
        static_cast<double>(toSigned16(frame.bytes[2], frame.bytes[3])) / 32768.0 * 2000.0;
    data.wyDegPerSec =
        static_cast<double>(toSigned16(frame.bytes[4], frame.bytes[5])) / 32768.0 * 2000.0;
    data.wzDegPerSec =
        static_cast<double>(toSigned16(frame.bytes[6], frame.bytes[7])) / 32768.0 * 2000.0;
    data.auxiliaryValue = static_cast<double>(toUnsigned16(frame.bytes[8], frame.bytes[9])) / 100.0;

    return data;
}

AngleData parseAngleFrame(const Frame& frame) {
    ensureFrameType(frame, 0x53, "Angle");

    AngleData data;
    data.rollDeg = static_cast<double>(toSigned16(frame.bytes[2], frame.bytes[3])) / 32768.0 * 180.0;
    data.pitchDeg = static_cast<double>(toSigned16(frame.bytes[4], frame.bytes[5])) / 32768.0 * 180.0;
    data.yawDeg = static_cast<double>(toSigned16(frame.bytes[6], frame.bytes[7])) / 32768.0 * 180.0;
    data.version = toUnsigned16(frame.bytes[8], frame.bytes[9]);

    return data;
}

double calculateInclineDeg(const AngleData& data) {
    const double rollRad = degToRad(data.rollDeg);
    const double pitchRad = degToRad(data.pitchDeg);
    const double tangentMagnitude =
        std::sqrt(std::tan(rollRad) * std::tan(rollRad) + std::tan(pitchRad) * std::tan(pitchRad));

    return std::atan(tangentMagnitude) * 180.0 / kPi;
}

double calculateCompassHeadingDeg(const AngleData& data) {
    // WT61 yaw pada pemasangan ini berputar berlawanan dengan heading kompas umum,
    // jadi tandanya dibalik agar rotasi kanan menaikkan derajat 0..360.
    double heading = std::fmod(-data.yawDeg, 360.0);
    if (heading < 0.0) {
        heading += 360.0;
    }
    return heading;
}

std::string describeFrame(const Frame& frame) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3);

    switch (frame.type()) {
        case 0x51: {
            const auto data = parseAccelerationFrame(frame);
            oss << "ACC"
                << " ax=" << data.axG << " g"
                << " ay=" << data.ayG << " g"
                << " az=" << data.azG << " g"
                << " temp=" << data.temperatureC << " C";
            break;
        }
        case 0x52: {
            const auto data = parseAngularVelocityFrame(frame);
            oss << "GYRO"
                << " wx=" << data.wxDegPerSec << " deg/s"
                << " wy=" << data.wyDegPerSec << " deg/s"
                << " wz=" << data.wzDegPerSec << " deg/s"
                << " aux=" << data.auxiliaryValue;
            break;
        }
        case 0x53: {
            const auto data = parseAngleFrame(frame);
            oss << "ANGLE"
                << " roll=" << data.rollDeg << " deg"
                << " pitch=" << data.pitchDeg << " deg"
                << " yaw=" << data.yawDeg << " deg"
                << " ver=" << data.version;
            break;
        }
        default:
            oss << packetTypeName(frame.type()) << " belum diparse";
            break;
    }

    return oss.str();
}

std::string describeSelectedData(const AngleData& angleData,
                                 const AccelerationData& accelerationData,
                                 const AngularVelocityData& angularVelocityData) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3);
    oss << "DATA"
        << " roll=" << angleData.rollDeg << " deg"
        << " pitch=" << angleData.pitchDeg << " deg"
        << " incline=" << calculateInclineDeg(angleData) << " deg"
        << " heading=" << calculateCompassHeadingDeg(angleData) << " deg"
        << " suhu=" << accelerationData.temperatureC << " C"
        << " ax=" << accelerationData.axG << " g"
        << " ay=" << accelerationData.ayG << " g"
        << " az=" << accelerationData.azG << " g"
        << " wx=" << angularVelocityData.wxDegPerSec << " deg/s"
        << " wy=" << angularVelocityData.wyDegPerSec << " deg/s"
        << " wz=" << angularVelocityData.wzDegPerSec << " deg/s";

    return oss.str();
}

}  // namespace modules::wt61
