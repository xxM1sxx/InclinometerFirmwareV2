/**
 * @file lcd_modbus_display.h
 * @brief LCD Display Modbus RTU Communication Library
 *
 * C++ wrapper for communicating with LCD Display Excavator via Modbus RTU.
 * Handles serial connection, GPIO DE pin control, and register writing.
 *
 * Hardware: BeagleBone -> SP3485EN -> MAX485 -> ESP32 (LCD Display)
 * Protocol: Modbus RTU, FC 0x10 (Write Multiple Holding Registers)
 *
 * The display is fire-and-forget: no reply is ever read, so "connected" only
 * means "the last write succeeded", not that the LCD received or acknowledged it.
 * After a send error the link is dropped and the next send* call re-inits it
 * with exponential backoff (1 s up to 10 s). getLastError() is thread-safe.
 *
 * NOTE: the *_x10 field names are historical; the caller decides the scale
 * (main.cpp currently sends value x100). Scale is pending hardware confirmation.
 */

#ifndef LCD_MODBUS_DISPLAY_H
#define LCD_MODBUS_DISPLAY_H

#include <cstdint>
#include <string>

/**
 * @brief Data structure representing all display registers
 */
struct DisplayData {
    // Register 0x1700 - ID unit character (2 ASCII chars, e.g. "CE" = 0x4345)
    char id_char1 = 'C';
    char id_char2 = 'E';

    // Register 0x1701 - ID unit number
    uint16_t id_number = 0;

    // Register 0x1702 - Pitch (value x10, e.g. 55 = 5.5 degrees)
    int16_t pitch_x10 = 0;

    // Register 0x1703 - Roll (value x10)
    int16_t roll_x10 = 0;

    // Register 0x1704 - Incline (value x10)
    uint16_t incline_x10 = 0;

    // Register 0x1705 - Event code
    uint16_t event = 0;

    // Register 0x1706 - Date: day (high byte) & month (low byte)
    uint8_t day = 1;
    uint8_t month = 1;

    // Register 0x1707 - Year
    uint16_t year = 2025;

    // Register 0x1708 - Time: hour (high byte) & minute (low byte)
    uint8_t hour = 0;
    uint8_t minute = 0;

    // Register 0x1709 - Seconds
    uint16_t seconds = 0;

    // Register 0x170A-0x170B - Hourmeter traveling time (4 bytes, unit: hours)
    uint32_t hourmeter_hours = 0;
};

/**
 * @brief Configuration for the LCD Modbus Display connection
 */
struct DisplayConfig {
    std::string serial_port = "/dev/ttyO4";  // UART device
    int baudrate = 38400;
    char parity = 'N';
    int data_bits = 8;
    int stop_bits = 1;
    int slave_id = 3;
    int gpio_de_pin = 115;       // GPIO pin for DE (P9_27 = GPIO 115), -1 to disable
    int inter_frame_ms = 100;    // Delay between frames in ms
    bool debug = false;          // Enable libmodbus debug output
};

/**
 * @brief LCD Display Modbus RTU Communication Class
 */
class LcdModbusDisplay {
public:
    LcdModbusDisplay();
    ~LcdModbusDisplay();

    // Non-copyable
    LcdModbusDisplay(const LcdModbusDisplay&) = delete;
    LcdModbusDisplay& operator=(const LcdModbusDisplay&) = delete;

    /**
     * @brief Initialize connection with given configuration
     * @param config Display configuration
     * @return true on success, false on failure
     */
    bool init(const DisplayConfig& config);

    /**
     * @brief Close connection and release resources
     */
    void close();

    /**
     * @brief True if the link is up, i.e. the last write succeeded (no LCD reply is read)
     */
    bool isConnected() const;

    /**
     * @brief Send all display data in one call
     * @param data Display data to send
     * @return true on success, false on failure
     */
    bool sendData(const DisplayData& data);

    /**
     * @brief Send only pitch/roll/incline data (registers 0x1702-0x1704)
     * @return true on success
     */
    bool sendAngleData(int16_t pitch_x10, int16_t roll_x10, uint16_t incline_x10);

    /**
     * @brief Send only date/time data (registers 0x1706-0x1709)
     * @return true on success
     */
    bool sendDateTime(uint8_t day, uint8_t month, uint16_t year,
                      uint8_t hour, uint8_t minute, uint16_t seconds);

    /**
     * @brief Send hourmeter value (registers 0x170A-0x170B)
     * @return true on success
     */
    bool sendHourmeter(uint32_t hours);

    /**
     * @brief Get last error message
     */
    std::string getLastError() const;

private:
    struct Impl;
    Impl* m_impl;
};

#endif // LCD_MODBUS_DISPLAY_H
