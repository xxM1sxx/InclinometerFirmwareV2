#include "inclinometer/tilt_logger.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <deque>
#include <fcntl.h>
#include <fstream>
#include <iostream>
#include <mutex>
#include <sys/stat.h>
#include <unistd.h>

namespace inclinometer {

namespace {

constexpr std::size_t kMaxPendingLines = 100;

// FR15: unit name is used as a path component.
std::string sanitizeName(const std::string& in) {
    std::string out = in.empty() ? std::string("UNKNOWN") : in;
    for (char& c : out) {
        if (c == '/') c = '_';
    }
    std::size_t pos;
    while ((pos = out.find("..")) != std::string::npos) {
        out.replace(pos, 2, "__");
    }
    return out;
}

// mkdir -p; EEXIST is success so a retry after a full disk keeps working.
bool ensureDirs(const std::string& dir) {
    if (dir.empty()) return false;
    std::string partial;
    std::size_t i = 0;
    if (dir[0] == '/') {
        partial = "/";
        i = 1;
    }
    while (i <= dir.size()) {
        std::size_t next = dir.find('/', i);
        if (next == std::string::npos) next = dir.size();
        if (next > i) {
            if (!partial.empty() && partial.back() != '/') partial += '/';
            partial.append(dir, i, next - i);
            if (mkdir(partial.c_str(), 0755) != 0 && errno != EEXIST) {
                std::cerr << "TiltLogger: mkdir gagal: " << partial
                          << ": " << std::strerror(errno) << '\n';
                return false;
            }
        }
        i = next + 1;
    }
    return true;
}

std::string parentDir(const std::string& path) {
    const std::size_t slash = path.find_last_of('/');
    return (slash == std::string::npos) ? std::string(".") : path.substr(0, slash);
}

void fsyncDirectory(const std::string& filePath) {
    int fd = open(parentDir(filePath).c_str(), O_RDONLY | O_DIRECTORY);
    if (fd < 0) return;
    fsync(fd);
    close(fd);
}

// Every step is checked: a failed write must reach the pending queue (FR15).
bool appendLine(const std::string& path, const std::string& line) {
    if (path.empty() || !ensureDirs(parentDir(path))) return false;

    const bool existed = (access(path.c_str(), F_OK) == 0);
    FILE* f = std::fopen(path.c_str(), "a");
    if (f == nullptr) return false;

    bool ok = std::fprintf(f, "%s", line.c_str()) >= 0;
    if (ok && std::fflush(f) != 0) ok = false;
    if (ok && fsync(fileno(f)) != 0) ok = false;
    if (std::fclose(f) != 0) ok = false;
    if (ok && !existed) fsyncDirectory(path);
    return ok;
}

std::string fmtDate(const std::tm& t) {
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &t);
    return buf;
}

std::string fmtTime(const std::tm& t) {
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &t);
    return buf;
}

std::string fmtDuration(uint32_t sec) {
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", sec / 3600, (sec % 3600) / 60, sec % 60);
    return buf;
}

const char* zoneStr(ZoneStatus z) {
    return toString(z);
}

// FR5: durations come from steady_clock only; a negative span clamps to 0.
uint32_t steadySeconds(std::chrono::steady_clock::time_point from,
                       std::chrono::steady_clock::time_point to) {
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(to - from).count();
    if (secs <= 0) return 0;
    if (secs > static_cast<long long>(UINT32_MAX)) return UINT32_MAX;
    return static_cast<uint32_t>(secs);
}

// FR15: daily file and folder come from the event START time.
std::string getLogPath(const std::string& logDir, const std::string& unitName,
                       const std::tm& startTm) {
    const std::string unitDir = logDir + "/" + sanitizeName(unitName);
    char yearSuffix[32];
    char monthSuffix[32];
    std::snprintf(yearSuffix, sizeof(yearSuffix), "Year_%04d", startTm.tm_year + 1900);
    std::snprintf(monthSuffix, sizeof(monthSuffix), "Month_%02d", startTm.tm_mon + 1);
    const std::string monthDir = unitDir + "/" + yearSuffix + "/" + monthSuffix;

    char fileName[256];
    const int n = std::snprintf(fileName, sizeof(fileName), "eventmiring_%s_%04d%02d%02d.txt",
                                sanitizeName(unitName).c_str(),
                                startTm.tm_year + 1900, startTm.tm_mon + 1, startTm.tm_mday);
    if (n < 0 || static_cast<std::size_t>(n) >= sizeof(fileName)) {
        std::cerr << "TiltLogger: nama file log terpotong\n";
        return std::string();
    }
    return monthDir + "/" + fileName;
}

// FR15: a trailing line without '\n' is a torn write, not an event.
int countLines(const std::string& path) {
    std::ifstream f(path, std::ios::binary);
    if (!f.is_open()) return 0;
    int count = 0;
    char c;
    while (f.get(c)) {
        if (c == '\n') count++;
    }
    return count;
}

}  // namespace

struct TiltLogger::Impl {
    TiltLoggerConfig config;
    bool initialized = false;
    bool firstUpdate = true;

    // Event state
    bool inDangerEvent = false;
    std::time_t eventStartWall = 0;                               // label only
    std::chrono::steady_clock::time_point eventStartSteady{};     // durations
    TiltEventSnapshot startSnapshot;
    int eventCount = 0;

    std::mutex mutex;
    std::deque<std::pair<std::string, std::string>> pending;  // path, line

    void flushPendingLocked() {
        while (!pending.empty()) {
            if (!appendLine(pending.front().first, pending.front().second)) {
                std::cerr << "TiltLogger: " << pending.size()
                          << " baris tertunda masih gagal ditulis\n";
                return;
            }
            pending.pop_front();
        }
    }

    void queueLineLocked(const std::string& path, const std::string& line) {
        if (pending.size() >= kMaxPendingLines) {
            std::cerr << "TiltLogger: antrean penuh, baris event terlama dibuang\n";
            pending.pop_front();
        }
        pending.emplace_back(path, line);
    }
};

TiltLogger::TiltLogger()
    : m_impl(new Impl())
{
}

TiltLogger::~TiltLogger()
{
    delete m_impl;
}

void TiltLogger::initialize(const TiltLoggerConfig& config)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    m_impl->config = config;
    m_impl->initialized = true;
    m_impl->firstUpdate = true;
    m_impl->inDangerEvent = false;
    m_impl->eventStartWall = 0;
    m_impl->eventStartSteady = {};

    // Load existing event count from today's file
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    m_impl->eventCount = countLines(getLogPath(config.logDirectory, config.unitName, local));

    std::cerr << "TiltLogger: loaded " << m_impl->eventCount << " events\n";
}

void TiltLogger::update(ZoneStatus eventZone, const TiltEventSnapshot& snapshot)
{
    if (!m_impl->initialized) return;

    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // FR15: retry anything the previous event could not write.
    m_impl->flushPendingLocked();

    // Skip first update
    if (m_impl->firstUpdate) {
        m_impl->firstUpdate = false;
        if (eventZone == ZoneStatus::Danger) {
            m_impl->inDangerEvent = true;
            m_impl->eventStartWall = std::time(nullptr);
            m_impl->eventStartSteady = std::chrono::steady_clock::now();
            m_impl->startSnapshot = snapshot;
        }
        return;
    }

    // Detect entry into Danger (start event)
    if (eventZone == ZoneStatus::Danger && !m_impl->inDangerEvent) {
        m_impl->inDangerEvent = true;
        m_impl->eventStartWall = std::time(nullptr);
        m_impl->eventStartSteady = std::chrono::steady_clock::now();
        m_impl->startSnapshot = snapshot;
        std::cerr << "TiltLogger: danger event started\n";
    }

    // Detect exit from Danger to Warning/Safe (end event, save log)
    if (eventZone != ZoneStatus::Danger && m_impl->inDangerEvent) {
        const std::time_t endTime = std::time(nullptr);

        // FR5: steady clock, never wall clock, never negative.
        const uint32_t durationSec =
            steadySeconds(m_impl->eventStartSteady, std::chrono::steady_clock::now());

        if (durationSec <= m_impl->config.minDurationSeconds) {
            std::cerr << "TiltLogger: skipped event duration="
                      << fmtDuration(durationSec)
                      << " threshold=" << fmtDuration(m_impl->config.minDurationSeconds)
                      << '\n';
            m_impl->inDangerEvent = false;
            return;
        }

        m_impl->eventCount++;

        std::tm startTm{};
        std::tm endTm{};
        localtime_r(&m_impl->eventStartWall, &startTm);
        localtime_r(&endTime, &endTm);

        const std::string startDate = fmtDate(startTm);
        const std::string startTimeStr = fmtTime(startTm);
        const std::string endDate = fmtDate(endTm);
        const std::string endTimeStr = fmtTime(endTm);

        // Build CSV line - new format:
        // timestamp,count,start_date,start_time,event_flag_start,
        // status_pitch_start,status_roll_start,status_incline_start,
        // pitch1,roll1,incline1,status_traveling1,
        // end_date,end_time,event_flag_end,
        // status_pitch_end,status_roll_end,status_incline_end,
        // pitch2,roll2,incline2,status_traveling2,duration
        char timestamp[32];
        std::snprintf(timestamp, sizeof(timestamp), "%lld", static_cast<long long>(endTime));

        std::string csv;
        csv += std::string(timestamp) + ",";
        csv += std::to_string(m_impl->eventCount) + ",";
        csv += startDate + "," + startTimeStr + ",";

        // Event flag start + per-axis status start
        csv += std::string(zoneStr(m_impl->startSnapshot.eventZone)) + ",";
        csv += std::string(zoneStr(m_impl->startSnapshot.pitchZone)) + ",";
        csv += std::string(zoneStr(m_impl->startSnapshot.rollZone)) + ",";
        csv += std::string(zoneStr(m_impl->startSnapshot.inclineZone)) + ",";

        // Sensor data at start + traveling status start
        char numBuf[32];
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", m_impl->startSnapshot.pitch);
        csv += std::string(numBuf) + ",";
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", m_impl->startSnapshot.roll);
        csv += std::string(numBuf) + ",";
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", m_impl->startSnapshot.incline);
        csv += std::string(numBuf) + ",";
        csv += std::string(m_impl->startSnapshot.traveling ? "TRAVELING" : "STATIONARY") + ",";

        // End date/time + event flag end + per-axis status end (current exit snapshot)
        csv += endDate + "," + endTimeStr + ",";
        csv += std::string(zoneStr(eventZone)) + ",";
        csv += std::string(zoneStr(snapshot.pitchZone)) + ",";
        csv += std::string(zoneStr(snapshot.rollZone)) + ",";
        csv += std::string(zoneStr(snapshot.inclineZone)) + ",";

        // Sensor data at exit moment (warning/safe)
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", snapshot.pitch);
        csv += std::string(numBuf) + ",";
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", snapshot.roll);
        csv += std::string(numBuf) + ",";
        std::snprintf(numBuf, sizeof(numBuf), "%.2f", snapshot.incline);
        csv += std::string(numBuf) + ",";
        csv += std::string(snapshot.traveling ? "TRAVELING" : "STATIONARY") + ",";

        // Duration
        csv += fmtDuration(durationSec) + "\n";

        const std::string logFile =
            getLogPath(m_impl->config.logDirectory, m_impl->config.unitName, startTm);

        if (!appendLine(logFile, csv)) {
            std::cerr << "TiltLogger: event #" << m_impl->eventCount
                      << " gagal ditulis, masuk antrean: " << logFile << '\n';
            m_impl->queueLineLocked(logFile, csv);
        } else {
            std::cerr << "TiltLogger: event #" << m_impl->eventCount
                      << " duration=" << fmtDuration(durationSec) << '\n';
        }

        m_impl->inDangerEvent = false;
    }
}

int TiltLogger::eventCount() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->eventCount;
}

void TiltLogger::setMinDurationSeconds(uint32_t minDurationSeconds)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->config.minDurationSeconds = minDurationSeconds;
}

}  // namespace inclinometer
