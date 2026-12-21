/*
* @file vimo_adc.c
* @brief VIMO BeagleBone ADC interface

*/
#include <stdio.h>
#include <stdint.h>

#include "vimo_adc.h"

#define MAX_PATH 50
#define ADC_PATH "/sys/bus/iio/devices/iio:device0/"

/**
 * @brief Fungsi untuk mendapatkan nilai ADC
 * @param[in]  pin Menunjukkan pin ADC yang akan diambil datanya
 * @param[out] val Pointer ke variabel output
 * @retval ADC_OK  Operasi normal
 * @retval ADC_ERR_OPEN  Gagal membuka file ADC
 * @retval ADC_ERR_FORMAT  Isi file ADC tidak dikenali
 * @retval ADC_ERR_RANGE  Nilai ADC di luar rentang valid
 */
int8_t adc_getval(uint8_t pin, uint16_t *val)
{
    if (!val) return ADC_ERR_FORMAT;  // antisipasi pointer NULL

    FILE *fl = NULL;
    char path[64];  // ADC_PATH + "in_voltage%u_raw" is longer than MAX_PATH
    char buf[MAX_PATH];

    snprintf(path, sizeof(path), ADC_PATH "in_voltage%d_raw", pin);

    fl = fopen(path, "rb");
    if (!fl) {
        perror("adc_getval: fopen");
        return ADC_ERR_OPEN;
    }

    if (!fgets(buf, sizeof(buf), fl)) {
        perror("adc_getval: fgets");
        fclose(fl);
        return ADC_ERR_FORMAT;
    }
    fclose(fl);

    if (sscanf(buf, "%hu", val) != 1) {
        fprintf(stderr, "adc_getval: sscanf gagal parsing\n");
        return ADC_ERR_FORMAT;
    }

    if (*val <= 4095) {
        return ADC_OK;  // sukses
    } else {
        fprintf(stderr, "adc_getval: nilai %u di luar rentang\n", *val);
        return ADC_ERR_RANGE;
    }
}
