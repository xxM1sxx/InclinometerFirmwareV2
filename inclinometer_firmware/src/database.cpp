#include "inclinometer/database.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <iostream>
#include <sqlite3.h>

namespace inclinometer {

namespace {

// NaN/inf tidak boleh ter-bind (jadi NULL pada kolom NOT NULL)
double finiteOrZero(float v) { return std::isfinite(v) ? static_cast<double>(v) : 0.0; }

uint32_t clampU32(sqlite3_int64 v, sqlite3_int64 hi = 0xFFFFFFFFLL) {
    return static_cast<uint32_t>(std::min<sqlite3_int64>(std::max<sqlite3_int64>(v, 0), hi));
}

bool isFiniteIn(float v, float hi) { return std::isfinite(v) && v > 0.0F && v <= hi; }

bool validName(const std::string& v) {
    if (v.empty() || v.size() > 32) return false;
    return std::all_of(v.begin(), v.end(), [](unsigned char c) {
        return std::isalnum(c) || c == '_' || c == '-';
    });
}

// Path perangkat sensor: harus di /dev/, tapi tolak node berbahaya (bisa menggantung
// firmware root atau membaca memori kernel). Denylist, bukan whitelist tty, supaya
// path eksotis (/dev/rfcomm0, symlink pabrikan) tetap boleh.
bool validSerialPath(const std::string& p) {
    if (p.rfind("/dev/", 0) != 0 || p.size() <= 5) return false;
    static const char* denied[] = {
        "/dev/mem", "/dev/kmem", "/dev/port", "/dev/zero", "/dev/null",
        "/dev/random", "/dev/urandom", "/dev/full", "/dev/tty"
    };
    for (const char* d : denied) {
        if (p == d) return false;
    }
    return true;
}

}  // namespace

struct Database::Impl {
    sqlite3* db = nullptr;
    bool connected = false;
    std::string lastError;
};

Database::Database()
    : m_impl(new Impl())
{
}

Database::~Database()
{
    close();
    delete m_impl;
}

bool Database::open(const std::string& dbPath)
{
    close();
    // Tanpa SQLITE_OPEN_CREATE: file hilang = gagal, bukan DB kosong baru
    int rc = sqlite3_open_v2(dbPath.c_str(), &m_impl->db, SQLITE_OPEN_READWRITE, nullptr);
    if (rc != SQLITE_OK) {
        m_impl->lastError = std::string("Cannot open database: ") + sqlite3_errmsg(m_impl->db);
        sqlite3_close(m_impl->db);
        m_impl->db = nullptr;
        return false;
    }

    // busy_timeout dulu supaya PRAGMA berikutnya ikut menunggu bila web sedang menulis
    sqlite3_busy_timeout(m_impl->db, 5000);

    // WAL: web PHP membaca sementara firmware menulis
    sqlite3_stmt* st = nullptr;
    if (sqlite3_prepare_v2(m_impl->db, "PRAGMA journal_mode=WAL;", -1, &st, nullptr) == SQLITE_OK) {
        const char* mode = sqlite3_step(st) == SQLITE_ROW
            ? reinterpret_cast<const char*>(sqlite3_column_text(st, 0)) : nullptr;
        if (!mode || std::strcmp(mode, "wal") != 0) {
            std::cerr << "[DB] journal_mode bukan WAL: " << (mode ? mode : sqlite3_errmsg(m_impl->db)) << '\n';
        }
    }
    sqlite3_finalize(st);
    sqlite3_exec(m_impl->db, "PRAGMA synchronous=NORMAL;", nullptr, nullptr, nullptr);

    m_impl->connected = true;
    return true;
}

void Database::close()
{
    if (m_impl->db != nullptr) {
        sqlite3_wal_checkpoint_v2(m_impl->db, nullptr,
            SQLITE_CHECKPOINT_TRUNCATE, nullptr, nullptr);
        sqlite3_close(m_impl->db);
        m_impl->db = nullptr;
    }
    m_impl->connected = false;
}

bool Database::isOpen() const
{
    return m_impl->connected;
}

bool Database::loadSettings(DatabaseSettings& settings)
{
    if (!m_impl->connected) {
        m_impl->lastError = "Database not open";
        return false;
    }

    const char* sql = "SELECT sensor_a, sensor_b, warning_percent, "
                      "pitch_diam, roll_diam, incline_diam, "
                      "pitch_travel, roll_travel, incline_travel, "
                      "vdiv_ratio, voltage_threshold, "
                      "COALESCE(tilt_threshold_time_sec, 0), "
                      "COALESCE(travel_threshold_time_sec, 0), "
                      "unit_id_char, unit_id_number, "
                      "COALESCE(brand, ''), tenant, site, COALESCE(unit_type, '') "
                      "FROM TBL_INCLINO_SETTINGS WHERE id=1";
    const char* legacySqlWithThreshold = "SELECT sensor_a, sensor_b, warning_percent, "
                                         "pitch_diam, roll_diam, incline_diam, "
                                         "pitch_travel, roll_travel, incline_travel, "
                                         "vdiv_ratio, voltage_threshold, "
                                         "COALESCE(tilt_threshold_time_sec, 0), "
                                         "COALESCE(travel_threshold_time_sec, 0), "
                                         "unit_id_char, unit_id_number, "
                                         "COALESCE(brand, ''), tenant, site "
                                         "FROM TBL_INCLINO_SETTINGS WHERE id=1";
    const char* legacySql = "SELECT sensor_a, sensor_b, warning_percent, "
                            "pitch_diam, roll_diam, incline_diam, "
                            "pitch_travel, roll_travel, incline_travel, "
                            "vdiv_ratio, voltage_threshold, "
                            "unit_id_char, unit_id_number, "
                            "COALESCE(brand, ''), tenant, site "
                            "FROM TBL_INCLINO_SETTINGS WHERE id=1";

    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        rc = sqlite3_prepare_v2(m_impl->db, legacySqlWithThreshold, -1, &stmt, nullptr);
        if (rc != SQLITE_OK) {
            rc = sqlite3_prepare_v2(m_impl->db, legacySql, -1, &stmt, nullptr);
        }
        if (rc != SQLITE_OK) {
            m_impl->lastError = std::string("Prepare failed: ") + sqlite3_errmsg(m_impl->db);
            return false;
        }
    }

    rc = sqlite3_step(stmt);
    if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        m_impl->lastError = std::string("Settings read failed: ") + sqlite3_errmsg(m_impl->db);
        sqlite3_finalize(stmt);
        return false;
    }
    if (rc == SQLITE_ROW) {
        const char* sensorA = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        const char* sensorB = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 1));
        settings.sensorA = sensorA ? sensorA : "";
        settings.sensorB = sensorB ? sensorB : "";
        settings.warningPercent = static_cast<float>(sqlite3_column_double(stmt, 2));
        settings.pitchDiam = static_cast<float>(sqlite3_column_double(stmt, 3));
        settings.rollDiam = static_cast<float>(sqlite3_column_double(stmt, 4));
        settings.inclineDiam = static_cast<float>(sqlite3_column_double(stmt, 5));
        settings.pitchTravel = static_cast<float>(sqlite3_column_double(stmt, 6));
        settings.rollTravel = static_cast<float>(sqlite3_column_double(stmt, 7));
        settings.inclineTravel = static_cast<float>(sqlite3_column_double(stmt, 8));
        settings.vdivRatio = static_cast<float>(sqlite3_column_double(stmt, 9));
        settings.voltageThreshold = static_cast<float>(sqlite3_column_double(stmt, 10));
        const int columnCount = sqlite3_column_count(stmt);
        const bool hasThresholdTimeColumns = columnCount >= 18;
        const bool hasUnitTypeColumn = columnCount >= 19;
        settings.tiltThresholdTimeSec = hasThresholdTimeColumns
            ? clampU32(sqlite3_column_int64(stmt, 11), 86400) : 0U;
        settings.travelThresholdTimeSec = hasThresholdTimeColumns
            ? clampU32(sqlite3_column_int64(stmt, 12), 86400) : 0U;
        const int unitCharIndex = hasThresholdTimeColumns ? 13 : 11;
        const int unitNumberIndex = hasThresholdTimeColumns ? 14 : 12;
        const int brandIndex = hasThresholdTimeColumns ? 15 : 13;
        const int tenantIndex = hasThresholdTimeColumns ? 16 : 14;
        const int siteIndex = hasThresholdTimeColumns ? 17 : 15;
        const int unitTypeIndex = hasUnitTypeColumn ? 18 : -1;
        const char* unitIdChar = reinterpret_cast<const char*>(sqlite3_column_text(stmt, unitCharIndex));
        settings.unitIdChar = unitIdChar ? unitIdChar : "CE";
        settings.unitIdNumber = static_cast<uint16_t>(clampU32(sqlite3_column_int64(stmt, unitNumberIndex), 65535));
        const char* brand = reinterpret_cast<const char*>(sqlite3_column_text(stmt, brandIndex));
        settings.brand = (brand && brand[0] != '\0') ? brand : "";
        const char* tenant = reinterpret_cast<const char*>(sqlite3_column_text(stmt, tenantIndex));
        settings.tenant = (tenant && tenant[0] != '\0') ? tenant : "tenant0";
        const char* site = reinterpret_cast<const char*>(sqlite3_column_text(stmt, siteIndex));
        settings.site = (site && site[0] != '\0') ? site : "site0";
        const char* unitType = (unitTypeIndex >= 0)
            ? reinterpret_cast<const char*>(sqlite3_column_text(stmt, unitTypeIndex))
            : nullptr;
        settings.unitType = (unitType && unitType[0] != '\0') ? unitType : "";
    } else {
        m_impl->lastError = "No settings row found";
        sqlite3_finalize(stmt);
        return false;
    }

    sqlite3_finalize(stmt);

    // Load MQTT broker and port from TBL_MQTT_SETTING
    const char* sqlMqtt = "SELECT Mqtt_ipbroker, Mqtt_port FROM TBL_MQTT_SETTING LIMIT 1";
    sqlite3_stmt* stmtMqtt = nullptr;
    rc = sqlite3_prepare_v2(m_impl->db, sqlMqtt, -1, &stmtMqtt, nullptr);
    if (rc == SQLITE_OK) {
        const int mrc = sqlite3_step(stmtMqtt);
        if (mrc != SQLITE_ROW && mrc != SQLITE_DONE) {
            m_impl->lastError = std::string("MQTT setting read failed: ") + sqlite3_errmsg(m_impl->db);
        }
        if (mrc == SQLITE_ROW) {
            const char* host = reinterpret_cast<const char*>(sqlite3_column_text(stmtMqtt, 0));
            settings.mqttHost = (host && host[0] != '\0') ? host : "";
            settings.mqttPort = sqlite3_column_int(stmtMqtt, 1);
            if (settings.mqttPort <= 0) settings.mqttPort = 8883;
        }
        sqlite3_finalize(stmtMqtt);
    }

    return true;
}

bool Database::writeRealtime(const RealtimeData& data)
{
    if (!m_impl->connected) {
        m_impl->lastError = "Database not open";
        return false;
    }

    const char* sql = "UPDATE TBL_INCLINO_REALTIME SET "
                      "sensor1_ok=?, sensor2_ok=?, "
                      "pitch=?, roll=?, incline=?, temperature=?, heading=?, "
                      "traveling=?, "
                      "pitch_zone=?, roll_zone=?, incline_zone=?, event_zone=?, "
                      "timestamp=?, adc_voltage=?, actual_voltage=?, "
                      "hm_total_seconds=COALESCE(?,hm_total_seconds), event_count=?, tilt_event_count=? "
                      "WHERE id=1";

    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        m_impl->lastError = std::string("Prepare failed: ") + sqlite3_errmsg(m_impl->db);
        return false;
    }

    // Get current timestamp
    std::string ts = data.timestamp;
    if (ts.empty()) {
        std::time_t now = std::time(nullptr);
        std::tm local{};
        char buf[32] = "";
        if (localtime_r(&now, &local) != nullptr) {
            std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &local);
        }
        ts = buf;
    }

    sqlite3_bind_int(stmt, 1, data.sensor1Ok ? 1 : 0);
    sqlite3_bind_int(stmt, 2, data.sensor2Ok ? 1 : 0);
    sqlite3_bind_double(stmt, 3, finiteOrZero(data.pitch));
    sqlite3_bind_double(stmt, 4, finiteOrZero(data.roll));
    sqlite3_bind_double(stmt, 5, finiteOrZero(data.incline));
    sqlite3_bind_double(stmt, 6, finiteOrZero(data.temperature));
    sqlite3_bind_double(stmt, 7, finiteOrZero(data.heading));
    sqlite3_bind_int(stmt, 8, data.traveling ? 1 : 0);
    sqlite3_bind_text(stmt, 9, data.pitchZone.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 10, data.rollZone.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 11, data.inclineZone.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 12, data.eventZone.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_text(stmt, 13, ts.c_str(), -1, SQLITE_TRANSIENT);
    sqlite3_bind_double(stmt, 14, finiteOrZero(data.adcVoltage));
    sqlite3_bind_double(stmt, 15, finiteOrZero(data.actualVoltage));
    if (data.hmValid) {
        sqlite3_bind_int64(stmt, 16, static_cast<sqlite3_int64>(data.hmTotalSeconds));
    } else {
        sqlite3_bind_null(stmt, 16);
    }
    sqlite3_bind_int64(stmt, 17, static_cast<sqlite3_int64>(data.eventCount));
    sqlite3_bind_int64(stmt, 18, static_cast<sqlite3_int64>(data.tiltEventCount));

    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        m_impl->lastError = std::string("Write failed: ") + sqlite3_errmsg(m_impl->db);
        return false;
    }
    if (sqlite3_changes(m_impl->db) != 1) {
        m_impl->lastError = "Row id=1 tidak ada";
        return false;
    }

    return true;
}

bool Database::saveFirmwareVersion(const std::string& version)
{
    if (!m_impl->connected) {
        m_impl->lastError = "Database not open";
        return false;
    }

    const char* sql = "UPDATE logger_settings SET version_firmware=? WHERE id=1";
    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        m_impl->lastError = std::string("Prepare failed: ") + sqlite3_errmsg(m_impl->db);
        return false;
    }

    sqlite3_bind_text(stmt, 1, version.c_str(), -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);

    if (rc != SQLITE_DONE) {
        m_impl->lastError = std::string("Save firmware version failed: ") + sqlite3_errmsg(m_impl->db);
        return false;
    }

    return true;
}

std::string Database::getLastError() const
{
    return m_impl->lastError;
}

std::string Database::readCommand()
{
    if (!m_impl->connected) return "";

    const char* sql = "SELECT command FROM TBL_INCLINO_REALTIME WHERE id=1";
    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK) {
        m_impl->lastError = std::string("readCommand prepare failed: ") + sqlite3_errmsg(m_impl->db);
        return "";
    }

    std::string cmd;
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        const char* text = reinterpret_cast<const char*>(sqlite3_column_text(stmt, 0));
        if (text && text[0] != '\0') {
            cmd = text;
        }
    } else if (rc != SQLITE_DONE) {
        m_impl->lastError = std::string("readCommand failed: ") + sqlite3_errmsg(m_impl->db);
    }
    sqlite3_finalize(stmt);
    if (cmd.empty()) return "";

    // Klaim atomik: perintah hanya dikembalikan bila kita yang berhasil mengosongkannya
    const char* clearSql = "UPDATE TBL_INCLINO_REALTIME SET command='' WHERE id=1 AND command=?";
    if (sqlite3_prepare_v2(m_impl->db, clearSql, -1, &stmt, nullptr) != SQLITE_OK) {
        m_impl->lastError = std::string("readCommand clear prepare failed: ") + sqlite3_errmsg(m_impl->db);
        return "";
    }
    sqlite3_bind_text(stmt, 1, cmd.c_str(), -1, SQLITE_TRANSIENT);
    rc = sqlite3_step(stmt);
    sqlite3_finalize(stmt);
    if (rc != SQLITE_DONE) {
        m_impl->lastError = std::string("readCommand clear failed: ") + sqlite3_errmsg(m_impl->db);
        return "";
    }
    return sqlite3_changes(m_impl->db) == 1 ? cmd : "";
}

static bool loadRealtimeCounter(sqlite3* db, const char* sql, std::string& err, uint32_t& out)
{
    sqlite3_stmt* stmt = nullptr;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, nullptr) != SQLITE_OK) {
        err = std::string("Load counter prepare failed: ") + sqlite3_errmsg(db);
        return false;
    }
    bool ok = false;
    const int rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW && sqlite3_column_type(stmt, 0) != SQLITE_NULL) {
        out = clampU32(sqlite3_column_int64(stmt, 0));
        ok = true;
    } else if (rc != SQLITE_ROW && rc != SQLITE_DONE) {
        err = std::string("Load counter failed: ") + sqlite3_errmsg(db);
    } else {
        err = "Counter NULL atau baris id=1 tidak ada";
    }
    sqlite3_finalize(stmt);
    return ok;
}

bool Database::loadHmTotal(uint32_t& out)
{
    if (!m_impl->connected) return false;
    return loadRealtimeCounter(m_impl->db,
        "SELECT hm_total_seconds FROM TBL_INCLINO_REALTIME WHERE id=1", m_impl->lastError, out);
}

bool Database::loadEventCount(uint32_t& out)
{
    if (!m_impl->connected) return false;
    return loadRealtimeCounter(m_impl->db,
        "SELECT event_count FROM TBL_INCLINO_REALTIME WHERE id=1", m_impl->lastError, out);
}

int Database::loadLogRotation()
{
    if (!m_impl->connected) return 0;

    const char* sql = "SELECT logfile_day_rotation FROM logger_settings WHERE id=1";
    sqlite3_stmt* stmt = nullptr;
    int rc = sqlite3_prepare_v2(m_impl->db, sql, -1, &stmt, nullptr);
    if (rc != SQLITE_OK) return 0;

    int months = 0;
    rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        months = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return months;
}

void Database::checkpoint()
{
    if (m_impl->db != nullptr) {
        sqlite3_wal_checkpoint_v2(m_impl->db, nullptr,
            SQLITE_CHECKPOINT_PASSIVE, nullptr, nullptr);
    }
}

bool validateSettings(const DatabaseSettings& s, std::string& err)
{
    auto fail = [&err](const char* field) { err = field; return false; };

    if (!(std::isfinite(s.warningPercent) && s.warningPercent > 0.0F && s.warningPercent <= 100.0F))
        return fail("warning_percent");
    if (!isFiniteIn(s.pitchDiam, 90.0F)) return fail("pitch_diam");
    if (!isFiniteIn(s.rollDiam, 90.0F)) return fail("roll_diam");
    if (!isFiniteIn(s.inclineDiam, 90.0F)) return fail("incline_diam");
    if (!isFiniteIn(s.pitchTravel, 90.0F)) return fail("pitch_travel");
    if (!isFiniteIn(s.rollTravel, 90.0F)) return fail("roll_travel");
    if (!isFiniteIn(s.inclineTravel, 90.0F)) return fail("incline_travel");
    if (!isFiniteIn(s.vdivRatio, 1000.0F)) return fail("vdiv_ratio");
    if (!isFiniteIn(s.voltageThreshold, 1000.0F)) return fail("voltage_threshold");
    if (s.unitIdChar.empty()) return fail("unit_id_char");
    if (s.unitIdNumber < 1) return fail("unit_id_number");
    if (!validName(s.tenant)) return fail("tenant");
    if (!validName(s.site)) return fail("site");
    for (const std::string* p : {&s.sensorA, &s.sensorB}) {
        if (!validSerialPath(*p))
            return fail(p == &s.sensorA ? "sensor_a" : "sensor_b");
    }
    if (s.sensorA == s.sensorB) return fail("sensor_a == sensor_b");
    if (s.mqttPort < 1 || s.mqttPort > 65535) return fail("mqtt_port");
    return true;
}

}  // namespace inclinometer
