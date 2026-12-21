/*
* @file vimo_tmr.h
* @brief VIMO BeagleBone Timer interface
*
*/
#ifndef __VIMO_TMR_H
#define __VIMO_TMR_H

#include <stdint.h>
#include <signal.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Tipe fungsi handler untuk timer */
typedef void (*tmr_handler_t)(int, siginfo_t *, void *);

/* API */
int8_t tmr_set(timer_t *timerid, uint64_t interval_ms, uint8_t single_shot);
int8_t tmr_stop(timer_t timerid);
int8_t tmr_create_handler(
    timer_t *timerid,
    tmr_handler_t handler,
    uint64_t interval_ms,
    uint8_t periodic_firing
);

#ifdef __cplusplus
}
#endif

#endif /* __VIMO_TMR_H */
