#pragma once

#include <cstdint>
#include <string>

namespace inclinometer {

/**
 * @brief MQTT configuration for AWS IoT Core
 */
struct MqttConfig {
    std::string host = "a3hpoynckabcj1-ats.iot.ap-southeast-2.amazonaws.com";
    int port = 8883;
    std::string caFile = "/home/user/Apps/AmazonRootCA1.pem";
    std::string certFile = "/home/user/Apps/certificate.pem.crt";
    std::string keyFile = "/home/user/Apps/private.pem.key";
    std::string tenant = "CK";
    std::string site = "BIB";
    std::string unitId = "CE2007";
    int realtimeIntervalSec = 5;
    int maxBatchBytes = 4800;
    std::string outboxDbPath = "/home/user/Apps/mqtt_outbox.db";
    std::string legacyPendingDir = "/home/user/Apps/mqtt_pending";
    int outboxRetentionDays = 7;
    int outboxMaxRows = 5000;
    long outboxMaxTotalBytes = 52428800;
    int outboxDiskThresholdPct = 85;
    int realtimePersistIntervalSec = 30;
};

/**
 * @brief Realtime sensor data point
 */
struct MqttRealtimeData {
    std::string timeUtc;
    float pitch = 0;
    float roll = 0;
    float incline = 0;
    float heading = 0;
    std::string brand;
    std::string unitType;
    std::string site;
    int sensor1Status = 0;
    int sensor2Status = 0;
    int travelingStatus = 0;
    uint32_t hmTotalSeconds = 0;
    float thresholdPitchS = 10;
    float thresholdRollS = 10;
    float thresholdInclineS = 10;
    float thresholdPitchT = 15;
    float thresholdRollT = 15;
    float thresholdInclineT = 15;
};

struct MqttTransportStatus {
    bool connected = false;
    int queuedCount = 0;
    int sentCount = 0;
    int failedCount = 0;
    bool lastPublishOk = false;
};

/**
 * @brief MQTT Publisher with SQLite outbox, batching, and retry
 *
 * - Realtime batched in RAM, persisted to TBL_MQTT_OUTBOX periodically
 * - Events inserted to outbox immediately
 * - Worker drains outbox when connected; failed rows stay for retry
 */
class MqttPublisher {
public:
    MqttPublisher();
    ~MqttPublisher();

    bool init(const MqttConfig& config);
    void addRealtimeData(const MqttRealtimeData& data);
    void addEventMiring(const std::string& eventJson);
    void addEventTravel(const std::string& eventJson);
    void update();
    bool reconfigure(const MqttConfig& config);
    void close();
    bool isConnected() const;
    MqttTransportStatus getStatus() const;

private:
    struct Impl;
    Impl* m_impl;
};

}  // namespace inclinometer
