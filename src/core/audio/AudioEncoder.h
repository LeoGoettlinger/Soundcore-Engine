#pragma once

#include <QString>
#include <memory>
#include <vector>

class AudioEncoder
{
public:
    AudioEncoder();
    ~AudioEncoder();

    bool open(const QString& filePath, const QString& format, int sampleRate = 48000, int channels = 2, int bitDepth = 16);
    bool writeFrames(const float* interleavedSamples, int frameCount);
    // Finalize the encoder and container; false means the output may be incomplete.
    bool close();

    bool isOpen() const { return m_isOpen; }
    QString lastError() const { return m_lastError; }

    // One-shot export stages and atomically publishes a completed file.
    // Streaming open/writeFrames/close does not provide this guarantee.
    static bool encodeBuffer(const QString& filePath,
                             const QString& format,
                             const std::vector<float>& interleavedSamples,
                             int sampleRate,
                             int channels,
                             int bitDepth = 16,
                             QString* errorOut = nullptr);

private:
    struct Impl;
    std::unique_ptr<Impl> pimpl;
    bool m_isOpen = false;
    bool m_failed = false;
    QString m_lastError;
};
