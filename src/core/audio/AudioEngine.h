#pragma once

#include <QObject>
#include <QVector>
#include <QMap>
#include <QMutex>
#include <functional>
#include <memory>
#include <atomic>
#include <portaudio.h>
#include <soxr.h>

class AudioDevice;
class RingBuffer;
class QTimer;

class AudioEngine : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(AudioEngine)

public:
    enum class Mode { DJ, Recording };
    enum class Backend { PortAudio, JACK, PipeWire };

    using AudioCallback = std::function<void(const float* input, int inChannels,
                                             float* output, int outChannels,
                                             int frames, double sampleRate)>;

    static AudioEngine& instance();

    bool initialize(Backend backend = Backend::PortAudio);
    void shutdown();

    // Device management
    QVector<AudioDevice> getInputDevices() const;
    QVector<AudioDevice> getOutputDevices() const;
    // Configured devices; input can be unavailable during output-only fallback.
    QString currentInputDeviceId() const;
    int activeInputChannels() const { return m_activeInputChannels.load(); }
    int activeOutputChannels() const { return m_activeOutputChannels.load(); }
    QString currentOutputDeviceId() const;
    bool setInputDevice(const QString& deviceId);
    bool setOutputDevice(const QString& deviceId);
    bool setSampleRate(double sampleRate);
    bool setBufferSize(int frames);

    // Device-facing RingBuffer clients. Buffers must remain alive until the
    // client is unregistered and must obey RingBuffer's SPSC ownership rules.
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
    // Arbitrary client-to-client routing is not implemented; both return false.
    bool connectClients(int sourceId, int destId);
    bool disconnectClients(int sourceId, int destId);

    // Real-time DSP callback registration (DJ / Recording engines)
    int registerAudioCallback(AudioCallback cb);
    void unregisterAudioCallback(int callbackId);

    // Processing (start, stop and configuration run on the owning thread).
    bool startProcessing();
    void stopProcessing();
    bool isProcessing() const;

    // Diagnostics / Test tone
    // Control thread only. Requires an active output; requests replace any
    // previous test tone and are discarded when the stream stops.
    bool playTestTone(int durationMs = 500, double frequencyHz = 440.0);
    float outputRmsLeft() const;
    float outputRmsRight() const;

    // Latency
    double getInputLatency() const;
    double getOutputLatency() const;
    double getRoundTripLatency() const;

    // Getters
    double sampleRate() const { return m_sampleRate; }
    int bufferSize() const { return m_bufferSize; }
    bool isRecording() const;

    // Mode switching
    // Mode changes must be made on the engine's owning/control thread.
    // Requests made by a transition signal are applied after that transition;
    // if several are made, the last request wins.
    void setMode(Mode mode);
    Mode getMode() const { return m_mode.load(std::memory_order_acquire); }

signals:
    void deviceListChanged();
    void sampleRateChanged(double sampleRate);
    void bufferSizeChanged(int frames);
    // Emitted on the control thread before callbacks switch to the new mode.
    void modeAboutToChange(Mode nextMode);
    void modeChanged(Mode mode);
    void xrunOccurred();
    // Emitted on the control thread after a running stream has stopped.
    void processingStopped();
    void errorOccurred(const QString& message);

private:
    friend class SoundcoreTests; // Exercise audio blocks without a physical device.
    AudioEngine();
    ~AudioEngine();

    struct StreamApi {
        decltype(&Pa_OpenStream) open = &Pa_OpenStream;
        decltype(&Pa_StartStream) start = &Pa_StartStream;
        decltype(&Pa_StopStream) stop = &Pa_StopStream;
        decltype(&Pa_IsStreamActive) isActive = &Pa_IsStreamActive;
        decltype(&Pa_CloseStream) close = &Pa_CloseStream;
        decltype(&Pa_Terminate) terminate = &Pa_Terminate;
    };
    StreamApi m_streamApi;
    QTimer* m_healthTimer = nullptr;
    bool m_initialized = false;
    std::atomic<int> m_activeInputChannels{0};
    std::atomic<int> m_activeOutputChannels{0};

    struct Impl;
    std::unique_ptr<Impl> pimpl;

    std::atomic<Mode> m_mode{Mode::DJ};
    bool m_modeTransitionInProgress = false; // Control thread only.
    bool m_hasPendingMode = false;
    Mode m_pendingMode = Mode::DJ;
    Backend m_backend = Backend::PortAudio;
    PaStream* m_stream = nullptr;
    PaStreamParameters m_inputParams{};
    PaStreamParameters m_outputParams{};
    double m_sampleRate = 48000.0;
    int m_bufferSize = 256;
    int m_nextClientId = 1;

    static int paCallback(const void* input, void* output,
                          unsigned long frameCount,
                          const PaStreamCallbackTimeInfo* timeInfo,
                          PaStreamCallbackFlags statusFlags,
                          void* userData);
    bool closeProcessingStream();
    void checkStreamHealth();
    void queueXrun();
    void processAudio(const float* input, float* output, unsigned long frames);
    void processAudioBlock(const float* input, int inChannels, float* output, int outChannels,
                           unsigned long frames);
    bool applyInputDevice(const PaStreamParameters& params, const QString& id);
    bool applyOutputDevice(const PaStreamParameters& params, const QString& id);
};
