/*
* @file vimo_tmr.c
* @brief VIMO BeagleBone Timer interface
*
*/
#include <stdio.h>
#include <stdint.h>
#include <time.h>
#include <errno.h>
#include <string.h>
#include <signal.h>
#include <pthread.h>

#include "vimo_tmr.h"

#define CLOCKID CLOCK_MONOTONIC

/**
 * @brief Set POSIX timer interval dan mode (single shot / periodic).
 *
 * Fungsi ini mengatur timer POSIX yang sebelumnya dibuat dengan
 * timer_create(). Timer bisa dijalankan sekali (single shot) atau
 * berulang (periodic) sesuai parameter @p single_shot.
 *
 * @param[in]  timerid     Pointer ke timer_t yang valid.
 * @param[in]  interval_ms Interval dalam milidetik (> 0).
 * @param[in]  single_shot 1 = single-shot (sekali jalan),
 *                         0 = periodic (berulang).
 *
 * @return 0 (TMR_OK) jika sukses.  
 * @return -1 (TMR_ERR) jika gagal, dengan errno diset sesuai error.
 *
 * @note Interval terlalu besar bisa menghasilkan EINVAL dari timer_settime().
 */
int8_t tmr_set(timer_t *timerid, uint64_t interval_ms, uint8_t single_shot)
{
    if (timerid == NULL || interval_ms == 0) {
        errno = EINVAL;
        return -1;
    }

    struct itimerspec its;
    uint64_t freq_nanosecs = interval_ms * 1000000ULL;

    its.it_value.tv_sec  = freq_nanosecs / 1000000000ULL;
    its.it_value.tv_nsec = freq_nanosecs % 1000000000ULL;

    if (single_shot) {
        its.it_interval.tv_sec  = 0;
        its.it_interval.tv_nsec = 0;
    } else {
        its.it_interval.tv_sec  = its.it_value.tv_sec;
        its.it_interval.tv_nsec = its.it_value.tv_nsec;
    }

    if (timer_settime(*timerid, 0, &its, NULL) == -1) {
        perror("tmr_set: timer_settime");
        return -1;
    }

    return 0;
}

/**
 * @brief Hentikan timer POSIX.
 *
 * Fungsi ini menghentikan timer yang sebelumnya dibuat dengan timer_create().
 * Dilakukan dengan menyetel interval dan waktu awal ke nol.
 *
 * @param[in] timerid Timer yang valid (hasil timer_create()).
 *
 * @return 0 jika sukses.  
 * @return -1 jika gagal, dengan errno diset sesuai error.
 *
 * @note Timer tetap ada di sistem, hanya tidak berjalan.
 *       Untuk menghapus timer sepenuhnya gunakan timer_delete().
 */
int8_t tmr_stop(timer_t timerid)
{
    struct itimerspec its = {0};

    if (timer_settime(timerid, 0, &its, NULL) == -1) {
        perror("tmr_stop: timer_settime");
        return -1;
    }

    return 0;
}

/**
 * @brief Membuat timer POSIX dengan handler callback.
 *
 * Fungsi ini membuat timer POSIX yang akan men-trigger signal
 * real-time (SIGRTMIN..SIGRTMAX) dan memanggil handler user.
 *
 * @param[out] timerid          Pointer ke timer_t untuk menyimpan ID timer.
 * @param[in]  handler          Callback handler (sigaction style).
 * @param[in]  interval_ms      Interval timer dalam milidetik (>0).
 * @param[in]  periodic_firing  1 = periodic, 0 = single-shot.
 *
 * @return 0 jika sukses.  
 * @return -1 jika gagal, dengan errno diset sesuai error.
 *
 * @note Menggunakan signal unik per timer (SIGRTMIN..SIGRTMAX).
 *       Caller harus memastikan jumlah timer tidak melebihi range.
 *       Gunakan tmr_stop() atau timer_delete() untuk menghentikan.
 */
int8_t tmr_create_handler(
        timer_t *timerid,
        void (*handler)(int, siginfo_t *, void *),
        uint64_t interval_ms,
        uint8_t periodic_firing
        )
{
    static int next_sig = 0;
    struct sigaction sa;
    struct sigevent sev;
    sigset_t mask;

    /* Pilih signal unik: SIGRTMIN..SIGRTMAX-1 (SIGRTMAX itu sendiri sudah di luar range) */
    if (next_sig == 0) {
        next_sig = SIGRTMIN;
    } else if (next_sig >= SIGRTMAX) {
        errno = EAGAIN;  /* terlalu banyak timer */
        return -1;
    } else {
        next_sig++;
    }

    /* Pasang handler */
    memset(&sa, 0, sizeof(sa));
    sa.sa_flags = SA_SIGINFO;
    sa.sa_sigaction = handler;
    sigemptyset(&sa.sa_mask);
    if (sigaction(next_sig, &sa, NULL) == -1) {
        perror("tmr_create_handler: sigaction");
        return -1;
    }

    /* Block signal sementara; pthread_sigmask karena timer_create memakai
       signal per-thread, bukan per-proses */
    sigemptyset(&mask);
    sigaddset(&mask, next_sig);
    int rc = pthread_sigmask(SIG_BLOCK, &mask, NULL);
    if (rc != 0) {
        errno = rc;  /* pthread_sigmask returns the error number */
        perror("tmr_create_handler: pthread_sigmask block");
        return -1;
    }

    /* Buat timer dengan CLOCK_MONOTONIC: lompatan jam tidak memicu timer */
    memset(&sev, 0, sizeof(sev));
    sev.sigev_notify = SIGEV_SIGNAL;
    sev.sigev_signo  = next_sig;
    sev.sigev_value.sival_ptr = timerid;
    if (timer_create(CLOCKID, &sev, timerid) == -1) {
        perror("tmr_create_handler: timer_create");
        pthread_sigmask(SIG_UNBLOCK, &mask, NULL);
        return -1;
    }

    /* Start timer */
    if (tmr_set(timerid, interval_ms, !periodic_firing) == -1) {
        perror("tmr_create_handler: tmr_set");
        timer_delete(*timerid);  /* jangan tinggalkan timer yang sudah dibuat */
        pthread_sigmask(SIG_UNBLOCK, &mask, NULL);
        return -1;
    }

    /* Unblock signal supaya handler bisa dipanggil */
    rc = pthread_sigmask(SIG_UNBLOCK, &mask, NULL);
    if (rc != 0) {
        errno = rc;
        perror("tmr_create_handler: pthread_sigmask unblock");
        timer_delete(*timerid);
        return -1;
    }

    return 0;
}

