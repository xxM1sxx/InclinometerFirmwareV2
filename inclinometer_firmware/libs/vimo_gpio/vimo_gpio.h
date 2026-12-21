/*
* @file vimo_gpio.h
* @brief A collection of functions related to the Beaglebone GPIO
* @version 0.1
*/
#ifndef __VIMO_GPIO_H
#define __VIMO_GPIO_H

#include <stdint.h>
#include <stdio.h>
#include <poll.h>
#include <linux/input.h>

#define GPIO_OK     0
#define GPIO_ERR    -1

typedef enum
{
    GPIO_DIR_IN = 0,
    GPIO_DIR_OUT = 1
} gpio_dir_e;

typedef enum
{
    GPIO_EDGE_NONE = 0,
    GPIO_EDGE_FALLING,
    GPIO_EDGE_RISING,
    GPIO_EDGE_BOTH
} gpio_edge_e;

#define L_OFF   1
#define L_ON    9

#ifdef __cplusplus
extern "C" {
#endif

int8_t gpio_export(uint8_t gpio);
int8_t gpio_unexport(uint8_t gpio);
int8_t gpio_setdir(uint8_t gpio, gpio_dir_e dir);
int8_t gpio_setedge(uint8_t gpio, gpio_edge_e edge);
int8_t gpio_setval(uint8_t gpio, uint8_t val);
int8_t gpio_toggleval(uint8_t gpio);
int8_t gpio_getval(uint8_t gpio, uint8_t *val);
FILE * gpio_fopen(uint8_t gpio);
int gpio_fd_open(uint8_t gpio);
int8_t gpio_fclose(FILE *fl);
int gpio_keys_open(struct pollfd *fdset);
int gpio_keys_close(struct pollfd *fdset);
int8_t gpio_keys_poll(struct pollfd *fdset, struct input_event *key_events, uint16_t event_size);

#ifdef __cplusplus
}
#endif

#endif /* __VIMO_GPIO_H */
