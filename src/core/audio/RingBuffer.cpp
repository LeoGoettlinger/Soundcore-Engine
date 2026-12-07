#include "RingBuffer.h"
#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace {
size_t sampleCount(int channels, int capacity)
{
    if (channels <= 0 || capacity <= 0)
        throw std::invalid_argument("RingBuffer channels and capacity must be positive");
    const size_t c = static_cast<size_t>(channels);
    const size_t n = static_cast<size_t>(capacity);
    if (n > std::vector<float>().max_size() / c)
        throw std::length_error("RingBuffer size is too large");
    return n * c;
}

void convertFrame(const float* input, int inChannels, float* output, int outChannels)
{
    if (inChannels == 1 && outChannels == 2) {
        output[0] = output[1] = input[0];
    } else if (inChannels == 2 && outChannels == 1) {
        output[0] = 0.5f * input[0] + 0.5f * input[1];
    } else {
        const int common = std::min(inChannels, outChannels);
        std::copy_n(input, common, output);
        std::fill(output + common, output + outChannels, 0.0f);
    }
}
}

RingBuffer::RingBuffer(int channels, int capacityFrames, QObject* parent)
    : QObject(parent), m_channels(channels), m_capacity(capacityFrames),
      m_buffer(sampleCount(channels, capacityFrames), 0.0f)
{
}

RingBuffer::~RingBuffer() = default;

RingBuffer::Position RingBuffer::advance(Position pos, int frames) const
{
    const Position range = static_cast<Position>(m_capacity) * 2;
    return (pos + static_cast<Position>(frames)) % range;
}

int RingBuffer::distance(Position write, Position read) const
{
    const Position range = static_cast<Position>(m_capacity) * 2;
    const Position count = (write + range - read) % range;
    // Third-party availability queries can observe different snapshots. Only
    // producer/consumer operations use the value to access the sample array.
    return static_cast<int>(std::min(count, static_cast<Position>(m_capacity)));
}

int RingBuffer::availableRead() const
{
    const Position read = m_readPos.load(std::memory_order_acquire);
    const Position write = m_writePos.load(std::memory_order_acquire);
    return distance(write, read);
}

int RingBuffer::availableWrite() const
{
    const Position write = m_writePos.load(std::memory_order_acquire);
    const Position read = m_readPos.load(std::memory_order_acquire);
    return m_capacity - distance(write, read);
}

int RingBuffer::write(const float* data, int frames, int srcChannels, int dstChannels)
{
    if (!data || frames <= 0 || srcChannels <= 0 ||
        (dstChannels != -1 && dstChannels != m_channels)) return 0;

    const Position write = m_writePos.load(std::memory_order_relaxed);
    const Position read = m_readPos.load(std::memory_order_acquire);
    frames = std::min(frames, m_capacity - distance(write, read));
    if (frames <= 0) return 0;
    const size_t start = static_cast<size_t>(write % static_cast<Position>(m_capacity));
    const size_t channels = static_cast<size_t>(m_channels);
    if (srcChannels == m_channels) {
        const size_t first = std::min(static_cast<size_t>(frames), static_cast<size_t>(m_capacity) - start);
        std::copy_n(data, first * channels, m_buffer.data() + start * channels);
        std::copy_n(data + first * channels, (static_cast<size_t>(frames) - first) * channels, m_buffer.data());
    } else {
        for (int f = 0; f < frames; ++f) {
            const size_t index = (start + static_cast<size_t>(f)) % static_cast<size_t>(m_capacity);
            convertFrame(data + static_cast<size_t>(f) * srcChannels, srcChannels,
                         m_buffer.data() + index * channels, m_channels);
        }
    }
    m_writePos.store(advance(write, frames), std::memory_order_release);
    return frames;
}

int RingBuffer::copyOutSnapshot(float* data, int frames, int srcChannels, int dstChannels,
                                Position read, Position write) const
{
    if (!data || frames <= 0 || srcChannels != m_channels || dstChannels <= 0) return 0;
    frames = std::min(frames, distance(write, read));
    if (frames <= 0) return 0;
    const size_t start = static_cast<size_t>(read % static_cast<Position>(m_capacity));
    const size_t channels = static_cast<size_t>(m_channels);
    if (dstChannels == m_channels) {
        const size_t first = std::min(static_cast<size_t>(frames), static_cast<size_t>(m_capacity) - start);
        std::copy_n(m_buffer.data() + start * channels, first * channels, data);
        std::copy_n(m_buffer.data(), (static_cast<size_t>(frames) - first) * channels, data + first * channels);
    } else {
        for (int f = 0; f < frames; ++f) {
            const size_t index = (start + static_cast<size_t>(f)) % static_cast<size_t>(m_capacity);
            convertFrame(m_buffer.data() + index * channels, m_channels,
                         data + static_cast<size_t>(f) * dstChannels, dstChannels);
        }
    }
    return frames;
}

int RingBuffer::copyOut(float* data, int frames, int srcChannels, int dstChannels)
{
    if (dstChannels == -1) dstChannels = m_channels;
    const Position read = m_readPos.load(std::memory_order_relaxed);
    const Position write = m_writePos.load(std::memory_order_acquire);
    const int copied = copyOutSnapshot(data, frames, srcChannels, dstChannels, read, write);
    if (copied > 0) m_readPos.store(advance(read, copied), std::memory_order_release);
    return copied;
}

int RingBuffer::read(float* data, int frames, int srcChannels, int dstChannels)
{
    return copyOut(data, frames, srcChannels, dstChannels);
}

int RingBuffer::peek(float* data, int frames, int srcChannels, int dstChannels) const
{
    if (dstChannels == -1) dstChannels = m_channels;
    const Position read = m_readPos.load(std::memory_order_relaxed);
    const Position write = m_writePos.load(std::memory_order_acquire);
    return copyOutSnapshot(data, frames, srcChannels, dstChannels, read, write);
}

void RingBuffer::clear()
{
    // Caller must stop both sides first; no need to zero inaccessible samples.
    m_readPos.store(0, std::memory_order_relaxed);
    m_writePos.store(0, std::memory_order_relaxed);
}

float RingBuffer::getRmsLevel(int channel) const
{
    if (channel < 0 || channel >= m_channels) return 0.0f;
    const Position read = m_readPos.load(std::memory_order_relaxed);
    const Position write = m_writePos.load(std::memory_order_acquire);
    const int frames = distance(write, read);
    if (!frames) return 0.0f;
    const size_t start = static_cast<size_t>(read % static_cast<Position>(m_capacity));
    double sum = 0.0;
    for (int f = 0; f < frames; ++f) {
        const size_t index = (start + static_cast<size_t>(f)) % static_cast<size_t>(m_capacity);
        const float sample = m_buffer[index * static_cast<size_t>(m_channels) + channel];
        sum += static_cast<double>(sample) * sample;
    }
    return static_cast<float>(std::sqrt(sum / frames));
}
