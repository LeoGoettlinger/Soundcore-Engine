#include "AudioEngine.h"
#include "AudioDevice.h"
#include "RingBuffer.h"
#include "SampleRateConverter.h"
#include <QDebug>
#include <QThread>
#include <algorithm>

struct AudioEngine::Impl {
    QVector<AudioDevice> inputDevices;
    QVector<AudioDevice> outputDevices;
    QMap<int, AudioClient> clients;
    QMutex clientsMutex;
    RingBuffer* mixBuffer = nullptr;
    SampleRateConverter* src = nullptr;
    bool initialized = false;
    bool running = false;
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

    // Enumerate devices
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
        device.isDefaultInput = (i == Pa_GetDefaultInputDevice());
        device.isDefaultOutput = (i == Pa_GetDefaultOutputDevice());

        if (device.maxInputChannels > 0)
            pimpl->inputDevices.append(device);
        if (device.maxOutputChannels > 0)
            pimpl->outputDevices.append(device);
    }

    // Default to Mixcast 4 if available
    for (const auto& dev : pimpl->inputDevices) {
        if (dev.name.contains("Mixcast", Qt::CaseInsensitive) ||
            dev.name.contains("TASCAM", Qt::CaseInsensitive)) {
            setInputDevice(dev.id);
            break;
        }
    }
    for (const auto& dev : pimpl->outputDevices) {
        if (dev.name.contains("Mixcast", Qt::CaseInsensitive) ||
            dev.name.contains("TASCAM", Qt::CaseInsensitive)) {
            setOutputDevice(dev.id);
            break;
        }
    }

    // Create mix buffer (stereo, 48kHz, 1 second)
    pimpl->mixBuffer = new RingBuffer(2, 48000);

    qInfo() << "AudioEngine initialized with" << pimpl->inputDevices.size() << "input devices,"
            << pimpl->outputDevices.size() << "output devices";

    emit deviceListChanged();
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

bool AudioEngine::setInputDevice(const QString& deviceId)
{
    if (deviceId.isEmpty())
        return false;

    bool found = false;
    for (const auto& dev : pimpl->inputDevices) {
        if (dev.id == deviceId) {
            // Find PortAudio device index by name
            int numDevices = Pa_GetDeviceCount();
            PaDeviceIndex matchedIdx = paNoDevice;
            for (int i = 0; i < numDevices; ++i) {
                const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
                if (info && QString::fromUtf8(info->name) == dev.name) {
                    matchedIdx = i;
                    break;
                }
            }
            const PaDeviceInfo* matchedInfo = (matchedIdx != paNoDevice) ? Pa_GetDeviceInfo(matchedIdx) : nullptr;
            if (matchedInfo) {
                m_inputParams.device = matchedIdx;
                m_inputParams.channelCount = std::min(dev.maxInputChannels, 14);
                m_inputParams.sampleFormat = paFloat32;
                m_inputParams.suggestedLatency = matchedInfo->defaultLowInputLatency;
                m_inputParams.hostApiSpecificStreamInfo = nullptr;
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
            int numDevices = Pa_GetDeviceCount();
            PaDeviceIndex matchedIdx = paNoDevice;
            for (int i = 0; i < numDevices; ++i) {
                const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
                if (info && QString::fromUtf8(info->name) == dev.name) {
                    matchedIdx = i;
                    break;
                }
            }
            const PaDeviceInfo* matchedInfo = (matchedIdx != paNoDevice) ? Pa_GetDeviceInfo(matchedIdx) : nullptr;
            if (matchedInfo) {
                m_outputParams.device = matchedIdx;
                m_outputParams.channelCount = std::min(dev.maxOutputChannels, 2);
                m_outputParams.sampleFormat = paFloat32;
                m_outputParams.suggestedLatency = matchedInfo->defaultLowOutputLatency;
                m_outputParams.hostApiSpecificStreamInfo = nullptr;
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
    if (qFuzzyCompare(m_sampleRate, sampleRate))
        return true;

    m_sampleRate = sampleRate;
    if (m_stream) {
        return restartStream();
    }
    emit sampleRateChanged(sampleRate);
    return true;
}

bool AudioEngine::setBufferSize(int frames)
{
    if (m_bufferSize == frames)
        return true;

    m_bufferSize = frames;
    if (m_stream) {
        return restartStream();
    }
    emit bufferSizeChanged(frames);
    return true;
}

bool AudioEngine::restartStream()
{
    bool wasRunning = pimpl->running;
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
    qInfo() << "Registered audio client" << id << "type" << static_cast<int>(client.type);
    return id;
}

void AudioEngine::unregisterClient(int clientId)
{
    QMutexLocker locker(&pimpl->clientsMutex);
    pimpl->clients.remove(clientId);
}

bool AudioEngine::connectClients(int sourceId, int destId)
{
    QMutexLocker locker(&pimpl->clientsMutex);
    if (!pimpl->clients.contains(sourceId) || !pimpl->clients.contains(destId))
        return false;

    // Connection logic would go here (patchbay)
    // For now, just log
    qInfo() << "Connected client" << sourceId << "->" << destId;
    return true;
}

bool AudioEngine::disconnectClients(int sourceId, int destId)
{
    QMutexLocker locker(&pimpl->clientsMutex);
    qInfo() << "Disconnected client" << sourceId << "->" << destId;
    return true;
}

bool AudioEngine::startProcessing()
{
    if (pimpl->running)
        return true;

    if (m_inputParams.device == paNoDevice || m_outputParams.device == paNoDevice) {
        qWarning() << "No audio devices selected";
        return false;
    }

    PaError err = Pa_OpenStream(&m_stream,
                                &m_inputParams,
                                &m_outputParams,
                                m_sampleRate,
                                m_bufferSize,
                                paClipOff,
                                paCallback,
                                this);

    if (err != paNoError) {
        qCritical() << "Failed to open PortAudio stream:" << Pa_GetErrorText(err);
        emit errorOccurred(QString("PortAudio error: %1").arg(Pa_GetErrorText(err)));
        return false;
    }

    err = Pa_StartStream(m_stream);
    if (err != paNoError) {
        qCritical() << "Failed to start PortAudio stream:" << Pa_GetErrorText(err);
        Pa_CloseStream(m_stream);
        m_stream = nullptr;
        emit errorOccurred(QString("PortAudio error: %1").arg(Pa_GetErrorText(err)));
        return false;
    }

    pimpl->running = true;
    qInfo() << "Audio processing started at" << m_sampleRate << "Hz, buffer" << m_bufferSize;
    return true;
}

void AudioEngine::stopProcessing()
{
    if (!pimpl->running)
        return;

    if (m_stream) {
        PaError err = Pa_StopStream(m_stream);
        if (err != paNoError) {
            qWarning() << "Pa_StopStream error:" << Pa_GetErrorText(err);
        }
        err = Pa_CloseStream(m_stream);
        if (err != paNoError) {
            qWarning() << "Pa_CloseStream error:" << Pa_GetErrorText(err);
        }
        m_stream = nullptr;
    }

    pimpl->running = false;
    qInfo() << "Audio processing stopped";
}

void AudioEngine::processAudio(const float* input, float* output, unsigned long frames)
{
    // Mix all active clients into output
    QMutexLocker locker(&pimpl->clientsMutex);

    // Clear output
    int outChannels = m_outputParams.channelCount;
    std::fill(output, output + frames * outChannels, 0.0f);

    // Process each client
    for (auto it = pimpl->clients.begin(); it != pimpl->clients.end(); ++it) {
        AudioClient& client = it.value();
        if (!client.outputBuffer)
            continue;

        // Read from client's output buffer
        int clientChannels = client.channelCount;
        int readFrames = client.outputBuffer->read(output, frames, clientChannels, outChannels);

        // If client didn't provide enough frames, pad with silence
        if (readFrames < frames) {
            // Already zeroed
        }
    }

    // Write input to clients that need it (recording, monitoring)
    int inChannels = m_inputParams.channelCount;
    for (auto it = pimpl->clients.begin(); it != pimpl->clients.end(); ++it) {
        AudioClient& client = it.value();
        if (client.type == AudioEngine::ClientType::Recorder && client.inputBuffer) {
            client.inputBuffer->write(input, frames, inChannels, inChannels);
        } else if (client.type == AudioEngine::ClientType::Monitor && client.inputBuffer) {
            client.inputBuffer->write(input, frames, inChannels, inChannels);
        }
    }

    // Also write to mix buffer for level meters
    if (pimpl->mixBuffer) {
        pimpl->mixBuffer->write(output, frames, outChannels, outChannels);
    }
}

int AudioEngine::paCallback(const void* input, void* output,
                            unsigned long frameCount,
                            const PaStreamCallbackTimeInfo* timeInfo,
                            PaStreamCallbackFlags statusFlags,
                            void* userData)
{
    AudioEngine* engine = static_cast<AudioEngine*>(userData);

    if (statusFlags & paInputOverflow) {
        qWarning() << "Input overflow (xrun)";
        emit engine->xrunOccurred();
    }
    if (statusFlags & paOutputUnderflow) {
        qWarning() << "Output underflow (xrun)";
        emit engine->xrunOccurred();
    }

    const float* in = static_cast<const float*>(input);
    float* out = static_cast<float*>(output);

    if (in) {
        engine->processAudio(in, out, frameCount);
    } else {
        // No input - just process clients
        std::fill(out, out + frameCount * engine->m_outputParams.channelCount, 0.0f);
        engine->processAudio(nullptr, out, frameCount);
    }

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
    return pimpl->running && m_mode == Mode::Recording;
}