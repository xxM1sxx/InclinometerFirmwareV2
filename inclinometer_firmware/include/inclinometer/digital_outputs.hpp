#pragma once

#include "inclinometer/merge_logic.hpp"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <mutex>
#include <thread>

namespace inclinometer {

class DigitalOutputs {
public:
    ~DigitalOutputs();

    void initialize();
    void applyZone(ZoneStatus zone);
    void update();  // No-op now, kept for API compatibility
    void allOff();

    // Set buzzer volume level (0-100%)
    void setBuzzerVolume(int volumePercent);

private:
    bool initialized_ = false;
    std::atomic<bool> zoneApplied_{false};  // FR14: nothing is applied before the first applyZone()
    std::atomic<ZoneStatus> currentZone_{ZoneStatus::Safe};
    std::atomic<int> buzzerVolume_{100};  // Default full volume (100%)

    // Buzzer thread
    std::thread buzzerThread_;
    std::atomic<bool> buzzerRunning_{false};
    std::mutex zoneMutex_;
    std::condition_variable zoneCv_;

    // Blink timing (milliseconds)
    // Warning: ON 500ms, OFF 1000ms
    // Danger:  ON 500ms, OFF 500ms
    static constexpr int BuzzerOnTimeMs = 200;
    static constexpr int BuzzerOffWarningMs = 300;
    static constexpr int BuzzerOffDangerMs = 100;

    void buzzerThreadFunc();
};

}  // namespace inclinometer
