// Inclinometer Firmware 
// Maker: Qimtronics
// By : Fatih Nurrobi A
// Version : 1.1.0
#include "inclinometer/database.hpp"
#include "inclinometer/digital_outputs.hpp"
#include "inclinometer/log_rotation.hpp"
#include "inclinometer/merge_logic.hpp"
#include "inclinometer/mqtt_publisher.hpp"
#include "inclinometer/tilt_logger.hpp"
#include "inclinometer/traveling_input.hpp"
#include "inclinometer/traveling_logger.hpp"
#include "inclinometer/version.hpp"
#include "wt61.hpp"
#include "lcd_modbus_display.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cctype>
#include <cerrno>
#include <climits>
#include <cmath>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <exception>
#include <iomanip>
#include <iostream>
#include <mutex>
#include <optional>
#include <queue>
#include <stdexcept>
#include <sstream>
#include <string>
#include <thread>
#include <utility>

#include <fcntl.h>
#include <sys/file.h>
#include <sys/select.h>
#include <csignal>
#include <unistd.h>

namespace {

volatile std::sig_atomic_t g_running = 1;

struct AppOptions {
    std::string sensorADevice = "/dev/serial/by-path/platform-musb-hdrc.1-usb-0:1.2:1.0-port0"; //sensor Kanan 
    std::string sensorBDevice = "/dev/serial/by-path/platform-musb-hdrc.1-usb-0:1.3:1.0-port0"; //sensor Kiri
    int baudRate = 9600;
    int serialTimeoutMs = 20;
    int sensorStaleMs = 300;
    int outputIntervalMs = 200;
    int loopSleepMs = 5;
    int buzzerVolume = 100;  // 0-100%
    inclinometer::MergeConfig merge;
    inclinometer::ThresholdConfig threshold;                    // Threshold diam (stationary)
    inclinometer::ThresholdTravelingConfig thresholdTraveling;  // Threshold traveling
    inclinometer::TravelingInputConfig travelingInput;          // ADC config for mode detection
    bool enableDigitalOutputs = true;
    bool zeroOnStart = false;
    wt61::InstallationMode installationMode = wt61::InstallationMode::None;
    // LCD Display options
    bool enableDisplay = true;
    std::string displayPort = "/dev/ttyO4";
    int displaySlaveId = 3;
    int displayGpioDePin = 115;
    int displayIntervalMs = 1000;  // Send to display every 1 second
    // Database options
    std::string databasePath = "/home/user/Apps/qims_logger.db";
    bool enableDatabase = true;
    // MQTT options
    bool enableMqtt = true;
    inclinometer::MqttConfig mqtt;
};

struct SensorNode {
    std::string name;
    wt61::Sensor sensor;

    SensorNode(std::string nodeName, wt61::Config config)
        : name(std::move(nodeName)), sensor(std::move(config)) {}
};

using SensorList = std::array<SensorNode*, 2>;

inclinometer::SensorState makeSensorState(const std::optional<wt61::Sample>& sample,
                                          std::chrono::steady_clock::time_point now,
                                          int sensorStaleMs);

class SensorReaders {
public:
    SensorReaders(SensorList sensors, int sensorStaleMs)
        : sensorStaleMs_(sensorStaleMs)
    {
        workers_[0].node = sensors[0];
        workers_[1].node = sensors[1];
    }

    ~SensorReaders() {
        stop();
    }

    void start() {
        if (running_.exchange(true)) {
            return;
        }

        for (auto& worker : workers_) {
            worker.thread = std::thread(&SensorReaders::readerLoop, this, std::ref(worker));
        }
    }

    void stop() {
        if (!running_.exchange(false)) {
            return;
        }

        for (auto& worker : workers_) {
            if (worker.thread.joinable()) {
                worker.thread.join();
            }
        }
    }

    std::array<inclinometer::SensorState, 2> readStates() const {
        const auto now = std::chrono::steady_clock::now();
        return {{
            makeSensorState(copyLatest(workers_[0]), now, sensorStaleMs_),
            makeSensorState(copyLatest(workers_[1]), now, sensorStaleMs_)
        }};
    }

    std::array<std::optional<wt61::Sample>, 2> readSamples() const {
        return {{
            copyLatest(workers_[0]),
            copyLatest(workers_[1])
        }};
    }

    void sendCommandToAll(wt61::Command command, const std::string& label) {
        for (auto& worker : workers_) {
            std::lock_guard<std::mutex> lock(worker.ioMutex);
            try {
                worker.node->sensor.sendCommand(command);
                std::cerr << "Command " << label << " dikirim ke sensor "
                          << worker.node->name << '\n';
            } catch (const std::exception& ex) {
                std::cerr << "WARNING: Command " << label << " gagal ke sensor "
                          << worker.node->name << ": " << ex.what() << '\n';
            }
        }
    }

private:
    struct Worker {
        SensorNode* node = nullptr;
        mutable std::mutex ioMutex;
        mutable std::mutex sampleMutex;
        std::optional<wt61::Sample> latestSample;
        std::thread thread;
    };

    static std::optional<wt61::Sample> copyLatest(const Worker& worker) {
        std::lock_guard<std::mutex> lock(worker.sampleMutex);
        return worker.latestSample;
    }

    void readerLoop(Worker& worker) {
        using Clock = std::chrono::steady_clock;
        int backoffMs = 1000;
        auto lastLog = Clock::now() - std::chrono::seconds(60);

        while (running_.load()) {
            std::string error;
            try {
                std::optional<wt61::Sample> sample;
                {
                    std::lock_guard<std::mutex> lock(worker.ioMutex);
                    sample = worker.node->sensor.readSample();
                }

                if (sample.has_value()) {
                    backoffMs = 1000;
                    std::lock_guard<std::mutex> lock(worker.sampleMutex);
                    worker.latestSample = sample;
                }
            } catch (const std::exception& ex) {
                error = ex.what();
            } catch (...) {
                error = "unknown exception";
            }

            if (!error.empty()) {
                // Sensor reads as stale (sensorStaleMs) while it is closed/reopening.
                if (Clock::now() - lastLog >= std::chrono::seconds(10)) {
                    std::cerr << "WARNING: sensor " << worker.node->name
                              << " error: " << error << " (reopen dalam " << backoffMs << " ms)\n";
                    lastLog = Clock::now();
                }
                try {
                    std::lock_guard<std::mutex> lock(worker.ioMutex);
                    worker.node->sensor.close();
                } catch (...) {
                }
                for (int waited = 0; waited < backoffMs && running_.load(); waited += 50) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                }
                backoffMs = std::min(backoffMs * 2, 5000);
                if (!running_.load()) {
                    break;
                }
                try {
                    std::lock_guard<std::mutex> lock(worker.ioMutex);
                    worker.node->sensor.open();
                } catch (...) {
                    // next readSample() throws again and the loop backs off further
                }
                continue;
            }

            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        }
    }

    std::array<Worker, 2> workers_{};
    int sensorStaleMs_ = 300;
    std::atomic<bool> running_{false};
};

class AsyncRealtimeWriter {
public:
    struct Status {
        bool running = false;
        int successCount = 0;
        int failCount = 0;
        bool lastWriteOk = false;
    };

    ~AsyncRealtimeWriter() {
        stop();
    }

    bool start(const std::string& dbPath) {
        if (running_.load()) {
            return true;
        }

        dbPath_ = dbPath;
        if (!database.open(dbPath)) {
            std::lock_guard<std::mutex> lock(mutex_);
            lastError_ = database.getLastError();
            return false;
        }

        stopRequested_ = false;
        pending_ = false;
        running_.store(true);
        worker_ = std::thread(&AsyncRealtimeWriter::workerLoop, this);
        return true;
    }

    void submit(const inclinometer::RealtimeData& data) {
        if (!running_.load()) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            latestData_ = data;
            pending_ = true;
        }
        cv_.notify_one();
    }

    void stop() {
        if (!running_.load() && !worker_.joinable()) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopRequested_ = true;
        }
        cv_.notify_one();

        if (worker_.joinable()) {
            worker_.join();
        }

        database.close();
        running_.store(false);
    }

    std::string getLastError() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastError_;
    }

    bool isRunning() const {
        return running_.load();
    }

    Status getStatus() const {
        Status status;
        status.running = running_.load();
        status.successCount = successCount_.load();
        status.failCount = failCount_.load();
        status.lastWriteOk = lastWriteOk_.load();
        return status;
    }

private:
    void workerLoop() {
        int writeCount = 0;
        int consecutiveFails = 0;
        auto lastWarn = std::chrono::steady_clock::now() - std::chrono::seconds(60);
        while (true) {
            inclinometer::RealtimeData data;

            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] {
                    return pending_ || stopRequested_;
                });

                if (!pending_ && stopRequested_) {
                    break;
                }

                data = latestData_;
                pending_ = false;
            }

            bool ok = false;
            std::string error;
            try {
                ok = database.writeRealtime(data);
                if (!ok) {
                    error = database.getLastError();
                }
            } catch (const std::exception& ex) {
                error = ex.what();
            } catch (...) {
                error = "unknown exception";
            }

            if (!ok) {
                failCount_.fetch_add(1);
                lastWriteOk_.store(false);
                {
                    std::lock_guard<std::mutex> lock(mutex_);
                    lastError_ = error;
                }
                const auto now = std::chrono::steady_clock::now();
                if (now - lastWarn >= std::chrono::seconds(10)) {
                    std::cerr << "WARNING: Async DB write failed: " << error << '\n';
                    lastWarn = now;
                }
                if (++consecutiveFails >= 20) {
                    std::cerr << "WARNING: DB write gagal 20x berturut-turut, reopen database\n";
                    try {
                        database.close();
                        if (!database.open(dbPath_)) {
                            std::lock_guard<std::mutex> lock(mutex_);
                            lastError_ = database.getLastError();
                        }
                    } catch (...) {
                    }
                    consecutiveFails = 0;
                }
            } else {
                consecutiveFails = 0;
                successCount_.fetch_add(1);
                lastWriteOk_.store(true);
            }

            if (++writeCount >= 300) {
                try {
                    database.checkpoint();  // result ignored by design
                } catch (...) {
                }
                writeCount = 0;
            }
        }
    }

    inclinometer::Database database;
    std::string dbPath_;
    std::thread worker_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    inclinometer::RealtimeData latestData_{};
    std::string lastError_;
    bool pending_ = false;
    bool stopRequested_ = false;
    std::atomic<bool> running_{false};
    std::atomic<int> successCount_{0};
    std::atomic<int> failCount_{0};
    std::atomic<bool> lastWriteOk_{false};
};

class AsyncTerminalLogger {
public:
    ~AsyncTerminalLogger() {
        stop();
    }

    void start() {
        if (running_.exchange(true)) {
            return;
        }

        stopRequested_ = false;
        worker_ = std::thread(&AsyncTerminalLogger::workerLoop, this);
    }

    void submit(std::string line) {
        if (!running_.load()) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            if (queue_.size() >= 1000) {
                queue_.pop();  // drop oldest
            }
            queue_.push(std::move(line));
        }
        cv_.notify_one();
    }

    void stop() {
        if (!running_.load() && !worker_.joinable()) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopRequested_ = true;
        }
        cv_.notify_one();

        if (worker_.joinable()) {
            worker_.join();
        }
        running_.store(false);
    }

private:
    void workerLoop() {
        while (true) {
            std::string line;

            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] {
                    return !queue_.empty() || stopRequested_;
                });

                if (queue_.empty() && stopRequested_) {
                    break;
                }

                line = std::move(queue_.front());
                queue_.pop();
            }

            try {
                if (!std::cout) {
                    std::cout.clear();
                }
                std::cout << line << '\n';
                std::cout.flush();
            } catch (...) {
            }
        }
    }

    std::thread worker_;
    std::mutex mutex_;
    std::condition_variable cv_;
    std::queue<std::string> queue_;
    bool stopRequested_ = false;
    std::atomic<bool> running_{false};
};

class AsyncDisplayWriter {
public:
    struct Status {
        bool running = false;
        bool connected = false;
        int successCount = 0;
        int failCount = 0;
        bool lastSendOk = false;
    };

    ~AsyncDisplayWriter() {
        stop();
    }

    bool start(const DisplayConfig& config) {
        if (running_.load()) {
            return true;
        }

        if (!display_.init(config)) {
            std::lock_guard<std::mutex> lock(mutex_);
            lastError_ = display_.getLastError();
            return false;
        }

        stopRequested_ = false;
        pending_ = false;
        displayOk_.store(true);
        running_.store(true);
        worker_ = std::thread(&AsyncDisplayWriter::workerLoop, this);
        return true;
    }

    void submit(const DisplayData& data) {
        if (!running_.load()) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            latestData_ = data;
            pending_ = true;
        }
        cv_.notify_one();
    }

    void stop() {
        if (!running_.load() && !worker_.joinable()) {
            return;
        }

        {
            std::lock_guard<std::mutex> lock(mutex_);
            stopRequested_ = true;
        }
        cv_.notify_one();

        if (worker_.joinable()) {
            worker_.join();
        }

        display_.close();
        displayOk_.store(false);
        running_.store(false);
    }

    std::string getLastError() const {
        std::lock_guard<std::mutex> lock(mutex_);
        return lastError_;
    }

    bool isRunning() const {
        return running_.load();
    }

    bool isConnected() const {
        return running_.load() && displayOk_.load();
    }

    Status getStatus() const {
        Status status;
        status.running = running_.load();
        status.connected = displayOk_.load();
        status.successCount = successCount_.load();
        status.failCount = failCount_.load();
        status.lastSendOk = lastSendOk_.load();
        return status;
    }

private:
    void workerLoop() {
        while (true) {
            DisplayData data;

            {
                std::unique_lock<std::mutex> lock(mutex_);
                cv_.wait(lock, [this] {
                    return pending_ || stopRequested_;
                });

                if (!pending_ && stopRequested_) {
                    break;
                }

                data = latestData_;
                pending_ = false;
            }

            bool sent = false;
            try {
                sent = display_.sendData(data);
            } catch (const std::exception& ex) {
                std::cerr << "Display exception: " << ex.what() << '\n';
            } catch (...) {
                std::cerr << "Display exception: unknown\n";
            }

            if (!sent) {
                displayOk_.store(false);
                failCount_.fetch_add(1);
                lastSendOk_.store(false);
                std::lock_guard<std::mutex> lock(mutex_);
                lastError_ = display_.getLastError();
                std::cerr << "Display send error: " << lastError_ << '\n';
            } else {
                displayOk_.store(true);
                successCount_.fetch_add(1);
                lastSendOk_.store(true);
            }
        }
    }

    LcdModbusDisplay display_;
    std::thread worker_;
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    DisplayData latestData_{};
    std::string lastError_;
    bool pending_ = false;
    bool stopRequested_ = false;
    std::atomic<bool> running_{false};
    std::atomic<bool> displayOk_{false};
    std::atomic<int> successCount_{0};
    std::atomic<int> failCount_{0};
    std::atomic<bool> lastSendOk_{false};
};

class SingleInstanceGuard {
public:
    SingleInstanceGuard() = default;
    SingleInstanceGuard(const SingleInstanceGuard&) = delete;
    SingleInstanceGuard& operator=(const SingleInstanceGuard&) = delete;
    ~SingleInstanceGuard() {
        release();
    }

    bool acquire(const std::string& lockPath) {
        if (fd_ >= 0) {
            return true;
        }

        fd_ = ::open(lockPath.c_str(), O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0644);
        if (fd_ < 0) {
            lastError_ = "tidak bisa membuka lock file: " + lockPath;
            return false;
        }

        if (flock(fd_, LOCK_EX | LOCK_NB) != 0) {
            lastError_ = "firmware instance lain masih berjalan (lock file: " + lockPath + ")";
            ::close(fd_);
            fd_ = -1;
            return false;
        }

        lockPath_ = lockPath;
        return true;
    }

    void release() {
        if (fd_ >= 0) {
            flock(fd_, LOCK_UN);
            ::close(fd_);
            fd_ = -1;
        }
    }

    const std::string& lastError() const {
        return lastError_;
    }

private:
    int fd_ = -1;
    std::string lockPath_;
    std::string lastError_;
};

void handleSignal(int) {
    g_running = 0;
}

int parseInt(const std::string& text, const std::string& optionName) {
    char* end = nullptr;
    errno = 0;
    const long value = std::strtol(text.c_str(), &end, 10);
    if (end == text.c_str() || *end != '\0' || errno == ERANGE ||
        value < INT_MIN || value > INT_MAX) {
        throw std::invalid_argument("Nilai " + optionName + " tidak valid: " + text);
    }
    return static_cast<int>(value);
}

float parseFloat(const std::string& text, const std::string& optionName) {
    char* end = nullptr;
    const float value = std::strtof(text.c_str(), &end);
    if (end == text.c_str() || *end != '\0' || !std::isfinite(value)) {
        throw std::invalid_argument("Nilai " + optionName + " tidak valid: " + text);
    }
    return value;
}

std::string takeValue(int& index, int argc, char* argv[], const std::string& optionName) {
    if (index + 1 >= argc) {
        throw std::invalid_argument(optionName + " membutuhkan nilai");
    }
    ++index;
    const std::string value = argv[index];
    if (value.rfind("--", 0) == 0) {  // negative numbers (-5) are still allowed
        throw std::invalid_argument(optionName + " membutuhkan nilai, bukan opsi: " + value);
    }
    return value;
}

void printUsage(const char* programName) {
    std::cout
        << "Usage:\n"
        << "  " << programName << " [options]\n\n"
        << "Options:\n"
        << "  --sensor-a <dev>       Serial sensor A (default /dev/serial/by-path/...usb-0:1.2:1.0-port0)\n"
        << "  --sensor-b <dev>       Serial sensor B (default /dev/serial/by-path/...usb-0:1.3:1.0-port0)\n"
        << "  --baud <rate>          Baud rate WT61C (default 9600)\n"
        << "  --timeout-ms <ms>      Timeout baca serial per sensor (default 20)\n"
        << "  --sensor-stale-ms <ms> Sensor ERROR jika tidak update selama ms (default 300)\n"
        << "  --interval-ms <ms>     Interval output data (default 200)\n"
        << "  --loop-sleep-ms <ms>   Jeda loop utama (default 5)\n"
        << "  --sensor-factor <0..1> Bobot sensor A saat dua sensor OK (default 0.5)\n"
        << "  --warning-percent <p>  Batas warning percent dari danger (default 80)\n"
        << "  --pitch-danger <deg>   Threshold danger pitch (default 10)\n"
        << "  --roll-danger <deg>    Threshold danger roll (default 10)\n"
        << "  --incline-danger <deg> Threshold danger incline (default 10)\n"
        << "  --buzzer-volume <0-100> Volume buzzer dalam persen (default 100)\n"
        << "  --disable-do           Nonaktifkan digital output untuk test tanpa GPIO\n"
        << "  --zero-on-start        Kirim zero Z-axis saat start\n"
        << "  --horizontal           Set WT61 mode horizontal saat start\n"
        << "  --vertical             Set WT61 mode vertical saat start\n"
        << "  --traveling-pitch <deg> Threshold danger pitch traveling (default 15)\n"
        << "  --traveling-roll <deg>  Threshold danger roll traveling (default 15)\n"
        << "  --traveling-incline <deg> Threshold danger incline traveling (default 15)\n"
        << "  --adc-channel <ch>     ADC channel untuk traveling detect (default 0, P9_39)\n"
        << "  --adc-vdiv-ratio <r>   Voltage divider ratio (default 22.20)\n"
        << "  --adc-voltage-threshold <V> Actual voltage threshold traveling (default 24.0V)\n"
        << "  --disable-display      Nonaktifkan LCD display Modbus\n"
        << "  --display-port <dev>   Serial port display (default /dev/ttyO4)\n"
        << "  --display-slave <id>   Slave ID display (default 3)\n"
        << "  --display-gpio <pin>   GPIO DE pin (default 115, -1 disable)\n"
        << "  --display-interval <ms> Interval kirim ke display (default 1000)\n"
        << "  --disable-mqtt         Nonaktifkan MQTT publisher\n"
        << "  --mqtt-interval <sec>  Interval collect MQTT realtime (default 5)\n"
        << "  --help                 Tampilkan bantuan\n\n"
        << "Command saat program berjalan:\n"
        << "  help                   Tampilkan bantuan command\n"
        << "  all                    Tampilkan snapshot resume/merge terakhir\n"
        << "  z                      Kirim zero Z-axis ke dua sensor\n"
        << "  acc                    Kirim kalibrasi acceleration ke dua sensor\n"
        << "  h                      Set horizontal installation ke dua sensor\n"
        << "  v                      Set vertical installation ke dua sensor\n"
        << "  quit                   Keluar program\n";
}

AppOptions parseArgs(int argc, char* argv[]) {
    AppOptions options;
    int adcChannel = options.travelingInput.adcChannel;

    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];

        if (arg == "--help" || arg == "-h") {
            printUsage(argv[0]);
            std::exit(0);
        } else if (arg == "--sensor-a") {
            options.sensorADevice = takeValue(i, argc, argv, arg);
        } else if (arg == "--sensor-b") {
            options.sensorBDevice = takeValue(i, argc, argv, arg);
        } else if (arg == "--baud") {
            options.baudRate = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--timeout-ms") {
            options.serialTimeoutMs = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--sensor-stale-ms") {
            options.sensorStaleMs = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--interval-ms") {
            options.outputIntervalMs = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--loop-sleep-ms") {
            options.loopSleepMs = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--sensor-factor") {
            options.merge.dataSensorFactorContribution =
                parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--warning-percent") {
            options.threshold.warningPercent = parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--pitch-danger") {
            options.threshold.pitchDangerDeg = parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--roll-danger") {
            options.threshold.rollDangerDeg = parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--incline-danger") {
            options.threshold.inclineDangerDeg = parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--buzzer-volume") {
            options.buzzerVolume = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--disable-do") {
            options.enableDigitalOutputs = false;
        } else if (arg == "--zero-on-start") {
            options.zeroOnStart = true;
        } else if (arg == "--horizontal") {
            options.installationMode = wt61::InstallationMode::Horizontal;
        } else if (arg == "--vertical") {
            options.installationMode = wt61::InstallationMode::Vertical;
        } else if (arg == "--traveling-pitch") {
            options.thresholdTraveling.pitchDangerDeg =
                parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--traveling-roll") {
            options.thresholdTraveling.rollDangerDeg =
                parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--traveling-incline") {
            options.thresholdTraveling.inclineDangerDeg =
                parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--adc-channel") {
            adcChannel = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--adc-vdiv-ratio") {
            options.travelingInput.voltageDividerRatio =
                parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--adc-voltage-threshold") {
            options.travelingInput.thresholdVoltage =
                parseFloat(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--disable-display") {
            options.enableDisplay = false;
        } else if (arg == "--display-port") {
            options.displayPort = takeValue(i, argc, argv, arg);
        } else if (arg == "--display-slave") {
            options.displaySlaveId = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--display-gpio") {
            options.displayGpioDePin = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--display-interval") {
            options.displayIntervalMs = parseInt(takeValue(i, argc, argv, arg), arg);
        } else if (arg == "--disable-mqtt") {
            options.enableMqtt = false;
        } else if (arg == "--mqtt-interval") {
            options.mqtt.realtimeIntervalSec = parseInt(takeValue(i, argc, argv, arg), arg);
        } else {
            throw std::invalid_argument("Option tidak dikenal: " + arg);
        }
    }

    if (options.serialTimeoutMs < 0 ||
        options.sensorStaleMs <= 0 ||
        options.outputIntervalMs <= 0 ||
        options.displayIntervalMs <= 0 ||
        options.mqtt.realtimeIntervalSec <= 0 ||
        options.loopSleepMs < 1) {
        throw std::invalid_argument("Nilai timeout/interval harus positif (loop-sleep-ms >= 1)");
    }

    if (adcChannel < 0 || adcChannel > 7) {
        throw std::invalid_argument("--adc-channel harus di antara 0 sampai 7");
    }
    options.travelingInput.adcChannel = static_cast<uint8_t>(adcChannel);

    if (options.displaySlaveId < 1 || options.displaySlaveId > 247) {
        throw std::invalid_argument("--display-slave harus di antara 1 sampai 247");
    }

    if (!(options.travelingInput.voltageDividerRatio > 0.0F)) {
        throw std::invalid_argument("--adc-vdiv-ratio harus lebih besar dari 0");
    }

    if (!std::isfinite(options.merge.dataSensorFactorContribution) ||
        options.merge.dataSensorFactorContribution < 0.0F ||
        options.merge.dataSensorFactorContribution > 1.0F) {
        throw std::invalid_argument("--sensor-factor harus di antara 0 sampai 1");
    }

    if (!std::isfinite(options.threshold.warningPercent) ||
        options.threshold.warningPercent < 0.0F || options.threshold.warningPercent > 100.0F) {
        throw std::invalid_argument("--warning-percent harus di antara 0 sampai 100");
    }

    if (!(options.threshold.pitchDangerDeg > 0.0F) ||
        !(options.threshold.rollDangerDeg > 0.0F) ||
        !(options.threshold.inclineDangerDeg > 0.0F) ||
        !(options.thresholdTraveling.pitchDangerDeg > 0.0F) ||
        !(options.thresholdTraveling.rollDangerDeg > 0.0F) ||
        !(options.thresholdTraveling.inclineDangerDeg > 0.0F) ||
        !std::isfinite(options.threshold.pitchDangerDeg) ||
        !std::isfinite(options.threshold.rollDangerDeg) ||
        !std::isfinite(options.threshold.inclineDangerDeg) ||
        !std::isfinite(options.thresholdTraveling.pitchDangerDeg) ||
        !std::isfinite(options.thresholdTraveling.rollDangerDeg) ||
        !std::isfinite(options.thresholdTraveling.inclineDangerDeg)) {
        throw std::invalid_argument("Threshold danger harus lebih besar dari 0");
    }

    if (options.buzzerVolume < 0 || options.buzzerVolume > 100) {
        throw std::invalid_argument("--buzzer-volume harus di antara 0 sampai 100");
    }

    return options;
}

wt61::Config makeSensorConfig(const AppOptions& options, const std::string& device) {
    wt61::Config config;
    config.device = device;
    config.baudRate = options.baudRate;
    config.chunkSize = 32;
    config.timeoutMs = options.serialTimeoutMs;
    config.outputIntervalMs = options.outputIntervalMs;
    config.sendZAxisZeroOnStart = options.zeroOnStart;
    config.installationMode = options.installationMode;
    return config;
}

long long uptimeMs(std::chrono::steady_clock::time_point startTime) {
    const auto now = std::chrono::steady_clock::now();
    return std::chrono::duration_cast<std::chrono::milliseconds>(now - startTime).count();
}

std::string localTimeStr() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    if (localtime_r(&now, &local) == nullptr) {
        return "0000-00-00 00:00:00";
    }
    char buf[32];
    std::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &local);
    return buf;
}

std::string buildMergeLog(const std::string& ts,
                          const inclinometer::ResumeAngles& resume) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(2)
        << "[MERGE] ts=" << ts
        << " pitch=" << resume.pitchDeg
        << " roll=" << resume.rollDeg
        << " incline=" << resume.inclineDeg
        << " heading=" << resume.headingDeg
        << " temp=" << resume.temperatureC;
    return oss.str();
}

std::string buildStatusLog(const std::string& ts,
                           const std::array<inclinometer::SensorState, 2>& states,
                           const inclinometer::ZoneResume& zones,
                           bool traveling,
                           float adcVoltage,
                           float actualVoltage) {
    std::ostringstream oss;
    oss << std::fixed << std::setprecision(3)
        << "[STATUS] ts=" << ts
        << " s1=" << inclinometer::toString(states[0].status)
        << " s2=" << inclinometer::toString(states[1].status)
        << " pitch_zone=" << inclinometer::toString(zones.pitch)
        << " roll_zone=" << inclinometer::toString(zones.roll)
        << " incline_zone=" << inclinometer::toString(zones.incline)
        << " event_zone=" << inclinometer::toString(zones.event)
        << " travel=" << (traveling ? "TRAVELING" : "STATIONARY")
        << " adc=" << adcVoltage
        << " actual_v=" << actualVoltage;
    return oss.str();
}

std::string buildCommLog(const std::string& ts,
                         bool mqttConnected,
                         bool lcdConnected) {
    std::ostringstream oss;
    oss << "[COMM] ts=" << ts
        << " mqtt=" << (mqttConnected ? "CONNECTED" : "DISCONNECTED")
        << " lcd=" << (lcdConnected ? "CONNECTED" : "DISCONNECTED");
    return oss.str();
}

std::string buildTxLog(const std::string& ts,
                       const inclinometer::MqttTransportStatus& mqttStatus,
                       const AsyncDisplayWriter::Status& displayStatus,
                       const AsyncRealtimeWriter::Status& dbStatus) {
    const auto txLabel = [](int okCount, int failCount, bool lastOk) {
        if ((okCount + failCount) == 0) {
            return "IDLE";
        }
        return lastOk ? "OK" : "FAIL";
    };

    std::ostringstream oss;
    oss << "[TX] ts=" << ts
        << " mqtt_last=" << txLabel(mqttStatus.sentCount, mqttStatus.failedCount, mqttStatus.lastPublishOk)
        << " mqtt_q=" << mqttStatus.queuedCount
        << " mqtt_ok=" << mqttStatus.sentCount
        << " mqtt_fail=" << mqttStatus.failedCount
        << " lcd_last=" << txLabel(displayStatus.successCount, displayStatus.failCount, displayStatus.lastSendOk)
        << " lcd_ok=" << displayStatus.successCount
        << " lcd_fail=" << displayStatus.failCount
        << " db_last=" << txLabel(dbStatus.successCount, dbStatus.failCount, dbStatus.lastWriteOk)
        << " db_ok=" << dbStatus.successCount
        << " db_fail=" << dbStatus.failCount;
    return oss.str();
}

std::string trim(const std::string& text) {
    std::size_t begin = 0;
    while (begin < text.size() && std::isspace(static_cast<unsigned char>(text[begin])) != 0) {
        ++begin;
    }

    std::size_t end = text.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
        --end;
    }

    return text.substr(begin, end - begin);
}

std::string toLower(std::string text) {
    std::transform(text.begin(), text.end(), text.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return text;
}

inclinometer::SensorState makeSensorState(const std::optional<wt61::Sample>& sample,
                                          std::chrono::steady_clock::time_point now,
                                          int sensorStaleMs) {
    inclinometer::SensorState state;
    if (!sample.has_value()) {
        return state;
    }

    const auto ageMs =
        std::chrono::duration_cast<std::chrono::milliseconds>(now - sample->updatedAt).count();
    if (ageMs > sensorStaleMs) {
        return state;
    }

    state.status = inclinometer::SensorStatus::Ok;
    state.angles.pitchDeg = static_cast<float>(sample->angle.pitchDeg);
    state.angles.rollDeg = static_cast<float>(sample->angle.rollDeg);
    state.angles.inclineDeg = static_cast<float>(sample->inclineDeg);
    state.angles.headingDeg = static_cast<float>(sample->headingDeg);
    state.angles.temperatureC = static_cast<float>(sample->acceleration.temperatureC);
    return state;
}

std::array<inclinometer::SensorState, 2> readSensorStates(const SensorReaders& sensorReaders) {
    return sensorReaders.readStates();
}

bool stdinHasLine() {
    if (::isatty(STDIN_FILENO) == 0) {
        return false;
    }

    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(STDIN_FILENO, &readSet);

    timeval timeout{};
    timeout.tv_sec = 0;
    timeout.tv_usec = 0;

    const int ready = ::select(STDIN_FILENO + 1, &readSet, nullptr, nullptr, &timeout);
    return ready > 0 && FD_ISSET(STDIN_FILENO, &readSet);
}

void printCommandHelp() {
    std::cerr
        << "Command:\n"
        << "  help   tampilkan bantuan\n"
        << "  all    tampilkan snapshot resume/merge terakhir\n"
        << "  z      zero Z-axis dua sensor\n"
        << "  acc    kalibrasi acceleration dua sensor\n"
        << "  h      set horizontal installation dua sensor\n"
        << "  v      set vertical installation dua sensor\n"
        << "  quit   keluar program\n";
}

void sendCommandToBoth(SensorReaders& sensorReaders,
                       wt61::Command command,
                       const std::string& label) {
    sensorReaders.sendCommandToAll(command, label);
}

// Convert ThresholdTravelingConfig to ThresholdConfig for evaluateResumeZones
inclinometer::ThresholdConfig toThresholdConfig(const inclinometer::ThresholdTravelingConfig& t) {
    inclinometer::ThresholdConfig cfg;
    cfg.pitchDangerDeg = t.pitchDangerDeg;
    cfg.rollDangerDeg = t.rollDangerDeg;
    cfg.inclineDangerDeg = t.inclineDangerDeg;
    cfg.warningPercent = t.warningPercent;
    return cfg;
}

// Get active threshold based on traveling mode
inclinometer::ThresholdConfig getActiveThreshold(
    bool traveling,
    const inclinometer::ThresholdConfig& stationary,
    const inclinometer::ThresholdTravelingConfig& travelingCfg) {
    return traveling ? toThresholdConfig(travelingCfg) : stationary;
}

bool handleCommand(SensorReaders& sensorReaders,
                   const std::string& rawLine,
                   long long timeMs,
                   const AppOptions& options,
                   const inclinometer::TravelingInput& travelingInput) {
    const std::string command = toLower(trim(rawLine));
    if (command.empty()) {
        return true;
    }

    if (command == "help" || command == "?") {
        printCommandHelp();
        return true;
    }

    if (command == "quit" || command == "exit") {
        return false;
    }

    if (command == "all") {
        const auto states = readSensorStates(sensorReaders);
        const auto resume =
            inclinometer::calculateResumeAngles(states[0], states[1], options.merge);
        const bool traveling = travelingInput.isTraveling();
        const auto activeThreshold = getActiveThreshold(
            traveling, options.threshold, options.thresholdTraveling);
        const auto zones = inclinometer::evaluateResumeZones(resume, activeThreshold);
        const std::string ts = localTimeStr();
        std::cout << "[SNAPSHOT] uptime_ms=" << timeMs << '\n';
        std::cout << buildStatusLog(ts, states, zones, traveling,
                                    travelingInput.lastAdcVoltage(),
                                    travelingInput.lastActualVoltage()) << '\n';
        std::cout << buildMergeLog(ts, resume) << '\n';
        std::cout.flush();
        return true;
    }

    if (command == "z" || command == "zero" || command == "zeroz") {
        sendCommandToBoth(sensorReaders, wt61::Command::ZAxisZero, "zero Z-axis");
        return true;
    }

    if (command == "acc" || command == "calacc") {
        sendCommandToBoth(sensorReaders,
                          wt61::Command::AccelerationCalibration,
                          "acceleration calibration");
        return true;
    }

    if (command == "h" || command == "horizontal") {
        sendCommandToBoth(sensorReaders,
                          wt61::Command::HorizontalInstallation,
                          "horizontal installation");
        return true;
    }

    if (command == "v" || command == "vertical") {
        sendCommandToBoth(sensorReaders,
                          wt61::Command::VerticalInstallation,
                          "vertical installation");
        return true;
    }

    std::cerr << "Command tidak dikenal. Ketik help.\n";
    return true;
}

}  // namespace

namespace {

std::string utcTimeStr(std::time_t value) {
    std::tm utc{};
    if (gmtime_r(&value, &utc) == nullptr) {
        return "1970-01-01T00:00:00Z";
    }
    char buf[64];
    std::snprintf(buf, sizeof(buf), "%04d-%02d-%02dT%02d:%02d:%02dZ",
                  utc.tm_year + 1900, utc.tm_mon + 1, utc.tm_mday,
                  utc.tm_hour, utc.tm_min, utc.tm_sec);
    return buf;
}

const char* travelModeStr(bool traveling) {
    return traveling ? "TRAVELING" : "STATIONARY";
}

struct TiltMqttEventState {
    bool active = false;
    std::time_t startTime = 0;
    std::chrono::steady_clock::time_point startSteady{};
    inclinometer::ZoneResume startZones{};
    inclinometer::ResumeAngles startResume{};
    bool startTraveling = false;
};

struct TravelMqttEventState {
    bool active = false;
    std::time_t startTime = 0;
    std::chrono::steady_clock::time_point startSteady{};
};

// Duration from steady_clock (wall clock may jump), clamped >= 0.
uint32_t elapsedSec(std::chrono::steady_clock::time_point start) {
    const auto ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - start).count();
    return ms > 0 ? static_cast<uint32_t>(ms / 1000) : 0U;
}

std::string outboxPathFor(const std::string& dbPath) {
    const auto slash = dbPath.find_last_of('/');
    return (slash == std::string::npos ? std::string(".") : dbPath.substr(0, slash)) +
           "/mqtt_outbox.db";
}

void applyMqttSettings(inclinometer::MqttConfig& mqtt,
                       const inclinometer::DatabaseSettings& settings) {
    mqtt.unitId = settings.unitIdChar + std::to_string(settings.unitIdNumber);
    mqtt.tenant = settings.tenant;
    mqtt.site = settings.site;
    if (!settings.mqttHost.empty()) {
        mqtt.host = settings.mqttHost;
    }
    mqtt.port = settings.mqttPort;
}

// Map ZoneStatus to 2-bit event code for display
uint16_t zoneTo2Bit(inclinometer::ZoneStatus zone) {
    switch (zone) {
        case inclinometer::ZoneStatus::Safe:    return 0;
        case inclinometer::ZoneStatus::Warning: return 1;
        case inclinometer::ZoneStatus::Danger:  return 2;
        default: return 0;
    }
}

// Fill DisplayData from current sensor resume and system time
DisplayData buildDisplayData(const inclinometer::ResumeAngles& resume,
                             const inclinometer::ZoneResume& zones,
                             uint32_t totalTravelingSeconds,
                             const std::string& unitIdChar,
                             uint16_t unitIdNumber) {
    DisplayData data;

    // ID unit character: 0="-", 1="CE", 2="XCE"
    uint16_t idCharValue = 0;
    if (unitIdChar == "CE") idCharValue = 1;
    else if (unitIdChar == "XCE") idCharValue = 2;
    data.id_char1 = static_cast<char>((idCharValue >> 8) & 0xFF);
    data.id_char2 = static_cast<char>(idCharValue & 0xFF);
    data.id_number = unitIdNumber;

    // Sensor data (x100 for display, range -9000 to 9000)
    // NOTE: fields are named *_x10 but scaled x100 here; verify with LCD spec (FR13).
    data.pitch_x10 = static_cast<int16_t>(resume.pitchDeg * 100.0F);
    data.roll_x10 = static_cast<int16_t>(resume.rollDeg * 100.0F);
    data.incline_x10 = static_cast<uint16_t>(
        std::abs(resume.inclineDeg) * 100.0F);

    // Event bitfield: bit0-1=pitch, bit2-3=roll, bit4-5=incline
    uint16_t eventBits = 0;
    eventBits |= (zoneTo2Bit(zones.pitch) & 0x03);        // bit 0-1
    eventBits |= (zoneTo2Bit(zones.roll) & 0x03) << 2;    // bit 2-3
    eventBits |= (zoneTo2Bit(zones.incline) & 0x03) << 4; // bit 4-5
    data.event = eventBits;

    // Get current time from Linux system clock
    std::time_t now = std::time(nullptr);
    std::tm localBuf{};
    const std::tm* local = localtime_r(&now, &localBuf);
    if (local != nullptr) {
        data.day = static_cast<uint8_t>(local->tm_mday);
        data.month = static_cast<uint8_t>(local->tm_mon + 1);
        data.year = static_cast<uint16_t>(local->tm_year + 1900);
        data.hour = static_cast<uint8_t>(local->tm_hour);
        data.minute = static_cast<uint8_t>(local->tm_min);
        data.seconds = static_cast<uint16_t>(local->tm_sec);
    }

    // Hourmeter register stores "actual value x100", so 1.23 hour -> 123.
    data.hourmeter_hours = static_cast<uint32_t>(
        std::llround(static_cast<double>(totalTravelingSeconds) * 100.0 / 3600.0));

    return data;
}

}  // namespace

int main(int argc, char* argv[]) {
    try {
        AppOptions options = parseArgs(argc, argv);
        struct sigaction sa {};
        sa.sa_handler = handleSignal;
        sigemptyset(&sa.sa_mask);
        sa.sa_flags = 0;  // no SA_RESTART so blocking calls return on signal
        sigaction(SIGINT, &sa, nullptr);
        sigaction(SIGTERM, &sa, nullptr);

        SingleInstanceGuard instanceGuard;
        const std::string lockPath = (::access("/run", W_OK) == 0)
            ? "/run/inclinometer_fw.lock" : "/tmp/inclinometer_fw.lock";
        if (!instanceGuard.acquire(lockPath)) {
            std::cerr << "ERROR: " << instanceGuard.lastError() << '\n'
                      << "Hint: cek apakah service `qimtronics-inclinometer` masih aktif "
                      << "atau ada proses `inclinometer_fw` lain yang sedang jalan.\n";
            return 1;
        }

        // Load settings from database (overrides defaults, CLI still takes priority)
        inclinometer::Database database;
        uint32_t tiltLogThresholdTimeSec = 0;
        uint32_t travelLogThresholdTimeSec = 0;
        inclinometer::DatabaseSettings dbSettings;
        bool settingsLoaded = false;
        if (options.enableDatabase) {
            for (int attempt = 1; attempt <= 5 && !settingsLoaded && g_running != 0; ++attempt) {
                if (attempt > 1) {
                    std::this_thread::sleep_for(std::chrono::seconds(1));
                }
                if (!database.isOpen() && !database.open(options.databasePath)) {
                    std::cerr << "WARNING: Cannot open database (" << attempt << "/5): "
                              << database.getLastError() << '\n';
                    continue;
                }
                if (!database.loadSettings(dbSettings)) {
                    std::cerr << "WARNING: Cannot load DB settings (" << attempt << "/5): "
                              << database.getLastError() << '\n';
                    continue;
                }
                std::string settingsErr;
                if (!inclinometer::validateSettings(dbSettings, settingsErr)) {
                    std::cerr << "WARNING: DB settings tidak valid (" << attempt << "/5): "
                              << settingsErr << '\n';
                    continue;
                }
                settingsLoaded = true;
            }

            if (!settingsLoaded) {
                std::cerr << "ERROR: database/setting tidak bisa dimuat dari "
                          << options.databasePath << ", berhenti (systemd akan restart)\n";
                return 1;
            }

            if (!database.saveFirmwareVersion(inclinometer::FirmwareVersion)) {
                std::cerr << "WARNING: Cannot save firmware version: "
                          << database.getLastError() << '\n';
            }
            // Apply DB settings (only if not overridden by CLI - use defaults as check)
            options.sensorADevice = dbSettings.sensorA;
            options.sensorBDevice = dbSettings.sensorB;
            options.threshold.warningPercent = dbSettings.warningPercent;
            options.threshold.pitchDangerDeg = dbSettings.pitchDiam;
            options.threshold.rollDangerDeg = dbSettings.rollDiam;
            options.threshold.inclineDangerDeg = dbSettings.inclineDiam;
            options.thresholdTraveling.pitchDangerDeg = dbSettings.pitchTravel;
            options.thresholdTraveling.rollDangerDeg = dbSettings.rollTravel;
            options.thresholdTraveling.inclineDangerDeg = dbSettings.inclineTravel;
            options.travelingInput.voltageDividerRatio = dbSettings.vdivRatio;
            options.travelingInput.thresholdVoltage = dbSettings.voltageThreshold;
            tiltLogThresholdTimeSec = dbSettings.tiltThresholdTimeSec;
            travelLogThresholdTimeSec = dbSettings.travelThresholdTimeSec;
            applyMqttSettings(options.mqtt, dbSettings);
            std::cerr << "Database settings loaded from " << options.databasePath << '\n';
        }
        options.mqtt.outboxDbPath = outboxPathFor(options.databasePath);
        if (options.enableMqtt && !settingsLoaded) {
            // Never publish with the compiled-in default identity.
            std::cerr << "WARNING: setting tidak dimuat dari DB, MQTT dinonaktifkan\n";
            options.enableMqtt = false;
        }

        std::cerr << inclinometer::FirmwareName << " "
                  << inclinometer::FirmwareVersion << '\n';

        SensorNode sensorA{"A", makeSensorConfig(options, options.sensorADevice)};
        SensorNode sensorB{"B", makeSensorConfig(options, options.sensorBDevice)};
        SensorList sensors{{&sensorA, &sensorB}};

        for (auto& node : sensors) {
            try {
                node->sensor.open();
                std::cerr << "Opened sensor " << node->name << ": "
                          << node->sensor.config().device << '\n';
            } catch (const std::exception& ex) {
                std::cerr << "WARNING: sensor " << node->name
                          << " gagal dibuka, akan dicoba ulang: " << ex.what() << '\n';
            }
        }
        SensorReaders sensorReaders(sensors, options.sensorStaleMs);
        sensorReaders.start();

        inclinometer::DigitalOutputs digitalOutputs;
        if (options.enableDigitalOutputs) {
            try {
                digitalOutputs.initialize();
                digitalOutputs.setBuzzerVolume(options.buzzerVolume);
                std::cerr << "Digital outputs initialized (buzzer volume: "
                          << options.buzzerVolume << "%)\n";
            } catch (const std::exception& ex) {
                std::cerr << "WARNING: digital outputs gagal init, lanjut mode degraded: "
                          << ex.what() << '\n';
            }
        }

        // Traveling mode detection via ADC
        inclinometer::TravelingInput travelingInput;
        try {
            travelingInput.initialize(options.travelingInput);
        } catch (const std::exception& ex) {
            std::cerr << "WARNING: traveling input gagal init, lanjut mode degraded: "
                      << ex.what() << '\n';
        }
        std::cerr << "Traveling input: ADC ch" << (int)options.travelingInput.adcChannel
                  << ", vdiv ratio=" << options.travelingInput.voltageDividerRatio
                  << ", threshold=" << options.travelingInput.thresholdVoltage << "V\n";
        std::cerr << "Threshold diam: pitch=" << options.threshold.pitchDangerDeg
                  << " roll=" << options.threshold.rollDangerDeg
                  << " incline=" << options.threshold.inclineDangerDeg << '\n';
        std::cerr << "Threshold traveling: pitch=" << options.thresholdTraveling.pitchDangerDeg
                  << " roll=" << options.thresholdTraveling.rollDangerDeg
                  << " incline=" << options.thresholdTraveling.inclineDangerDeg << '\n';

        // Traveling event logger (HM Traveling)
        bool hmValid = true;  // false = HM not loaded from DB; writeRealtime must not overwrite it
        inclinometer::TravelingLogger travelingLogger;
        {
            inclinometer::TravelingLoggerConfig logConfig;
            logConfig.logDirectory = "/home/user/Apps/log";
            logConfig.unitName = "INCLINOMETER";
            logConfig.minDurationSeconds = travelLogThresholdTimeSec;
            travelingLogger.initialize(logConfig);

            // Restore total and event count from database (survives power cycle and reset)
            if (database.isOpen()) {
                uint32_t savedTotal = 0;
                hmValid = false;
                for (int attempt = 0; attempt < 3 && !hmValid; ++attempt) {
                    if (attempt > 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    }
                    hmValid = database.loadHmTotal(savedTotal);
                }
                if (!hmValid) {
                    std::cerr << "WARNING: HM tidak bisa dimuat dari DB, HM di DB tidak ditimpa\n";
                } else if (savedTotal > 0) {
                    travelingLogger.setTotal(savedTotal);
                    std::cerr << "TravelingLogger: restored " << savedTotal << "s from DB\n";
                }

                uint32_t savedEventCount = 0;
                bool eventCountOk = false;
                for (int attempt = 0; attempt < 3 && !eventCountOk; ++attempt) {
                    if (attempt > 0) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(500));
                    }
                    eventCountOk = database.loadEventCount(savedEventCount);
                }
                if (eventCountOk && savedEventCount > 0) {
                    int fileCount = travelingLogger.eventCount();
                    if (static_cast<uint32_t>(fileCount) < savedEventCount) {
                        travelingLogger.setEventCount(static_cast<int>(savedEventCount));
                    }
                    std::cerr << "TravelingLogger: restored event count "
                              << savedEventCount << " from DB (file had " << fileCount << ")\n";
                }
            }
        }

        // Tilt event logger (Kemiringan)
        inclinometer::TiltLogger tiltLogger;
        {
            inclinometer::TiltLoggerConfig logConfig;
            logConfig.logDirectory = "/home/user/Apps/log";
            logConfig.unitName = "INCLINOMETER";
            logConfig.minDurationSeconds = tiltLogThresholdTimeSec;
            tiltLogger.initialize(logConfig);
        }

        // Log rotation
        inclinometer::LogRotation logRotation;
        logRotation.initialize("/home/user/Apps/log", "INCLINOMETER");

        // LCD Display via Modbus RTU (worker thread)
        AsyncDisplayWriter displayWriter;
        if (options.enableDisplay) {
            DisplayConfig displayConfig;
            displayConfig.serial_port = options.displayPort;
            displayConfig.baudrate = 38400;
            displayConfig.slave_id = options.displaySlaveId;
            displayConfig.gpio_de_pin = options.displayGpioDePin;
            displayConfig.inter_frame_ms = 100;
            displayConfig.debug = false;

            bool displayStarted = false;
            try {
                displayStarted = displayWriter.start(displayConfig);
            } catch (const std::exception& ex) {
                std::cerr << "WARNING: LCD display exception: " << ex.what() << '\n';
            }
            if (displayStarted) {
                std::cerr << "LCD display initialized on " << options.displayPort
                          << " (slave " << options.displaySlaveId
                          << ", DE GPIO " << options.displayGpioDePin << ")\n";
            } else {
                std::cerr << "WARNING: LCD display init failed: "
                          << displayWriter.getLastError()
                          << "\n  Pastikan jalankan dengan sudo untuk akses GPIO\n";
            }
        }

        // Realtime database writer (worker thread)
        AsyncRealtimeWriter realtimeWriter;
        bool useAsyncRealtimeWriter = false;
        if (options.enableDatabase && database.isOpen()) {
            useAsyncRealtimeWriter = realtimeWriter.start(options.databasePath);
            if (!useAsyncRealtimeWriter) {
                std::cerr << "WARNING: Async DB writer init failed: "
                          << realtimeWriter.getLastError()
                          << "\n  Realtime DB write akan fallback ke loop utama\n";
            }
        }

        // MQTT Publisher (AWS IoT Core)
        inclinometer::MqttPublisher mqttPublisher;
        if (options.enableMqtt) {
            if (mqttPublisher.init(options.mqtt)) {
                std::cerr << "[MQTT] Publisher started (interval="
                          << options.mqtt.realtimeIntervalSec << "s, unit="
                          << options.mqtt.unitId << ")\n";
            } else {
                std::cerr << "WARNING: MQTT init failed, will retry in background\n";
            }
        }

        if (::isatty(STDIN_FILENO) != 0) {
            printCommandHelp();
        }
        AsyncTerminalLogger terminalLogger;
        terminalLogger.start();
        // Under systemd (no tty) log per-second status only every 10 s to spare the SD card.
        const int terminalIntervalMs = (::isatty(STDIN_FILENO) != 0) ? 1000 : 10000;
        terminalLogger.submit("[INFO] Terminal log aktif: status/merge/comm/tx tiap " +
                              std::to_string(terminalIntervalMs / 1000) + " detik");
        const auto startTime = std::chrono::steady_clock::now();
        auto lastOutput = startTime;
        auto lastTerminalLog = startTime;
        auto lastDisplayUpdate = startTime;
        auto lastSettingsReload = startTime;
        auto lastMqttCollect = startTime;
        auto lastDbWrite = startTime;
        auto lastDbPoll = startTime;
        std::string lastSettingsErr;
        // Non-blocking web calibration burst (10x, 30 ms apart)
        wt61::Command burstCmd{};
        std::string burstLabel;
        int burstLeft = 0;
        auto burstNext = startTime;

        // Unit ID from database (for display)
        std::string displayUnitIdChar = "CE";
        uint16_t displayUnitIdNumber = 1;
        std::string mqttBrand;
        std::string mqttUnitType;
        std::string mqttSite = options.mqtt.site;
        if (settingsLoaded) {
            displayUnitIdChar = dbSettings.unitIdChar;
            displayUnitIdNumber = dbSettings.unitIdNumber;
            mqttBrand = dbSettings.brand;
            mqttUnitType = dbSettings.unitType;
            mqttSite = dbSettings.site;
        }

        // MQTT event detection state
        TiltMqttEventState tiltMqttEvent;
        TravelMqttEventState travelMqttEvent;
        int lastTiltEventCount = tiltLogger.eventCount();
        int lastTravelEventCount = travelingLogger.eventCount();
        std::array<inclinometer::SensorState, 2> lastStates{};
        inclinometer::ResumeAngles lastResume{};
        inclinometer::ZoneResume lastZones{};
        bool lastTraveling = false;
        bool hasRealtimeSnapshot = false;

        while (g_running != 0) {
            // Update traveling input ADC filter
            travelingInput.update();

            const auto now = std::chrono::steady_clock::now();
            const auto states = readSensorStates(sensorReaders);
            const auto resume =
                inclinometer::calculateResumeAngles(states[0], states[1], options.merge);

            // Select threshold based on traveling mode (ADC P9_40)
            const bool traveling = travelingInput.isTraveling();
            const auto activeThreshold = getActiveThreshold(
                traveling, options.threshold, options.thresholdTraveling);
            const auto zones = inclinometer::evaluateResumeZones(resume, activeThreshold);

            // Apply safety output every loop, not only at CSV/output interval.
            digitalOutputs.applyZone(zones.event);
            travelingLogger.update(traveling);

            {
                inclinometer::TiltEventSnapshot snap;
                snap.pitchZone = zones.pitch;
                snap.rollZone = zones.roll;
                snap.inclineZone = zones.incline;
                snap.eventZone = zones.event;
                snap.pitch = resume.pitchDeg;
                snap.roll = resume.rollDeg;
                snap.incline = resume.inclineDeg;
                snap.traveling = traveling;
                tiltLogger.update(zones.event, snap);
            }

            // MQTT event detection: tilt (Danger -> Safe transition)
            if (options.enableMqtt) {
                if (zones.event == inclinometer::ZoneStatus::Danger && !tiltMqttEvent.active) {
                    tiltMqttEvent.active = true;
                    tiltMqttEvent.startTime = std::time(nullptr);
                    tiltMqttEvent.startSteady = std::chrono::steady_clock::now();
                    tiltMqttEvent.startZones = zones;
                    tiltMqttEvent.startResume = resume;
                    tiltMqttEvent.startTraveling = traveling;
                } else if (zones.event != inclinometer::ZoneStatus::Danger && tiltMqttEvent.active) {
                    const int currentTiltEventCount = tiltLogger.eventCount();
                    if (currentTiltEventCount < lastTiltEventCount) {
                        lastTiltEventCount = currentTiltEventCount;  // counter reset, resync
                    } else if (currentTiltEventCount > lastTiltEventCount) {
                        const std::time_t endTime = std::time(nullptr);
                        const uint32_t durationSec = elapsedSec(tiltMqttEvent.startSteady);
                        char json[1024];
                        std::snprintf(json, sizeof(json),
                            "{\"id\":\"%s\","
                            "\"ts\":\"%s\","
                            "\"cnt\":%d,"
                            "\"t_start\":\"%s\","
                            "\"evt_flag_start\":\"%s\","
                            "\"pitch_zone_start\":\"%s\","
                            "\"roll_zone_start\":\"%s\","
                            "\"incline_zone_start\":\"%s\","
                            "\"p1\":%.2f,\"r1\":%.2f,\"i1\":%.2f,"
                            "\"travel_start\":\"%s\","
                            "\"t_end\":\"%s\","
                            "\"evt_flag_end\":\"%s\","
                            "\"pitch_zone_end\":\"%s\","
                            "\"roll_zone_end\":\"%s\","
                            "\"incline_zone_end\":\"%s\","
                            "\"p2\":%.2f,\"r2\":%.2f,\"i2\":%.2f,"
                            "\"travel_end\":\"%s\","
                            "\"dur_sec\":%u}",
                            options.mqtt.unitId.c_str(),
                            utcTimeStr(endTime).c_str(),
                            currentTiltEventCount,
                            utcTimeStr(tiltMqttEvent.startTime).c_str(),
                            inclinometer::toString(tiltMqttEvent.startZones.event),
                            inclinometer::toString(tiltMqttEvent.startZones.pitch),
                            inclinometer::toString(tiltMqttEvent.startZones.roll),
                            inclinometer::toString(tiltMqttEvent.startZones.incline),
                            tiltMqttEvent.startResume.pitchDeg,
                            tiltMqttEvent.startResume.rollDeg,
                            tiltMqttEvent.startResume.inclineDeg,
                            travelModeStr(tiltMqttEvent.startTraveling),
                            utcTimeStr(endTime).c_str(),
                            inclinometer::toString(zones.event),
                            inclinometer::toString(zones.pitch),
                            inclinometer::toString(zones.roll),
                            inclinometer::toString(zones.incline),
                            resume.pitchDeg,
                            resume.rollDeg,
                            resume.inclineDeg,
                            travelModeStr(traveling),
                            durationSec);
                        mqttPublisher.addEventMiring(json);
                        lastTiltEventCount = currentTiltEventCount;
                    }
                    tiltMqttEvent.active = false;
                }

                if (traveling && !travelMqttEvent.active) {
                    travelMqttEvent.active = true;
                    travelMqttEvent.startTime = std::time(nullptr);
                    travelMqttEvent.startSteady = std::chrono::steady_clock::now();
                } else if (!traveling && travelMqttEvent.active) {
                    const int currentTravelEventCount = travelingLogger.eventCount();
                    if (currentTravelEventCount < lastTravelEventCount) {
                        lastTravelEventCount = currentTravelEventCount;  // counter reset, resync
                    } else if (currentTravelEventCount > lastTravelEventCount) {
                        const std::time_t endTime = std::time(nullptr);
                        const uint32_t durationSec = elapsedSec(travelMqttEvent.startSteady);
                        char json[512];
                        std::snprintf(json, sizeof(json),
                            "{\"id\":\"%s\","
                            "\"ts\":\"%s\","
                            "\"cnt\":%d,"
                            "\"t_start\":\"%s\","
                            "\"t_end\":\"%s\","
                            "\"dur_sec\":%u,"
                            "\"hm_total\":%u}",
                            options.mqtt.unitId.c_str(),
                            utcTimeStr(endTime).c_str(),
                            currentTravelEventCount,
                            utcTimeStr(travelMqttEvent.startTime).c_str(),
                            utcTimeStr(endTime).c_str(),
                            durationSec,
                            travelingLogger.totalTravelingSeconds());
                        mqttPublisher.addEventTravel(json);
                        lastTravelEventCount = currentTravelEventCount;
                    }
                    travelMqttEvent.active = false;
                }
            }

            lastStates = states;
            lastResume = resume;
            lastZones = zones;
            lastTraveling = traveling;
            hasRealtimeSnapshot = true;

            const auto terminalElapsedMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - lastTerminalLog).count();
            if (hasRealtimeSnapshot && terminalElapsedMs >= terminalIntervalMs) {
                const std::string ts = localTimeStr();
                terminalLogger.submit(buildStatusLog(
                    ts, lastStates, lastZones, lastTraveling,
                    travelingInput.lastAdcVoltage(), travelingInput.lastActualVoltage()));
                terminalLogger.submit(buildMergeLog(ts, lastResume));
                terminalLogger.submit(buildCommLog(
                    ts,
                    options.enableMqtt && mqttPublisher.isConnected(),
                    options.enableDisplay && displayWriter.isConnected()));
                terminalLogger.submit(buildTxLog(
                    ts,
                    options.enableMqtt ? mqttPublisher.getStatus() : inclinometer::MqttTransportStatus{},
                    displayWriter.getStatus(),
                    realtimeWriter.getStatus()));
                lastTerminalLog = now;
            }

            const auto elapsedMs =
                std::chrono::duration_cast<std::chrono::milliseconds>(now - lastOutput).count();

            if (hasRealtimeSnapshot && elapsedMs >= options.outputIntervalMs) {
                lastOutput = now;

                // Send to LCD display at its own interval
                if (options.enableDisplay && displayWriter.isRunning()) {
                    const auto displayElapsed =
                        std::chrono::duration_cast<std::chrono::milliseconds>(
                            now - lastDisplayUpdate).count();
                    if (displayElapsed >= options.displayIntervalMs) {
                        const DisplayData displayData = buildDisplayData(
                            lastResume, lastZones, travelingLogger.totalTravelingSeconds(),
                            displayUnitIdChar, displayUnitIdNumber);
                        displayWriter.submit(displayData);
                        lastDisplayUpdate = now;
                    }
                }

                // Write realtime data to database
                if (options.enableDatabase && database.isOpen() &&
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - lastDbWrite).count() >= 1000) {
                    lastDbWrite = now;
                    inclinometer::RealtimeData rtData;
                    rtData.hmValid = hmValid;
                    rtData.sensor1Ok = (lastStates[0].status == inclinometer::SensorStatus::Ok);
                    rtData.sensor2Ok = (lastStates[1].status == inclinometer::SensorStatus::Ok);
                    rtData.pitch = lastResume.pitchDeg;
                    rtData.roll = lastResume.rollDeg;
                    rtData.incline = lastResume.inclineDeg;
                    rtData.temperature = lastResume.temperatureC;
                    rtData.heading = lastResume.headingDeg;
                    rtData.traveling = lastTraveling;
                    rtData.pitchZone = inclinometer::toString(lastZones.pitch);
                    rtData.rollZone = inclinometer::toString(lastZones.roll);
                    rtData.inclineZone = inclinometer::toString(lastZones.incline);
                    rtData.eventZone = inclinometer::toString(lastZones.event);
                    rtData.adcVoltage = travelingInput.lastAdcVoltage();
                    rtData.actualVoltage = travelingInput.lastActualVoltage();
                    rtData.hmTotalSeconds = travelingLogger.totalTravelingSeconds();
                    rtData.eventCount = static_cast<uint32_t>(travelingLogger.eventCount());
                    rtData.tiltEventCount = static_cast<uint32_t>(tiltLogger.eventCount());
                    if (useAsyncRealtimeWriter) {
                        realtimeWriter.submit(rtData);
                    } else {
                        database.writeRealtime(rtData);
                    }
                }

                // Collect MQTT realtime data at configured interval
                if (options.enableMqtt) {
                    const auto mqttElapsed =
                        std::chrono::duration_cast<std::chrono::seconds>(
                            now - lastMqttCollect).count();
                    if (mqttElapsed >= options.mqtt.realtimeIntervalSec) {
                        // Build UTC timestamp
                        std::time_t nowTime = std::time(nullptr);
                        inclinometer::MqttRealtimeData mqttData;
                        mqttData.timeUtc = utcTimeStr(nowTime);
                        mqttData.pitch = lastResume.pitchDeg;
                        mqttData.roll = lastResume.rollDeg;
                        mqttData.incline = lastResume.inclineDeg;
                        mqttData.heading = lastResume.headingDeg;
                        mqttData.brand = mqttBrand;
                        mqttData.unitType = mqttUnitType;
                        mqttData.site = mqttSite;
                        mqttData.sensor1Status =
                            (lastStates[0].status == inclinometer::SensorStatus::Ok) ? 1 : 0;
                        mqttData.sensor2Status =
                            (lastStates[1].status == inclinometer::SensorStatus::Ok) ? 1 : 0;
                        mqttData.travelingStatus = lastTraveling ? 1 : 0;
                        mqttData.hmTotalSeconds = travelingLogger.totalTravelingSeconds();
                        mqttData.thresholdPitchS = options.threshold.pitchDangerDeg;
                        mqttData.thresholdRollS = options.threshold.rollDangerDeg;
                        mqttData.thresholdInclineS = options.threshold.inclineDangerDeg;
                        mqttData.thresholdPitchT = options.thresholdTraveling.pitchDangerDeg;
                        mqttData.thresholdRollT = options.thresholdTraveling.rollDangerDeg;
                        mqttData.thresholdInclineT = options.thresholdTraveling.inclineDangerDeg;
                        mqttPublisher.addRealtimeData(mqttData);
                        lastMqttCollect = now;
                    }
                }
            }

            // Update digital outputs (for buzzer blinking) - AFTER applyZone
            digitalOutputs.update();

            // Periodic settings reload from database (every 5 seconds)
            if (options.enableDatabase && database.isOpen()) {
                const auto settingsElapsed =
                    std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - lastSettingsReload).count();
                if (settingsElapsed >= 5000) {
                    inclinometer::DatabaseSettings dbSettings;
                    bool reloadOk = database.loadSettings(dbSettings);
                    if (reloadOk) {
                        std::string settingsErr;
                        if (!inclinometer::validateSettings(dbSettings, settingsErr)) {
                            reloadOk = false;
                            if (settingsErr != lastSettingsErr) {  // log once per distinct error
                                std::cerr << "WARNING: DB settings tidak valid, pakai nilai lama: "
                                          << settingsErr << '\n';
                                lastSettingsErr = settingsErr;
                            }
                        } else {
                            lastSettingsErr.clear();
                        }
                    }
                    if (reloadOk) {
                        options.threshold.warningPercent = dbSettings.warningPercent;
                        options.threshold.pitchDangerDeg = dbSettings.pitchDiam;
                        options.threshold.rollDangerDeg = dbSettings.rollDiam;
                        options.threshold.inclineDangerDeg = dbSettings.inclineDiam;
                        options.thresholdTraveling.pitchDangerDeg = dbSettings.pitchTravel;
                        options.thresholdTraveling.rollDangerDeg = dbSettings.rollTravel;
                        options.thresholdTraveling.inclineDangerDeg = dbSettings.inclineTravel;
                        options.travelingInput.voltageDividerRatio = dbSettings.vdivRatio;
                        options.travelingInput.thresholdVoltage = dbSettings.voltageThreshold;
                        tiltLogThresholdTimeSec = dbSettings.tiltThresholdTimeSec;
                        travelLogThresholdTimeSec = dbSettings.travelThresholdTimeSec;
                        travelingInput.updateConfig(
                            dbSettings.vdivRatio, dbSettings.voltageThreshold);
                        tiltLogger.setMinDurationSeconds(tiltLogThresholdTimeSec);
                        travelingLogger.setMinDurationSeconds(travelLogThresholdTimeSec);
                        displayUnitIdChar = dbSettings.unitIdChar;
                        displayUnitIdNumber = dbSettings.unitIdNumber;
                        mqttBrand = dbSettings.brand;
                        mqttUnitType = dbSettings.unitType;
                        mqttSite = dbSettings.site;
                        if (options.enableMqtt) {
                            auto updatedMqtt = options.mqtt;
                            applyMqttSettings(updatedMqtt, dbSettings);
                            updatedMqtt.outboxDbPath = outboxPathFor(options.databasePath);
                            if (mqttPublisher.reconfigure(updatedMqtt)) {
                                options.mqtt = updatedMqtt;
                            }
                        }
                    }
                    lastSettingsReload = now;
                }

                // Log rotation + web commands: poll at most once per second
                if (std::chrono::duration_cast<std::chrono::milliseconds>(
                        now - lastDbPoll).count() >= 1000) {
                    lastDbPoll = now;
                    int retention = database.loadLogRotation();
                    logRotation.check(retention);

                    // Check for commands from web interface
                    std::string webCmd = database.readCommand();
                    if (!webCmd.empty()) {
                        wt61::Command cmd{};
                        std::string label;

                        if (webCmd == "zero") {
                            cmd = wt61::Command::ZAxisZero;
                            label = "zero Z-axis";
                        } else if (webCmd == "acc") {
                            cmd = wt61::Command::AccelerationCalibration;
                            label = "acceleration calibration";
                        } else if (webCmd == "horizontal") {
                            cmd = wt61::Command::HorizontalInstallation;
                            label = "horizontal installation";
                        } else if (webCmd == "vertical") {
                            cmd = wt61::Command::VerticalInstallation;
                            label = "vertical installation";
                        }

                        if (!label.empty()) {
                            if (traveling || zones.event == inclinometer::ZoneStatus::Danger) {
                                std::cerr << "Web command: " << label
                                          << " ditolak (traveling/danger)\n";
                            } else {
                                burstCmd = cmd;
                                burstLabel = label;
                                burstLeft = 10;
                                burstNext = now;
                            }
                        }

                        // Handle HM reset command
                        if (webCmd == "reset_hm") {
                            travelingLogger.resetTotal();
                            hmValid = true;
                            std::cerr << "Web command: HM traveling reset\n";
                        }
                    }
                }
            }

            // Burst send, one per due iteration (sensor sometimes misses a command)
            if (burstLeft > 0 && now >= burstNext) {
                sensorReaders.sendCommandToAll(burstCmd, burstLabel);
                if (--burstLeft == 0) {
                    std::cerr << "Web command: " << burstLabel << " sent (10x burst)\n";
                } else {
                    burstNext = now + std::chrono::milliseconds(30);
                }
            }

            // Update MQTT publisher (reconnect, send pending files)
            if (options.enableMqtt) {
                mqttPublisher.update();
            }

            if (stdinHasLine()) {
                std::string line;
                if (std::getline(std::cin, line)) {
                    const long long ms = uptimeMs(startTime);
                    if (!handleCommand(sensorReaders, line, ms, options, travelingInput)) {
                        g_running = 0;
                    }
                } else {
                    g_running = 0;
                }
            }

            if (options.loopSleepMs > 0) {
                std::this_thread::sleep_for(std::chrono::milliseconds(options.loopSleepMs));
            }
        }

        terminalLogger.stop();
        sensorReaders.stop();
        digitalOutputs.allOff();
        displayWriter.stop();
        realtimeWriter.stop();
        mqttPublisher.close();
        database.close();
        std::cerr << "Stopped inclinometer firmware\n";
        return 0;
    } catch (const std::exception& ex) {
        std::cerr << "ERROR: " << ex.what() << '\n';
        return 1;
    } catch (...) {
        std::cerr << "ERROR: unknown exception\n";
        return 1;
    }
}
