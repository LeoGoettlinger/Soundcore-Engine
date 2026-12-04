#pragma once

#include <QObject>
#include <QVector>
#include <QString>
#include <portaudio.h>

class UsbAudioDevice
{
public:
    QString id;
    QString name;
    QString manufacturer;
    int maxInputChannels = 0;
    int maxOutputChannels = 0;
    double defaultSampleRate = 48000.0;
    PaDeviceIndex portaudioIndex = paNoDevice;
    bool isMixcast4 = false;
    QString usbPath;
};

class UsbAudioManager : public QObject
{
    Q_OBJECT
public:
    static UsbAudioManager& instance();

    void initialize();
    void shutdown();

    QVector<UsbAudioDevice> getInputDevices() const;
    QVector<UsbAudioDevice> getOutputDevices() const;
    QVector<UsbAudioDevice> getAllDevices() const;

    bool setPreferredInput(const QString& deviceId);
    bool setPreferredOutput(const QString& deviceId);

    // Mixcast 4 specific
    UsbAudioDevice findMixcast4() const;
    bool configureMixcast4(int sampleRate = 48000, int bufferSize = 256);

signals:
    void deviceListChanged();
    void deviceConnected(const UsbAudioDevice& device);
    void deviceDisconnected(const UsbAudioDevice& device);
    void mixcast4Found(const UsbAudioDevice& device);
    void mixcast4Lost();

private:
    UsbAudioManager() = default;
    ~UsbAudioManager() = default;

    void scanDevices();
    void identifyMixcast4(UsbAudioDevice& device);

    QVector<UsbAudioDevice> m_inputDevices;
    QVector<UsbAudioDevice> m_outputDevices;
    QString m_preferredInput;
    QString m_preferredOutput;
};