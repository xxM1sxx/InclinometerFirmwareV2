/*
 * Minimal libmodbus configuration for the bundled RTU-only build used by
 * level_sensor_lib on Linux targets such as BeagleBone.
 */
#ifndef LIBMODBUS_BUNDLED_CONFIG_H
#define LIBMODBUS_BUNDLED_CONFIG_H

#define PACKAGE "libmodbus"
#define PACKAGE_NAME "libmodbus"
#define PACKAGE_STRING "libmodbus 3.1.12"
#define PACKAGE_VERSION "3.1.12"
#define VERSION "3.1.12"

#define HAVE_ERRNO_H 1
#define HAVE_FCNTL_H 1
#define HAVE_INTTYPES_H 1
#define HAVE_LIMITS_H 1
#define HAVE_MEMORY_H 1
#define HAVE_STDINT_H 1
#define HAVE_STDLIB_H 1
#define HAVE_STRING_H 1
#define HAVE_STRINGS_H 1
#define HAVE_SYS_IOCTL_H 1
#define HAVE_SYS_STAT_H 1
#define HAVE_SYS_TIME_H 1
#define HAVE_SYS_TYPES_H 1
#define HAVE_TERMIOS_H 1
#define HAVE_TIME_H 1
#define HAVE_UNISTD_H 1

/* Required for struct timespec and nanosleep */
#define _POSIX_C_SOURCE 199309L

/*
 * Keep Linux RS485 kernel ioctls disabled for USB-RS485 adapters. The adapter
 * handles direction control, so users normally do not need RTS toggling.
 */
#define HAVE_DECL_TIOCSRS485 0
#define HAVE_DECL_TIOCM_RTS 0

#endif /* LIBMODBUS_BUNDLED_CONFIG_H */
