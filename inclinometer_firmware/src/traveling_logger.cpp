#include "inclinometer/traveling_logger.hpp"

#include <atomic>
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

// [ponytail: file write uses C-style fopen/fflush for corruption resistance]
// upgrade to: open/fwrite/fsync when full journal is needed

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
                std::cerr << "TravelingLogger: mkdir gagal: " << partial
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

std::string formatDate(const std::tm& t) {
    char buf[16];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d", &t);
    return buf;
}

std::string formatTime(const std::tm& t) {
    char buf[16];
    std::strftime(buf, sizeof(buf), "%H:%M:%S", &t);
    return buf;
}

std::string formatDuration(uint32_t totalSeconds) {
    uint32_t hours = totalSeconds / 3600;
    uint32_t minutes = (totalSeconds % 3600) / 60;
    uint32_t seconds = totalSeconds % 60;
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%02u:%02u:%02u", hours, minutes, seconds);
    return buf;
}

// FR5: durations come from steady_clock only; a negative span clamps to 0.
uint32_t steadySeconds(std::chrono::steady_clock::time_point from,
                       std::chrono::steady_clock::time_point to) {
    const auto secs = std::chrono::duration_cast<std::chrono::seconds>(to - from).count();
    if (secs <= 0) return 0;
    if (secs > static_cast<long long>(UINT32_MAX)) return UINT32_MAX;
    return static_cast<uint32_t>(secs);
}

uint32_t clampTotal(uint64_t total) {
    return total > UINT32_MAX ? UINT32_MAX : static_cast<uint32_t>(total);
}

// FR15: daily file and folder come from the event START time.
std::string getLogFilePath(const std::string& logDir, const std::string& unitName,
                           const std::tm& startTm) {
    const std::string unitDir = logDir + "/" + sanitizeName(unitName);
    char yearSuffix[32];
    char monthSuffix[32];
    std::snprintf(yearSuffix, sizeof(yearSuffix), "Year_%04d", startTm.tm_year + 1900);
    std::snprintf(monthSuffix, sizeof(monthSuffix), "Month_%02d", startTm.tm_mon + 1);
    const std::string monthDir = unitDir + "/" + yearSuffix + "/" + monthSuffix;

    char fileName[256];
    const int n = std::snprintf(fileName, sizeof(fileName), "eventtravel_%s_%04d%02d%02d.txt",
                                sanitizeName(unitName).c_str(),
                                startTm.tm_year + 1900, startTm.tm_mon + 1, startTm.tm_mday);
    if (n < 0 || static_cast<std::size_t>(n) >= sizeof(fileName)) {
        std::cerr << "TravelingLogger: nama file log terpotong\n";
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

struct TravelingLogger::Impl {
    TravelingLoggerConfig config;
    bool initialized = false;
    bool prevTraveling = false;
    bool firstUpdate = true;

    // Read from the realtime writer thread while update() runs on the sensor
    // loop thread (FR15).
    std::atomic<bool> currentlyTraveling{false};
    std::atomic<uint32_t> totalDurationSeconds{0};

    // Wall clock labels the event; steady clock measures its duration (FR5).
    std::time_t eventStartWall = 0;
    std::chrono::steady_clock::time_point eventStartSteady{};
    int eventCount = 0;

    std::mutex mutex;
    std::deque<std::pair<std::string, std::string>> pending;  // path, line

    void flushPendingLocked() {
        while (!pending.empty()) {
            if (!appendLine(pending.front().first, pending.front().second)) {
                std::cerr << "TravelingLogger: " << pending.size()
                          << " baris tertunda masih gagal ditulis\n";
                return;
            }
            pending.pop_front();
        }
    }

    void queueLineLocked(const std::string& path, const std::string& line) {
        if (pending.size() >= kMaxPendingLines) {
            std::cerr << "TravelingLogger: antrean penuh, baris event terlama dibuang\n";
            pending.pop_front();
        }
        pending.emplace_back(path, line);
    }
};

TravelingLogger::TravelingLogger()
    : m_impl(new Impl())
{
}

TravelingLogger::~TravelingLogger()
{
    delete m_impl;
}

void TravelingLogger::initialize(const TravelingLoggerConfig& config)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    m_impl->config = config;
    m_impl->initialized = true;
    m_impl->prevTraveling = false;
    m_impl->currentlyTraveling.store(false);
    m_impl->firstUpdate = true;
    m_impl->eventStartWall = 0;
    m_impl->eventStartSteady = {};
    m_impl->eventCount = 0;

    // FD1: totalDurationSeconds is NOT zeroed here. main.cpp restores HM from
    // the DB; zeroing it here loses HM whenever the DB is slow or unavailable.

    // Continue event numbering from today's file, same behavior as tilt logger.
    std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    m_impl->eventCount = countLines(getLogFilePath(config.logDirectory, config.unitName, local));

    std::cerr << "TravelingLogger: loaded " << m_impl->eventCount
              << " events (HM total loaded from DB at runtime)\n";
}

void TravelingLogger::update(bool isTraveling)
{
    if (!m_impl->initialized) return;

    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // FR15: retry anything the previous event could not write.
    m_impl->flushPendingLocked();

    // Skip first update (establish baseline)
    if (m_impl->firstUpdate) {
        m_impl->prevTraveling = isTraveling;
        m_impl->currentlyTraveling.store(isTraveling);
        if (isTraveling) {
            m_impl->eventStartWall = std::time(nullptr);
            m_impl->eventStartSteady = std::chrono::steady_clock::now();
        }
        m_impl->firstUpdate = false;
        return;
    }

    // Detect transition: Stationary -> Traveling (start event)
    if (isTraveling && !m_impl->prevTraveling) {
        m_impl->currentlyTraveling.store(true);
        m_impl->eventStartWall = std::time(nullptr);
        m_impl->eventStartSteady = std::chrono::steady_clock::now();
        std::cerr << "TravelingLogger: event started\n";
    }

    // Detect transition: Traveling -> Stationary (end event, save log)
    if (!isTraveling && m_impl->prevTraveling && m_impl->currentlyTraveling.load()) {
        const std::time_t endTime = std::time(nullptr);
        const std::time_t startTime = m_impl->eventStartWall;

        // FR5: steady clock, never wall clock, never negative.
        const uint32_t durationSec =
            steadySeconds(m_impl->eventStartSteady, std::chrono::steady_clock::now());

        m_impl->totalDurationSeconds.store(clampTotal(
            static_cast<uint64_t>(m_impl->totalDurationSeconds.load()) + durationSec));

        if (durationSec <= m_impl->config.minDurationSeconds) {
            std::cerr << "TravelingLogger: skipped event duration="
                      << formatDuration(durationSec)
                      << " threshold=" << formatDuration(m_impl->config.minDurationSeconds)
                      << '\n';
            m_impl->currentlyTraveling.store(false);
            m_impl->prevTraveling = isTraveling;
            return;
        }

        m_impl->eventCount++;

        std::tm startTm{};
        std::tm endTm{};
        localtime_r(&startTime, &startTm);
        localtime_r(&endTime, &endTm);

        const std::string startDate = formatDate(startTm);
        const std::string startTimeStr = formatTime(startTm);
        const std::string endDate = formatDate(endTm);
        const std::string endTimeStr = formatTime(endTm);

        const std::string durationCurrent = formatDuration(durationSec);
        const std::string durationTotal = formatDuration(m_impl->totalDurationSeconds.load());

        char timestamp[32];
        std::snprintf(timestamp, sizeof(timestamp), "%lld",
                      static_cast<long long>(endTime));

        std::string csvLine = std::string(timestamp) + ","
            + std::to_string(m_impl->eventCount) + ","
            + startDate + "," + startTimeStr + ","
            + endDate + "," + endTimeStr + ","
            + durationCurrent + "," + durationTotal + "\n";

        const std::string logFile =
            getLogFilePath(m_impl->config.logDirectory, m_impl->config.unitName, startTm);

        if (!appendLine(logFile, csvLine)) {
            std::cerr << "TravelingLogger: event #" << m_impl->eventCount
                      << " gagal ditulis, masuk antrean: " << logFile << '\n';
            m_impl->queueLineLocked(logFile, csvLine);
        } else {
            std::cerr << "TravelingLogger: event #" << m_impl->eventCount
                      << " duration=" << durationCurrent
                      << " total=" << durationTotal << '\n';
        }

        m_impl->currentlyTraveling.store(false);
    }

    m_impl->prevTraveling = isTraveling;
}

uint32_t TravelingLogger::totalTravelingSeconds() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    uint64_t total = m_impl->totalDurationSeconds.load();
    if (m_impl->currentlyTraveling.load()) {
        // FR5: the in-progress part also uses steady time.
        total += steadySeconds(m_impl->eventStartSteady, std::chrono::steady_clock::now());
    }
    return clampTotal(total);
}

int TravelingLogger::eventCount() const
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    return m_impl->eventCount;
}

void TravelingLogger::resetTotal()
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);

    // FD1: reset the total only; eventCount keeps counting.
    m_impl->totalDurationSeconds.store(0);
    m_impl->eventStartWall = 0;
    m_impl->eventStartSteady = {};
    m_impl->prevTraveling = false;
    m_impl->currentlyTraveling.store(false);
    m_impl->firstUpdate = true;
    std::cerr << "TravelingLogger: HM reset to 0\n";
}

void TravelingLogger::setTotal(uint32_t totalSeconds)
{
    m_impl->totalDurationSeconds.store(totalSeconds);
}

void TravelingLogger::setEventCount(int count)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->eventCount = count;
}

void TravelingLogger::setMinDurationSeconds(uint32_t minDurationSeconds)
{
    std::lock_guard<std::mutex> lock(m_impl->mutex);
    m_impl->config.minDurationSeconds = minDurationSeconds;
}

}  // namespace inclinometer
