/**
 * @file lcd_modbus_display.cpp
 * @brief Implementation of LCD Display Modbus RTU Communication Library
 */

#include "lcd_modbus_display.h"

#include <algorithm>
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <mutex>
#include <chrono>
#include <thread>

extern "C" {
#include "modbus.h"
}

// ============================================================================
// Register addresses
// ============================================================================
static constexpr int REG_ID_UNIT_CHAR   = 0x1700;
static constexpr int REG_ID_UNIT_NUMBER = 0x1701;
static constexpr int REG_DATA_PITCH     = 0x1702;
static constexpr int REG_DATA_ROLL      = 0x1703;
static constexpr int REG_DATA_INCLINE   = 0x1704;
static constexpr int REG_EVENT          = 0x1705;
static constexpr int REG_DATE_DAY_MONTH = 0x1706;
static constexpr int REG_DATE_YEAR      = 0x1707;
static constexpr int REG_TIME_HOUR_MIN  = 0x1708;
static constexpr int REG_TIME_SEC       = 0x1709;
static constexpr int REG_HOURMETER      = 0x170A;

// ============================================================================
// GPIO helpers
// ============================================================================
static bool gpio_export(int pin)
{
    // Check if already exported
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/direction", pin);
    std::ifstream check(path);
    if (check.is_open()) {
        check.close();
        return true;  // Already exported
    }

    std::ofstream fs("/sys/class/gpio/export");
    if (!fs.is_open()) return false;
    fs << pin;
    fs.close();
    if (fs.fail()) return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
    return true;
}

static bool gpio_set_direction(int pin, const char* dir)
{
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/direction", pin);
    std::ofstream fs(path);
    if (!fs.is_open()) return false;
    fs << dir;
    fs.close();
    return !fs.fail();
}

static bool gpio_set_value(int pin, int value)
{
    char path[64];
    snprintf(path, sizeof(path), "/sys/class/gpio/gpio%d/value", pin);
    std::ofstream fs(path);
    if (!fs.is_open()) return false;
    fs << value;
    fs.close();
    return !fs.fail();
}

static void gpio_unexport(int pin)
{
    std::ofstream fs("/sys/class/gpio/unexport");
    if (fs.is_open()) {
        fs << pin;
        fs.close();
    }
}

// ============================================================================
// Implementation (PIMPL)
// ============================================================================
struct LcdModbusDisplay::Impl {
    using Clock = std::chrono::steady_clock;

    modbus_t* ctx = nullptr;
    DisplayConfig config;
    bool has_config = false;
    bool gpio_available = false;
    bool connected = false;
    std::string last_error;
    mutable std::mutex mtx;  // guards last_error (read from other threads via getLastError)
    int backoff_ms = 1000;   // reconnect backoff, 1 s doubling up to 10 s
    Clock::time_point next_retry{};

    void setError(const std::string& msg)
    {
        std::lock_guard<std::mutex> lock(mtx);
        last_error = msg;
    }

    std::string error() const
    {
        std::lock_guard<std::mutex> lock(mtx);
        return last_error;
    }

    // Release modbus ctx and DE pin (DE low + unexport); safe to call repeatedly.
    void teardown()
    {
        if (ctx != nullptr) {
            modbus_close(ctx);
            modbus_free(ctx);
            ctx = nullptr;
        }
        if (gpio_available && config.gpio_de_pin >= 0) {
            gpio_set_value(config.gpio_de_pin, 0);
            gpio_unexport(config.gpio_de_pin);
        }
        gpio_available = false;
        connected = false;
    }

    void scheduleRetry()
    {
        next_retry = Clock::now() + std::chrono::milliseconds(backoff_ms);
        backoff_ms = std::min(backoff_ms * 2, 10000);
    }

    // Any failure here leaves nothing acquired (no leaked GPIO export / ctx).
    bool open()
    {
        teardown();

        if (config.gpio_de_pin >= 0) {
            const int pin = config.gpio_de_pin;
            if (!gpio_export(pin)) {
                setError("GPIO export failed for DE pin " + std::to_string(pin));
                std::fprintf(stderr, "[LCD] %s\n", error().c_str());
                scheduleRetry();
                return false;
            }
            // direction may already be set by the system; only the value write is mandatory
            if (!gpio_set_direction(pin, "out")) {
                std::fprintf(stderr, "[LCD] GPIO %d direction write failed (continuing)\n", pin);
            }
            if (!gpio_set_value(pin, 1)) {  // DE HIGH = always transmit
                setError("Cannot drive DE pin " + std::to_string(pin));
                std::fprintf(stderr, "[LCD] %s\n", error().c_str());
                gpio_unexport(pin);
                scheduleRetry();
                return false;
            }
            gpio_available = true;
        }

        ctx = modbus_new_rtu(config.serial_port.c_str(), config.baudrate, config.parity,
                             config.data_bits, config.stop_bits);
        if (ctx == nullptr) {
            setError(std::string("Cannot create context: ") + modbus_strerror(errno));
        } else if (modbus_set_slave(ctx, config.slave_id) == -1) {
            setError(std::string("Cannot set slave: ") + modbus_strerror(errno));
        } else {
            modbus_set_debug(ctx, config.debug ? TRUE : FALSE);
            modbus_set_error_recovery(ctx,
                static_cast<modbus_error_recovery_mode>(
                    MODBUS_ERROR_RECOVERY_LINK | MODBUS_ERROR_RECOVERY_PROTOCOL));
            modbus_set_response_timeout(ctx, 1, 0);
            if (modbus_connect(ctx) != -1) {
                connected = true;
                return true;
            }
            setError(std::string("Connection failed: ") + modbus_strerror(errno));
        }

        teardown();
        scheduleRetry();
        return false;
    }

    // Reconnect (rate limited by backoff) after a previous send failure.
    bool ensureConnected()
    {
        if (connected) return true;
        if (!has_config) {
            setError("Not connected");
            return false;
        }
        if (Clock::now() < next_retry) {
            setError("Not connected (reconnect backoff)");
            return false;
        }
        return open();
    }

    // Send error: drop the link so the next send re-inits after backoff.
    void markSendFailed(const std::string& msg)
    {
        setError(msg);
        teardown();
        scheduleRetry();
    }

    void waitTxComplete(int frame_len_bytes) const
    {
        const int tx_time_ms = (frame_len_bytes + 4) * 10 * 1000 / config.baudrate + 2;
        std::this_thread::sleep_for(std::chrono::milliseconds(tx_time_ms));
    }

    bool sendRawFrame(int start_addr, const uint16_t* regs, int nb_regs)
    {
        // Build raw Modbus frame: [slave][FC][addr_hi][addr_lo][qty_hi][qty_lo][byte_count][data...]
        int data_bytes = nb_regs * 2;
        int raw_len = 7 + data_bytes;
        uint8_t raw[256];

        if (raw_len > (int)sizeof(raw)) {
            setError("Frame too large");
            return false;
        }

        raw[0] = static_cast<uint8_t>(config.slave_id);
        raw[1] = 0x10;  // FC: Write Multiple Registers
        raw[2] = (start_addr >> 8) & 0xFF;
        raw[3] = start_addr & 0xFF;
        raw[4] = (nb_regs >> 8) & 0xFF;
        raw[5] = nb_regs & 0xFF;
        raw[6] = static_cast<uint8_t>(data_bytes);

        for (int i = 0; i < nb_regs; i++) {
            raw[7 + i * 2]     = (regs[i] >> 8) & 0xFF;
            raw[7 + i * 2 + 1] = regs[i] & 0xFF;
        }

        int rc = modbus_send_raw_request(ctx, raw, raw_len);
        if (rc == -1) {
            markSendFailed(std::string("Send failed: ") + modbus_strerror(errno));
            return false;
        }

        // Wait for TX to complete
        waitTxComplete(raw_len);
        backoff_ms = 1000;

        return true;
    }

    bool sendRawSingleRegister(int reg_addr, uint16_t value)
    {
        uint8_t raw[6];
        raw[0] = static_cast<uint8_t>(config.slave_id);
        raw[1] = 0x06;  // FC: Write Single Register
        raw[2] = (reg_addr >> 8) & 0xFF;
        raw[3] = reg_addr & 0xFF;
        raw[4] = (value >> 8) & 0xFF;
        raw[5] = value & 0xFF;

        int rc = modbus_send_raw_request(ctx, raw, static_cast<int>(sizeof(raw)));
        if (rc == -1) {
            markSendFailed(std::string("Single register send failed: ") + modbus_strerror(errno));
            return false;
        }

        waitTxComplete(static_cast<int>(sizeof(raw)));
        backoff_ms = 1000;

        return true;
    }
};

// ============================================================================
// Public API
// ============================================================================
LcdModbusDisplay::LcdModbusDisplay()
    : m_impl(new Impl())
{
}

LcdModbusDisplay::~LcdModbusDisplay()
{
    close();
    delete m_impl;
}

bool LcdModbusDisplay::init(const DisplayConfig& config)
{
    close();  // drop any previous ctx / DE export first
    m_impl->config = config;
    m_impl->has_config = true;
    m_impl->backoff_ms = 1000;
    return m_impl->open();
}

void LcdModbusDisplay::close()
{
    m_impl->teardown();
}

bool LcdModbusDisplay::isConnected() const
{
    return m_impl->connected;
}

bool LcdModbusDisplay::sendData(const DisplayData& data)
{
    if (!m_impl->ensureConnected()) {
        return false;
    }

    // Flush buffer
    modbus_flush(m_impl->ctx);

    // Build register array for 0x1700-0x1709
    uint16_t regs[10];
    // Register 0x1700: ID unit character as UINT16 (0="-", 1="CE", 2="XCE")
    regs[0] = (static_cast<uint16_t>(static_cast<uint8_t>(data.id_char1)) << 8) |
               static_cast<uint16_t>(static_cast<uint8_t>(data.id_char2));
    regs[1] = data.id_number;
    regs[2] = static_cast<uint16_t>(data.pitch_x10);
    regs[3] = static_cast<uint16_t>(data.roll_x10);
    regs[4] = data.incline_x10;
    regs[5] = data.event;
    regs[6] = (static_cast<uint16_t>(data.day) << 8) | static_cast<uint16_t>(data.month);
    regs[7] = data.year;
    regs[8] = (static_cast<uint16_t>(data.hour) << 8) | static_cast<uint16_t>(data.minute);
    regs[9] = data.seconds;

    // Send batch 1: registers 0x1700-0x1709
    if (!m_impl->sendRawFrame(REG_ID_UNIT_CHAR, regs, 10)) {
        return false;
    }

    // Inter-frame delay
    std::this_thread::sleep_for(std::chrono::milliseconds(m_impl->config.inter_frame_ms));

    // HM is defined as UINT32 with start address 0x170A.
    // In Modbus this means one logical item starting at 0x170A, stored in
    // two 16-bit registers: 0x170A = high word, 0x170B = low word.
    uint16_t hour_regs[2];
    hour_regs[0] = static_cast<uint16_t>((data.hourmeter_hours >> 16) & 0xFFFF);
    hour_regs[1] = static_cast<uint16_t>(data.hourmeter_hours & 0xFFFF);

    if (!m_impl->sendRawFrame(REG_HOURMETER, hour_regs, 2)) {
        char detail[128];
        std::snprintf(detail, sizeof(detail),
                      "Hourmeter write failed addr=0x%04X value=%u hi=%u lo=%u (%s)",
                      REG_HOURMETER,
                      static_cast<unsigned>(data.hourmeter_hours),
                      static_cast<unsigned>(hour_regs[0]),
                      static_cast<unsigned>(hour_regs[1]),
                      m_impl->error().c_str());
        m_impl->setError(detail);
        return false;
    }

    return true;
}

bool LcdModbusDisplay::sendAngleData(int16_t pitch_x10, int16_t roll_x10, uint16_t incline_x10)
{
    if (!m_impl->ensureConnected()) {
        return false;
    }

    uint16_t regs[3];
    regs[0] = static_cast<uint16_t>(pitch_x10);
    regs[1] = static_cast<uint16_t>(roll_x10);
    regs[2] = incline_x10;

    return m_impl->sendRawFrame(REG_DATA_PITCH, regs, 3);
}

bool LcdModbusDisplay::sendDateTime(uint8_t day, uint8_t month, uint16_t year,
                                     uint8_t hour, uint8_t minute, uint16_t seconds)
{
    if (!m_impl->ensureConnected()) {
        return false;
    }

    uint16_t regs[4];
    regs[0] = (static_cast<uint16_t>(day) << 8) | static_cast<uint16_t>(month);
    regs[1] = year;
    regs[2] = (static_cast<uint16_t>(hour) << 8) | static_cast<uint16_t>(minute);
    regs[3] = seconds;

    return m_impl->sendRawFrame(REG_DATE_DAY_MONTH, regs, 4);
}

bool LcdModbusDisplay::sendHourmeter(uint32_t hours)
{
    if (!m_impl->ensureConnected()) {
        return false;
    }

    uint16_t regs[2];
    regs[0] = static_cast<uint16_t>((hours >> 16) & 0xFFFF);
    regs[1] = static_cast<uint16_t>(hours & 0xFFFF);
    return m_impl->sendRawFrame(REG_HOURMETER, regs, 2);
}

std::string LcdModbusDisplay::getLastError() const
{
    return m_impl->error();
}
