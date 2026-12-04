#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QVector>
#include <QThread>
#include <QTimer>
#include <hidapi.h>

class Mixcast4HID : public QObject
{
    Q_OBJECT
public:
    struct DeviceInfo {
        QString path;
        unsigned short vendorId;
        unsigned short productId;
        QString serialNumber;
        QString manufacturer;
        QString product;
        int interfaceNumber;
    };

    struct ChannelState {
        // Fader (0-127, read-only - physical fader)
        int fader = 0;
        // Mute (inverted: false = muted)
        bool mute = false;
        // Gain (0.0 - 1.0, via processing)
        float gain = 1.0f;
        // EQ
        float eqHigh = 1.0f;
        float eqMid = 1.0f;
        float eqLow = 1.0f;
        // High-pass filter
        bool hpEnabled = false;
        float hpFreq = 80.0f;
        // Compressor
        bool compEnabled = false;
        float compThreshold = -20.0f;
        float compRatio = 4.0f;
        float compAttack = 10.0f;
        float compRelease = 100.0f;
        // Gate
        bool gateEnabled = false;
        float gateThreshold = -50.0f;
        // De-esser
        bool deesserEnabled = false;
        // Aphex
        bool aphexEnabled = false;
        // Pan
        float pan = 0.0f;
    };

    struct GlobalState {
        // Master
        int masterFader = 0;
        bool masterMute = false;
        float masterGain = 1.0f;
        // Headphones
        float hp1Level = 1.0f;
        float hp2Level = 1.0f;
        float hp3Level = 1.0f;
        float hp4Level = 1.0f;
        bool hp1Mute = false;
        bool hp2Mute = false;
        bool hp3Mute = false;
        bool hp4Mute = false;
        // Monitor
        float monitorLevel = 1.0f;
        bool monitorMute = false;
        bool monitorMono = false;
        bool monitorDim = false;
        // Soundpads (8 pads)
        struct Soundpad {
            bool playing = false;
            float level = 1.0f;
            bool loop = false;
            int assignedChannel = -1; // Which output channel
        };
        Soundpad soundpads[8];
        // Routing matrix (13 sources x 14 destinations)
        bool routing[13][14] = {{false}};
    };

    explicit Mixcast4HID(QObject* parent = nullptr);
    ~Mixcast4HID() override;

    static QVector<DeviceInfo> enumerateDevices();
    bool open(const QString& devicePath = "");
    void close();
    bool isOpen() const { return m_device != nullptr; }

    // State access
    const ChannelState& channelState(int channel) const; // 0-13
    const GlobalState& globalState() const { return m_globalState; }
    int channelCount() const { return 14; }

    // Control commands (things we CAN control)
    bool setChannelMute(int channel, bool mute);
    bool setChannelGain(int channel, float gain); // Via processing gain
    bool setChannelEQ(int channel, float high, float mid, float low);
    bool setChannelHPF(int channel, bool enabled, float freq);
    bool setChannelCompressor(int channel, bool enabled, float threshold, float ratio, float attack, float release);
    bool setChannelGate(int channel, bool enabled, float threshold);
    bool setChannelPan(int channel, float pan);
    bool setChannelRouting(int sourceChannel, int destBus, bool enabled);
    bool setSoundpadLevel(int pad, float level);
    bool setSoundpadPlaying(int pad, bool playing);
    bool setMasterMute(bool mute);
    bool setMasterGain(float gain);
    bool setHeadphoneLevel(int hp, float level);
    bool setHeadphoneMute(int hp, bool mute);
    bool setMonitorLevel(float level);
    bool setMonitorMute(bool mute);
    bool setMonitorMono(bool mono);
    bool setMonitorDim(bool dim);

    // Request full state refresh
    void refreshState();

signals:
    void deviceConnected();
    void deviceDisconnected();
    void stateChanged();
    void channelStateChanged(int channel);
    void globalStateChanged();
    void faderChanged(int channel, int value);
    void muteChanged(int channel, bool mute);
    void soundpadTriggered(int pad);
    void errorOccurred(const QString& message);

private:
    void startPolling();
    void stopPolling();
    void pollDevice();
    bool readState();
    bool writeCommand(unsigned char reportId, const QByteArray& data);
    void parseStateDump(const unsigned char* data, int length);

    hid_device* m_device = nullptr;
    QString m_devicePath;
    QThread* m_pollThread = nullptr;
    QTimer* m_pollTimer = nullptr;
    bool m_polling = false;

    ChannelState m_channelStates[14];
    GlobalState m_globalState;

    // Protocol constants (from rodey reverse engineering, adapted for Mixcast 4)
    static constexpr unsigned char REPORT_ID_HANDSHAKE = 0x01;
    static constexpr unsigned char REPORT_ID_STATE = 0x03;
    static constexpr unsigned char REPORT_ID_COMMAND = 0x02;
    static constexpr unsigned char CMD_CHANNEL_MUTE = 0x10;
    static constexpr unsigned char CMD_CHANNEL_GAIN = 0x11;
    static constexpr unsigned char CMD_CHANNEL_EQ = 0x12;
    static constexpr unsigned char CMD_ROUTING = 0x20;
    static constexpr unsigned char CMD_SOUNDPAD = 0x30;
    static constexpr unsigned char CMD_MASTER = 0x40;
    static constexpr unsigned char CMD_HEADPHONE = 0x50;
    static constexpr unsigned char CMD_MONITOR = 0x60;

    // Mixcast 4 USB IDs (TASCAM)
    static constexpr unsigned short VID_TASCAM = 0x16d0;
    static constexpr unsigned short PID_MIXCAST4 = 0x09b3; // TASCAM Mixcast 4
};

inline const Mixcast4HID::ChannelState& Mixcast4HID::channelState(int channel) const
{
    static ChannelState dummy;
    if (channel >= 0 && channel < 14)
        return m_channelStates[channel];
    return dummy;
}