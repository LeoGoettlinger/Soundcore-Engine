#pragma once

#include <QObject>
#include <soxr.h>
#include <vector>

class SampleRateConverter : public QObject
{
    Q_OBJECT
public:
    SampleRateConverter(double inputRate, double outputRate, int channels, QObject* parent = nullptr);
    ~SampleRateConverter();

    // Accept all interleaved input frames and return the number of output frames
    // written. Input not yet consumed by soxr is retained for subsequent calls.
    // Providing too little output capacity over time can grow the input queue.
    int process(const float* input, int inputFrames, float* output, int maxOutputFrames);

    // End the stream and drain remaining output. Call repeatedly until it returns
    // zero; reset() is required before processing a new stream.
    int flush(float* output, int maxOutputFrames);

    // Reset converter state
    void reset();

    double inputRate() const { return m_inputRate; }
    double outputRate() const { return m_outputRate; }
    int channels() const { return m_channels; }
    double ratio() const { return m_inputRate > 0 ? m_outputRate / m_inputRate : 0.0; }

    // Pending output latency in output frames (approximate)
    int latencyFrames() const;

private:
    const double m_inputRate;
    const double m_outputRate;
    const int m_channels;
    soxr_t m_soxr = nullptr;
    std::vector<float> m_inputBuffer;
    size_t m_inputOffset = 0;
    bool m_initialized = false;
    bool m_flushing = false;
};