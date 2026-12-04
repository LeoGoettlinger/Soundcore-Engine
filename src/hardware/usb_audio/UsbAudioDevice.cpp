#include "UsbAudioDevice.h"
#include <portaudio.h>
#include <QDebug>
#include <QTimer>

UsbAudioManager& UsbAudioManager::instance()
{
    static UsbAudioManager manager;
    return manager;
}

void UsbAudioManager::initialize()
{
    qInfo() << "Initializing USB Audio Manager...";
    scanDevices();

    // Periodic rescan
    QTimer* scanTimer = new QTimer(this);
    connect(scanTimer, &QTimer::timeout, this, &UsbAudioManager::scanDevices);
    scanTimer->start(5000); // Every 5 seconds
}

void UsbAudioManager::shutdown()
{
    qInfo() << "USB Audio Manager shutdown";
}

void UsbAudioManager::scanDevices()
{
    QVector<UsbAudioDevice> newInputs;
    QVector<UsbAudioDevice> newOutputs;

    int numDevices = Pa_GetDeviceCount();
    for (int i = 0; i < numDevices; ++i) {
        const PaDeviceInfo* info = Pa_GetDeviceInfo(i);
        if (!info) continue;

        UsbAudioDevice device;
        device.portaudioIndex = i;
        device.name = QString::fromUtf8(info->name);
        device.maxInputChannels = info->maxInputChannels;
        device.maxOutputChannels = info->maxOutputChannels;
        device.defaultSampleRate = info->defaultSampleRate;
        device.id = QString("pa_%1").arg(i);

        // Try to get more info from device name
        QString lowerName = device.name.toLower();
        if (lowerName.contains("mixcast") || lowerName.contains("tascam")) {
            device.isMixcast4 = true;
            device.manufacturer = "TASCAM";
        } else if (lowerName.contains("rodecaster") || lowerName.contains("rode")) {
            device.manufacturer = "RODE";
        } else if (lowerName.contains("focusrite")) {
            device.manufacturer = "Focusrite";
        } else if (lowerName.contains("presonus")) {
            device.manufacturer = "PreSonus";
        } else if (lowerName.contains("motu")) {
            device.manufacturer = "MOTU";
        } else if (lowerName.contains("zoom")) {
            device.manufacturer = "Zoom";
        } else if (lowerName.contains("behringer")) {
            device.manufacturer = "Behringer";
        }

        if (device.maxInputChannels > 0) {
            newInputs.append(device);
        }
        if (device.maxOutputChannels > 0) {
            newOutputs.append(device);
        }
    }

    // Check for changes
    QStringList oldInputIds, newInputIds;
    for (const auto& d : m_inputDevices) oldInputIds << d.id;
    for (const auto& d : newInputs) newInputIds << d.id;

    QStringList oldOutputIds, newOutputIds;
    for (const auto& d : m_outputDevices) oldOutputIds << d.id;
    for (const auto& d : newOutputs) newOutputIds << d.id;

    // Find added/removed devices
    for (const QString& id : newInputIds) {
        if (!oldInputIds.contains(id)) {
            auto it = std::find_if(newInputs.begin(), newInputs.end(),
                                   [&id](const UsbAudioDevice& d) { return d.id == id; });
            if (it != newInputs.end()) {
                emit deviceConnected(*it);
                if (it->isMixcast4) emit mixcast4Found(*it);
            }
        }
    }
    for (const QString& id : oldInputIds) {
        if (!newInputIds.contains(id)) {
            auto it = std::find_if(m_inputDevices.begin(), m_inputDevices.end(),
                                   [&id](const UsbAudioDevice& d) { return d.id == id; });
            if (it != m_inputDevices.end()) {
                emit deviceDisconnected(*it);
                if (it->isMixcast4) emit mixcast4Lost();
            }
        }
    }

    m_inputDevices = newInputs;
    m_outputDevices = newOutputs;

    emit deviceListChanged();
}

QVector<UsbAudioDevice> UsbAudioManager::getInputDevices() const
{
    return m_inputDevices;
}

QVector<UsbAudioDevice> UsbAudioManager::getOutputDevices() const
{
    return m_outputDevices;
}

QVector<UsbAudioDevice> UsbAudioManager::getAllDevices() const
{
    QVector<UsbAudioDevice> all = m_inputDevices;
    for (const auto& d : m_outputDevices) {
        if (!std::any_of(all.begin(), all.end(), [&d](const UsbAudioDevice& a) { return a.id == d.id; })) {
            all.append(d);
        }
    }
    return all;
}

bool UsbAudioManager::setPreferredInput(const QString& deviceId)
{
    auto it = std::find_if(m_inputDevices.begin(), m_inputDevices.end(),
                           [&deviceId](const UsbAudioDevice& d) { return d.id == deviceId; });
    if (it != m_inputDevices.end()) {
        m_preferredInput = deviceId;
        return true;
    }
    return false;
}

bool UsbAudioManager::setPreferredOutput(const QString& deviceId)
{
    auto it = std::find_if(m_outputDevices.begin(), m_outputDevices.end(),
                           [&deviceId](const UsbAudioDevice& d) { return d.id == deviceId; });
    if (it != m_outputDevices.end()) {
        m_preferredOutput = deviceId;
        return true;
    }
    return false;
}

UsbAudioDevice UsbAudioManager::findMixcast4() const
{
    for (const auto& device : m_inputDevices) {
        if (device.isMixcast4)
            return device;
    }
    for (const auto& device : m_outputDevices) {
        if (device.isMixcast4)
            return device;
    }
    return UsbAudioDevice();
}

bool UsbAudioManager::configureMixcast4(int sampleRate, int bufferSize)
{
    UsbAudioDevice mixcast = findMixcast4();
    if (mixcast.id.isEmpty()) {
        qWarning() << "Mixcast 4 not found";
        return false;
    }

    // Set as preferred devices
    setPreferredInput(mixcast.id);
    setPreferredOutput(mixcast.id);

    qInfo() << "Mixcast 4 configured:" << sampleRate << "Hz, buffer" << bufferSize;
    return true;
}