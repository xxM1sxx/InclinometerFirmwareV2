#include "inclinometer/digital_outputs.hpp"

#include "vimo_gpio.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>

namespace inclinometer {
namespace {

// Logic levels per output type:
//   Strobo & Buzzer: active-low  (GPIO 0 = ON, GPIO 1 = OFF)
//   Pilot lamps:     active-high (GPIO 1 = ON, GPIO 0 = OFF)

struct OutputPin {
    const char* name;
    std::uint8_t gpio;
    bool activeLow;  // true = active-low, false = active-high
};

constexpr OutputPin Strobo{"Strobo", 77, true};           // active-low
constexpr OutputPin LampKuning{"Lamp kuning", 69, false}; // active-high
constexpr OutputPin LampMerah{"Lamp merah", 67, false};   // active-high
constexpr OutputPin LampHijau{"Lamp hijau", 68, false};   // active-high
constexpr OutputPin Buzzer{"Buzzer", 76, true};           // active-low

constexpr std::array<OutputPin, 5> AllOutputs{{
    Strobo,
    LampKuning,
    LampMerah,
    LampHijau,
    Buzzer
}};

// Indices of the zone-driven outputs (buzzer blinks on its own timing).
constexpr std::size_t StroboIndex = 0;
constexpr std::size_t LampKuningIndex = 1;
constexpr std::size_t LampMerahIndex = 2;
constexpr std::size_t LampHijauIndex = 3;
constexpr std::size_t StaticOutputCount = 4;

void throwGpioError(const char* action, const OutputPin& pin) {
    throw std::runtime_error(std::string(action) + " gagal untuk " +
                             pin.name + " GPIO " + std::to_string(pin.gpio));
}

std::uint8_t levelFor(const OutputPin& pin, bool on) {
    return pin.activeLow ? (on ? 0 : 1) : (on ? 1 : 0);
}

// FR14: every gpio write result is checked. Logged instead of thrown because
// this also runs in the output worker thread, where an exception terminates.
bool setOutput(const OutputPin& pin, bool on) {
    if (gpio_setval(pin.gpio, levelFor(pin, on)) != GPIO_OK) {
        std::cerr << "DigitalOutputs: gagal menulis " << pin.name
                  << " GPIO " << static_cast<int>(pin.gpio) << '\n';
        return false;
    }
    return true;
}

// Export GPIO and set direction with correct initial OFF state.
void setupOutputOff(const OutputPin& pin) {
    if (gpio_export(pin.gpio) != GPIO_OK) {
        throwGpioError("gpio_export", pin);
    }

    char path[64];
    const int n = std::snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/direction", pin.gpio);
    if (n < 0 || static_cast<std::size_t>(n) >= sizeof(path)) {
        throwGpioError("gpio direction path", pin);
    }

    FILE* fl = std::fopen(path, "w");
    if (fl == nullptr) {
        throwGpioError("gpio direction open", pin);
    }

    const char* initDir = pin.activeLow ? "high" : "low";
    if (std::fprintf(fl, "%s", initDir) < 0 || std::fflush(fl) != 0) {
        std::fclose(fl);
        throwGpioError("gpio direction write", pin);
    }
    if (std::fclose(fl) != 0) {
        throwGpioError("gpio direction close", pin);
    }
}

}  // namespace

DigitalOutputs::~DigitalOutputs() {
    allOff();
}

void DigitalOutputs::initialize() {
    // FR14: a second initialize() must not start a second worker thread.
    if (initialized_) {
        return;
    }

    // All outputs go OFF; no zone is assumed until the first applyZone().
    for (const auto& pin : AllOutputs) {
        setupOutputOff(pin);
    }

    initialized_ = true;
    zoneApplied_.store(false);
    currentZone_.store(ZoneStatus::Safe);
    buzzerVolume_.store(100);

    // Start output worker thread. It owns lamp/strobo/buzzer GPIO timing.
    buzzerRunning_.store(true);
    buzzerThread_ = std::thread(&DigitalOutputs::buzzerThreadFunc, this);
}

void DigitalOutputs::setBuzzerVolume(int volumePercent) {
    if (volumePercent < 0) {
        buzzerVolume_.store(0);
    } else if (volumePercent > 100) {
        buzzerVolume_.store(100);
    } else {
        buzzerVolume_.store(volumePercent);
    }
}

void DigitalOutputs::applyZone(ZoneStatus zone) {
    if (!initialized_) {
        return;
    }

    {
        // FR14: store the zone under the mutex so the worker cannot miss the wakeup.
        std::lock_guard<std::mutex> lock(zoneMutex_);
        if (zoneApplied_.load() && currentZone_.load() == zone) {
            return;
        }
        currentZone_.store(zone);
        zoneApplied_.store(true);
    }
    zoneCv_.notify_one();
}

void DigitalOutputs::update() {
    // No-op: buzzer now runs in its own thread
    // Kept for API compatibility with main.cpp
}

void DigitalOutputs::buzzerThreadFunc() {
    // Last state written per pin, so a zone change only touches pins that change
    // (no flicker) while the periodic re-assert below can still recover a pin.
    std::array<bool, AllOutputs.size()> desired{};
    std::array<bool, AllOutputs.size()> known{};

    auto staticDesired = [](ZoneStatus zone, std::size_t index) {
        switch (index) {
            case StroboIndex:      return zone == ZoneStatus::Danger;
            case LampKuningIndex:  return zone == ZoneStatus::Warning;
            case LampMerahIndex:   return zone == ZoneStatus::Danger;
            case LampHijauIndex:   return zone == ZoneStatus::Safe;
            default:               return false;  // buzzer is driven by blink timing
        }
    };

    auto applyStaticOutputs = [&](ZoneStatus zone) {
        for (std::size_t i = 0; i < StaticOutputCount; ++i) {
            const bool want = staticDesired(zone, i);
            if (known[i] && desired[i] == want) continue;
            if (setOutput(AllOutputs[i], want)) {
                desired[i] = want;
                known[i] = true;
            }
        }
    };

    // FR14: write the current static state again every second, even if unchanged.
    auto reassertStaticOutputs = [&]() {
        for (std::size_t i = 0; i < StaticOutputCount; ++i) {
            if (known[i] && !setOutput(AllOutputs[i], desired[i])) {
                known[i] = false;  // retry on the next re-assert
            }
        }
    };

    ZoneStatus appliedZone = ZoneStatus::Safe;
    bool haveAppliedZone = false;   // first applyZone() seen
    bool zoneWritten = false;       // static outputs written at least once
    bool buzzerOn = false;
    auto phaseStart = std::chrono::steady_clock::now();
    auto lastAssert = phaseStart;

    while (buzzerRunning_.load()) {
        // FR14: wait for the first real zone; no "assumed Safe" lamp at boot.
        if (!haveAppliedZone) {
            std::unique_lock<std::mutex> lock(zoneMutex_);
            zoneCv_.wait(lock, [this] {
                return !buzzerRunning_.load() || zoneApplied_.load();
            });
            if (!buzzerRunning_.load()) break;
            haveAppliedZone = true;
        }

        const ZoneStatus zone = currentZone_.load();
        const auto now = std::chrono::steady_clock::now();

        if (!zoneWritten || zone != appliedZone) {
            applyStaticOutputs(zone);
            appliedZone = zone;
            zoneWritten = true;
            phaseStart = now;
            lastAssert = now;

            if (zone == ZoneStatus::Safe) {
                setOutput(Buzzer, false);
                buzzerOn = false;
            } else {
                buzzerOn = buzzerVolume_.load() > 0;
                setOutput(Buzzer, buzzerOn);
            }
        } else if (now - lastAssert >= std::chrono::seconds(1)) {
            reassertStaticOutputs();
            lastAssert = now;
        }

        if (zone == ZoneStatus::Safe) {
            std::unique_lock<std::mutex> lock(zoneMutex_);
            zoneCv_.wait_for(lock, std::chrono::milliseconds(250), [this, zone] {
                return !buzzerRunning_.load() || currentZone_.load() != zone;
            });
            continue;
        }

        const auto elapsedMs =
            std::chrono::duration_cast<std::chrono::milliseconds>(now - phaseStart).count();
        int offTimeMs = (zone == ZoneStatus::Warning) ? BuzzerOffWarningMs : BuzzerOffDangerMs;
        const int targetMs = buzzerOn ? BuzzerOnTimeMs : offTimeMs;
        const int waitMs = std::max(1, targetMs - static_cast<int>(elapsedMs));

        if (buzzerOn) {
            if (buzzerVolume_.load() <= 0 || elapsedMs >= BuzzerOnTimeMs) {
                setOutput(Buzzer, false);
                buzzerOn = false;
                phaseStart = now;
            }
        } else if (elapsedMs >= offTimeMs) {
            buzzerOn = buzzerVolume_.load() > 0;
            setOutput(Buzzer, buzzerOn);
            phaseStart = now;
        }

        std::unique_lock<std::mutex> lock(zoneMutex_);
        zoneCv_.wait_for(lock, std::chrono::milliseconds(waitMs), [this, zone] {
            return !buzzerRunning_.load() || currentZone_.load() != zone;
        });
    }

    // Ensure buzzer off on exit
    setOutput(Buzzer, false);
}

void DigitalOutputs::allOff() {
    if (!initialized_) {
        return;
    }

    // Stop buzzer thread
    buzzerRunning_.store(false);
    zoneCv_.notify_one();
    if (buzzerThread_.joinable()) {
        buzzerThread_.join();
    }

    for (const auto& pin : AllOutputs) {
        setOutput(pin, false);
    }
}

}  // namespace inclinometer
