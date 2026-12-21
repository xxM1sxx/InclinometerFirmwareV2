#pragma once

#define INCLINO_STR_(x) #x
#define INCLINO_STR(x) INCLINO_STR_(x)

namespace inclinometer {

inline constexpr const char* FirmwareName = "qimtronics-inclinometer-fw";
// 1.1.0: audit keamanan + integritas data (outbox terpisah, PUBACK, HM, CSRF/token web).
#ifdef FIRMWARE_GIT_HASH
// CMake passes the hash as a bare token (not a string literal), so stringify it.
inline constexpr const char* FirmwareVersion = "1.1.0+" INCLINO_STR(FIRMWARE_GIT_HASH);
#else
inline constexpr const char* FirmwareVersion = "1.1.0";
#endif

}  // namespace inclinometer
