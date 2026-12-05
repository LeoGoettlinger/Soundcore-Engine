#include "SampleRateConverter.h"
#include <QDebug>
#include <algorithm>

SampleRateConverter::SampleRateConverter(double inputRate, double outputRate, int channels, QObject* parent)
    : QObject(parent), m_inputRate(inputRate), m_outputRate(outputRate), m_channels(channels)
{
    soxr_io_spec_t io = soxr_io_spec(SOXR_FLOAT32_I, SOXR_FLOAT32_I);
    soxr_quality_spec_t quality = soxr_quality_spec(SOXR_HQ, 0);
    soxr_runtime_spec_t runtime = soxr_runtime_spec(0);
    soxr_error_t error = nullptr;

    m_soxr = soxr_create(inputRate, outputRate, channels, &error, &io, &quality, &runtime);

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

    soxr_error_t error = soxr_process(m_soxr,
                                      input, static_cast<size_t>(inputFrames), &inputFramesDone,
                                      output, static_cast<size_t>(maxOutputFrames), &outputFramesDone);

    if (error) {
        qWarning() << "soxr_process error:" << error;
        return 0;
    }

    return static_cast<int>(outputFramesDone);
}

int SampleRateConverter::flush(float* output, int maxOutputFrames)
{
    if (!m_initialized || !output || maxOutputFrames <= 0)
        return 0;

    size_t outputFramesDone = 0;

    soxr_error_t error = soxr_process(m_soxr,
                                      nullptr, 0, nullptr,
                                      output, static_cast<size_t>(maxOutputFrames), &outputFramesDone);

    if (error) {
        qWarning() << "soxr_flush error:" << error;
        return 0;
    }

    return static_cast<int>(outputFramesDone);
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
    return static_cast<int>(m_inputRate * 0.005);
}
