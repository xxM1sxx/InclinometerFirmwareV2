/**
 * @file vimo_adc.h
 * @brief VIMO BeagleBone ADC interface
 *
 * Header untuk akses ADC pada BeagleBone Black.
 * Mendefinisikan error code dan fungsi pembacaan nilai ADC.
 */

#ifndef __VIMO_ADC_H
#define __VIMO_ADC_H

#include <stdint.h>  // untuk int8_t, uint8_t, uint16_t

/** @name ADC status codes */
///@{
#define ADC_OK          0   /**< Operasi berhasil */
#define ADC_ERR_OPEN    -1  /**< Gagal membuka device */
#define ADC_ERR_FORMAT  -2  /**< Format data tidak valid */
#define ADC_ERR_RANGE   -3  /**< Nilai ADC di luar jangkauan */
///@}

#ifdef __cplusplus
extern "C" {
#endif

/**
 * @brief Membaca nilai ADC dari pin tertentu.
 *
 * Fungsi ini membuka file device sysfs ADC (biasanya /sys/bus/iio/)
 * lalu membaca nilai digital hasil konversi analog pada channel yang
 * sesuai dengan @p pin.
 *
 * @param[in]  pin Nomor channel ADC (biasanya 0–6 untuk BeagleBone Black).
 * @param[out] val Pointer ke variabel untuk menyimpan hasil pembacaan
 *                 dalam satuan raw ADC (0–4095 untuk 12-bit ADC).
 *
 * @return ADC_OK (0) jika sukses.  
 * @return ADC_ERR_OPEN (-1) jika gagal membuka device.  
 * @return ADC_ERR_FORMAT (-2) jika data tidak valid.  
 * @return ADC_ERR_RANGE (-3) jika nilai di luar range ADC.
 *
 * @note Caller harus memastikan pointer @p val valid.
 */
int8_t adc_getval(uint8_t pin, uint16_t *val);

#ifdef __cplusplus
}
#endif

#endif /* __VIMO_ADC_H */
