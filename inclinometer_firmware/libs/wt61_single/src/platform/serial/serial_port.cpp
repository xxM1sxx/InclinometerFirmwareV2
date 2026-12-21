#include "platform/serial/serial_port.hpp"

#include <cerrno>
#include <chrono>
#include <cstring>
#include <fcntl.h>
#include <stdexcept>
#include <string>
#include <poll.h>
#include <sys/ioctl.h>
#include <thread>
#include <sys/select.h>
#include <unistd.h>

namespace platform::serial {
namespace {
std::string errnoMessage(const std::string& prefix) {
    return prefix + ": " + std::strerror(errno);
}
}  // namespace

SerialPort::SerialPort() : fd_(-1), oldTermios_{}, hasOldTermios_(false) {}

SerialPort::~SerialPort() {
    closePort();
}

void SerialPort::openPort(const std::string& device, int baudRate) {
    closePort();

    fd_ = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) {
        throw std::runtime_error(errnoMessage("Gagal membuka port " + device));
    }

    if (::tcgetattr(fd_, &oldTermios_) == 0) {
        hasOldTermios_ = true;
    } else {
        hasOldTermios_ = false;
    }

    try {
        configurePort(baudRate);
    } catch (...) {
        closePort();  // don't leak the fd / leave isOpen() true
        throw;
    }
}

void SerialPort::closePort() {
    if (fd_ >= 0) {
        if (hasOldTermios_) {
            ::tcsetattr(fd_, TCSANOW, &oldTermios_);
        }

        ::close(fd_);
        fd_ = -1;
        hasOldTermios_ = false;
    }
}

bool SerialPort::isOpen() const noexcept {
    return fd_ >= 0;
}

std::vector<uint8_t> SerialPort::readSome(std::size_t maxBytes, int timeoutMs) {
    if (!isOpen()) {
        throw std::runtime_error("Port serial belum dibuka");
    }

    if (maxBytes == 0) {
        return {};
    }

    fd_set readSet;
    FD_ZERO(&readSet);
    FD_SET(fd_, &readSet);

    timeval timeout{};
    timeout.tv_sec = timeoutMs / 1000;
    timeout.tv_usec = (timeoutMs % 1000) * 1000;

    const int ready = ::select(fd_ + 1, &readSet, nullptr, nullptr, &timeout);
    if (ready < 0) {
        if (errno == EINTR) {
            return {};
        }
        throw std::runtime_error(errnoMessage("select() gagal"));
    }

    if (ready == 0) {
        return {};
    }

    std::vector<uint8_t> buffer(maxBytes);
    const ssize_t bytesRead = ::read(fd_, buffer.data(), buffer.size());
    if (bytesRead < 0) {
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            return {};
        }
        throw std::runtime_error(errnoMessage("read() gagal"));  // EIO = device unplugged
    }
    if (bytesRead == 0) {
        // select said readable but no data: hangup
        throw std::runtime_error("serial port closed");
    }

    buffer.resize(static_cast<std::size_t>(bytesRead));
    return buffer;
}

void SerialPort::writeBytes(const std::vector<uint8_t>& data) {
    if (!isOpen()) {
        throw std::runtime_error("Port serial belum dibuka");
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    std::size_t totalWritten = 0;
    while (totalWritten < data.size()) {
        const ssize_t bytesWritten =
            ::write(fd_, data.data() + totalWritten, data.size() - totalWritten);

        if (bytesWritten < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
                                      deadline - std::chrono::steady_clock::now()).count();
                if (left <= 0) {
                    throw std::runtime_error("write() timeout");
                }
                pollfd pfd{fd_, POLLOUT, 0};
                ::poll(&pfd, 1, static_cast<int>(left));  // EINTR/timeout handled by loop + deadline
                continue;
            }
            throw std::runtime_error(errnoMessage("write() gagal"));
        }

        totalWritten += static_cast<std::size_t>(bytesWritten);
    }

    waitForWriteComplete();
}

void SerialPort::waitForWriteComplete() {
    if (!isOpen()) {
        throw std::runtime_error("Port serial belum dibuka");
    }

    // bounded replacement for tcdrain(): poll the TX queue with a deadline
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    int pending = 0;
    while (::ioctl(fd_, TIOCOUTQ, &pending) == 0 && pending > 0) {
        if (std::chrono::steady_clock::now() >= deadline) {
            throw std::runtime_error("serial drain timeout");
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
}

speed_t SerialPort::toSpeed(int baudRate) {
    switch (baudRate) {
        case 1200: return B1200;
        case 2400: return B2400;
        case 4800: return B4800;
        case 9600: return B9600;
        case 19200: return B19200;
        case 38400: return B38400;
        case 57600: return B57600;
        case 115200: return B115200;
        default:
            throw std::invalid_argument("Baud rate tidak didukung: " + std::to_string(baudRate));
    }
}

void SerialPort::configurePort(int baudRate) {
    termios tio{};
    if (::tcgetattr(fd_, &tio) != 0) {
        throw std::runtime_error(errnoMessage("tcgetattr() gagal"));
    }

    ::cfmakeraw(&tio);

    const speed_t speed = toSpeed(baudRate);
    ::cfsetispeed(&tio, speed);
    ::cfsetospeed(&tio, speed);

    tio.c_cflag |= (CLOCAL | CREAD);
    tio.c_cflag &= ~PARENB;
    tio.c_cflag &= ~CSTOPB;
    tio.c_cflag &= ~CSIZE;
    tio.c_cflag |= CS8;
    tio.c_cflag &= ~CRTSCTS;

    tio.c_iflag &= ~(IXON | IXOFF | IXANY);
    tio.c_oflag = 0;
    tio.c_lflag = 0;

    tio.c_cc[VMIN] = 0;
    tio.c_cc[VTIME] = 0;

    if (::tcsetattr(fd_, TCSANOW, &tio) != 0) {
        throw std::runtime_error(errnoMessage("tcsetattr() gagal"));
    }

    if (::tcflush(fd_, TCIOFLUSH) != 0) {
        throw std::runtime_error(errnoMessage("tcflush() gagal"));
    }
}

}  // namespace platform::serial
