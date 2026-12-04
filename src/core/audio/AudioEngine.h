#pragma once

#include <QObject>
#include <QVector>
#include <QMap>
#include <QMutex>
#include <memory>
#include <portaudio.h>
#include <soxr.h>

class AudioDevice;
class RingBuffer;

class AudioEngine : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(AudioEngine)

public:
    enum class Mode { DJ, Recording };
    enum class Backend { PortAudio, JACK, PipeWire };

    static AudioEngine& instance();

    bool initialize(Backend backend = Backend::PortAudio);
    void shutdown();

    // Device management
    QVector<AudioDevice> getInputDevices() const;
    QVector<AudioDevice> getOutputDevices() const;
    bool setInputDevice(const QString& deviceId);
    bool setOutputDevice(const QString& deviceId);
    bool setSampleRate(double sampleRate);
    bool setBufferSize(int frames);

    // Multi-client audio routing
    enum class ClientType { Deck, Sampler, Recorder, Monitor, Master };
    struct AudioClient {
        ClientType type;
        int channelCount;
        RingBuffer* inputBuffer;
        RingBuffer* outputBuffer;
        QObject* owner;
    };
    int registerClient(const AudioClient& client);
    void unregisterClient(int clientId);
    bool connectClients(int sourceId, int destId);
    bool disconnectClients(int sourceId, int destId);

    // Processing
    bool startProcessing();
    void stopProcessing();

    // Latency
    double getInputLatency() const;
    double getOutputLatency() const;
    double getRoundTripLatency() const;

    // Getters
    double sampleRate() const { return m_sampleRate; }
    bool isRecording() const;

    // Mode switching
    void setMode(Mode mode);
    Mode getMode() const { return m_mode; }

signals:
    void deviceListChanged();
    void sampleRateChanged(double sampleRate);
    void bufferSizeChanged(int frames);
    void modeChanged(Mode mode);
    void xrunOccurred();
    void errorOccurred(const QString& message);

private:
    AudioEngine();
    ~AudioEngine();

    struct Impl;
    std::unique_ptr<Impl> pimpl;

    Mode m_mode = Mode::DJ;
    Backend m_backend = Backend::PortAudio;
    PaStream* m_stream = nullptr;
    PaStreamParameters m_inputParams;
    PaStreamParameters m_outputParams;
    double m_sampleRate = 48000.0;
    int m_bufferSize = 256;
    QMap<int, AudioClient> m_clients;
    QMutex m_clientsMutex;
    int m_nextClientId = 1;

    static int paCallback(const void* input, void* output,
                          unsigned long frameCount,
                          const PaStreamCallbackTimeInfo* timeInfo,
                          PaStreamCallbackFlags statusFlags,
                          void* userData);
    void processAudio(const float* input, float* output, unsigned long frames);
    bool restartStream();

private:
};