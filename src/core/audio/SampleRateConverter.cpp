#include "SampleRateConverter.h"
#include <QDebug>
#include <algorithm>

SampleRateConverter::SampleRateConverter(double inputRate, double outputRate, int channels, QObject* parent)
    : QObject(parent), m_inputRate(inputRate), m_outputRate(outputRate), m_channels(channels)
{
    soxr_quality_spec_t quality = soxr_quality_spec(SOXR_HQ, 0);
    soxr_runtime_spec_t runtime = soxr_runtime_spec(0);
    soxr_error_t error = nullptr;

    // Correct parameter order: io_spec=NULL, then quality_spec, then runtime_spec
    m_soxr = soxr_create(inputRate, outputRate, channels, &error, nullptr, &quality, &runtime);

    if (!m_soxr || error) {
        qCritical() << "Failed to create soxr converter:" << (error ? error : "unknown error");
        m_initialized = false;
        return;
    }

    m_initialized = true;
    qInfo() << "SampleRateConverter created:" << inputRate << "->" << outputRate << "Hz," << channels << "channels";
}

SampleRateConverter::~SampleRateConverter()
{
    if (m_soxr) {
        soxr_delete(m_soxr);
        m_soxr = nullptr;
    }
}

int SampleRateConverter::process(const float* input, int inputFrames, float* output, int maxOutputFrames)
{
    if (!m_initialized || !input || !output || inputFrames <= 0 || maxOutputFrames <= 0)
        return 0;

    size_t inputFramesDone = 0;
    size_t outputFramesDone = 0;

    // soxr expects planar format, but we have interleaved
    // We need to deinterleave input, process, then interleave output
    // For simplicity, process channel by channel

    int estimatedOutputFrames = static_cast<int>(inputFrames * ratio()) + 10;
    estimatedOutputFrames = std::min(estimatedOutputFrames, maxOutputFrames);

    std::vector<const float*> inputPtrs(m_channels);
    std::vector<float*> outputPtrs(m_channels);

    // Deinterleave input
    m_inputBuffer.resize(inputFrames * m_channels);
    for (int c = 0; c < m_channels; ++c) {
        inputPtrs[c] = &m_inputBuffer[c * inputFrames];
        for (int f = 0; f < inputFrames; ++f) {
            m_inputBuffer[c * inputFrames + f] = input[f * m_channels + c];
        }
    }

    // Prepare output buffers
    m_outputBuffer.resize(estimatedOutputFrames * m_channels);
    for (int c = 0; c < m_channels; ++c) {
        outputPtrs[c] = &m_outputBuffer[c * estimatedOutputFrames];
    }

    soxr_error_t error = soxr_process(m_soxr,
                                      inputPtrs.data(), inputFrames, &inputFramesDone,
                                      outputPtrs.data(), estimatedOutputFrames, &outputFramesDone);

    if (error) {
        qWarning() << "soxr_process error:" << error;
        return 0;
    }

    // Interleave output
    int actualOutputFrames = static_cast<int>(outputFramesDone);
    actualOutputFrames = std::min(actualOutputFrames, maxOutputFrames);

    for (int f = 0; f < actualOutputFrames; ++f) {
        for (int c = 0; c < m_channels; ++c) {
            output[f * m_channels + c] = m_outputBuffer[c * estimatedOutputFrames + f];
        }
    }

    return actualOutputFrames;
}

int SampleRateConverter::flush(float* output, int maxOutputFrames)
{
    if (!m_initialized || !output || maxOutputFrames <= 0)
        return 0;

    size_t outputFramesDone = 0;

    std::vector<float*> outputPtrs(m_channels);
    int estimatedOutputFrames = maxOutputFrames;
    m_outputBuffer.resize(estimatedOutputFrames * m_channels);

    for (int c = 0; c < m_channels; ++c) {
        outputPtrs[c] = &m_outputBuffer[c * estimatedOutputFrames];
    }

    soxr_error_t error = soxr_process(m_soxr,
                                      nullptr, 0, nullptr,
                                      outputPtrs.data(), estimatedOutputFrames, &outputFramesDone);

    if (error) {
        qWarning() << "soxr_flush error:" << error;
        return 0;
    }

    int actualOutputFrames = static_cast<int>(outputFramesDone);
    actualOutputFrames = std::min(actualOutputFrames, maxOutputFrames);

    for (int f = 0; f < actualOutputFrames; ++f) {
        for (int c = 0; c < m_channels; ++c) {
            output[f * m_channels + c] = m_outputBuffer[c * estimatedOutputFrames + f];
        }
    }

    return actualOutputFrames;
}

void SampleRateConverter::reset()
{
    if (m_soxr) {
        soxr_clear(m_soxr);
    }
}

int SampleRateConverter::latencyFrames() const
{
    if (!m_initialized)
        return 0;
    // Approximate latency for HQ mode
    return static_cast<int>(m_inputRate * 0.005); // ~5ms
}