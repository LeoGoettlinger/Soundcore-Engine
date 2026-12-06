#include "SampleRateConverter.h"
#include <QDebug>
#include <algorithm>
#include <cmath>
#include <limits>

SampleRateConverter::SampleRateConverter(double inputRate, double outputRate, int channels, QObject* parent)
    : QObject(parent), m_inputRate(inputRate), m_outputRate(outputRate), m_channels(channels)
{
    if (!std::isfinite(inputRate) || !std::isfinite(outputRate) ||
        inputRate <= 0 || outputRate <= 0 || channels <= 0) {
        qWarning() << "Invalid sample rate converter parameters";
        return;
    }

    soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
    soxr_quality_spec_t quality = soxr_quality_spec(SOXR_HQ, 0);
    soxr_runtime_spec_t runtime = soxr_runtime_spec(0);
    soxr_error_t error = nullptr;
    m_soxr = soxr_create(inputRate, outputRate, static_cast<unsigned>(channels), &error, &io, &quality, &runtime);
    if (!m_soxr || error) {
        qCritical() << "Failed to create soxr converter:" << (error ? error : "unknown error");
        return;
    }
    m_initialized = true;
}

SampleRateConverter::~SampleRateConverter()
{
    if (m_soxr)
        soxr_delete(m_soxr);
}

int SampleRateConverter::process(const float* input, int inputFrames, float* output, int maxOutputFrames)
{
    if (!m_initialized || m_flushing || !input || !output || inputFrames <= 0 || maxOutputFrames <= 0)
        return 0;

    // Keep any input that did not fit in the previous call's output buffer.
    if (m_inputOffset > 0) {
        m_inputBuffer.erase(m_inputBuffer.begin(), m_inputBuffer.begin() + m_inputOffset);
        m_inputOffset = 0;
    }
    m_inputBuffer.insert(m_inputBuffer.end(), input, input + static_cast<size_t>(inputFrames) * m_channels);
    size_t inputDone = 0;
    size_t outputDone = 0;
    soxr_error_t error = soxr_process(m_soxr, m_inputBuffer.data(), m_inputBuffer.size() / m_channels,
                                      &inputDone, output, static_cast<size_t>(maxOutputFrames), &outputDone);
    m_inputOffset += inputDone * m_channels;
    if (error) {
        qWarning() << "soxr_process error:" << error;
        return 0;
    }
    return static_cast<int>(outputDone);
}

int SampleRateConverter::flush(float* output, int maxOutputFrames)
{
    if (!m_initialized || !output || maxOutputFrames <= 0)
        return 0;
    m_flushing = true;
    size_t written = 0;
    const size_t capacity = static_cast<size_t>(maxOutputFrames);

    // Feed queued input before signalling end-of-input to soxr. A small output
    // buffer may require this to be repeated over several flush calls.
    while (m_inputOffset < m_inputBuffer.size() && written < capacity) {
        size_t inputDone = 0;
        size_t outputDone = 0;
        soxr_error_t error = soxr_process(m_soxr, m_inputBuffer.data() + m_inputOffset,
                                          (m_inputBuffer.size() - m_inputOffset) / m_channels, &inputDone,
                                          output + written * m_channels, capacity - written, &outputDone);
        m_inputOffset += inputDone * m_channels;
        written += outputDone;
        if (error) {
            qWarning() << "soxr_process error:" << error;
            return static_cast<int>(written);
        }
        if (inputDone == 0 && outputDone == 0)
            return static_cast<int>(written);
    }
    if (m_inputOffset == m_inputBuffer.size()) {
        m_inputBuffer.clear();
        m_inputOffset = 0;
        if (written < capacity) {
            size_t outputDone = 0;
            soxr_error_t error = soxr_process(m_soxr, nullptr, 0, nullptr,
                                              output + written * m_channels, capacity - written, &outputDone);
            written += outputDone;
            if (error)
                qWarning() << "soxr_flush error:" << error;
        }
    }
    return static_cast<int>(written);
}

void SampleRateConverter::reset()
{
    if (m_soxr)
        soxr_clear(m_soxr);
    m_inputBuffer.clear();
    m_inputOffset = 0;
    m_flushing = false;
}

int SampleRateConverter::latencyFrames() const
{
    if (!m_initialized)
        return 0;
    double pending = soxr_delay(m_soxr) +
        static_cast<double>((m_inputBuffer.size() - m_inputOffset) / m_channels) * ratio();
    return static_cast<int>(std::min(std::ceil(pending), static_cast<double>(std::numeric_limits<int>::max())));
}
