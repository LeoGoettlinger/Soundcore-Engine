#include "RingBuffer.h"
#include <cmath>
#include <algorithm>

RingBuffer::RingBuffer(int channels, int capacityFrames, QObject* parent)
    : QObject(parent), m_channels(channels), m_capacity(capacityFrames),
      m_buffer(channels * capacityFrames, 0.0f)
{
}

RingBuffer::~RingBuffer() = default;

int RingBuffer::write(const float* data, int frames, int srcChannels, int dstChannels)
{
    if (!data || frames <= 0)
        return 0;

    if (dstChannels == -1)
        dstChannels = m_channels;

    int availWrite = availableWrite();
    frames = std::min(frames, availWrite);

    if (frames == 0) {
        emit bufferOverrun();
        return 0;
    }

    int writePos = m_writePos.load(std::memory_order_relaxed);

    if (srcChannels == dstChannels && srcChannels == m_channels) {
        // Fast path: same channel count, interleaved
        int samples = frames * m_channels;
        int endPos = writePos + samples;
        if (endPos <= m_buffer.size()) {
            std::copy(data, data + samples, m_buffer.data() + writePos);
        } else {
            int firstPart = m_buffer.size() - writePos;
            std::copy(data, data + firstPart, m_buffer.data() + writePos);
            std::copy(data + firstPart, data + samples, m_buffer.data());
        }
    } else {
        // Channel conversion needed
        for (int f = 0; f < frames; ++f) {
            int bufIdx = nextIndex(writePos, f);
            for (int c = 0; c < dstChannels; ++c) {
                float val = 0.0f;
                if (c < srcChannels) {
                    val = data[f * srcChannels + c];
                }
                m_buffer[bufIdx + c] = val;
            }
        }
    }

    m_writePos.store(nextIndex(writePos, frames), std::memory_order_release);

    if (availableRead() > 0) {
        emit dataAvailable(frames);
    }

    return frames;
}

int RingBuffer::read(float* data, int frames, int srcChannels, int dstChannels)
{
    if (!data || frames <= 0)
        return 0;

    if (dstChannels == -1)
        dstChannels = m_channels;

    int availRead = availableRead();
    frames = std::min(frames, availRead);

    if (frames == 0) {
        emit bufferUnderrun();
        return 0;
    }

    int readPos = m_readPos.load(std::memory_order_relaxed);

    if (srcChannels == dstChannels && srcChannels == m_channels) {
        // Fast path
        int samples = frames * m_channels;
        int endPos = readPos + samples;
        if (endPos <= m_buffer.size()) {
            std::copy(m_buffer.data() + readPos, m_buffer.data() + endPos, data);
        } else {
            int firstPart = m_buffer.size() - readPos;
            std::copy(m_buffer.data() + readPos, m_buffer.data() + m_buffer.size(), data);
            std::copy(m_buffer.data(), m_buffer.data() + (samples - firstPart), data + firstPart);
        }
    } else {
        // Channel conversion
        for (int f = 0; f < frames; ++f) {
            int bufIdx = nextIndex(readPos, f);
            for (int c = 0; c < dstChannels; ++c) {
                float val = 0.0f;
                if (c < m_channels) {
                    val = m_buffer[bufIdx + c];
                }
                data[f * dstChannels + c] = val;
            }
        }
    }

    m_readPos.store(nextIndex(readPos, frames), std::memory_order_release);
    return frames;
}

int RingBuffer::peek(float* data, int frames, int srcChannels, int dstChannels) const
{
    QMutexLocker locker(&m_peekMutex);
    if (!data || frames <= 0)
        return 0;

    if (dstChannels == -1)
        dstChannels = m_channels;

    int availRead = availableRead();
    frames = std::min(frames, availRead);

    if (frames == 0)
        return 0;

    int readPos = m_readPos.load(std::memory_order_acquire);

    if (srcChannels == dstChannels && srcChannels == m_channels) {
        int samples = frames * m_channels;
        int endPos = readPos + samples;
        if (endPos <= m_buffer.size()) {
            std::copy(m_buffer.data() + readPos, m_buffer.data() + endPos, data);
        } else {
            int firstPart = m_buffer.size() - readPos;
            std::copy(m_buffer.data() + readPos, m_buffer.data() + m_buffer.size(), data);
            std::copy(m_buffer.data(), m_buffer.data() + (samples - firstPart), data + firstPart);
        }
    } else {
        for (int f = 0; f < frames; ++f) {
            int bufIdx = nextIndex(readPos, f);
            for (int c = 0; c < dstChannels; ++c) {
                float val = 0.0f;
                if (c < m_channels) {
                    val = m_buffer[bufIdx + c];
                }
                data[f * dstChannels + c] = val;
            }
        }
    }

    return frames;
}

void RingBuffer::clear()
{
    m_writePos.store(0, std::memory_order_release);
    m_readPos.store(0, std::memory_order_release);
    std::fill(m_buffer.begin(), m_buffer.end(), 0.0f);
}

float RingBuffer::getRmsLevel(int channel) const
{
    if (channel >= m_channels)
        return 0.0f;

    int avail = availableRead();
    if (avail == 0)
        return 0.0f;

    int readPos = m_readPos.load(std::memory_order_acquire);
    float sum = 0.0f;
    int count = 0;

    for (int f = 0; f < avail; ++f) {
        int bufIdx = nextIndex(readPos, f);
        float sample = m_buffer[bufIdx + channel];
        sum += sample * sample;
        count++;
    }

    return std::sqrt(sum / count);
}