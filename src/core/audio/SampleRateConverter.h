#pragma once

#include <QObject>
#include <soxr.h>
#include <memory>
#include <vector>

class SampleRateConverter : public QObject
{
    Q_OBJECT
public:
    SampleRateConverter(double inputRate, double outputRate, int channels, QObject* parent = nullptr);
    ~SampleRateConverter();

    // Process interleaved frames
    // Returns number of output frames written
    int process(const float* input, int inputFrames, float* output, int maxOutputFrames);

    // Flush remaining samples (end of stream)
    int flush(float* output, int maxOutputFrames);

    // Reset converter state
    void reset();

    double inputRate() const { return m_inputRate; }
    double outputRate() const { return m_outputRate; }
    int channels() const { return m_channels; }
    double ratio() const { return m_outputRate / m_inputRate; }

    // Latency in frames (approximate)
    int latencyFrames() const;

private:
    const double m_inputRate;
    const double m_outputRate;
    const int m_channels;
    soxr_t m_soxr = nullptr;
    std::vector<float> m_inputBuffer;
    std::vector<float> m_outputBuffer;
    bool m_initialized = false;
};