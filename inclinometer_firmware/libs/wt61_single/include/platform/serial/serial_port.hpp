#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <termios.h>
#include <vector>

namespace platform::serial {

class SerialPort {
public:
    SerialPort();
    ~SerialPort();

    SerialPort(const SerialPort&) = delete;
    SerialPort& operator=(const SerialPort&) = delete;

    void openPort(const std::string& device, int baudRate);
    void closePort();

    bool isOpen() const noexcept;
    std::vector<uint8_t> readSome(std::size_t maxBytes, int timeoutMs);
    void writeBytes(const std::vector<uint8_t>& data);
    void waitForWriteComplete();

private:
    int fd_;
    termios oldTermios_;
    bool hasOldTermios_;

    static speed_t toSpeed(int baudRate);
    void configurePort(int baudRate);
};

}  // namespace platform::serial
