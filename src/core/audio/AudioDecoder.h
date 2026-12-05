#pragma once

#include <QString>
#include <QVector>
#include <vector>

class AudioDecoder
{
public:
    struct DecodedAudio {
        bool valid = false;
        QString error;
        QString filePath;
        QString title;
        QString artist;
        QString album;
        int sourceSampleRate = 0;
        int sourceChannels = 0;
        int sampleRate = 48000;
        int channels = 2; // Always interleaved stereo (or requested channels)
        double durationSeconds = 0.0;
        std::vector<float> samples; // Interleaved float PCM [-1.0, 1.0]
    };

    static DecodedAudio decodeFile(const QString& filePath, int targetSampleRate = 48000, int targetChannels = 2);
    static DecodedAudio readMetadata(const QString& filePath);
    static QVector<float> computeWaveformPeaks(const std::vector<float>& samples, int channels, int numPeaks);
};
