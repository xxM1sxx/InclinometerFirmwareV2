#include "inclinometer/mqtt_outbox.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <unistd.h>

#include <sqlite3.h>

namespace inclinometer {

namespace {

const char* kCreateTableSql =
    "CREATE TABLE IF NOT EXISTS TBL_MQTT_OUTBOX ("
    "id INTEGER PRIMARY KEY AUTOINCREMENT,"
    "topic TEXT NOT NULL,"
    "payload TEXT NOT NULL,"
    "payload_type TEXT NOT NULL,"
    "state TEXT NOT NULL DEFAULT 'queued',"
    "created_at INTEGER NOT NULL,"
    "retry_count INTEGER NOT NULL DEFAULT 0,"
    "last_retry INTEGER NOT NULL DEFAULT 0)";

const char* kCreateIndexSql =
    "CREATE INDEX IF NOT EXISTS idx_mqtt_outbox_drain "
    "ON TBL_MQTT_OUTBOX(state, created_at)";

std::string inferPayloadType(const std::string& topic) {
    if (topic.find("event-miring") != std::string::npos) {
        return "event-miring";
    }
    if (topic.find("event-travel") != std::string::npos) {
        return "event-travel";
    }
    return "realtime";
}

constexpr int kMaxRetries = 20;
constexpr int kKeepCorruptFiles = 3;

bool execOk(sqlite3* db, const char* sql) {
    return sqlite3_exec(db, sql, nullptr, nullptr, nullptr) == SQLITE_OK;
}

// Hasil PRAGMA satu kolom teks; "" bila gagal.
std::string pragmaText(sqlite3* db, const char* sql) {
    sqlite3_stmt* stmt = nullptr;
    std::string out;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
        const char* t = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (t) out = t;
    }
    sqlite3_finalize(stmt);
    return out;
}

// Buka/buat file outbox, pastikan sehat. false = file harus dikarantina.
bool tryOpen(const std::string& path, sqlite3*& db, std::string& err) {
    int rc = sqlite3_open_v2(path.c_str(), &db,
                             SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, nullptr);
    if (rc != SQLITE_OK) {
        err = std::string("Cannot open outbox db: ") + (db ? sqlite3_errmsg(db) : sqlite3_errstr(rc));
    } else {
        sqlite3_busy_timeout(db, 5000);  // sebelum PRAGMA lain
        if (pragmaText(db, "PRAGMA journal_mode=WAL;") != "wal") {
            err = "Outbox journal_mode bukan WAL";
        } else if (pragmaText(db, "PRAGMA quick_check;") != "ok") {
            err = "Outbox quick_check gagal";
        } else if (!execOk(db, kCreateTableSql) || !execOk(db, kCreateIndexSql)) {
            err = std::string("Outbox create table gagal: ") + sqlite3_errmsg(db);
        } else {
            execOk(db, "PRAGMA synchronous=NORMAL;");
            return true;
        }
    }
    if (db) sqlite3_close(db);
    db = nullptr;
    return false;
}

void removeFileSet(const std::string& base) {
    for (const char* ext : {"", "-wal", "-shm"}) std::remove((base + ext).c_str());
}

// Pindahkan file + -wal + -shm ke <path>.corrupt-<epoch>; sisakan paling banyak 3 karantina.
bool quarantine(const std::string& path) {
    const std::string target = path + ".corrupt-" + std::to_string(static_cast<long long>(std::time(nullptr)));
    const bool moved = std::rename(path.c_str(), target.c_str()) == 0;
    std::rename((path + "-wal").c_str(), (target + "-wal").c_str());
    std::rename((path + "-shm").c_str(), (target + "-shm").c_str());

    const size_t slash = path.find_last_of('/');
    const std::string dirName = slash == std::string::npos ? "." : path.substr(0, slash);
    const std::string prefix = (slash == std::string::npos ? path : path.substr(slash + 1)) + ".corrupt-";
    std::vector<std::string> files;
    if (DIR* dir = opendir(dirName.c_str())) {
        while (dirent* en = readdir(dir)) {
            const std::string n = en->d_name;
            if (n.compare(0, prefix.size(), prefix) == 0 && n.size() > prefix.size() &&
                n.find('-', prefix.size()) == std::string::npos) {
                files.push_back(n);  // bukan -wal/-shm
            }
        }
        closedir(dir);
    }
    // epoch 10 digit: urutan leksikal = urutan waktu
    std::sort(files.begin(), files.end());
    for (size_t i = 0; i + kKeepCorruptFiles < files.size(); ++i) {
        removeFileSet(dirName + "/" + files[i]);
    }
    return moved;
}

}  // namespace

struct MqttOutbox::Impl {
    sqlite3* db = nullptr;
    bool connected = false;
    std::string lastError;
    std::string path;
};

MqttOutbox::MqttOutbox() : m_impl(new Impl()) {}

MqttOutbox::~MqttOutbox() {
    close();
    delete m_impl;
}

bool MqttOutbox::open(const std::string& dbPath) {
    close();
    m_impl->path = dbPath;
    if (!tryOpen(dbPath, m_impl->db, m_impl->lastError)) {
        std::cerr << "[MQTT] " << m_impl->lastError << '\n';
        if (quarantine(dbPath)) {
            std::cerr << "[MQTT] Outbox korup, dikarantina\n";
        }
        if (!tryOpen(dbPath, m_impl->db, m_impl->lastError)) {
            return false;
        }
    }
    m_impl->connected = true;
    return true;
}

void MqttOutbox::close() {
    if (m_impl->db != nullptr) {
        sqlite3_wal_checkpoint_v2(m_impl->db, nullptr,
            SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
        sqlite3_close(m_impl->db);
        m_impl->db = nullptr;
    }
    m_impl->connected = false;
}

bool MqttOutbox::isOpen() const {
    return m_impl->connected;
}

bool MqttOutbox::insert(const std::string& topic,
                        const std::string& payload,
                        const std::string& payloadType) {
    if (!m_impl->connected) {
        m_impl->lastError = "Outbox not open";
        return false;
    }

    const char* sql =
        "INSERT INTO TBL_MQTT_OUTBOX "
        "(topic, payload, payload_type, state, created_at, retry_count, last_retry) "
        "VALUES (?, ?, ?, 'queued', ?, 0, 0)";

    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return false;
    }

    const std::time_t now = std::time(nullptr);
    sqlite3_bind_text(stmt, 1, topic.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 2, payload.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 3, payloadType.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_int64(stmt, 4, static_cast<sqlite3_int64>(now));

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return false;
    }
    return true;
}

std::optional<MqttOutboxRow> MqttOutbox::fetchNext() {
    if (!m_impl->connected) {
        return std::nullopt;
    }

    const char* selectSql =
        "SELECT id, topic, payload, payload_type FROM TBL_MQTT_OUTBOX "
        "WHERE state='queued' ORDER BY id ASC LIMIT 1";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_impl->db, selectSql, -1, &stmt, nullptr) != SQLITE_OK) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return std::nullopt;
    }

    MqttOutboxRow row;
    int rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW) {
        if (rc != SQLITE_DONE) m_impl->lastError = std::string("fetchNext: ") + sqlite3_errmsg(m_impl->db);
        sqlite3_finalize(stmt);
        return std::nullopt;
    }

    row.id = sqlite3_column_int64(stmt, 0);
    const char* topic = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
    const char* payload = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 2));
    const char* type = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 3));
    row.topic = topic ? topic : "";
    row.payload = payload ? payload : "";
    row.payloadType = type ? type : "";
    sqlite3_finalize(stmt);

    const char* updateSql =
        "UPDATE TBL_MQTT_OUTBOX SET state='sending', last_retry=? WHERE id=? AND state='queued'";
    if (sqlite3_prepare_v2(m_impl->db, updateSql, -1, &stmt, nullptr) != SQLITE_OK) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return std::nullopt;
    }
    sqlite3_bind_int64(stmt, 1, static_cast<sqlite3_int64>(std::time(nullptr)));
    sqlite3_bind_int64(stmt, 2, row.id);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE || sqlite3_changes(m_impl->db) != 1) {
        return std::nullopt;
    }

    return row;
}

bool MqttOutbox::markSent(int64_t id) {
    if (!m_impl->connected) return false;

    const char* sql = "DELETE FROM TBL_MQTT_OUTBOX WHERE id=?";
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return false;
    }
    sqlite3_bind_int64(stmt, 1, id);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) m_impl->lastError = sqlite3_errmsg(m_impl->db);
    return rc == SQLITE_DONE;
}

bool MqttOutbox::markFailed(int64_t id) {
    if (!m_impl->connected) return false;

    const std::time_t now = std::time(nullptr);
    const char* sql =
        "UPDATE TBL_MQTT_OUTBOX SET "
        "state=CASE WHEN retry_count+1>=? THEN 'dead' ELSE 'queued' END, "
        "retry_count=retry_count+1, last_retry=? WHERE id=?";

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return false;
    }
    sqlite3_bind_int(stmt, 1, kMaxRetries);
    sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(now));
    sqlite3_bind_int64(stmt, 3, id);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) m_impl->lastError = sqlite3_errmsg(m_impl->db);
    return rc == SQLITE_DONE;
}

bool MqttOutbox::markDead(int64_t id) {
    if (!m_impl->connected) return false;

    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(m_impl->db, "UPDATE TBL_MQTT_OUTBOX SET state='dead' WHERE id=?",
                           -1, &stmt, nullptr) != SQLITE_OK) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return false;
    }
    sqlite3_bind_int64(stmt, 1, id);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) m_impl->lastError = sqlite3_errmsg(m_impl->db);
    return rc == SQLITE_DONE;
}

int MqttOutbox::requeueExpiredSending(int olderThanSec) {
    if (!m_impl->connected) return 0;

    sqlite3_stmt* stmt = nullptr;
    const char* sql =
        "UPDATE TBL_MQTT_OUTBOX SET "
        "state=CASE WHEN retry_count+1>=? THEN 'dead' ELSE 'queued' END, "
        "retry_count=retry_count+1 WHERE state='sending' AND last_retry<?";
    if (sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return 0;
    }
    sqlite3_bind_int(stmt, 1, kMaxRetries);
    sqlite3_bind_int64(stmt, 2, static_cast<sqlite3_int64>(std::time(nullptr)) - olderThanSec);
    const int rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        m_impl->lastError = sqlite3_errmsg(m_impl->db);
        return 0;
    }
    return sqlite3_changes(m_impl->db);
}

void MqttOutbox::resetStaleSending() {
    if (!m_impl->connected) return;
    sqlite3_exec(m_impl->db,
        "UPDATE TBL_MQTT_OUTBOX SET state='queued' WHERE state='sending'",
        nullptr, nullptr, nullptr);
}

int MqttOutbox::migrateJsonFiles(const std::string& legacyPendingDir) {
    if (!m_impl->connected) return 0;

    DIR* dir = opendir(legacyPendingDir.c_str());
    if (!dir) return 0;

    int migrated = 0;
    struct dirent* entry;
    while ((entry = readdir(dir)) != nullptr) {
        if (!strstr(entry->d_name, "pending_")) continue;
        const std::string name = entry->d_name;
        if (name.size() < 5 || name.compare(name.size() - 5, 5, ".json") != 0) continue;  // bukan .json.tmp

        const std::string filepath = legacyPendingDir + "/" + entry->d_name;
        std::ifstream f(filepath);
        if (!f.is_open()) continue;

        std::string topic;
        std::getline(f, topic);
        std::ostringstream ss;
        std::string line;
        while (std::getline(f, line)) {
            ss << line << '\n';
        }
        f.close();

        std::string payload = ss.str();
        while (!payload.empty() && (payload.back() == '\n' || payload.back() == '\r')) {
            payload.pop_back();
        }
        if (topic.empty() || payload.empty()) {
            std::cerr << "[MQTT] Skip bad pending file: " << filepath << '\n';
            continue;
        }

        const std::string type = inferPayloadType(topic);
        if (insert(topic, payload, type)) {
            if (unlink(filepath.c_str()) == 0) {
                migrated++;
                std::cerr << "[MQTT] Migrated pending: " << filepath << '\n';
            }
        } else {
            std::cerr << "[MQTT] Migrate failed: " << filepath
                      << " (" << m_impl->lastError << ")\n";
        }
    }
    closedir(dir);

    if (migrated > 0) {
        std::cerr << "[MQTT] Migrated " << migrated << " legacy pending file(s)\n";
    }
    return migrated;
}

void MqttOutbox::rotate(const MqttOutboxConfig& config) {
    if (!m_impl->connected) return;

    // retentionDays<=0 akan menghapus seluruh antrean
    const int days = std::max(config.retentionDays, 1);
    const sqlite3_int64 cutoff = static_cast<sqlite3_int64>(std::time(nullptr))
        - static_cast<sqlite3_int64>(days) * 86400LL;

    // Urut id (bukan created_at): lompatan jam tidak mengacak baris mana yang tertua.
    // Batas ukuran: pertahankan baris terbaru yang jumlah payload-nya <= maxTotalBytes (window, 1 statement).
    struct Step { const char* sql; sqlite3_int64 arg; };
    const Step steps[] = {
        {"DELETE FROM TBL_MQTT_OUTBOX WHERE created_at < ?", cutoff},
        {"DELETE FROM TBL_MQTT_OUTBOX WHERE id IN "
         "(SELECT id FROM TBL_MQTT_OUTBOX ORDER BY id DESC LIMIT -1 OFFSET ?)",
         static_cast<sqlite3_int64>(std::max(config.maxRows, 1))},
        {"DELETE FROM TBL_MQTT_OUTBOX WHERE id IN (SELECT id FROM ("
         "SELECT id, SUM(LENGTH(payload)) OVER (ORDER BY id DESC) AS run FROM TBL_MQTT_OUTBOX"
         ") WHERE run > ?)", static_cast<sqlite3_int64>(config.maxTotalBytes)},
    };
    for (const Step& st : steps) {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(m_impl->db, st.sql, -1, &stmt, nullptr) != SQLITE_OK) {
            m_impl->lastError = sqlite3_errmsg(m_impl->db);
            continue;
        }
        sqlite3_bind_int64(stmt, 1, st.arg);
        if (sqlite3_step(stmt) != SQLITE_DONE) m_impl->lastError = sqlite3_errmsg(m_impl->db);
        sqlite3_finalize(stmt);
    }
    // diskThresholdPct tidak dipakai lagi: ukuran sudah dibatasi lewat maxTotalBytes
}

void MqttOutbox::checkpoint() {
    if (m_impl->db != nullptr) {
        sqlite3_wal_checkpoint_v2(m_impl->db, nullptr,
            SQLITE_CHECKPOINT_PASSIVE, nullptr, nullptr);
    }
}

std::string MqttOutbox::getLastError() const {
    return m_impl->lastError;
}

}  // namespace inclinometer
