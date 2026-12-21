#include "inclinometer/log_rotation.hpp"

#include <cerrno>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <dirent.h>
#include <iostream>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace inclinometer {

struct LogRotation::Impl {
    std::string logDirectory;
    std::string unitName;
    bool initialized = false;
    bool firstCheckDone = false;
    std::chrono::steady_clock::time_point lastCheck{};
};

LogRotation::LogRotation()
    : m_impl(new Impl())
{
}

LogRotation::~LogRotation()
{
    delete m_impl;
}

void LogRotation::initialize(const std::string& logDirectory, const std::string& unitName)
{
    m_impl->logDirectory = logDirectory;
    m_impl->unitName = unitName;
    m_impl->initialized = true;
    m_impl->firstCheckDone = false;
    m_impl->lastCheck = std::chrono::steady_clock::now();
    std::cerr << "LogRotation: initialized (" << logDirectory << "/" << unitName << ")\n";
}

namespace {

// Exactly `digits` decimal digits; anything else is not one of our folders.
bool parseNumber(const std::string& text, std::size_t digits, int& out)
{
    if (text.size() != digits) return false;
    int value = 0;
    for (char c : text) {
        if (c < '0' || c > '9') return false;
        value = value * 10 + (c - '0');
    }
    out = value;
    return true;
}

std::vector<std::string> listNames(const std::string& path)
{
    std::vector<std::string> names;
    DIR* dir = opendir(path.c_str());
    if (!dir) return names;

    while (struct dirent* entry = readdir(dir)) {
        if (std::strcmp(entry->d_name, ".") == 0 || std::strcmp(entry->d_name, "..") == 0)
            continue;
        names.emplace_back(entry->d_name);
    }
    closedir(dir);
    return names;
}

// FR16: lstat everywhere - a symlink is unlinked itself, never followed.
bool removeDirectoryRecursive(const std::string& path)
{
    bool ok = true;

    for (const auto& name : listNames(path)) {
        const std::string fullPath = path + "/" + name;
        struct stat st;
        if (lstat(fullPath.c_str(), &st) != 0) {
            std::cerr << "LogRotation: lstat gagal: " << fullPath
                      << ": " << std::strerror(errno) << '\n';
            ok = false;
            continue;
        }
        if (S_ISDIR(st.st_mode)) {
            if (!removeDirectoryRecursive(fullPath)) ok = false;
        } else if (unlink(fullPath.c_str()) != 0) {
            std::cerr << "LogRotation: unlink gagal: " << fullPath
                      << ": " << std::strerror(errno) << '\n';
            ok = false;
        }
    }

    if (rmdir(path.c_str()) != 0) {
        std::cerr << "LogRotation: rmdir gagal: " << path
                  << ": " << std::strerror(errno) << '\n';
        ok = false;
    }
    return ok;
}

}  // namespace

void LogRotation::check(int retentionMonths)
{
    if (!m_impl->initialized || retentionMonths <= 0) return;

    // FR16: first check 5 minutes after start, then hourly.
    const auto now = std::chrono::steady_clock::now();
    const auto interval = m_impl->firstCheckDone
                              ? std::chrono::hours(1)
                              : std::chrono::minutes(5);
    if (now - m_impl->lastCheck < interval) return;
    m_impl->lastCheck = now;
    m_impl->firstCheckDone = true;

    std::time_t t = std::time(nullptr);
    std::tm local{};
    localtime_r(&t, &local);
    const int curYear = local.tm_year + 1900;
    const int curMonth = local.tm_mon + 1;

    // FR16: no RTC / wrong clock -> deleting by date would destroy the wrong data.
    if (curYear < 2024) {
        std::cerr << "LogRotation: jam dinding " << curYear << " < 2024, rotasi dilewati\n";
        return;
    }

    const int curIndex = curYear * 12 + (curMonth - 1);
    const int cutoffIndex = curIndex - retentionMonths;  // older than this is deleted
    const int newestDeletable = curIndex - 2;            // never current/previous month
    if (cutoffIndex > newestDeletable) return;           // nothing old enough yet

    const std::string unitDir = m_impl->logDirectory + "/" + m_impl->unitName;
    const std::vector<std::string> yearNames = listNames(unitDir);
    if (yearNames.empty()) return;

    for (const auto& yearName : yearNames) {
        if (yearName.rfind("Year_", 0) != 0) continue;
        int year = 0;
        if (!parseNumber(yearName.substr(5), 4, year)) continue;

        const std::string yearDir = unitDir + "/" + yearName;
        struct stat st;
        if (lstat(yearDir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;

        bool deletedAny = false;
        for (const auto& monthName : listNames(yearDir)) {
            if (monthName.rfind("Month_", 0) != 0) continue;
            int month = 0;
            if (!parseNumber(monthName.substr(6), 2, month)) continue;
            if (month < 1 || month > 12) continue;

            const int index = year * 12 + (month - 1);
            if (index >= cutoffIndex || index > newestDeletable) continue;

            const std::string monthDir = yearDir + "/" + monthName;
            if (lstat(monthDir.c_str(), &st) != 0 || !S_ISDIR(st.st_mode)) continue;

            std::cerr << "LogRotation: deleting old logs: " << monthDir << '\n';
            if (removeDirectoryRecursive(monthDir)) deletedAny = true;
        }

        // Drop the Year_ folder once its last month is gone.
        if (deletedAny && rmdir(yearDir.c_str()) != 0 && errno != ENOTEMPTY) {
            std::cerr << "LogRotation: rmdir gagal: " << yearDir
                      << ": " << std::strerror(errno) << '\n';
        }
    }
}

}  // namespace inclinometer
