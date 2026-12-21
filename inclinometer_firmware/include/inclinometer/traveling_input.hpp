#pragma once

#include <cstdint>

namespace inclinometer {

/**
 * @brief Configuration for traveling mode detection via ADC with voltage divider
 */
struct TravelingInputConfig {
    uint8_t adcChannel = 0;             // ADC channel (P9_39 = AIN0 = 0)
    float voltageDividerRatio = 22.20F; // Voltage divider ratio (24.4V -> 1.099V = 22.20)
    float thresholdVoltage = 24.0F;     // Actual voltage threshold for traveling (Volts)
                                         // Above this = traveling (1)
                                         // Below this = stationary (0)

    // Filter parameters
    int medianFilterSize = 5;           // Number of samples for median filter
    int averageFilterSize = 10;         // Number of samples for moving average

    // Traveling turns ON above threshold, OFF only below threshold - hysteresisVolts (0 = no hysteresis)
    float hysteresisVolts = 0.0F;
};

/**
 * @brief Reads analog input with filtering to determine traveling/stationary mode
 *
 * Uses median filter (removes spikes) + moving average (smooths noise)
 * then converts to actual voltage via voltage divider ratio.
 */
class TravelingInput {
public:
    TravelingInput();
    ~TravelingInput();

    /**
     * @brief Initialize with configuration
     */
    void initialize(const TravelingInputConfig& config);

    /**
     * @brief Update filter (call periodically, e.g. every loop iteration)
     */
    void update();

    /**
     * @brief Check if traveling mode is active
     * @return true if actual voltage > threshold, false otherwise
     */
    bool isTraveling() const;

    /**
     * @brief false after 10 consecutive ADC read failures (isTraveling() is then false)
     */
    bool isValid() const;

    /**
     * @brief Get last filtered actual voltage (for debug/display)
     */
    float lastActualVoltage() const;

    /**
     * @brief Get last ADC pin voltage before divider scaling (for debug)
     */
    float lastAdcVoltage() const;

    /**
     * @brief Update voltage divider ratio and threshold at runtime
     */
    void updateConfig(float voltageDividerRatio, float thresholdVoltage);

    /**
     * @brief Get last raw ADC value (for debug)
     */
    uint16_t lastRawValue() const;

private:
    struct Impl;
    Impl* m_impl;
};

}  // namespace inclinometer
