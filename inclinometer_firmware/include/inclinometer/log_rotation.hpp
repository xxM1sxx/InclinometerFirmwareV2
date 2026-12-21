#pragma once

#include <string>

namespace inclinometer {

/**
 * @brief Log rotation - deletes old log folders based on retention period
 *
 * First check 5 minutes after initialize(), then hourly. If retention is
 * 5 months and current month is May 2026, the December 2025 folder is deleted
 * (together with every older Year_/Month_ folder). The current and previous
 * month are never deleted.
 */
class LogRotation {
public:
    LogRotation();
    ~LogRotation();

    /**
     * @brief Initialize with log directory and unit name
     * @param logDirectory Base log directory (e.g. /home/user/Apps/log)
     * @param unitName Unit folder name (e.g. INCLINOMETER)
     */
    void initialize(const std::string& logDirectory, const std::string& unitName);

    /**
     * @brief Check and perform rotation if needed (call periodically)
     * @param retentionMonths Number of months to keep (from DB)
     */
    void check(int retentionMonths);

private:
    struct Impl;
    Impl* m_impl;
};

}  // namespace inclinometer
