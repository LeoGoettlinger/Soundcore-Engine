#include "Mixcast4Protocol.h"
#include <QDebug>
#include <QVariant>
#include <cstring>

QByteArray Mixcast4Protocol::createHandshake()
{
    QByteArray data;
    data.append(static_cast<char>(REPORT_ID_HANDSHAKE));
    data.append('N'); // Handshake byte
    return data;
}

QByteArray Mixcast4Protocol::createCommand(uint8_t cmd, const QByteArray& payload)
{
    QByteArray data;
    data.append(static_cast<char>(REPORT_ID_COMMAND));
    data.append(static_cast<char>(cmd));
    data.append(payload);
    return data;
}

QByteArray Mixcast4Protocol::createChannelMute(uint8_t channel, bool mute)
{
    QByteArray payload;
    payload.append(static_cast<char>(channel));
    payload.append(static_cast<char>(mute ? 0 : 1)); // Inverted polarity
    return createCommand(CMD_CHANNEL_MUTE, payload);
}

QByteArray Mixcast4Protocol::createChannelGain(uint8_t channel, float gain)
{
    gain = qBound(0.0f, gain, 2.0f);
    uint16_t value = static_cast<uint16_t>(gain * 32767.0f);

    QByteArray payload;
    payload.append(static_cast<char>(channel));
    payload.append(static_cast<char>(value & 0xFF));
    payload.append(static_cast<char>((value >> 8) & 0xFF));
    return createCommand(CMD_CHANNEL_GAIN, payload);
}

QByteArray Mixcast4Protocol::createChannelEQ(uint8_t channel, float high, float mid, float low)
{
    high = qBound(0.0f, high, 2.0f);
    mid = qBound(0.0f, mid, 2.0f);
    low = qBound(0.0f, low, 2.0f);

    auto encode = [](float v) -> uint16_t {
        return static_cast<uint16_t>(v * 32767.0f);
    };

    QByteArray payload;
    payload.append(static_cast<char>(channel));
    uint16_t h = encode(high), m = encode(mid), l = encode(low);
    payload.append(static_cast<char>(h & 0xFF));
    payload.append(static_cast<char>((h >> 8) & 0xFF));
    payload.append(static_cast<char>(m & 0xFF));
    payload.append(static_cast<char>((m >> 8) & 0xFF));
    payload.append(static_cast<char>(l & 0xFF));
    payload.append(static_cast<char>((l >> 8) & 0xFF));
    return createCommand(CMD_CHANNEL_EQ, payload);
}

QByteArray Mixcast4Protocol::createChannelPan(uint8_t channel, float pan)
{
    pan = qBound(-1.0f, pan, 1.0f);
    uint8_t value = static_cast<uint8_t>((pan + 1.0f) * 63.5f);

    QByteArray payload;
    payload.append(static_cast<char>(channel));
    payload.append(static_cast<char>(0x80)); // Pan sub-command
    payload.append(static_cast<char>(value));
    return createCommand(CMD_CHANNEL_EQ, payload); // Reuse EQ command ID
}

QByteArray Mixcast4Protocol::createRouting(uint8_t source, uint8_t dest, bool enabled)
{
    QByteArray payload;
    payload.append(static_cast<char>(source));
    payload.append(static_cast<char>(dest));
    payload.append(static_cast<char>(enabled ? 1 : 0));
    return createCommand(CMD_ROUTING, payload);
}

QByteArray Mixcast4Protocol::createSoundpadLevel(uint8_t pad, float level)
{
    level = qBound(0.0f, level, 1.0f);
    uint16_t value = static_cast<uint16_t>(level * 32767.0f);

    QByteArray payload;
    payload.append(static_cast<char>(pad));
    payload.append(static_cast<char>(SP_LEVEL));
    payload.append(static_cast<char>(value & 0xFF));
    payload.append(static_cast<char>((value >> 8) & 0xFF));
    return createCommand(CMD_SOUNDPAD, payload);
}

QByteArray Mixcast4Protocol::createSoundpadPlay(uint8_t pad, bool play)
{
    QByteArray payload;
    payload.append(static_cast<char>(pad));
    payload.append(static_cast<char>(play ? SP_PLAY : SP_STOP));
    return createCommand(CMD_SOUNDPAD, payload);
}

QByteArray Mixcast4Protocol::createMasterMute(bool mute)
{
    QByteArray payload;
    payload.append(static_cast<char>(MST_MUTE));
    payload.append(static_cast<char>(mute ? 0 : 1)); // Inverted
    return createCommand(CMD_MASTER, payload);
}

QByteArray Mixcast4Protocol::createMasterGain(float gain)
{
    gain = qBound(0.0f, gain, 2.0f);
    uint16_t value = static_cast<uint16_t>(gain * 32767.0f);

    QByteArray payload;
    payload.append(static_cast<char>(MST_GAIN));
    payload.append(static_cast<char>(value & 0xFF));
    payload.append(static_cast<char>((value >> 8) & 0xFF));
    return createCommand(CMD_MASTER, payload);
}

QByteArray Mixcast4Protocol::createHeadphoneLevel(uint8_t hp, float level)
{
    level = qBound(0.0f, level, 1.0f);
    uint16_t value = static_cast<uint16_t>(level * 32767.0f);

    QByteArray payload;
    payload.append(static_cast<char>(hp));
    payload.append(static_cast<char>(HP_LEVEL));
    payload.append(static_cast<char>(value & 0xFF));
    payload.append(static_cast<char>((value >> 8) & 0xFF));
    return createCommand(CMD_HEADPHONE, payload);
}

QByteArray Mixcast4Protocol::createHeadphoneMute(uint8_t hp, bool mute)
{
    QByteArray payload;
    payload.append(static_cast<char>(hp));
    payload.append(static_cast<char>(HP_MUTE));
    payload.append(static_cast<char>(mute ? 0 : 1));
    return createCommand(CMD_HEADPHONE, payload);
}

QByteArray Mixcast4Protocol::createMonitorLevel(float level)
{
    level = qBound(0.0f, level, 1.0f);
    uint16_t value = static_cast<uint16_t>(level * 32767.0f);

    QByteArray payload;
    payload.append(static_cast<char>(MON_LEVEL));
    payload.append(static_cast<char>(value & 0xFF));
    payload.append(static_cast<char>((value >> 8) & 0xFF));
    return createCommand(CMD_MONITOR, payload);
}

QByteArray Mixcast4Protocol::createMonitorMute(bool mute)
{
    QByteArray payload;
    payload.append(static_cast<char>(MON_MUTE));
    payload.append(static_cast<char>(mute ? 0 : 1));
    return createCommand(CMD_MONITOR, payload);
}

QByteArray Mixcast4Protocol::createMonitorMono(bool mono)
{
    QByteArray payload;
    payload.append(static_cast<char>(MON_MONO));
    payload.append(static_cast<char>(mono ? 1 : 0));
    return createCommand(CMD_MONITOR, payload);
}

QByteArray Mixcast4Protocol::createMonitorDim(bool dim)
{
    QByteArray payload;
    payload.append(static_cast<char>(MON_DIM));
    payload.append(static_cast<char>(dim ? 1 : 0));
    return createCommand(CMD_MONITOR, payload);
}

bool Mixcast4Protocol::parseStateDump(const QByteArray& data, QMap<QString, QVariant>& state)
{
    if (data.size() < 2)
        return false;

    if (static_cast<uint8_t>(data[0]) != REPORT_ID_STATE)
        return false;

    int offset = 1;
    int length = data.size();

    while (offset < length) {
        if (offset + 1 >= length) break;

        // Parse object ID (2 bytes)
        uint16_t objId = static_cast<uint8_t>(data[offset]) | (static_cast<uint8_t>(data[offset + 1]) << 8);
        offset += 2;

        if (offset >= length) break;

        // Parse value type (1 byte)
        uint8_t valueType = static_cast<uint8_t>(data[offset++]);

        QString key = QString("obj_%1").arg(objId, 4, 16, QChar('0'));
        QVariant value;

        switch (valueType) {
            case TYPE_BOOL: {
                if (offset >= length) return false;
                value = decodeBool(reinterpret_cast<const uint8_t*>(data.constData() + offset));
                offset += 1;
                break;
            }
            case TYPE_UINT32: {
                if (offset + 3 >= length) return false;
                value = decodeUint32(reinterpret_cast<const uint8_t*>(data.constData() + offset));
                offset += 4;
                break;
            }
            case TYPE_FLOAT64: {
                if (offset + 7 >= length) return false;
                value = decodeFloat64(reinterpret_cast<const uint8_t*>(data.constData() + offset));
                offset += 8;
                break;
            }
            case TYPE_STRING: {
                if (offset + 1 >= length) return false;
                uint16_t strLen = static_cast<uint8_t>(data[offset]) | (static_cast<uint8_t>(data[offset + 1]) << 8);
                offset += 2;
                if (offset + strLen > length) return false;
                value = decodeString(reinterpret_cast<const uint8_t*>(data.constData() + offset), offset, strLen);
                break;
            }
            default:
                qWarning() << "Unknown value type:" << valueType;
                return false;
        }

        state[key] = value;
    }

    return true;
}

float Mixcast4Protocol::decodeFloat64(const uint8_t* data)
{
    // IEEE 754 double-precision (little-endian)
    uint64_t bits = 0;
    for (int i = 0; i < 8; ++i) {
        bits |= static_cast<uint64_t>(data[i]) << (i * 8);
    }
    double result;
    std::memcpy(&result, &bits, sizeof(double));
    return static_cast<float>(result);
}

uint32_t Mixcast4Protocol::decodeUint32(const uint8_t* data)
{
    return static_cast<uint32_t>(data[0]) |
           (static_cast<uint32_t>(data[1]) << 8) |
           (static_cast<uint32_t>(data[2]) << 16) |
           (static_cast<uint32_t>(data[3]) << 24);
}

bool Mixcast4Protocol::decodeBool(const uint8_t* data)
{
    return data[0] != 0;
}

QString Mixcast4Protocol::decodeString(const uint8_t* data, int& offset, int length)
{
    QByteArray bytes(reinterpret_cast<const char*>(data), length);
    offset += length;
    return QString::fromUtf8(bytes);
}