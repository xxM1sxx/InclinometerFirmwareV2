#pragma once

#include <cstdint>
#include <optional>
#include <string>

namespace inclinometer {

struct MqttOutboxConfig {
    int retentionDays = 7;
    int maxRows = 5000;
    long maxTotalBytes = 52428800L;
    int diskThresholdPct = 85;
};

struct MqttOutboxRow {
    int64_t id = 0;
    std::string topic;
    std::string payload;
    std::string payloadType;
};

/**
 * @brief SQLite-backed MQTT publish queue (batch + pending retry).
 *
 * Own SQLite file (mqtt_outbox.db), auto-quarantined when corrupt.
 * NOT thread-safe: the caller must serialise all calls with one mutex.
 */
class MqttOutbox {
public:
    MqttOutbox();
    ~MqttOutbox();

    bool open(const std::string& dbPath);
    void close();
    bool isOpen() const;

    bool insert(const std::string& topic,
                const std::string& payload,
                const std::string& payloadType);

    std::optional<MqttOutboxRow> fetchNext();
    bool markSent(int64_t id);
    bool markFailed(int64_t id);   // retry_count++, becomes 'dead' after the retry cap
    bool markDead(int64_t id);     // permanent error: never retried, purged by rotate()

    void resetStaleSending();                 // all 'sending' -> 'queued' (no retry penalty)
    int requeueExpiredSending(int olderThanSec);  // no PUBACK in time: queued/dead, retry_count++
    int migrateJsonFiles(const std::string& legacyPendingDir);
    void rotate(const MqttOutboxConfig& config);
    void checkpoint();

    std::string getLastError() const;

private:
    struct Impl;
    Impl* m_impl;
};

}  // namespace inclinometer
