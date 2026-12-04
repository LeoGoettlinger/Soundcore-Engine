#pragma once

#include <QObject>
#include <QVector>
#include <QMutex>
#include <atomic>
#include <algorithm>

class RingBuffer : public QObject
{
    Q_OBJECT
public:
    explicit RingBuffer(int channels, int capacityFrames, QObject* parent = nullptr);
    ~RingBuffer();

    // Write interleaved frames (input: planar or interleaved)
    int write(const float* data, int frames, int srcChannels, int dstChannels = -1);

    // Read interleaved frames (output: always interleaved)
    int read(float* data, int frames, int srcChannels, int dstChannels = -1);

    // Peek without consuming
    int peek(float* data, int frames, int srcChannels, int dstChannels = -1) const;

    // Available frames to read/write
    int availableRead() const;
    int availableWrite() const;

    // Clear buffer
    void clear();

    // Capacity in frames
    int capacity() const { return m_capacity; }
    int channels() const { return m_channels; }

    // Level meter (RMS)
    float getRmsLevel(int channel = 0) const;

signals:
    void dataAvailable(int frames);
    void bufferUnderrun();
    void bufferOverrun();

private:
    const int m_channels;
    const int m_capacity;
    QVector<float> m_buffer; // Interleaved: [ch0, ch1, ch0, ch1, ...]
    std::atomic<int> m_writePos{0};
    std::atomic<int> m_readPos{0};
    mutable QMutex m_peekMutex;

    int nextIndex(int index, int offset) const;
};

inline int RingBuffer::nextIndex(int index, int offset) const
{
    int next = index + offset * m_channels;
    if (next >= m_capacity * m_channels)
        next -= m_capacity * m_channels;
    return next;
}

inline int RingBuffer::availableRead() const
{
    int writePos = m_writePos.load(std::memory_order_acquire);
    int readPos = m_readPos.load(std::memory_order_acquire);
    int diff = writePos - readPos;
    if (diff < 0) diff += m_capacity * m_channels;
    return diff / m_channels;
}

inline int RingBuffer::availableWrite() const
{
    return m_capacity - availableRead();
}