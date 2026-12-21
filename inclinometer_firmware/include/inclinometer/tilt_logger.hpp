#pragma once

#include "inclinometer/merge_logic.hpp"

#include <chrono>
#include <cstdint>
#include <string>

namespace inclinometer {

/**
 * @brief Configuration for tilt event logger
 */
struct TiltLoggerConfig {
    std::string logDirectory = "/home/user/Apps/log";
    std::string unitName = "INCLINOMETER";
    uint32_t minDurationSeconds = 0;
};

/**
 * @brief Snapshot of sensor data at event start/end
 */
struct TiltEventSnapshot {
    ZoneStatus pitchZone = ZoneStatus::Safe;
    ZoneStatus rollZone = ZoneStatus::Safe;
    ZoneStatus inclineZone = ZoneStatus::Safe;
    ZoneStatus eventZone = ZoneStatus::Safe;
    float pitch = 0.0F;
    float roll = 0.0F;
    float incline = 0.0F;
    bool traveling = false;
};

/**
 * @brief Logs tilt/kemiringan events when leaving Danger
 *
 * Detects when overall event zone enters Danger, captures start data,
 * then when it leaves Danger (to Warning or Safe), logs the complete event.
 *
 * CSV: timestamp,count,start_date,start_time,event_flag_start,
 *      status_pitch_start,status_roll_start,status_incline_start,
 *      pitch1,roll1,incline1,pitch2,roll2,incline2,
 *      status_traveling1,status_traveling2,
 *      end_date,end_time,event_flag_end,duration
 */
class TiltLogger {
public:
    TiltLogger();
    ~TiltLogger();

    /**
     * @brief Initialize logger
     */
    void initialize(const TiltLoggerConfig& config);

    /**
     * @brief Update with current state (call every output interval)
     * @param eventZone Current overall event zone status
     * @param snapshot Current sensor data snapshot
     */
    void update(ZoneStatus eventZone, const TiltEventSnapshot& snapshot);

    /**
     * @brief Get current event count
     */
    int eventCount() const;

    /**
     * @brief Update minimum duration required before an event is logged
     */
    void setMinDurationSeconds(uint32_t minDurationSeconds);

private:
    struct Impl;
    Impl* m_impl;
};

}  // namespace inclinometer
