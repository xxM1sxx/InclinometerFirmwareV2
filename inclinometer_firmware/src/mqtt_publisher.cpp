#include "inclinometer/mqtt_publisher.hpp"

#include "inclinometer/mqtt_outbox.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iostream>
#include <mutex>
#include <optional>
#include <queue>
#include <thread>
#include <unordered_map>

#include <mosquitto.h>

namespace inclinometer {

static constexpr int MQTT_KEEPALIVE = 60;
static constexpr int kSetupRetrySec = 10;       // client belum siap (TLS/host): coba ulang
static constexpr int kRequeueSendingSec = 60;   // PUBACK tidak datang: kembalikan ke queued
static constexpr size_t kMaxInflight = 10;
static constexpr size_t kMaxRealtimeBufferBytes = 65536;
static constexpr size_t kRealtimeJsonBytes = 768;

namespace {

bool sameConfig(const MqttConfig& lhs, const MqttConfig& rhs) {
    return lhs.host == rhs.host &&
           lhs.port == rhs.port &&
           lhs.caFile == rhs.caFile &&
           lhs.certFile == rhs.certFile &&
           lhs.keyFile == rhs.keyFile &&
           lhs.tenant == rhs.tenant &&
           lhs.site == rhs.site &&
           lhs.unitId == rhs.unitId &&
           lhs.realtimeIntervalSec == rhs.realtimeIntervalSec &&
           lhs.maxBatchBytes == rhs.maxBatchBytes &&
           lhs.outboxDbPath == rhs.outboxDbPath &&
           lhs.legacyPendingDir == rhs.legacyPendingDir &&
           lhs.outboxRetentionDays == rhs.outboxRetentionDays &&
           lhs.outboxMaxRows == rhs.outboxMaxRows &&
           lhs.outboxMaxTotalBytes == rhs.outboxMaxTotalBytes &&
           lhs.outboxDiskThresholdPct == rhs.outboxDiskThresholdPct &&
           lhs.realtimePersistIntervalSec == rhs.realtimePersistIntervalSec;
}

// Escaping minimal supaya string dari DB tidak merusak JSON.
std::string jsonEscape(const std::string& in) {
    std::string out;
    out.reserve(in.size() + 8);
    for (const unsigned char c : in) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) {
                    char esc[8];
                    std::snprintf(esc, sizeof(esc), "\\u%04x", c);
                    out += esc;
                } else {
                    out += static_cast<char>(c);
                }
        }
    }
    return out;
}

double finiteOrZero(float v) {
    return std::isfinite(v) ? static_cast<double>(v) : 0.0;
}

// 6 hex terakhir MAC; kosong bila eth0 tidak ada.
std::string macSuffix() {
    std::ifstream f("/sys/class/net/eth0/address");
    std::string mac;
    if (!f.is_open() || !std::getline(f, mac)) return {};
    std::string hex;
    for (const char c : mac) {
        if (std::isxdigit(static_cast<unsigned char>(c))) hex += c;
    }
    return hex.size() < 6 ? std::string() : hex.substr(hex.size() - 6);
}

// Segmen MQTT: kosong / '/' / wildcard / whitespace / kontrol = tidak sah.
bool validSegment(const std::string& s) {
    if (s.empty()) return false;
    for (const unsigned char c : s) {
        if (c <= 0x20 || c == 0x7f || c == '/' || c == '+' || c == '#') return false;
    }
    return true;
}

bool validTopic(const std::string& topic) {
    size_t start = 0;
    while (true) {
        const size_t slash = topic.find('/', start);
        const std::string seg = topic.substr(
            start, slash == std::string::npos ? std::string::npos : slash - start);
        if (!validSegment(seg)) return false;
        if (slash == std::string::npos) return true;
        start = slash + 1;
    }
}

enum class PublishResult { ok, retry, permanent };

bool isPermanentPublishError(int rc) {
    switch (rc) {
        case MOSQ_ERR_INVAL:
        case MOSQ_ERR_PAYLOAD_SIZE:
// Enum ini baru ada di libmosquitto 1.6+; Debian 10 masih 1.5.7.
#if LIBMOSQUITTO_MAJOR > 1 || (LIBMOSQUITTO_MAJOR == 1 && LIBMOSQUITTO_MINOR >= 6)
        case MOSQ_ERR_QOS_NOT_SUPPORTED:
        case MOSQ_ERR_MALFORMED_UTF8:
#endif
            return true;
        default:
            return false;
    }
}

struct WorkerJob {
    std::string sentinel;
};

// Buang bagian buffer yang sudah tersimpan di outbox, sisakan poin yang masuk
// selama insert. Buffer selalu diawali '[' dan elemen pertama tanpa koma.
void commitFlushedPrefix(std::string& buffer, int& count, size_t flushedLen, int flushedCount) {
    if (buffer.size() <= flushedLen) {
        buffer = "[";
        count = 0;
        return;
    }
    buffer.erase(0, flushedLen);
    if (!buffer.empty() && buffer.front() == ',') buffer.erase(0, 1);
    count = std::max(count - flushedCount, 0);
    buffer.insert(0, "[");
}

}  // namespace

struct MqttImplData {
    MqttConfig config;
    MqttOutbox outbox;
    std::mutex outboxMutex;

    struct mosquitto* mosq = nullptr;
    std::atomic<bool> clientUp{false};   // mosq dibuat + loop_start jalan
    std::atomic<bool> connected{false};
    std::atomic<bool> initialized{false};

    std::mutex bufferMutex;
    std::string realtimeBuffer = "[";
    std::string realtimeTopic;   // topik batch dari sampel pertama (FM15)
    int realtimeCount = 0;

    std::mutex queueMutex;
    std::condition_variable queueCv;
    std::queue<WorkerJob> workerQueue;

    std::thread workerThread;
    std::atomic<bool> workerRunning{false};

    std::mutex inflightMutex;
    std::unordered_map<int, int64_t> inflight;   // mid -> outbox id, dihapus saat PUBACK

    std::chrono::steady_clock::time_point lastSetupAttempt{};
    std::chrono::steady_clock::time_point lastDrainCheck{};
    std::chrono::steady_clock::time_point lastRotateCheck{};
    std::chrono::steady_clock::time_point lastRealtimePersist{};

    std::atomic<int> queuedCount{0};
    std::atomic<int> publishOkCount{0};
    std::atomic<int> publishFailCount{0};
    std::atomic<bool> lastPublishOk{false};

    bool buildTopic(const std::string& suffix, std::string& out) {
        out.clear();
        const std::string* segs[4] = {&config.tenant, &config.site, &config.unitId, &suffix};
        for (const std::string* seg : segs) {
            if (!validSegment(*seg)) {
                std::cerr << "[MQTT] Topik ditolak, segmen tidak valid: '" << *seg << "'\n";
                return false;
            }
        }
        std::tm utc{};
        const std::time_t now = std::time(nullptr);
        if (gmtime_r(&now, &utc) == nullptr) return false;   // gmtime_r: aman multi-thread (FM15)

        char buf[320];
        const int n = std::snprintf(buf, sizeof(buf), "inclinometer/%s/%s/%s/%04d/%02d/%02d/%s",
                                    config.tenant.c_str(), config.site.c_str(), config.unitId.c_str(),
                                    utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday, suffix.c_str());
        if (n < 0 || static_cast<size_t>(n) >= sizeof(buf)) {
            std::cerr << "[MQTT] Topik terlalu panjang\n";
            return false;
        }
        out.assign(buf, static_cast<size_t>(n));
        return true;
    }

    void enqueueSentinel(const std::string& name) {
        {
            std::lock_guard<std::mutex> lock(queueMutex);
            workerQueue.push({name});
            queuedCount.store(static_cast<int>(workerQueue.size()));
        }
        queueCv.notify_one();
    }

    size_t inflightCount() {
        std::lock_guard<std::mutex> lock(inflightMutex);
        return inflight.size();
    }

    void clearInflight() {
        std::lock_guard<std::mutex> lock(inflightMutex);
        inflight.clear();
    }

    // Publish QoS1 tanpa menunggu PUBACK; mid dicatat supaya on_publish menghapus baris.
    PublishResult publishRow(const MqttOutboxRow& row, int* rcOut) {
        int mid = 0;
        std::lock_guard<std::mutex> lock(inflightMutex);
        if (!mosq || !connected.load()) {
            *rcOut = MOSQ_ERR_NO_CONN;
            return PublishResult::retry;
        }
        const int rc = mosquitto_publish(mosq, &mid, row.topic.c_str(),
                                         static_cast<int>(row.payload.size()),
                                         row.payload.c_str(), 1, false);
        *rcOut = rc;
        if (rc == MOSQ_ERR_SUCCESS) {
            inflight[mid] = row.id;
            return PublishResult::ok;
        }
        return isPermanentPublishError(rc) ? PublishResult::permanent : PublishResult::retry;
    }

    void drainOutbox() {
        while (connected.load()) {
            if (inflightCount() >= kMaxInflight) break;  // tunggu PUBACK dulu (FM5)

            std::optional<MqttOutboxRow> row;
            {
                std::lock_guard<std::mutex> lock(outboxMutex);
                row = outbox.fetchNext();
            }
            if (!row.has_value()) break;

            if (!validTopic(row->topic)) {
                {
                    std::lock_guard<std::mutex> lock(outboxMutex);
                    if (!outbox.markDead(row->id)) {
                        std::cerr << "[MQTT] markDead gagal #" << row->id << ": "
                                  << outbox.getLastError() << '\n';
                    }
                }
                std::cerr << "[MQTT] Topik tidak valid #" << row->id << " -> dead: '"
                          << row->topic << "'\n";
                continue;  // jangan blokir antrean (FM3)
            }

            int rc = MOSQ_ERR_SUCCESS;
            const PublishResult result = publishRow(*row, &rc);
            if (result == PublishResult::ok) {
                lastPublishOk.store(true);
                std::cerr << "[MQTT] Inflight #" << row->id << ": " << row->topic
                          << " (" << row->payload.size() << " bytes)\n";
                continue;
            }

            const char* err = mosquitto_strerror(rc);
            if (result == PublishResult::permanent) {
                {
                    std::lock_guard<std::mutex> lock(outboxMutex);
                    if (!outbox.markDead(row->id)) {
                        std::cerr << "[MQTT] markDead gagal #" << row->id << ": "
                                  << outbox.getLastError() << '\n';
                    }
                }
                std::cerr << "[MQTT] Publish gagal permanen #" << row->id << ": " << err
                          << " -> dead\n";
                continue;  // antrean lain tetap jalan (FM3)
            }

            publishFailCount++;
            lastPublishOk.store(false);
            {
                std::lock_guard<std::mutex> lock(outboxMutex);
                if (!outbox.markFailed(row->id)) {
                    std::cerr << "[MQTT] markFailed gagal #" << row->id << ": "
                              << outbox.getLastError() << '\n';
                }
            }
            std::cerr << "[MQTT] Outbox send gagal #" << row->id << ": " << err << '\n';
            return;
        }
    }

    void rotateOutbox() {
        MqttOutboxConfig rotConfig;
        rotConfig.retentionDays = config.outboxRetentionDays;
        rotConfig.maxRows = config.outboxMaxRows;
        rotConfig.maxTotalBytes = config.outboxMaxTotalBytes;
        rotConfig.diskThresholdPct = config.outboxDiskThresholdPct;
        std::lock_guard<std::mutex> lock(outboxMutex);
        outbox.rotate(rotConfig);
        outbox.checkpoint();
    }

    bool insertOutbox(const std::string& topic,
                      const std::string& payload,
                      const std::string& payloadType) {
        std::lock_guard<std::mutex> lock(outboxMutex);
        if (!outbox.insert(topic, payload, payloadType)) {
            std::cerr << "[MQTT] Outbox insert gagal: " << outbox.getLastError() << '\n';
            return false;
        }
        return true;
    }

    // FM2/FM14: payload dibangun dari salinan di bawah lock, insert di luar lock,
    // buffer baru dikosongkan setelah insert sukses.
    void flushRealtimeToOutbox() {
        std::string topic;
        std::string payload;
        size_t flushedLen = 0;
        int flushedCount = 0;
        {
            std::lock_guard<std::mutex> lock(bufferMutex);
            if (realtimeCount == 0) return;
            flushedLen = realtimeBuffer.size();
            flushedCount = realtimeCount;
            payload = realtimeBuffer + "]";
            topic = realtimeTopic;
        }
        if (topic.empty()) buildTopic("realtime", topic);
        if (topic.empty()) {
            std::lock_guard<std::mutex> lock(bufferMutex);
            realtimeBuffer = "[";
            realtimeCount = 0;
            realtimeTopic.clear();
            std::cerr << "[MQTT] Realtime dibuang: topik tidak valid\n";
            return;
        }

        if (!insertOutbox(topic, payload, "realtime")) {
            std::lock_guard<std::mutex> lock(bufferMutex);
            if (realtimeBuffer.size() > kMaxRealtimeBufferBytes) {
                std::cerr << "[MQTT] Buffer realtime > " << kMaxRealtimeBufferBytes
                          << " bytes dan insert gagal, dibuang\n";
                realtimeBuffer = "[";
                realtimeCount = 0;
                realtimeTopic.clear();
            }
            return;  // data tetap di buffer (FM2)
        }

        {
            std::lock_guard<std::mutex> lock(bufferMutex);
            commitFlushedPrefix(realtimeBuffer, realtimeCount, flushedLen, flushedCount);
            if (realtimeCount == 0) realtimeTopic.clear();
            else buildTopic("realtime", realtimeTopic);  // sisa disampel sesudah flush
        }
        std::cerr << "[MQTT] Outbox realtime: " << flushedCount
                  << " items, " << payload.size() << " bytes\n";
        enqueueSentinel("__DRAIN_OUTBOX__");
    }

    void workerFunc() {
        while (workerRunning.load()) {
            WorkerJob job;
            {
                std::unique_lock<std::mutex> lock(queueMutex);
                queueCv.wait_for(lock, std::chrono::milliseconds(500), [this] {
                    return !workerQueue.empty() || !workerRunning.load();
                });

                if (!workerRunning.load() && workerQueue.empty()) break;
                if (workerQueue.empty()) continue;

                job = std::move(workerQueue.front());
                workerQueue.pop();
                queuedCount.store(static_cast<int>(workerQueue.size()));
            }

            if (job.sentinel == "__DRAIN_OUTBOX__") {
                drainOutbox();
            } else if (job.sentinel == "__ROTATE_OUTBOX__") {
                rotateOutbox();
            }
            // Tidak ada job reconnect: thread loop libmosquitto reconnect sendiri (FM8).
        }
    }

    bool setupClient() {
        teardownClient();

        std::string clientId = "INCL_" + config.unitId;
        const std::string mac = macSuffix();
        if (!mac.empty()) clientId += "_" + mac;  // unit hasil clone tidak saling putus (FM10)

        mosq = mosquitto_new(clientId.c_str(), true, this);
        if (!mosq) {
            std::cerr << "[MQTT] mosquitto_new gagal, dicoba ulang\n";
            return false;
        }
        mosquitto_connect_callback_set(mosq, on_connectCb);
        mosquitto_disconnect_callback_set(mosq, on_disconnectCb);
        mosquitto_publish_callback_set(mosq, on_publishCb);
        mosquitto_reconnect_delay_set(mosq, 2, 60, true);   // FM8

        const int rcTls = mosquitto_tls_set(mosq, config.caFile.c_str(), nullptr,
                                            config.certFile.c_str(), config.keyFile.c_str(), nullptr);
        if (rcTls != MOSQ_ERR_SUCCESS) {
            std::cerr << "[MQTT] TLS setup gagal: " << mosquitto_strerror(rcTls)
                      << " (dicoba ulang " << kSetupRetrySec << "s)\n";
            teardownClient();
            return false;
        }
        const int rc = mosquitto_connect_async(mosq, config.host.c_str(), config.port, MQTT_KEEPALIVE);
        if (rc != MOSQ_ERR_SUCCESS) {
            std::cerr << "[MQTT] connect_async gagal: " << mosquitto_strerror(rc)
                      << " (dicoba ulang " << kSetupRetrySec << "s)\n";
            teardownClient();
            return false;
        }
        if (mosquitto_loop_start(mosq) != MOSQ_ERR_SUCCESS) {
            std::cerr << "[MQTT] loop_start gagal, dicoba ulang\n";
            teardownClient();
            return false;
        }
        clientUp.store(true);
        std::cerr << "[MQTT] Client siap (clientId=" << clientId << ")\n";
        return true;
    }

    void teardownClient() {
        if (!mosq) return;
        if (clientUp.load()) mosquitto_loop_stop(mosq, false);
        mosquitto_destroy(mosq);
        mosq = nullptr;
        clientUp.store(false);
        connected.store(false);
        clearInflight();
    }

    static void on_connectCb(struct mosquitto*, void* obj, int rc);
    static void on_disconnectCb(struct mosquitto*, void* obj, int rc);
    static void on_publishCb(struct mosquitto*, void* obj, int mid);
};

struct MqttPublisher::Impl : public MqttImplData {};

void MqttImplData::on_connectCb(struct mosquitto*, void* obj, int rc) {
    auto* impl = static_cast<MqttImplData*>(obj);
    if (rc != 0) {
        impl->connected.store(false);
        std::cerr << "[MQTT] Connect failed: " << mosquitto_connack_string(rc) << '\n';
        return;
    }
    impl->connected.store(true);
    std::cerr << "[MQTT] Connected to " << impl->config.host << '\n';
    impl->enqueueSentinel("__DRAIN_OUTBOX__");  // FM15
}

void MqttImplData::on_disconnectCb(struct mosquitto*, void* obj, int rc) {
    auto* impl = static_cast<MqttImplData*>(obj);
    impl->connected.store(false);
    impl->clearInflight();
    {
        // PUBACK yang tidak akan datang: baris 'sending' kembali ke antrean (FM5)
        std::lock_guard<std::mutex> lock(impl->outboxMutex);
        impl->outbox.resetStaleSending();
    }
    if (rc == 0) {
        std::cerr << "[MQTT] Disconnected (clean shutdown)\n";
    } else {
        std::cerr << "[MQTT] Disconnected (rc=" << rc << ", broker/network/client-id issue)\n";
    }
}

void MqttImplData::on_publishCb(struct mosquitto*, void* obj, int mid) {
    auto* impl = static_cast<MqttImplData*>(obj);
    int64_t rowId = 0;
    {
        std::lock_guard<std::mutex> lock(impl->inflightMutex);
        const auto it = impl->inflight.find(mid);
        if (it == impl->inflight.end()) return;  // sudah di-requeue saat disconnect
        rowId = it->second;
        impl->inflight.erase(it);
    }

    bool sent = false;
    {
        std::lock_guard<std::mutex> lock(impl->outboxMutex);
        sent = impl->outbox.markSent(rowId);  // FM1: hasil dicek
        if (!sent) {
            std::cerr << "[MQTT] markSent gagal #" << rowId << ": "
                      << impl->outbox.getLastError() << '\n';
        }
    }
    if (sent) {
        impl->publishOkCount++;
        std::cerr << "[MQTT] Sent outbox #" << rowId << '\n';
    }
    impl->enqueueSentinel("__DRAIN_OUTBOX__");  // slot inflight bebas
}

MqttPublisher::MqttPublisher() : m_impl(new Impl()) {}

MqttPublisher::~MqttPublisher() {
    close();
    delete m_impl;
}

bool MqttPublisher::init(const MqttConfig& config) {
    if (m_impl->initialized.load()) close();
    m_impl->config = config;

    {
        std::lock_guard<std::mutex> lock(m_impl->outboxMutex);
        if (!m_impl->outbox.open(config.outboxDbPath)) {
            std::cerr << "[MQTT] Outbox open failed: " << m_impl->outbox.getLastError() << '\n';
            return false;  // satu-satunya kegagalan fatal (FM6)
        }
        m_impl->outbox.resetStaleSending();
        m_impl->outbox.migrateJsonFiles(config.legacyPendingDir);
    }

    mosquitto_lib_init();

    // Worker + outbox hidup dulu: event tetap masuk antrean walau broker/TLS belum siap.
    const auto now = std::chrono::steady_clock::now();
    m_impl->lastSetupAttempt = now;
    m_impl->lastDrainCheck = now;
    m_impl->lastRotateCheck = now;
    m_impl->lastRealtimePersist = now;

    m_impl->workerRunning.store(true);
    m_impl->workerThread = std::thread(&MqttImplData::workerFunc, m_impl);
    m_impl->initialized.store(true);

    if (!m_impl->setupClient()) {
        std::cerr << "[MQTT] Client belum siap, akan dicoba ulang dari update()\n";
    }

    m_impl->enqueueSentinel("__DRAIN_OUTBOX__");
    m_impl->enqueueSentinel("__ROTATE_OUTBOX__");

    std::cerr << "[MQTT] Initialized (host=" << config.host
              << ", unit=" << config.unitId << ")\n";
    return true;
}

void MqttPublisher::addRealtimeData(const MqttRealtimeData& data) {
    if (!m_impl->initialized.load()) return;

    // FM11: buffer 768, hasil snprintf dicek, NaN/inf -> 0, string di-escape
    const std::string id = jsonEscape(m_impl->config.unitId);
    const std::string brand = jsonEscape(data.brand);
    const std::string unitType = jsonEscape(data.unitType);
    const std::string site = jsonEscape(data.site);
    const std::string timeUtc = jsonEscape(data.timeUtc);

    char json[kRealtimeJsonBytes];
    const int n = std::snprintf(json, sizeof(json),
        "%s{\"id\":\"%s\",\"brand\":\"%s\",\"unit_type\":\"%s\",\"site\":\"%s\",\"t\":\"%s\","
        "\"p\":%.2f,\"r\":%.2f,\"i\":%.2f,\"h\":%.2f,"
        "\"s1s\":%d,\"s2s\":%d,\"ts\":%d,\"hmts\":%u,"
        "\"tps\":%.1f,\"trs\":%.1f,\"tis\":%.1f,\"tpt\":%.1f,\"trt\":%.1f,\"tit\":%.1f}",
        m_impl->realtimeCount > 0 ? "," : "",
        id.c_str(), brand.c_str(), unitType.c_str(), site.c_str(), timeUtc.c_str(),
        finiteOrZero(data.pitch), finiteOrZero(data.roll), finiteOrZero(data.incline),
        finiteOrZero(data.heading),
        data.sensor1Status, data.sensor2Status, data.travelingStatus,
        static_cast<unsigned>(data.hmTotalSeconds),
        finiteOrZero(data.thresholdPitchS), finiteOrZero(data.thresholdRollS),
        finiteOrZero(data.thresholdInclineS), finiteOrZero(data.thresholdPitchT),
        finiteOrZero(data.thresholdRollT), finiteOrZero(data.thresholdInclineT));
    if (n < 0 || static_cast<size_t>(n) >= sizeof(json)) {
        std::cerr << "[MQTT] Poin realtime tidak muat (" << n << " bytes), dilewati\n";
        return;
    }

    bool shouldFlush = false;
    {
        std::lock_guard<std::mutex> lock(m_impl->bufferMutex);
        if (m_impl->realtimeCount == 0) {
            m_impl->buildTopic("realtime", m_impl->realtimeTopic);  // tanggal sampel pertama
        }
        m_impl->realtimeBuffer.append(json, static_cast<size_t>(n));
        m_impl->realtimeCount++;
        shouldFlush = static_cast<int>(m_impl->realtimeBuffer.size())
            >= m_impl->config.maxBatchBytes;
    }

    if (shouldFlush) {
        m_impl->flushRealtimeToOutbox();
    }
}

void MqttPublisher::addEventMiring(const std::string& eventJson) {
    if (!m_impl->initialized.load()) return;

    std::string topic;
    if (!m_impl->buildTopic("event-miring", topic)) return;  // FM3
    if (m_impl->insertOutbox(topic, "[" + eventJson + "]", "event-miring")) {
        m_impl->enqueueSentinel("__DRAIN_OUTBOX__");
    }
}

void MqttPublisher::addEventTravel(const std::string& eventJson) {
    if (!m_impl->initialized.load()) return;

    std::string topic;
    if (!m_impl->buildTopic("event-travel", topic)) return;  // FM3
    if (m_impl->insertOutbox(topic, "[" + eventJson + "]", "event-travel")) {
        m_impl->enqueueSentinel("__DRAIN_OUTBOX__");
    }
}

void MqttPublisher::update() {
    if (!m_impl->initialized.load()) return;

    const auto now = std::chrono::steady_clock::now();

    // FM6: TLS/connect gagal saat init -> ulang di sini. Setelah client siap,
    // thread loop libmosquitto yang reconnect sendiri (FM8).
    if (!m_impl->clientUp.load()) {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - m_impl->lastSetupAttempt).count();
        if (elapsed >= kSetupRetrySec) {
            m_impl->lastSetupAttempt = now;
            m_impl->setupClient();
        }
    }

    {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - m_impl->lastRealtimePersist).count();
        if (elapsed >= m_impl->config.realtimePersistIntervalSec) {
            m_impl->flushRealtimeToOutbox();
            m_impl->lastRealtimePersist = now;
        }
    }

    {
        const auto elapsed = std::chrono::duration_cast<std::chrono::seconds>(
            now - m_impl->lastRotateCheck).count();
        if (elapsed >= 3600) {
            m_impl->enqueueSentinel("__ROTATE_OUTBOX__");
            m_impl->lastRotateCheck = now;
        }
    }

    if (!m_impl->connected.load()) return;

    const auto sinceDrain = std::chrono::duration_cast<std::chrono::seconds>(
        now - m_impl->lastDrainCheck).count();
    if (sinceDrain < 30) return;

    {
        // FM5: PUBACK tidak datang > 60 s -> baris 'sending' kembali ke antrean
        std::lock_guard<std::mutex> lock(m_impl->outboxMutex);
        const int requeued = m_impl->outbox.requeueExpiredSending(kRequeueSendingSec);
        if (requeued > 0) {
            std::cerr << "[MQTT] " << requeued << " baris sending dikembalikan ke queued\n";
        }
    }
    m_impl->lastDrainCheck = now;
    m_impl->enqueueSentinel("__DRAIN_OUTBOX__");
}

bool MqttPublisher::reconfigure(const MqttConfig& config) {
    if (!m_impl->initialized.load()) {
        return init(config);
    }
    if (sameConfig(m_impl->config, config)) {
        return true;
    }

    std::cerr << "[MQTT] Reconfiguring publisher\n";
    close();
    return init(config);
}

void MqttPublisher::close() {
    if (!m_impl->initialized.load() && !m_impl->mosq && !m_impl->outbox.isOpen()) return;

    if (m_impl->initialized.load()) {
        m_impl->flushRealtimeToOutbox();  // FM9
    }

    m_impl->workerRunning.store(false);
    m_impl->queueCv.notify_all();
    if (m_impl->workerThread.joinable()) m_impl->workerThread.join();

    if (m_impl->connected.load()) m_impl->drainOutbox();  // kirim sisa antrean

    if (m_impl->mosq) {
        if (m_impl->clientUp.load()) {
            mosquitto_disconnect(m_impl->mosq);
            for (int i = 0; i < 20 && m_impl->inflightCount() > 0; ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            mosquitto_loop_stop(m_impl->mosq, false);
        }
        mosquitto_destroy(m_impl->mosq);
        m_impl->mosq = nullptr;
        m_impl->clientUp.store(false);
    }
    mosquitto_lib_cleanup();
    m_impl->clearInflight();

    {
        std::lock_guard<std::mutex> lock(m_impl->outboxMutex);
        m_impl->outbox.close();
    }
    m_impl->connected.store(false);
    m_impl->initialized.store(false);
    std::cerr << "[MQTT] Closed (sent=" << m_impl->publishOkCount.load()
              << ", failed=" << m_impl->publishFailCount.load() << ")\n";
}

bool MqttPublisher::isConnected() const {
    return m_impl->connected.load();
}

MqttTransportStatus MqttPublisher::getStatus() const {
    MqttTransportStatus status;
    status.connected = m_impl->connected.load();
    status.queuedCount = m_impl->queuedCount.load();
    status.sentCount = m_impl->publishOkCount.load();
    status.failedCount = m_impl->publishFailCount.load();
    status.lastPublishOk = m_impl->lastPublishOk.load();
    return status;
}

}  // namespace inclinometer
