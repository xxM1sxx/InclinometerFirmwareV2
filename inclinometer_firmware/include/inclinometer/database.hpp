#pragma once

#include "inclinometer/merge_logic.hpp"
#include "inclinometer/traveling_input.hpp"

#include <cstdint>
#include <string>

namespace inclinometer {

/**
 * @brief Settings loaded from TBL_INCLINO_SETTINGS in SQLite database
 */
struct DatabaseSettings {
    std::string sensorA;
    std::string sensorB;
    float warningPercent = 80.0F;
    float pitchDiam = 10.0F;
    float rollDiam = 10.0F;
    float inclineDiam = 10.0F;
    float pitchTravel = 15.0F;
    float rollTravel = 15.0F;
    float inclineTravel = 15.0F;
    float vdivRatio = 22.20F;
    float voltageThreshold = 12.0F;
    uint32_t tiltThresholdTimeSec = 0;
    uint32_t travelThresholdTimeSec = 0;
    std::string unitIdChar = "CE";
    uint16_t unitIdNumber = 1;
    std::string brand = "";
    std::string unitType = "";
    std::string tenant = "tenant0";
    std::string site = "site0";
    std::string mqttHost = "";
    int mqttPort = 8883;
};

/**
 * @brief Realtime data written to TBL_INCLINO_REALTIME in SQLite database
 */
struct RealtimeData {
    bool sensor1Ok = false;
    bool sensor2Ok = false;
    float pitch = 0.0F;
    float roll = 0.0F;
    float incline = 0.0F;
    float temperature = 0.0F;
    float heading = 0.0F;
    bool traveling = false;
    std::string pitchZone = "Safe";
    std::string rollZone = "Safe";
    std::string inclineZone = "Safe";
    std::string eventZone = "Safe";
    std::string timestamp;
    float adcVoltage = 0.0F;
    float actualVoltage = 0.0F;
    uint32_t hmTotalSeconds = 0;
    uint32_t eventCount = 0;
    uint32_t tiltEventCount = 0;
    bool hmValid = true;  // false: HM tidak terbaca dari DB, jangan timpa nilai tersimpan
};

/**
 * @brief Database interface for inclinometer firmware
 *
 * Reads settings from TBL_INCLINO_SETTINGS and writes realtime data
 * to TBL_INCLINO_REALTIME in the shared SQLite database.
 */
class Database {
public:
    Database();
    ~Database();

    /**
     * @brief Open database connection
     * @param dbPath Path to SQLite database file
     * @return true on success
     */
    bool open(const std::string& dbPath);

    /**
     * @brief Close database connection
     */
    void close();

    /**
     * @brief Check if database is open
     */
    bool isOpen() const;

    /**
     * @brief Load settings from TBL_INCLINO_SETTINGS
     * @param settings Output settings struct
     * @return true on success
     */
    bool loadSettings(DatabaseSettings& settings);

    /**
     * @brief Write realtime data to TBL_INCLINO_REALTIME
     * @param data Realtime data to write
     * @return true on success
     */
    bool writeRealtime(const RealtimeData& data);

    /**
     * @brief Save firmware version to logger_settings
     * @param version Firmware version string
     * @return true on success
     */
    bool saveFirmwareVersion(const std::string& version);

    /**
     * @brief Atomically claim and clear pending command from TBL_INCLINO_REALTIME
     * @return command string (empty if none or someone else claimed it)
     */
    std::string readCommand();

    /**
     * @brief Load HM total seconds from TBL_INCLINO_REALTIME
     * @return true only if row exists and value is not NULL (stored 0 -> true, out=0)
     */
    bool loadHmTotal(uint32_t& out);

    /**
     * @brief Load event count from TBL_INCLINO_REALTIME
     * @return same rule as loadHmTotal
     */
    bool loadEventCount(uint32_t& out);

    /**
     * @brief Load log rotation months from logger_settings
     * @return retention months (0 if not found)
     */
    int loadLogRotation();

    /**
     * @brief Trigger WAL checkpoint to limit WAL file size
     */
    void checkpoint();

    /**
     * @brief Get last error message
     */
    std::string getLastError() const;

private:
    struct Impl;
    Impl* m_impl;
};

/**
 * @brief Validate settings loaded from DB; err names the first failing field.
 */
bool validateSettings(const DatabaseSettings& s, std::string& err);

}  // namespace inclinometer
