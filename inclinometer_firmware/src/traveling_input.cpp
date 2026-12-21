#include "inclinometer/traveling_input.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include "vimo_adc.h"
}

namespace inclinometer {

// Maximum filter sizes
static constexpr int MAX_MEDIAN_SIZE = 15;
static constexpr int MAX_AVG_SIZE = 30;
static constexpr int MAX_ADC_FAILS = 10;

struct TravelingInput::Impl {
    TravelingInputConfig config;
    bool initialized = false;
    bool valid = true;
    bool traveling = false;
    int failCount = 0;

    // Last computed values
    uint16_t lastRaw = 0;
    float lastVoltage = 0.0F;
    float lastAdcV = 0.0F;

    // Median filter buffer
    uint16_t medianBuf[MAX_MEDIAN_SIZE] = {};
    int medianIdx = 0;
    int medianCount = 0;

    // Moving average buffer
    float avgBuf[MAX_AVG_SIZE] = {};
    int avgIdx = 0;
    int avgCount = 0;

    uint16_t computeMedian() const {
        int count = (medianCount < config.medianFilterSize)
                        ? medianCount : config.medianFilterSize;
        if (count == 0) return 0;

        uint16_t sorted[MAX_MEDIAN_SIZE];
        std::memcpy(sorted, medianBuf, count * sizeof(uint16_t));
        std::sort(sorted, sorted + count);
        return sorted[count / 2];
    }

    float computeAverage() const {
        int count = (avgCount < config.averageFilterSize)
                        ? avgCount : config.averageFilterSize;
        if (count == 0) return 0.0F;

        float sum = 0.0F;
        for (int i = 0; i < count; i++) {
            sum += avgBuf[i];
        }
        return sum / static_cast<float>(count);
    }
};

TravelingInput::TravelingInput()
    : m_impl(new Impl())
{
}

TravelingInput::~TravelingInput()
{
    delete m_impl;
}

void TravelingInput::initialize(const TravelingInputConfig& config)
{
    m_impl->config = config;

    // Clamp filter sizes to [1, max] (0 would divide by zero in the ring index)
    m_impl->config.medianFilterSize = std::clamp(m_impl->config.medianFilterSize, 1, MAX_MEDIAN_SIZE);
    m_impl->config.averageFilterSize = std::clamp(m_impl->config.averageFilterSize, 1, MAX_AVG_SIZE);
    if (!std::isfinite(m_impl->config.hysteresisVolts) || m_impl->config.hysteresisVolts < 0.0F) {
        m_impl->config.hysteresisVolts = 0.0F;
    }
    m_impl->valid = true;
    m_impl->traveling = false;
    m_impl->failCount = 0;

    // Reset buffers
    std::memset(m_impl->medianBuf, 0, sizeof(m_impl->medianBuf));
    std::memset(m_impl->avgBuf, 0, sizeof(m_impl->avgBuf));
    m_impl->medianIdx = 0;
    m_impl->medianCount = 0;
    m_impl->avgIdx = 0;
    m_impl->avgCount = 0;
    m_impl->lastRaw = 0;
    m_impl->lastVoltage = 0.0F;
    m_impl->initialized = true;
}

void TravelingInput::update()
{
    if (!m_impl->initialized) return;

    // Read raw ADC
    uint16_t raw = 0;
    int8_t rc = adc_getval(m_impl->config.adcChannel, &raw);
    if (rc != ADC_OK) {
        if (++m_impl->failCount >= MAX_ADC_FAILS) {  // stale value must not keep HM running
            m_impl->valid = false;
            m_impl->traveling = false;
            m_impl->failCount = MAX_ADC_FAILS;
        }
        return;
    }
    m_impl->failCount = 0;
    m_impl->valid = true;

    m_impl->lastRaw = raw;

    // Step 1: Insert into median buffer
    m_impl->medianBuf[m_impl->medianIdx] = raw;
    m_impl->medianIdx = (m_impl->medianIdx + 1) % m_impl->config.medianFilterSize;
    if (m_impl->medianCount < m_impl->config.medianFilterSize) {
        m_impl->medianCount++;
    }

    // Step 2: Get median value (removes spikes)
    uint16_t medVal = m_impl->computeMedian();

    // Step 3: Insert median into average buffer
    m_impl->avgBuf[m_impl->avgIdx] = static_cast<float>(medVal);
    m_impl->avgIdx = (m_impl->avgIdx + 1) % m_impl->config.averageFilterSize;
    if (m_impl->avgCount < m_impl->config.averageFilterSize) {
        m_impl->avgCount++;
    }

    // Step 4: Compute moving average (smooths noise)
    float filtered = m_impl->computeAverage();

    // Step 5: Convert to actual voltage
    float vAdc = (filtered / 4095.0F) * 1.8F;
    m_impl->lastAdcV = vAdc;
    m_impl->lastVoltage = vAdc * m_impl->config.voltageDividerRatio;

    // Schmitt trigger
    const float thr = m_impl->config.thresholdVoltage;
    if (m_impl->lastVoltage > thr) {
        m_impl->traveling = true;
    } else if (m_impl->lastVoltage < thr - m_impl->config.hysteresisVolts) {
        m_impl->traveling = false;
    }
}

void TravelingInput::updateConfig(float voltageDividerRatio, float thresholdVoltage)
{
    if (!m_impl->initialized) return;
    // Ignore invalid values, keep the old ones
    if (std::isfinite(voltageDividerRatio) && voltageDividerRatio > 0.0F) {
        m_impl->config.voltageDividerRatio = voltageDividerRatio;
    }
    if (std::isfinite(thresholdVoltage) && thresholdVoltage > 0.0F) {
        m_impl->config.thresholdVoltage = thresholdVoltage;
    }
}

bool TravelingInput::isTraveling() const
{
    if (!m_impl->initialized) return false;
    return m_impl->valid && m_impl->traveling;
}

bool TravelingInput::isValid() const
{
    return m_impl->valid;
}

float TravelingInput::lastActualVoltage() const
{
    return m_impl->lastVoltage;
}

float TravelingInput::lastAdcVoltage() const
{
    return m_impl->lastAdcV;
}

uint16_t TravelingInput::lastRawValue() const
{
    return m_impl->lastRaw;
}

}  // namespace inclinometer
