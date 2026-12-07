#include "AudioEngine.h"
#include "AudioDevice.h"
#include "RingBuffer.h"
#include "SampleRateConverter.h"
#include <QDebug>
#include <QMetaObject>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <limits>
#include <vector>

struct AudioEngine::Impl {
    QVector<AudioDevice> inputDevices;
    QVector<AudioDevice> outputDevices;
    QString currentInputId;
    QString currentOutputId;
    QMap<int, AudioClient> clients;
    QMap<int, AudioCallback> callbacks;
    QMutex clientsMutex;
    int nextCallbackId = 1;
    std::vector<float> scratchBuffer;
    RingBuffer* mixBuffer = nullptr;
    SampleRateConverter* src = nullptr;
    bool initialized = false;
    std::atomic<bool> running{false};
    std::atomic<bool> clientXrunPending{false};
    std::atomic<float> rmsLeft{0.0f};
    std::atomic<float> rmsRight{0.0f};
    std::atomic<int> testToneSamplesLeft{0};
    std::atomic<double> testToneFreq{440.0};
    double testTonePhase = 0.0;
};

AudioEngine& AudioEngine::instance()
{
    static AudioEngine engine;
    return engine;
}

AudioEngine::AudioEngine() : pimpl(std::make_unique<Impl>())
{
    m_inputParams.device = paNoDevice;
    m_outputParams.device = paNoDevice;
}

AudioEngine::~AudioEngine()
{
    shutdown();
}

bool AudioEngine::initialize(Backend backend)
{
    if (pimpl->initialized)
        return true;

    m_backend = backend;

    PaError err = Pa_Initialize();
    if (err != paNoError) {
        qCritical() << "PortAudio init failed:" << Pa_GetErrorText(err);
        return false;
    }

    pimpl->initialized = true;
    pimpl->inputDevices.clear();
    pimpl->outputDevices.clear();

    int defaultIn = Pa_GetDefaultInputDevice();
    int defaultOut = Pa_GetDefaultOutputDevice();

    int numDevices = Pa_GetDeviceCount();
    for (int i = 0; i < numDevices; ++i) {
        const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
        if (!info) continue;
        AudioDevice device;
        device.id = QString("pa_%1").arg(i);
        device.name = QString::fromUtf8(info->name);
        device.maxInputChannels = info->maxInputChannels;
        device.maxOutputChannels = info->maxOutputChannels;
        device.defaultSampleRate = info->defaultSampleRate;
        device.isDefaultInput = (i == defaultIn);
        device.isDefaultOutput = (i == defaultOut);

        if (device.maxInputChannels > 0)
            pimpl->inputDevices.append(device);
        if (device.maxOutputChannels > 0)
            pimpl->outputDevices.append(device);
    }

    // Prefer Mixcast 4 if connected, otherwise default devices
    for (const auto& dev : pimpl->inputDevices) {
        if (dev.name.contains("Mixcast", Qt::CaseInsensitive) ||
            dev.name.contains("TASCAM", Qt::CaseInsensitive)) {
            setInputDevice(dev.id);
            break;
        }
    }
    if (m_inputParams.device == paNoDevice && defaultIn != paNoDevice) {
        setInputDevice(QString("pa_%1").arg(defaultIn));
    } else if (m_inputParams.device == paNoDevice && !pimpl->inputDevices.isEmpty()) {
        setInputDevice(pimpl->inputDevices.first().id);
    }

    for (const auto& dev : pimpl->outputDevices) {
        if (dev.name.contains("Mixcast", Qt::CaseInsensitive) ||
            dev.name.contains("TASCAM", Qt::CaseInsensitive)) {
            setOutputDevice(dev.id);
            break;
        }
    }
    if (m_outputParams.device == paNoDevice && defaultOut != paNoDevice) {
        setOutputDevice(QString("pa_%1").arg(defaultOut));
    } else if (m_outputParams.device == paNoDevice && !pimpl->outputDevices.isEmpty()) {
        setOutputDevice(pimpl->outputDevices.first().id);
    }

    pimpl->mixBuffer = new RingBuffer(2, 48000);
    pimpl->scratchBuffer.resize(4096 * 2, 0.0f);

    qInfo() << "AudioEngine initialized with" << pimpl->inputDevices.size() << "input devices,"
            << pimpl->outputDevices.size() << "output devices";

    emit deviceListChanged();

    // Start PortAudio stream if at least an output or input device exists
    if (m_outputParams.device != paNoDevice || m_inputParams.device != paNoDevice) {
        startProcessing();
    }

    return true;
}

void AudioEngine::shutdown()
{
    if (!pimpl->initialized)
        return;

    stopProcessing();

    if (m_stream) {
        Pa_CloseStream(m_stream);
        m_stream = nullptr;
    }

    Pa_Terminate();
    pimpl->initialized = false;

    delete pimpl->mixBuffer;
    pimpl->mixBuffer = nullptr;
    delete pimpl->src;
    pimpl->src = nullptr;

    qInfo() << "AudioEngine shutdown complete";
}

QVector<AudioDevice> AudioEngine::getInputDevices() const
{
    return pimpl->inputDevices;
}

QVector<AudioDevice> AudioEngine::getOutputDevices() const
{
    return pimpl->outputDevices;
}

QString AudioEngine::currentInputDeviceId() const
{
    return pimpl->currentInputId;
}

QString AudioEngine::currentOutputDeviceId() const
{
    return pimpl->currentOutputId;
}

bool AudioEngine::setInputDevice(const QString& deviceId)
{
    if (deviceId.isEmpty())
        return false;

    bool found = false;
    for (const auto& dev : pimpl->inputDevices) {
        if (dev.id == deviceId) {
            bool okIdx = false;
            PaDeviceIndex matchedIdx = paNoDevice;
            if (deviceId.startsWith("pa_")) {
                int parsed = deviceId.mid(3).toInt(&okIdx);
                if (okIdx && parsed >= 0 && parsed < Pa_GetDeviceCount()) {
                    matchedIdx = parsed;
                }
            }
            if (matchedIdx == paNoDevice) {
                int numDevices = Pa_GetDeviceCount();
                for (int i = 0; i < numDevices; ++i) {
                    const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
                    if (info && QString::fromUtf8(info->name) == dev.name) {
                        matchedIdx = i;
                        break;
                    }
                }
            }
            const PaDeviceInfo* matchedInfo = (matchedIdx != paNoDevice) ? Pa_GetDeviceInfo(matchedIdx) : nullptr;
            if (matchedInfo && matchedInfo->maxInputChannels > 0) {
                m_inputParams.device = matchedIdx;
                m_inputParams.channelCount = std::min(matchedInfo->maxInputChannels, 14);
                m_inputParams.sampleFormat = paFloat32;
                m_inputParams.suggestedLatency = matchedInfo->defaultLowInputLatency;
                m_inputParams.hostApiSpecificStreamInfo = nullptr;
                pimpl->currentInputId = dev.id;
                found = true;
            }
            break;
        }
    }
    if (found && m_stream) {
        return restartStream();
    }
    return found;
}

bool AudioEngine::setOutputDevice(const QString& deviceId)
{
    if (deviceId.isEmpty())
        return false;

    bool found = false;
    for (const auto& dev : pimpl->outputDevices) {
        if (dev.id == deviceId) {
            bool okIdx = false;
            PaDeviceIndex matchedIdx = paNoDevice;
            if (deviceId.startsWith("pa_")) {
                int parsed = deviceId.mid(3).toInt(&okIdx);
                if (okIdx && parsed >= 0 && parsed < Pa_GetDeviceCount()) {
                    matchedIdx = parsed;
                }
            }
            if (matchedIdx == paNoDevice) {
                int numDevices = Pa_GetDeviceCount();
                for (int i = 0; i < numDevices; ++i) {
                    const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
                    if (info && QString::fromUtf8(info->name) == dev.name) {
                        matchedIdx = i;
                        break;
                    }
                }
            }
            const PaDeviceInfo* matchedInfo = (matchedIdx != paNoDevice) ? Pa_GetDeviceInfo(matchedIdx) : nullptr;
            if (matchedInfo && matchedInfo->maxOutputChannels > 0) {
                m_outputParams.device = matchedIdx;
                m_outputParams.channelCount = std::min(matchedInfo->maxOutputChannels, 2);
                m_outputParams.sampleFormat = paFloat32;
                m_outputParams.suggestedLatency = matchedInfo->defaultLowOutputLatency;
                m_outputParams.hostApiSpecificStreamInfo = nullptr;
                pimpl->currentOutputId = dev.id;
                found = true;
            }
            break;
        }
    }
    if (found && m_stream) {
        return restartStream();
    }
    return found;
}

bool AudioEngine::setSampleRate(double sampleRate)
{
    if (sampleRate <= 0.0)
        return false;
    if (qFuzzyCompare(m_sampleRate, sampleRate))
        return true;

    m_sampleRate = sampleRate;
    emit sampleRateChanged(sampleRate);
    if (m_stream) {
        return restartStream();
    }
    return true;
}

bool AudioEngine::setBufferSize(int frames)
{
    if (frames <= 0)
        return false;
    if (m_bufferSize == frames)
        return true;

    m_bufferSize = frames;
    emit bufferSizeChanged(frames);
    if (m_stream) {
        return restartStream();
    }
    return true;
}

bool AudioEngine::restartStream()
{
    bool wasRunning = pimpl->running.load();
    stopProcessing();
    bool ok = startProcessing();
    if (wasRunning && !ok) {
        qCritical() << "Failed to restart audio stream";
    }
    return ok;
}

int AudioEngine::registerClient(const AudioClient& client)
{
    QMutexLocker locker(&pimpl->clientsMutex);
    int id = m_nextClientId++;
    pimpl->clients[id] = client;
    return id;
}

void AudioEngine::unregisterClient(int clientId)
{
    QMutexLocker locker(&pimpl->clientsMutex);
    pimpl->clients.remove(clientId);
}

bool AudioEngine::connectClients(int sourceId, int destId)
{
    Q_UNUSED(sourceId);
    Q_UNUSED(destId);
    emit errorOccurred(tr("Client-to-client audio routing is not supported."));
    return false;
}

bool AudioEngine::disconnectClients(int sourceId, int destId)
{
    Q_UNUSED(sourceId);
    Q_UNUSED(destId);
    emit errorOccurred(tr("Client-to-client audio routing is not supported."));
    return false;
}

int AudioEngine::registerAudioCallback(AudioCallback cb)
{
    QMutexLocker locker(&pimpl->clientsMutex);
    int id = pimpl->nextCallbackId++;
    pimpl->callbacks[id] = std::move(cb);
    return id;
}

void AudioEngine::unregisterAudioCallback(int callbackId)
{
    QMutexLocker locker(&pimpl->clientsMutex);
    pimpl->callbacks.remove(callbackId);
}

bool AudioEngine::startProcessing()
{
    if (pimpl->running.load())
        return true;

    if (!pimpl->initialized)
        return false;

    const PaStreamParameters* inPtr = (m_inputParams.device != paNoDevice) ? &m_inputParams : nullptr;
    const PaStreamParameters* outPtr = (m_outputParams.device != paNoDevice) ? &m_outputParams : nullptr;

    if (!inPtr && !outPtr) {
        qWarning() << "No audio devices available";
        return false;
    }

    PaError err = Pa_OpenStream(&m_stream,
                                inPtr,
                                outPtr,
                                m_sampleRate,
                                static_cast<unsigned long>(m_bufferSize),
                                paClipOff,
                                paCallback,
                                this);

    // If full-duplex failed (e.g. input/output sample-rate mismatch), fall back to output-only
    if (err != paNoError && inPtr && outPtr) {
        qWarning() << "Full-duplex PortAudio open failed (" << Pa_GetErrorText(err)
                   << "), falling back to output-only stream";
        m_inputParams.device = paNoDevice;
        err = Pa_OpenStream(&m_stream,
                            nullptr,
                            outPtr,
                            m_sampleRate,
                            static_cast<unsigned long>(m_bufferSize),
                            paClipOff,
                            paCallback,
                            this);
    }

    if (err != paNoError) {
        qWarning() << "Failed to open PortAudio stream:" << Pa_GetErrorText(err);
        emit errorOccurred(QString("PortAudio error: %1").arg(Pa_GetErrorText(err)));
        return false;
    }

    err = Pa_StartStream(m_stream);
    if (err != paNoError) {
        qWarning() << "Failed to start PortAudio stream:" << Pa_GetErrorText(err);
        Pa_CloseStream(m_stream);
        m_stream = nullptr;
        emit errorOccurred(QString("PortAudio error: %1").arg(Pa_GetErrorText(err)));
        return false;
    }

    pimpl->running.store(true);
    qInfo() << "Audio processing started at" << m_sampleRate << "Hz, buffer" << m_bufferSize
            << "inCh:" << (m_inputParams.device != paNoDevice ? m_inputParams.channelCount : 0)
            << "outCh:" << (m_outputParams.device != paNoDevice ? m_outputParams.channelCount : 0);
    return true;
}

void AudioEngine::stopProcessing()
{
    if (!pimpl->running.load())
        return;

    pimpl->running.store(false);

    if (m_stream) {
        Pa_StopStream(m_stream);
        Pa_CloseStream(m_stream);
        m_stream = nullptr;
    }

    qInfo() << "Audio processing stopped";
}

bool AudioEngine::isProcessing() const
{
    return pimpl->running.load();
}

void AudioEngine::playTestTone(int durationMs, double frequencyHz)
{
    pimpl->testToneFreq.store(frequencyHz);
    int samples = static_cast<int>((m_sampleRate * durationMs) / 1000.0);
    pimpl->testToneSamplesLeft.store(samples);
}

float AudioEngine::outputRmsLeft() const
{
    return pimpl->rmsLeft.load(std::memory_order_relaxed);
}

float AudioEngine::outputRmsRight() const
{
    return pimpl->rmsRight.load(std::memory_order_relaxed);
}

void AudioEngine::processAudio(const float* input, float* output, unsigned long frames)
{
    const int outChannels = (m_outputParams.device != paNoDevice) ? m_outputParams.channelCount : 0;
    const int inChannels = (m_inputParams.device != paNoDevice) ? m_inputParams.channelCount : 0;
    processAudioBlock(input, inChannels, output, outChannels, frames);
}

void AudioEngine::processAudioBlock(const float* input, int inChannels, float* output,
                                    int outChannels, unsigned long frames)
{
    if (frames == 0 || frames > static_cast<unsigned long>(std::numeric_limits<int>::max())) return;
    if (output && outChannels > 0) {
        std::fill(output, output + frames * outChannels, 0.0f);
    }

    QMutexLocker locker(&pimpl->clientsMutex);

    // 1. Run real-time callbacks (DJ + Recording engines)
    for (auto it = pimpl->callbacks.begin(); it != pimpl->callbacks.end(); ++it) {
        it.value()(input, inChannels, output, outChannels, static_cast<int>(frames), m_sampleRate);
    }

    // 2. RingBuffer clients: output mixing and input capture are independent.
    // In particular, an input-only PortAudio stream has no output buffer.
    const bool hasOutput = output && outChannels > 0;
    const bool hasInput = input && inChannels > 0;
    const size_t needed = hasOutput ? static_cast<size_t>(frames) * outChannels : 0;
    if (hasOutput && !pimpl->clients.isEmpty() && pimpl->scratchBuffer.size() < needed)
        pimpl->scratchBuffer.resize(needed, 0.0f);
    bool inputOverflow = false;
    for (auto it = pimpl->clients.begin(); it != pimpl->clients.end(); ++it) {
        const AudioClient& client = it.value();
        if (hasOutput && client.outputBuffer) {
            int readFrames = client.outputBuffer->read(pimpl->scratchBuffer.data(),
                                                       static_cast<int>(frames),
                                                       client.outputBuffer->channels(),
                                                       outChannels);
            const size_t total = static_cast<size_t>(readFrames) * outChannels;
            for (size_t i = 0; i < total; ++i)
                output[i] += pimpl->scratchBuffer[i];
        }
        if (hasInput && client.inputBuffer &&
            (client.type == ClientType::Recorder || client.type == ClientType::Monitor)) {
            const int written = client.inputBuffer->write(input, static_cast<int>(frames), inChannels);
            inputOverflow |= written < static_cast<int>(frames);
        }
    }
    // Avoid flooding the UI queue when a client remains full. Device xruns use
    // the same signal; like that path, delivery is queued from the audio thread.
    if (inputOverflow && !pimpl->clientXrunPending.exchange(true, std::memory_order_relaxed)) {
        const bool queued = QMetaObject::invokeMethod(this, [this]() {
            pimpl->clientXrunPending.store(false, std::memory_order_relaxed);
            emit xrunOccurred();
        }, Qt::QueuedConnection);
        if (!queued) pimpl->clientXrunPending.store(false, std::memory_order_relaxed);
    }

    // 3. Test tone generator (additive)
    int toneLeft = pimpl->testToneSamplesLeft.load(std::memory_order_relaxed);
    if (toneLeft > 0 && output && outChannels > 0) {
        double freq = pimpl->testToneFreq.load(std::memory_order_relaxed);
        double phaseInc = 2.0 * M_PI * freq / m_sampleRate;
        int n = std::min(toneLeft, static_cast<int>(frames));
        for (int f = 0; f < n; ++f) {
            float s = 0.2f * static_cast<float>(std::sin(pimpl->testTonePhase));
            pimpl->testTonePhase += phaseInc;
            if (pimpl->testTonePhase >= 2.0 * M_PI)
                pimpl->testTonePhase -= 2.0 * M_PI;
            for (int c = 0; c < outChannels; ++c) {
                output[f * outChannels + c] += s;
            }
        }
        pimpl->testToneSamplesLeft.store(toneLeft - n, std::memory_order_relaxed);
    }

    // 4. Soft limiter & RMS meter calculation
    if (output && outChannels > 0) {
        double sumL = 0.0;
        double sumR = 0.0;
        for (unsigned long f = 0; f < frames; ++f) {
            for (int c = 0; c < outChannels; ++c) {
                float& sample = output[f * outChannels + c];
                if (sample > 1.0f || sample < -1.0f) {
                    sample = std::tanh(sample);
                }
            }
            float l = output[f * outChannels];
            float r = outChannels > 1 ? output[f * outChannels + 1] : l;
            sumL += static_cast<double>(l) * l;
            sumR += static_cast<double>(r) * r;
        }
        if (frames > 0) {
            pimpl->rmsLeft.store(static_cast<float>(std::sqrt(sumL / frames)), std::memory_order_relaxed);
            pimpl->rmsRight.store(static_cast<float>(std::sqrt(sumR / frames)), std::memory_order_relaxed);
        }
        if (pimpl->mixBuffer) {
            pimpl->mixBuffer->write(output, static_cast<int>(frames), outChannels, 2);
        }
    }
}

int AudioEngine::paCallback(const void* input, void* output,
                            unsigned long frameCount,
                            const PaStreamCallbackTimeInfo* timeInfo,
                            PaStreamCallbackFlags statusFlags,
                            void* userData)
{
    Q_UNUSED(timeInfo);
    AudioEngine* engine = static_cast<AudioEngine*>(userData);

    if (statusFlags & (paInputOverflow | paOutputUnderflow)) {
        QMetaObject::invokeMethod(engine, "xrunOccurred", Qt::QueuedConnection);
    }

    const float* in = static_cast<const float*>(input);
    float* out = static_cast<float*>(output);
    engine->processAudio(in, out, frameCount);

    return paContinue;
}

double AudioEngine::getInputLatency() const
{
    if (m_stream) {
        const PaStreamInfo* info = Pa_GetStreamInfo(m_stream);
        return info ? info->inputLatency : 0.0;
    }
    return 0.0;
}

double AudioEngine::getOutputLatency() const
{
    if (m_stream) {
        const PaStreamInfo* info = Pa_GetStreamInfo(m_stream);
        return info ? info->outputLatency : 0.0;
    }
    return 0.0;
}

double AudioEngine::getRoundTripLatency() const
{
    return getInputLatency() + getOutputLatency();
}

void AudioEngine::setMode(Mode mode)
{
    if (m_mode == mode)
        return;

    m_mode = mode;
    emit modeChanged(mode);
    qInfo() << "AudioEngine mode changed to" << (mode == Mode::DJ ? "DJ" : "Recording");
}

bool AudioEngine::isRecording() const
{
    return pimpl->running.load() && m_mode == Mode::Recording;
}
