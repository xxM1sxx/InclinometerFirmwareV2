/**
* @file vimo_gpio.c
* @brief Used for GPIO settings on Beaglebone
*/
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <string.h>
#include <fcntl.h>
#include <unistd.h>
#include <sys/stat.h>
#include <errno.h>

#include "vimo_gpio.h"

#define MAX_PATH 50
#define MAX_BUF 64

#define GPIO_PATH "/sys/class/gpio"
#define EVENT_PATH "/dev/input/event1"

/**
 * @brief Write one value to a sysfs GPIO file, checking every step.
 *
 * FR14: a silently failed write leaves the lamp/buzzer in the wrong state, so
 * fprintf, fflush and fclose must all succeed before GPIO_OK is returned.
 */
static int8_t gpio_write_value(const char *path, const char *value)
{
    FILE *fl = fopen(path, "w");
    if (fl == NULL) {
        perror(path);
        return GPIO_ERR;
    }

    int8_t ret = GPIO_OK;
    if (fprintf(fl, "%s", value) < 0 || fflush(fl) != 0) {
        perror(path);
        ret = GPIO_ERR;
    }
    if (fclose(fl) != 0) {
        perror(path);
        ret = GPIO_ERR;
    }
    return ret;
}

/**
 * @brief Export a GPIO pin to sysfs so it can be accessed from userspace.
 *
 * This function checks if the given GPIO is already exported. If not, it writes
 * the GPIO number into /sys/class/gpio/export to make it available under
 * /sys/class/gpio/gpioN/. After exporting, it waits for a short period to allow
 * the kernel to create the sysfs entries.
 *
 * @param[in] gpio GPIO pin number to export.
 *
 * @return GPIO_OK (0) if the operation was successful,
 *         GPIO_ERR (-1) if there was an error (e.g., permission denied, file not found).
 */
int8_t gpio_export(uint8_t gpio)
{
	int fd, len;
	char filename[MAX_BUF];
	struct stat statBuffer;

	// Check to see if it's already exported.
	len = snprintf(filename, sizeof(filename), "%s/gpio%d", GPIO_PATH , gpio);
	if(stat(filename, &statBuffer) == 0) {		// It's already exported, return
		// printf("gpio%d is already exported.\n", gpio);
		return GPIO_OK;
	}
	
	fd = open(GPIO_PATH "/export", O_WRONLY);
	if (fd < 0) {
		perror("gpio/export open");
		return GPIO_ERR;
	}
 
	// Write the number to export
	len = snprintf(filename, sizeof(filename), "%d", gpio);
	if (write(fd, filename, len) != len) {
        perror("gpio/export write");
        close(fd);
        return GPIO_ERR;
    }
	if (close(fd) != 0) {
		perror("gpio/export close");
		return GPIO_ERR;
	}
	
	usleep(100000);		// Sleep a bit while gpio is created
 
	return GPIO_OK;
}

/**
 * @brief Unexport a GPIO pin from sysfs.
 *
 * This function removes the GPIO pin from /sys/class/gpio/, effectively
 * disabling userspace access through the sysfs interface. It writes the
 * GPIO number into /sys/class/gpio/unexport.
 *
 * @param[in] gpio GPIO pin number to unexport. 
 *                 Must be in the valid range (2–117 on this platform).
 *
 * @return GPIO_OK (0) if the operation was successful,
 *         GPIO_ERR (-1) if there was an error (e.g., invalid GPIO number,
 *         permission denied, or write failure).
 */
int8_t gpio_unexport(uint8_t gpio)
{
    char path[MAX_PATH];
    char value[8];

    // Validasi range GPIO
    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "Invalid GPIO number: %d\n", gpio);
        return GPIO_ERR;
    }

    snprintf(path, sizeof(path), GPIO_PATH "/unexport");
    snprintf(value, sizeof(value), "%d", gpio);

    return gpio_write_value(path, value);
}

/**
 * @brief Set the direction of a GPIO pin.
 *
 * This function sets the specified GPIO pin as either input or output
 * by writing to /sys/class/gpio/gpioN/direction.
 *
 * @param[in] gpio GPIO pin number to configure. 
 *                 Must be in the valid range (2–117 on this platform).
 * @param[in] dir  GPIO direction:
 *                 - GPIO_DIR_IN  = configure as input
 *                 - GPIO_DIR_OUT = configure as output
 *
 * @return GPIO_OK (0) if the operation was successful,
 *         GPIO_ERR (-1) if there was an error (e.g., invalid parameters,
 *         permission denied, or write failure).
 */
int8_t gpio_setdir(uint8_t gpio, gpio_dir_e dir)
{
    char path[MAX_PATH];

    // Validasi parameter
    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "Invalid GPIO number: %d\n", gpio);
        return GPIO_ERR;
    }
    if (dir != GPIO_DIR_IN && dir != GPIO_DIR_OUT) {
        fprintf(stderr, "Invalid GPIO direction: %d\n", dir);
        return GPIO_ERR;
    }

    snprintf(path, sizeof(path), GPIO_PATH "/gpio%d/direction", gpio);
    return gpio_write_value(path, (dir == GPIO_DIR_IN) ? "in" : "out");
}

/**
 * @brief Configure edge detection for a GPIO pin.
 *
 * This function sets the edge trigger type for the specified GPIO pin
 * by writing to /sys/class/gpio/gpioN/edge. This is typically used when
 * the GPIO is configured as input and you want to receive interrupts or
 * poll for changes in pin state.
 *
 * @param[in] gpio GPIO pin number to configure. 
 *                 Must be in the valid range (2–117 on this platform).
 * @param[in] edge Edge detection mode:
 *                 - GPIO_EDGE_NONE    = no edge detection
 *                 - GPIO_EDGE_RISING  = rising edge
 *                 - GPIO_EDGE_FALLING = falling edge
 *                 - GPIO_EDGE_BOTH    = both rising and falling edges
 *
 * @return GPIO_OK (0) if the operation was successful,
 *         GPIO_ERR (-1) if there was an error (e.g., invalid parameters,
 *         permission denied, or write failure).
 */
int8_t gpio_setedge(uint8_t gpio, gpio_edge_e edge)
{
    char path[MAX_PATH];
    const char *value;

    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "gpio_setedge: Invalid GPIO number %d\n", gpio);
        return GPIO_ERR;
    }

    switch (edge) {
        case GPIO_EDGE_NONE:
            value = "none";
            break;
        case GPIO_EDGE_FALLING:
            value = "falling";
            break;
        case GPIO_EDGE_RISING:
            value = "rising";
            break;
        case GPIO_EDGE_BOTH:
            value = "both";
            break;
        default:
            fprintf(stderr, "gpio_setedge: Invalid edge option %d\n", edge);
            return GPIO_ERR;
    }

    snprintf(path, sizeof(path), GPIO_PATH "/gpio%d/edge", gpio);
    return gpio_write_value(path, value);
}

/**
 * @brief Set the logic value of a GPIO pin.
 *
 * This function writes a logic value (0 or 1) to the specified GPIO pin
 * by writing to /sys/class/gpio/gpioN/value. The GPIO must already be
 * exported and configured as output using gpio_export() and gpio_setdir().
 *
 * @param[in] gpio GPIO pin number to set. 
 *                 Must be in the valid range (2–117 on this platform).
 * @param[in] val  Logic level to write:
 *                 - 0 = logic low
 *                 - 1 = logic high
 *
 * @return GPIO_OK (0) if the operation was successful,
 *         GPIO_ERR (-1) if there was an error (e.g., invalid parameters,
 *         permission denied, or write failure).
 */
int8_t gpio_setval(uint8_t gpio, uint8_t val)
{
    char path[MAX_PATH];
    char value[8];

    // Validasi parameter
    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "Invalid GPIO number: %d\n", gpio);
        return GPIO_ERR;
    }
    if (val != 0 && val != 1) {
        fprintf(stderr, "Invalid GPIO value: %d\n", val);
        return GPIO_ERR;
    }

    snprintf(path, sizeof(path), GPIO_PATH "/gpio%d/value", gpio);
    snprintf(value, sizeof(value), "%d", val);
    return gpio_write_value(path, value);
}

/**
 * @brief Toggle the logic value of a GPIO pin.
 *
 * This function reads the current logic value of the specified GPIO pin
 * (using gpio_getval()), inverts it (0 → 1, 1 → 0), and writes the new
 * value back to /sys/class/gpio/gpioN/value. The GPIO must already be
 * exported and configured as output.
 *
 * @param[in] gpio GPIO pin number to toggle. 
 *                 Must be in the valid range (2–117 on this platform).
 *
 * @return GPIO_OK (0) if the operation was successful,
 *         GPIO_ERR (-1) if there was an error (e.g., invalid parameters,
 *         read/write failure, or permission denied).
 */
int8_t gpio_toggleval(uint8_t gpio)
{
    uint8_t val = 0;

    // Validasi GPIO
    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "Invalid GPIO number: %d\n", gpio);
        return GPIO_ERR;
    }

    // Baca nilai GPIO saat ini
    if (gpio_getval(gpio, &val) != GPIO_OK) {
        perror("gpio/value read");
        return GPIO_ERR;
    }

    // Tulis nilai kebalikannya (gpio_setval memeriksa hasil tulis)
    return gpio_setval(gpio, (val == 0) ? 1 : 0);
}

/**
 * @brief Get the current logic value of a GPIO pin.
 *
 * This function reads the value from /sys/class/gpio/gpioN/value
 * and stores it into the provided pointer. The GPIO must already be
 * exported and configured (usually as input, but output pins can also
 * be read back).
 *
 * @param[in]  gpio GPIO pin number to read.
 *                 Must be in the valid range (2–117 on this platform).
 * @param[out] val  Pointer to a variable where the logic value will be stored.
 *                  - 0 = logic low
 *                  - 1 = logic high
 *
 * @return GPIO_OK (0) if the operation was successful,
 *         GPIO_ERR (-1) if there was an error (e.g., invalid parameters,
 *         read failure, or parse error).
 */
int8_t gpio_getval(uint8_t gpio, uint8_t *val)
{
    FILE *fl = NULL;
    char path[MAX_PATH];
    char buf[16];  // buffer untuk isi file
    uint8_t t_val = 0;

    if (val == NULL) {
        fprintf(stderr, "gpio_getval: NULL pointer\n");
        return GPIO_ERR;
    }

    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "gpio_getval: Invalid GPIO number %d\n", gpio);
        return GPIO_ERR;
    }

    snprintf(path, sizeof(path), GPIO_PATH "/gpio%d/value", gpio);
    fl = fopen(path, "r");
    if (fl == NULL) {
        perror("gpio/value open");
        return GPIO_ERR;
    }

    if (fgets(buf, sizeof(buf), fl) == NULL) {
        perror("gpio/value read");
        fclose(fl);
        return GPIO_ERR;
    }
    fclose(fl);

    if (sscanf(buf, "%hhu", &t_val) != 1) {
        fprintf(stderr, "gpio/value parse error: %s\n", buf);
        return GPIO_ERR;
    }

    if (t_val == 0 || t_val == 1) {
        *val = t_val;
        return GPIO_OK;
    } else {
        fprintf(stderr, "gpio/value invalid: %u\n", t_val);
        return GPIO_ERR;
    }
}

/**
 * @brief Open a GPIO value file as a non-blocking file descriptor.
 *
 * This function opens /sys/class/gpio/gpioN/value with O_RDONLY | O_NONBLOCK
 * flags and returns the file descriptor. This is typically used together with
 * poll() or select() for edge-detection based event handling.
 *
 * A dummy read is performed immediately after opening to consume the initial
 * state, preventing an immediate trigger when poll() is first called.
 *
 * @param[in] gpio GPIO pin number to open.
 *                 Must be in the valid range (2–117 on this platform).
 *
 * @return On success: a valid non-negative file descriptor.
 *         On failure: GPIO_ERR (-1), with errno set appropriately.
 *
 * @note Caller is responsible for closing the file descriptor using close().
 */
int gpio_fd_open(uint8_t gpio)
{
    int fd;
    char path[MAX_PATH];

    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "gpio_fd_open: Invalid GPIO number %d\n", gpio);
        return GPIO_ERR;
    }

    snprintf(path, sizeof(path), GPIO_PATH "/gpio%d/value", gpio);
    fd = open(path, O_RDONLY | O_NONBLOCK);
    if (fd < 0) {
        perror("gpio/value open");
        return GPIO_ERR;
    }

    // Dummy read to consume initial edge state
    char buf;
    if (read(fd, &buf, 1) < 0) {
        perror("gpio/value read");
        close(fd);
        return GPIO_ERR;
    }

    return fd; // success
}

/**
 * @brief Open a GPIO value file for reading (polling support).
 *
 * This function opens /sys/class/gpio/gpioN/value as a FILE* stream
 * in read-only binary mode ("rb"). It also performs an initial read
 * (`fgetc()`) to clear any pending state, so that subsequent polling
 * or select() calls do not immediately trigger due to a stale event.
 *
 * @param[in] gpio GPIO pin number to open. 
 *                 Must be in the valid range (2–117 on this platform).
 *
 * @return A valid FILE* handle if successful,
 *         NULL if an error occurred (e.g., invalid GPIO number,
 *         file open failure, or read error).
 *
 * @note Caller is responsible for closing the returned FILE*
 *       using fclose() when done.
 */
FILE *gpio_fopen(uint8_t gpio)
{
    char path[MAX_PATH];
    FILE *fl = NULL;

    // A bad pin must not abort the process (assert); report it like other calls.
    if (gpio < 2 || gpio > 117) {
        fprintf(stderr, "gpio_fopen: Invalid GPIO number %d\n", gpio);
        errno = EINVAL;
        return NULL;
    }

    snprintf(path, sizeof(path), GPIO_PATH "/gpio%d/value", gpio);
    fl = fopen(path, "rb");
    if (!fl) {
        perror("gpio_fopen");
        return NULL;
    }

    // Flush first read so polling does not immediately trigger
    int ch = fgetc(fl);
    if (ch == EOF && ferror(fl)) {
        perror("gpio_fopen: fgetc");
        fclose(fl);
        return NULL;
    }

    return fl;
}

/**
 * @brief Close an opened GPIO file stream.
 *
 * This function is a wrapper around fclose() for GPIO file handles.
 * It validates the given file pointer before closing.
 *
 * @param[in] fl Pointer to a FILE object previously opened with gpio_fopen().
 *
 * @return On success: 0.  
 *         On failure: EOF (-1), and errno is set appropriately.
 *
 * @retval EOF if @p fl is NULL (errno = EINVAL).
 *
 * @note After calling this function, the FILE pointer should not be used again.
 */
int8_t gpio_fclose(FILE *fl)
{
    if (!fl) {
        errno = EINVAL;
        return EOF;
    }
    return fclose(fl);
}

/**
 * @brief Open GPIO keys input device for polling.
 *
 * This function opens the input event device defined by @c EVENT_PATH
 * and initializes a @c pollfd structure for use with poll().
 *
 * @param[out] fdset Pointer to a pollfd structure that will be initialized.
 *                   On success, fdset->fd will hold the opened file descriptor
 *                   and fdset->events will be set to POLLIN.
 *
 * @return GPIO_OK (0) on success.  
 * @return GPIO_ERR (-1) on failure, with errno set accordingly.
 *
 * @retval GPIO_ERR if @p fdset is NULL (errno = EINVAL).
 * @retval GPIO_ERR if @c open() fails (perror will print the reason).
 *
 * @note The caller is responsible for closing the file descriptor later
 *       (e.g., with @c close(fdset->fd)).
 */
int gpio_keys_open(struct pollfd *fdset)
{
    int fd;

    if (!fdset) {
        errno = EINVAL;
        return GPIO_ERR;
    }

    memset(fdset, 0, sizeof(*fdset));

    fd = open(EVENT_PATH, O_RDONLY);
    if (fd < 0) {
        perror("open error");
        return GPIO_ERR;
    }

    fdset->fd = fd;
    fdset->events = POLLIN;

    return GPIO_OK;
}

/**
 * @brief Close GPIO keys input device.
 *
 * This function closes the file descriptor stored in a @c pollfd structure
 * that was previously opened with gpio_keys_open().
 *
 * @param[in,out] fdset Pointer to a pollfd structure.
 *                      On success, fdset->fd will be set to -1.
 *
 * @return GPIO_OK (0) on success.  
 * @return GPIO_ERR (-1) on failure, with errno set accordingly.
 *
 * @retval GPIO_ERR if @p fdset is NULL (errno = EINVAL).  
 * @retval GPIO_ERR if @c close() fails.
 *
 * @note After closing, the caller should not reuse @p fdset->fd until
 *       it is reinitialized by gpio_keys_open().
 */
int gpio_keys_close(struct pollfd *fdset)
{
    if (!fdset) {
        errno = EINVAL;
        return GPIO_ERR;
    }

    int ret = close(fdset->fd);
    if (ret == 0) {
        fdset->fd = -1;  // tandai sudah ditutup
        return GPIO_OK;
    } else {
        perror("gpio_keys_close: close");
        return GPIO_ERR;
    }
}

/**
 * @brief Poll GPIO key events.
 *
 * This function waits for input events from a GPIO keys input device
 * previously opened with gpio_keys_open(). It uses poll() with a timeout.
 *
 * @param[in,out] fdset      Pointer to a pollfd structure with a valid fd.
 * @param[out]    key_events Buffer to store read input_event structures.
 * @param[in]     event_size Maximum number of events that can fit in buffer.
 *
 * @return >0  Number of events read successfully.  
 * @return  0  Timeout (no events).  
 * @return GPIO_ERR (-1) on error, with errno set accordingly.
 *
 * @note The timeout is fixed at 500 ms.  
 *       Caller should ensure @p key_events has at least event_size capacity.  
 */
int8_t gpio_keys_poll(struct pollfd *fdset, struct input_event *key_events, uint16_t event_size)
{
    if (!fdset || !key_events || event_size == 0) {
        errno = EINVAL;
        return GPIO_ERR;
    }

    int p_ret;
    do {
        p_ret = poll(fdset, 1, 500);
    } while (p_ret < 0 && errno == EINTR);  // a signal must not look like a poll failure

    if (p_ret < 0) {
        perror("gpio_keys_poll: poll");
        return GPIO_ERR;
    } else if (p_ret == 0) {
        return 0;   // timeout
    }

    if (fdset[0].revents & (POLLERR | POLLHUP | POLLNVAL)) {
        // Device gone or fd invalid: distinct errno per condition for the caller.
        if (fdset[0].revents & POLLNVAL) {
            errno = EBADF;
            perror("gpio_keys_poll: poll POLLNVAL");
        } else if (fdset[0].revents & POLLHUP) {
            errno = ENODEV;
            perror("gpio_keys_poll: poll POLLHUP");
        } else {
            errno = EIO;
            perror("gpio_keys_poll: poll POLLERR");
        }
        return GPIO_ERR;
    }

    if (fdset[0].revents & POLLIN) {
        ssize_t n_bytes = read(fdset[0].fd, key_events,
                               sizeof(*key_events) * event_size);
        if (n_bytes < 0) {
            if (errno == EINTR) return 0;  // retried on the next poll
            perror("gpio_keys_poll: read");
            return GPIO_ERR;
        }
        int n_events = (int)(n_bytes / sizeof(struct input_event));
        // int8_t return type: more than 127 events cannot be reported.
        return (n_events > INT8_MAX) ? INT8_MAX : (int8_t)n_events;
    }

    return GPIO_ERR; // kondisi tidak dikenali
}
