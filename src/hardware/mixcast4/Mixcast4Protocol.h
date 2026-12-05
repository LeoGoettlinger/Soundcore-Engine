#pragma once

#include <QObject>
#include <QByteArray>
#include <QMap>
#include <QVariant>

class Mixcast4Protocol : public QObject
{
    Q_OBJECT
public:
    // Protocol constants (based on rodey reverse engineering)
    static constexpr uint8_t REPORT_ID_HANDSHAKE = 0x01;
    static constexpr uint8_t REPORT_ID_COMMAND = 0x02;
    static constexpr uint8_t REPORT_ID_STATE = 0x03;

    // Command IDs
    enum Command : uint8_t {
        CMD_CHANNEL_MUTE = 0x10,
        CMD_CHANNEL_GAIN = 0x11,
        CMD_CHANNEL_EQ = 0x12,
        CMD_CHANNEL_HPF = 0x13,
        CMD_CHANNEL_COMP = 0x14,
        CMD_CHANNEL_GATE = 0x15,
        CMD_CHANNEL_DEESSER = 0x16,
        CMD_CHANNEL_APHEX = 0x17,
        CMD_CHANNEL_PAN = 0x18,
        CMD_ROUTING = 0x20,
        CMD_SOUNDPAD = 0x30,
        CMD_MASTER = 0x40,
        CMD_HEADPHONE = 0x50,
        CMD_MONITOR = 0x60,
        CMD_PRESET = 0x70,
        CMD_FIRMWARE = 0x80,
    };

    // Soundpad sub-commands
    enum SoundpadCmd : uint8_t {
        SP_LEVEL = 0x01,
        SP_PLAY = 0x02,
        SP_STOP = 0x03,
        SP_LOOP = 0x04,
        SP_ASSIGN = 0x05,
    };

    // Master sub-commands
    enum MasterCmd : uint8_t {
        MST_MUTE = 0x01,
        MST_GAIN = 0x02,
    };

    // Headphone sub-commands
    enum HeadphoneCmd : uint8_t {
        HP_LEVEL = 0x01,
        HP_MUTE = 0x02,
    };

    // Monitor sub-commands
    enum MonitorCmd : uint8_t {
        MON_LEVEL = 0x01,
        MON_MUTE = 0x02,
        MON_MONO = 0x03,
        MON_DIM = 0x04,
    };

    // Value types in state dump
    enum ValueType : uint8_t {
        TYPE_BOOL = 0x01,
        TYPE_UINT32 = 0x02,
        TYPE_FLOAT64 = 0x03,
        TYPE_STRING = 0x04,
    };

    static QByteArray createHandshake();
    static QByteArray createCommand(uint8_t cmd, const QByteArray& payload);
    static QByteArray createChannelMute(uint8_t channel, bool mute);
    static QByteArray createChannelGain(uint8_t channel, float gain);
    static QByteArray createChannelEQ(uint8_t channel, float high, float mid, float low);
    static QByteArray createChannelPan(uint8_t channel, float pan);
    static QByteArray createRouting(uint8_t source, uint8_t dest, bool enabled);
    static QByteArray createSoundpadLevel(uint8_t pad, float level);
    static QByteArray createSoundpadPlay(uint8_t pad, bool play);
    static QByteArray createMasterMute(bool mute);
    static QByteArray createMasterGain(float gain);
    static QByteArray createHeadphoneLevel(uint8_t hp, float level);
    static QByteArray createHeadphoneMute(uint8_t hp, bool mute);
    static QByteArray createMonitorLevel(float level);
    static QByteArray createMonitorMute(bool mute);
    static QByteArray createMonitorMono(bool mono);
    static QByteArray createMonitorDim(bool dim);

    static bool parseStateDump(const QByteArray& data, QMap<QString, QVariant>& state);
    static float decodeFloat64(const uint8_t* data);
    static uint32_t decodeUint32(const uint8_t* data);
    static bool decodeBool(const uint8_t* data);
    static QString decodeString(const uint8_t* data, int& offset, int length);
};