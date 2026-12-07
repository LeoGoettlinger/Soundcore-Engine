#pragma once

#include <QObject>
#include <atomic>
#include <cstdint>
#include <vector>

// Single-producer/single-consumer interleaved frame queue. write() belongs to
// the producer; read(), peek() and getRmsLevel() belong to the same consumer.
// clear() and destruction require both sides to be stopped. Availability
// queries are snapshots, not reservations; their values can immediately change.
class RingBuffer : public QObject
{
    Q_OBJECT
public:
    // Both arguments must be positive; invalid or unrepresentable sizes throw.
    explicit RingBuffer(int channels, int capacityFrames, QObject* parent = nullptr);
    ~RingBuffer();

    // Interleaved input/output. The ring's channel count is fixed: for write,
    // dstChannels must be -1 or channels(); for read/peek, srcChannels must be
    // channels(). Invalid arguments return 0 without modifying the queue.
    // Mono/stereo conversion duplicates mono or averages stereo respectively;
    // other conversions copy matching channels and zero-fill additional ones.
    int write(const float* data, int frames, int srcChannels, int dstChannels = -1);
    int read(float* data, int frames, int srcChannels, int dstChannels = -1);
    int peek(float* data, int frames, int srcChannels, int dstChannels = -1) const;

    int availableRead() const;
    int availableWrite() const;
    void clear();

    int capacity() const { return m_capacity; }
    int channels() const { return m_channels; }
    float getRmsLevel(int channel = 0) const;

signals:
    void dataAvailable(int frames);
    void bufferUnderrun();
    void bufferOverrun();

private:
    using Position = std::uint64_t;
    Position advance(Position pos, int frames) const;
    int distance(Position write, Position read) const;
    int copyOut(float* data, int frames, int srcChannels, int dstChannels);
    int copyOutSnapshot(float* data, int frames, int srcChannels, int dstChannels,
                        Position read, Position write) const;

    const int m_channels;
    const int m_capacity;
    std::vector<float> m_buffer;
    // Positions wrap at twice the capacity so full and empty remain distinct.
    std::atomic<Position> m_writePos{0};
    std::atomic<Position> m_readPos{0};
};
