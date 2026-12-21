#pragma once

#include <chrono>
#include <cstdint>
#include <string>

namespace inclinometer {

/**
 * @brief Configuration for traveling logger
 */
struct TravelingLoggerConfig {
    std::string logDirectory = "/home/user/Apps/log";
    std::string unitName = "INCLINOMETER";
    uint32_t minDurationSeconds = 0;
};

/**
 * @brief Logs traveling events (Traveling -> Stationary transitions)
 *
 * Detects when mode changes from Traveling to Stationary,
 * records the event with start/end time and duration,
 * and maintains a running total of all traveling time.
 *
 * CSV format: timestamp,count,start_date,start_time,end_date,end_time,duration_current,duration_total
 */
class TravelingLogger {
public:
    TravelingLogger();
    ~TravelingLogger();

    /**
     * @brief Initialize logger
     */
    void initialize(const TravelingLoggerConfig& config);

    /**
     * @brief Update with current traveling state (call every loop iteration)
     * @param isTraveling Current traveling mode state
     */
    void update(bool isTraveling);

    /**
     * @brief Get total traveling duration in seconds
     */
    uint32_t totalTravelingSeconds() const;

    /**
     * @brief Get current event count
     */
    int eventCount() const;

    /**
     * @brief Reset total duration to 0 (for HM reset from web)
     */
    void resetTotal();

    /**
     * @brief Set total from external source (e.g. database on startup)
     */
    void setTotal(uint32_t totalSeconds);

    /**
     * @brief Set event count from external source (e.g. database on startup)
     */
    void setEventCount(int count);

    /**
     * @brief Update minimum duration required before an event is logged
     */
    void setMinDurationSeconds(uint32_t minDurationSeconds);

private:
    struct Impl;
    Impl* m_impl;
};

}  // namespace inclinometer
