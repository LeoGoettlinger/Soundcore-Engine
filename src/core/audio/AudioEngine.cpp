#include "AudioEngine.h"
#include "AudioDevice.h"
#include "RingBuffer.h"
#include "SampleRateConverter.h"
#include <QDebug>
#include <QMetaObject>
#include <QTimer>
#include <algorithm>
#include <atomic>
#include <bit>
#include <cstdint>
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
    std::atomic<bool> running{false};
    std::atomic<bool> xrunPending{false};
    std::atomic<float> rmsLeft{0.0f};
    std::atomic<float> rmsRight{0.0f};
    // A request packs duration and frequency into one atomic word. The
    // callback consumes it once; newer requests cannot be lost by a callback
    // writing back the previous tone's remaining duration.
    std::atomic<std::uint64_t> testToneRequest{0};
    int testToneSamplesLeft = 0;       // Callback only, except after stop.
    double testToneFreq = 440.0;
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
    m_healthTimer = new QTimer(this);
    m_healthTimer->setInterval(500);
    connect(m_healthTimer, &QTimer::timeout, this, &AudioEngine::checkStreamHealth);
}

AudioEngine::~AudioEngine()
{
    shutdown();
}

bool AudioEngine::initialize(Backend backend)
{
    if (m_initialized)
        return true;

    m_backend = backend;

    PaError err = Pa_Initialize();
    if (err != paNoError) {
        qCritical() << "PortAudio init failed:" << Pa_GetErrorText(err);
        return false;
    }

    m_initialized = true;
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
    if (!m_initialized)
        return;

    stopProcessing();

    if (m_stream) {
        m_streamApi.close(m_stream);
        m_stream = nullptr;
    }

    m_streamApi.terminate();
    m_initialized = false;
    m_inputParams.device = paNoDevice;
    m_outputParams.device = paNoDevice;
    pimpl->currentInputId.clear();
    pimpl->currentOutputId.clear();
    pimpl->inputDevices.clear();
    pimpl->outputDevices.clear();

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
                PaStreamParameters params{};
                params.device = matchedIdx;
                params.channelCount = std::min(matchedInfo->maxInputChannels, 14);
                params.sampleFormat = paFloat32;
                params.suggestedLatency = matchedInfo->defaultLowInputLatency;
                return applyInputDevice(params, dev.id);
            }
            break;
        }
    }
    return false;
}

bool AudioEngine::setOutputDevice(const QString& deviceId)
{
    if (deviceId.isEmpty())
        return false;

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
                PaStreamParameters params{};
                params.device = matchedIdx;
                params.channelCount = std::min(matchedInfo->maxOutputChannels, 2);
                params.sampleFormat = paFloat32;
                params.suggestedLatency = matchedInfo->defaultLowOutputLatency;
                return applyOutputDevice(params, dev.id);
            }
            break;
        }
    }
    return false;
}

bool AudioEngine::applyInputDevice(const PaStreamParameters& params, const QString& id)
{
    const bool running = isProcessing();
    if (id == pimpl->currentInputId && (!running || activeInputChannels() > 0)) return true;
    const auto old = m_inputParams;
    const QString oldId = pimpl->currentInputId;
    if (running) stopProcessing();
    m_inputParams = params;
    pimpl->currentInputId = id;
    if (running && !startProcessing()) {
        m_inputParams = old;
        pimpl->currentInputId = oldId;
        if (!startProcessing()) emit errorOccurred(tr("Could not restore the previous audio stream."));
        return false;
    }
    // A successful output-only fallback is not a successful input selection.
    return !running || activeInputChannels() > 0;
}

bool AudioEngine::applyOutputDevice(const PaStreamParameters& params, const QString& id)
{
    const bool running = isProcessing();
    if (id == pimpl->currentOutputId) return true;
    const auto old = m_outputParams;
    const QString oldId = pimpl->currentOutputId;
    if (running) stopProcessing();
    m_outputParams = params;
    pimpl->currentOutputId = id;
    if (running && !startProcessing()) {
        m_outputParams = old;
        pimpl->currentOutputId = oldId;
        if (!startProcessing()) emit errorOccurred(tr("Could not restore the previous audio stream."));
        return false;
    }
    return true;
}

bool AudioEngine::setSampleRate(double sampleRate)
{
    if (!std::isfinite(sampleRate) || sampleRate < 1000.0 || sampleRate > 768000.0)
        return false;
    if (qFuzzyCompare(m_sampleRate, sampleRate)) return true;
    const bool running = isProcessing();
    const double old = m_sampleRate;
    if (running) stopProcessing();
    m_sampleRate = sampleRate;
    if (running && !startProcessing()) {
        m_sampleRate = old;
        if (!startProcessing()) emit errorOccurred(tr("Could not restore the previous audio stream."));
        return false;
    }
    emit sampleRateChanged(sampleRate);
    return true;
}

bool AudioEngine::setBufferSize(int frames)
{
    if (frames <= 0 || frames > 65536) return false;
    if (m_bufferSize == frames) return true;
    const bool running = isProcessing();
    const int old = m_bufferSize;
    if (running) stopProcessing();
    m_bufferSize = frames;
    if (running && !startProcessing()) {
        m_bufferSize = old;
        if (!startProcessing()) emit errorOccurred(tr("Could not restore the previous audio stream."));
        return false;
    }
    emit bufferSizeChanged(frames);
    return true;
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
    if (pimpl->running.load()) return true;
    if (!m_initialized) return false;
    const PaStreamParameters* inPtr = (m_inputParams.device != paNoDevice) ? &m_inputParams : nullptr;
    const PaStreamParameters* outPtr = (m_outputParams.device != paNoDevice) ? &m_outputParams : nullptr;
    if (!inPtr && !outPtr) {
        emit errorOccurred(tr("No audio devices available."));
        return false;
    }
    PaStream* stream = nullptr;
    PaError err = m_streamApi.open(&stream, inPtr, outPtr, m_sampleRate,
                                   static_cast<unsigned long>(m_bufferSize), paClipOff, paCallback, this);
    const bool fallback = err != paNoError && inPtr && outPtr;
    if (fallback) {
        qWarning() << "Full-duplex PortAudio open failed (" << Pa_GetErrorText(err) << "), trying output-only";
        stream = nullptr;
        err = m_streamApi.open(&stream, nullptr, outPtr, m_sampleRate,
                               static_cast<unsigned long>(m_bufferSize), paClipOff, paCallback, this);
    }
    if (err != paNoError) {
        emit errorOccurred(tr("PortAudio error: %1").arg(Pa_GetErrorText(err)));
        return false;
    }
    // The callback may run during Pa_StartStream, so publish the actual stream
    // channel counts before starting, and change them only after stopping.
    m_activeInputChannels.store(inPtr && !fallback ? inPtr->channelCount : 0);
    m_activeOutputChannels.store(outPtr ? outPtr->channelCount : 0);
    m_stream = stream;
    err = m_streamApi.start(m_stream);
    if (err != paNoError) {
        m_streamApi.close(m_stream);
        m_stream = nullptr;
        m_activeInputChannels.store(0);
        m_activeOutputChannels.store(0);
        emit errorOccurred(tr("PortAudio error: %1").arg(Pa_GetErrorText(err)));
        return false;
    }
    pimpl->running.store(true);
    m_healthTimer->start();
    if (fallback)
        emit errorOccurred(tr("Audio input is unavailable; running output-only. Check the selected devices and sample rate."));
    return true;
}

bool AudioEngine::closeProcessingStream()
{
    if (!pimpl->running.load()) return false;
    m_healthTimer->stop();
    pimpl->running.store(false);
    if (m_stream) {
        m_streamApi.stop(m_stream);
        m_streamApi.close(m_stream);
        m_stream = nullptr;
    }
    m_activeInputChannels.store(0);
    m_activeOutputChannels.store(0);
    pimpl->rmsLeft.store(0.0f, std::memory_order_relaxed);
    pimpl->rmsRight.store(0.0f, std::memory_order_relaxed);
    // Pa_StopStream/CloseStream have returned; no callback may still access
    // the active tone state. Do not replay a stale tone after a restart.
    pimpl->testToneRequest.store(0, std::memory_order_relaxed);
    pimpl->testToneSamplesLeft = 0;
    pimpl->testTonePhase = 0.0;
    return true;
}

void AudioEngine::stopProcessing()
{
    if (closeProcessingStream()) emit processingStopped();
}

void AudioEngine::checkStreamHealth()
{
    if (!pimpl->running.load() || !m_stream) return;
    const PaError active = m_streamApi.isActive(m_stream);
    if (active == 1) return;
    const QString detail = active < 0 ? QString::fromUtf8(Pa_GetErrorText(active)) : QString();
    // Close first so error handlers see the actual stream state. Announce the
    // stream failure before notifying transports: an encoder finalization
    // error raised during processingStopped must not be overwritten by it.
    if (!closeProcessingStream()) return;
    emit errorOccurred(detail.isEmpty()
        ? tr("Audio stream stopped unexpectedly. Check the device and restart audio.")
        : tr("Audio stream status failed: %1. Check the device and restart audio.").arg(detail));
    // This refers to the stream just closed, even if an error handler has
    // already started another one; the interrupted transport must still pause.
    emit processingStopped();
}

bool AudioEngine::isProcessing() const
{
    return pimpl->running.load();
}

bool AudioEngine::playTestTone(int durationMs, double frequencyHz)
{
    if (durationMs <= 0 || durationMs > 60000 || !std::isfinite(frequencyHz) ||
        frequencyHz < 1.0 || frequencyHz > m_sampleRate * 0.5) {
        emit errorOccurred(tr("Invalid test tone duration or frequency."));
        return false;
    }
    if (!isProcessing() || activeOutputChannels() <= 0) {
        emit errorOccurred(tr("Cannot play test tone: no active audio output stream."));
        return false;
    }
    const double count = m_sampleRate * durationMs / 1000.0;
    if (count < 1.0 || count > std::numeric_limits<int>::max()) {
        emit errorOccurred(tr("Invalid test tone duration or frequency."));
        return false;
    }
    const auto samples = static_cast<std::uint32_t>(count);
    const auto frequencyBits = std::bit_cast<std::uint32_t>(static_cast<float>(frequencyHz));
    const auto request = (static_cast<std::uint64_t>(samples) << 32) | frequencyBits;
    pimpl->testToneRequest.store(request, std::memory_order_relaxed);
    return true;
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
    const int outChannels = m_activeOutputChannels.load(std::memory_order_relaxed);
    const int inChannels = m_activeInputChannels.load(std::memory_order_relaxed);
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
    // Device and capture-buffer xruns share one pending UI notification.
    if (inputOverflow) queueXrun();

    // 3. Test tone generator (additive)
    if (output && outChannels > 0) {
        const auto request = pimpl->testToneRequest.exchange(0, std::memory_order_relaxed);
        if (request != 0) {
            pimpl->testToneSamplesLeft = static_cast<int>(request >> 32);
            pimpl->testToneFreq = std::bit_cast<float>(static_cast<std::uint32_t>(request));
            pimpl->testTonePhase = 0.0;
        }
        const int n = std::min(pimpl->testToneSamplesLeft, static_cast<int>(frames));
        const double phaseInc = 2.0 * M_PI * pimpl->testToneFreq / m_sampleRate;
        for (int f = 0; f < n; ++f) {
            float s = 0.2f * static_cast<float>(std::sin(pimpl->testTonePhase));
            pimpl->testTonePhase += phaseInc;
            if (pimpl->testTonePhase >= 2.0 * M_PI)
                pimpl->testTonePhase -= 2.0 * M_PI;
            for (int c = 0; c < outChannels; ++c) {
                output[f * outChannels + c] += s;
            }
        }
        pimpl->testToneSamplesLeft -= n;
    }

    // 4. Soft limiter & RMS meter calculation
    if (output && outChannels > 0) {
        double sumL = 0.0;
        double sumR = 0.0;
        for (unsigned long f = 0; f < frames; ++f) {
            for (int c = 0; c < outChannels; ++c) {
                float& sample = output[f * outChannels + c];
                // A client may produce NaN/Inf, or finite contributions may
                // overflow while mixing. Never send invalid samples to the
                // device, meters, or master capture buffer.
                if (!std::isfinite(sample)) {
                    sample = 0.0f;
                } else if (sample > 1.0f || sample < -1.0f) {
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

void AudioEngine::queueXrun()
{
    // Qt queued invocation may allocate; this limits queue growth but does
    // not make the existing audio callback hard real-time safe.
    if (pimpl->xrunPending.exchange(true, std::memory_order_relaxed)) return;
    const bool queued = QMetaObject::invokeMethod(this, [this]() {
        pimpl->xrunPending.store(false, std::memory_order_relaxed);
        emit xrunOccurred();
    }, Qt::QueuedConnection);
    if (!queued) pimpl->xrunPending.store(false, std::memory_order_relaxed);
}

int AudioEngine::paCallback(const void* input, void* output,
                            unsigned long frameCount,
                            const PaStreamCallbackTimeInfo* timeInfo,
                            PaStreamCallbackFlags statusFlags,
                            void* userData)
{
    Q_UNUSED(timeInfo);
    AudioEngine* engine = static_cast<AudioEngine*>(userData);

    if (statusFlags & (paInputUnderflow | paInputOverflow | paOutputUnderflow | paOutputOverflow))
        engine->queueXrun();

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
    if (m_modeTransitionInProgress) {
        // Even a request for the current mode matters here: the pending
        // transition may already be on its way to a different mode.
        m_pendingMode = mode;
        m_hasPendingMode = true;
        return;
    }

    m_modeTransitionInProgress = true;
    do {
        m_hasPendingMode = false;
        if (getMode() != mode) {
            emit modeAboutToChange(mode);
            m_mode.store(mode, std::memory_order_release);
            emit modeChanged(mode);
            qInfo() << "AudioEngine mode changed to" << (mode == Mode::DJ ? "DJ" : "Recording");
        }
        if (m_hasPendingMode) mode = m_pendingMode;
    } while (m_hasPendingMode);
    m_modeTransitionInProgress = false;
}

bool AudioEngine::isRecording() const
{
    return pimpl->running.load() && getMode() == Mode::Recording;
}
