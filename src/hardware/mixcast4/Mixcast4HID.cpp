#include "Mixcast4HID.h"
#include "Mixcast4Protocol.h"
#include <QDebug>
#include <QThread>
#include <QCoreApplication>
#include <algorithm>

Mixcast4HID::Mixcast4HID(QObject* parent)
    : QObject(parent)
{
    // Initialize default states
    for (int i = 0; i < 14; ++i) {
        m_channelStates[i].fader = 64; // Middle position
        m_channelStates[i].gain = 1.0f;
        m_channelStates[i].eqHigh = 1.0f;
        m_channelStates[i].eqMid = 1.0f;
        m_channelStates[i].eqLow = 1.0f;
    }

    m_globalState.masterFader = 100;
    for (int i = 0; i < 4; ++i) {
        m_globalState.soundpads[i].level = 1.0f;
    }
    for (int i = 0; i < 13; ++i) {
        for (int j = 0; j < 14; ++j) {
            m_globalState.routing[i][j] = (i == j); // Default: direct routing
        }
    }
}

Mixcast4HID::~Mixcast4HID()
{
    close();
}

QVector<Mixcast4HID::DeviceInfo> Mixcast4HID::enumerateDevices()
{
    QVector<DeviceInfo> devices;

    struct hid_device_info* devs = hid_enumerate(0, 0);
    struct hid_device_info* cur_dev = devs;

    while (cur_dev) {
        // Filter for TASCAM devices (VID 0x16d0) or RODE (VID 0x19f7) in case Mixcast uses RODE chipset
        if (cur_dev->vendor_id == 0x16d0 || cur_dev->vendor_id == 0x19f7) {
            DeviceInfo info;
            info.path = QString::fromUtf8(cur_dev->path);
            info.vendorId = cur_dev->vendor_id;
            info.productId = cur_dev->product_id;
            info.serialNumber = cur_dev->serial_number ? QString::fromWCharArray(cur_dev->serial_number) : "";
            info.manufacturer = cur_dev->manufacturer_string ? QString::fromWCharArray(cur_dev->manufacturer_string) : "";
            info.product = cur_dev->product_string ? QString::fromWCharArray(cur_dev->product_string) : "";
            info.interfaceNumber = cur_dev->interface_number;
            devices.append(info);
        }
        cur_dev = cur_dev->next;
    }

    hid_free_enumeration(devs);
    return devices;
}

bool Mixcast4HID::open(const QString& devicePath)
{
    if (m_device) {
        close();
    }

    // If no path specified, auto-detect Mixcast 4
    QString path = devicePath;
    if (path.isEmpty()) {
        auto devices = enumerateDevices();
        for (const auto& dev : devices) {
            if (dev.product.contains("Mixcast", Qt::CaseInsensitive) ||
                dev.product.contains("TASCAM", Qt::CaseInsensitive) ||
                (dev.vendorId == 0x16d0 && dev.productId == 0x09b3)) { // Guessed PID
                path = dev.path;
                break;
            }
        }
    }

    if (path.isEmpty()) {
        emit errorOccurred("Mixcast 4 not found. Please connect device.");
        return false;
    }

    m_device = hid_open_path(path.toUtf8().constData());
    if (!m_device) {
        const wchar_t* werr = hid_error(nullptr);
        QString errStr = werr ? QString::fromWCharArray(werr) : "Unknown HID error";
        emit errorOccurred(QString("Failed to open HID device: %1").arg(errStr));
        return false;
    }

    m_devicePath = path;

    // Set non-blocking mode
    hid_set_nonblocking(m_device, 1);

    // Perform handshake (based on rodey protocol)
    unsigned char handshake[] = {REPORT_ID_HANDSHAKE, 'N'};
    int res = hid_write(m_device, handshake, sizeof(handshake));
    if (res < 0) {
        const wchar_t* werr = hid_error(m_device);
        QString errStr = werr ? QString::fromWCharArray(werr) : "Unknown HID error";
        qWarning() << "Handshake write failed:" << errStr;
    }

    // Read initial state dump
    QThread::msleep(100);
    readState();

    startPolling();

    emit deviceConnected();
    qInfo() << "Mixcast 4 HID opened:" << path;
    return true;
}

void Mixcast4HID::close()
{
    stopPolling();

    bool wasOpen = (m_device != nullptr);
    if (m_device) {
        hid_close(m_device);
        m_device = nullptr;
    }

    m_devicePath.clear();
    if (wasOpen) {
        emit deviceDisconnected();
        qInfo() << "Mixcast 4 HID closed";
    }
}

void Mixcast4HID::startPolling()
{
    if (m_polling)
        return;

    m_polling = true;
    m_pollTimer = new QTimer(this);
    m_pollTimer->setInterval(50); // 20Hz polling
    connect(m_pollTimer, &QTimer::timeout, this, &Mixcast4HID::pollDevice);
    m_pollTimer->start();
}

void Mixcast4HID::stopPolling()
{
    m_polling = false;
    if (m_pollTimer) {
        m_pollTimer->stop();
        m_pollTimer->deleteLater();
        m_pollTimer = nullptr;
    }
}

void Mixcast4HID::pollDevice()
{
    if (!m_device || !m_polling)
        return;

    readState();
}

bool Mixcast4HID::readState()
{
    if (!m_device)
        return false;

    // Read state report (Report ID 0x03 based on rodey)
    unsigned char buffer[1024];
    buffer[0] = REPORT_ID_STATE;

    int res = hid_read_timeout(m_device, buffer, sizeof(buffer), 10);
    if (res <= 0) {
        // No data available or error
        if (res < 0) {
            qWarning() << "HID read error:" << hid_error(m_device);
        }
        return false;
    }

    // Parse state dump
    parseStateDump(buffer, res);
    return true;
}

void Mixcast4HID::parseStateDump(const unsigned char* data, int length)
{
    if (!data || length < 2 || data[0] != REPORT_ID_STATE)
        return;

    QByteArray raw(reinterpret_cast<const char*>(data), length);
    QMap<QString, QVariant> parsed;
    if (Mixcast4Protocol::parseStateDump(raw, parsed)) {
        for (int ch = 0; ch < 14; ++ch) {
            QString faderKey = QString("obj_%1").arg(0x1000 + ch, 4, 16, QChar('0'));
            if (parsed.contains(faderKey)) {
                int val = qBound(0, parsed.value(faderKey).toInt(), 127);
                if (m_channelStates[ch].fader != val) {
                    m_channelStates[ch].fader = val;
                    emit faderChanged(ch, val);
                }
            }
        }
    }
    emit stateChanged();
}

bool Mixcast4HID::writeCommand(unsigned char reportId, const QByteArray& data)
{
    if (!m_device)
        return false;

    QByteArray packet;
    packet.resize(1 + data.size());
    packet[0] = reportId;
    std::copy(data.begin(), data.end(), packet.begin() + 1);

    int res = hid_write(m_device, reinterpret_cast<const unsigned char*>(packet.constData()), packet.size());
    if (res < 0) {
        qWarning() << "HID write error:" << hid_error(m_device);
        return false;
    }

    // Read response to confirm
    unsigned char response[64];
    int readRes = hid_read_timeout(m_device, response, sizeof(response), 50);
    if (readRes < 0) {
        qWarning() << "HID read response error:" << hid_error(m_device);
    }

    return true;
}

// Channel control implementations
bool Mixcast4HID::setChannelMute(int channel, bool mute)
{
    if (channel < 0 || channel >= 14)
        return false;

    // Mute polarity is inverted (false = muted)
    QByteArray data;
    data.append(static_cast<char>(CMD_CHANNEL_MUTE));
    data.append(static_cast<char>(channel));
    data.append(static_cast<char>(mute ? 0 : 1)); // Inverted

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        m_channelStates[channel].mute = mute;
        emit muteChanged(channel, mute);
        emit channelStateChanged(channel);
    }
    return ok;
}

bool Mixcast4HID::setChannelGain(int channel, float gain)
{
    if (channel < 0 || channel >= 14)
        return false;

    gain = qBound(0.0f, gain, 2.0f);
    uint16_t gainValue = static_cast<uint16_t>(gain * 32767);

    QByteArray data;
    data.append(static_cast<char>(CMD_CHANNEL_GAIN));
    data.append(static_cast<char>(channel));
    data.append(static_cast<char>(gainValue & 0xFF));
    data.append(static_cast<char>((gainValue >> 8) & 0xFF));

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        m_channelStates[channel].gain = gain;
        emit channelStateChanged(channel);
    }
    return ok;
}

bool Mixcast4HID::setChannelEQ(int channel, float high, float mid, float low)
{
    if (channel < 0 || channel >= 14)
        return false;

    high = qBound(0.0f, high, 2.0f);
    mid = qBound(0.0f, mid, 2.0f);
    low = qBound(0.0f, low, 2.0f);

    QByteArray data;
    data.append(static_cast<char>(CMD_CHANNEL_EQ));
    data.append(static_cast<char>(channel));
    data.append(static_cast<char>(static_cast<uint16_t>(high * 32767) & 0xFF));
    data.append(static_cast<char>((static_cast<uint16_t>(high * 32767) >> 8) & 0xFF));
    data.append(static_cast<char>(static_cast<uint16_t>(mid * 32767) & 0xFF));
    data.append(static_cast<char>((static_cast<uint16_t>(mid * 32767) >> 8) & 0xFF));
    data.append(static_cast<char>(static_cast<uint16_t>(low * 32767) & 0xFF));
    data.append(static_cast<char>((static_cast<uint16_t>(low * 32767) >> 8) & 0xFF));

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        m_channelStates[channel].eqHigh = high;
        m_channelStates[channel].eqMid = mid;
        m_channelStates[channel].eqLow = low;
        emit channelStateChanged(channel);
    }
    return ok;
}

bool Mixcast4HID::setChannelHPF(int channel, bool enabled, float freq)
{
    if (channel < 0 || channel >= 14)
        return false;

    freq = qBound(20.0f, freq, 500.0f);
    uint16_t freqVal = static_cast<uint16_t>(freq);

    QByteArray data;
    data.append(static_cast<char>(CMD_CHANNEL_EQ));
    data.append(static_cast<char>(channel));
    data.append(static_cast<char>(0x81)); // HPF sub-command
    data.append(static_cast<char>(enabled ? 1 : 0));
    data.append(static_cast<char>(freqVal & 0xFF));
    data.append(static_cast<char>((freqVal >> 8) & 0xFF));

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        m_channelStates[channel].hpEnabled = enabled;
        m_channelStates[channel].hpFreq = freq;
        emit channelStateChanged(channel);
    }
    return ok;
}

bool Mixcast4HID::setChannelCompressor(int channel, bool enabled, float threshold, float ratio, float attack, float release)
{
    if (channel < 0 || channel >= 14)
        return false;

    QByteArray data;
    data.append(static_cast<char>(CMD_CHANNEL_DYNAMICS));
    data.append(static_cast<char>(channel));
    data.append(static_cast<char>(0x01)); // Compressor sub-command
    data.append(static_cast<char>(enabled ? 1 : 0));
    data.append(static_cast<char>(qBound(-60, static_cast<int>(threshold), 0) + 60));
    data.append(static_cast<char>(qBound(1, static_cast<int>(ratio * 10.0f), 200)));

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        m_channelStates[channel].compEnabled = enabled;
        m_channelStates[channel].compThreshold = threshold;
        m_channelStates[channel].compRatio = ratio;
        m_channelStates[channel].compAttack = attack;
        m_channelStates[channel].compRelease = release;
        emit channelStateChanged(channel);
    }
    return ok;
}

bool Mixcast4HID::setChannelGate(int channel, bool enabled, float threshold)
{
    if (channel < 0 || channel >= 14)
        return false;

    QByteArray data;
    data.append(static_cast<char>(CMD_CHANNEL_DYNAMICS));
    data.append(static_cast<char>(channel));
    data.append(static_cast<char>(0x02)); // Gate sub-command
    data.append(static_cast<char>(enabled ? 1 : 0));
    data.append(static_cast<char>(qBound(-80, static_cast<int>(threshold), 0) + 80));

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        m_channelStates[channel].gateEnabled = enabled;
        m_channelStates[channel].gateThreshold = threshold;
        emit channelStateChanged(channel);
    }
    return ok;
}

bool Mixcast4HID::setChannelPan(int channel, float pan)
{
    if (channel < 0 || channel >= 14)
        return false;

    pan = qBound(-1.0f, pan, 1.0f);
    // Convert to 0-127 range (64 = center)
    uint8_t panValue = static_cast<uint8_t>((pan + 1.0f) * 63.5f);

    QByteArray data;
    data.append(static_cast<char>(CMD_CHANNEL_EQ)); // Reusing EQ command for pan
    data.append(static_cast<char>(channel));
    data.append(static_cast<char>(0x80)); // Pan sub-command
    data.append(static_cast<char>(panValue));

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        m_channelStates[channel].pan = pan;
        emit channelStateChanged(channel);
    }
    return ok;
}

bool Mixcast4HID::setChannelRouting(int sourceChannel, int destBus, bool enabled)
{
    if (sourceChannel < 0 || sourceChannel >= 13 || destBus < 0 || destBus >= 14)
        return false;

    m_globalState.routing[sourceChannel][destBus] = enabled;

    QByteArray data;
    data.append(static_cast<char>(CMD_ROUTING));
    data.append(static_cast<char>(sourceChannel));
    data.append(static_cast<char>(destBus));
    data.append(static_cast<char>(enabled ? 1 : 0));

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        emit globalStateChanged();
    }
    return ok;
}

bool Mixcast4HID::setSoundpadLevel(int pad, float level)
{
    if (pad < 0 || pad >= 8)
        return false;

    level = qBound(0.0f, level, 1.0f);
    m_globalState.soundpads[pad].level = level;

    QByteArray data;
    data.append(static_cast<char>(CMD_SOUNDPAD));
    data.append(static_cast<char>(pad));
    data.append(static_cast<char>(0x01)); // Level sub-command
    data.append(static_cast<char>(static_cast<uint16_t>(level * 32767) & 0xFF));
    data.append(static_cast<char>((static_cast<uint16_t>(level * 32767) >> 8) & 0xFF));

    return writeCommand(REPORT_ID_COMMAND, data);
}

bool Mixcast4HID::setSoundpadPlaying(int pad, bool playing)
{
    if (pad < 0 || pad >= 8)
        return false;

    m_globalState.soundpads[pad].playing = playing;

    QByteArray data;
    data.append(static_cast<char>(CMD_SOUNDPAD));
    data.append(static_cast<char>(pad));
    data.append(static_cast<char>(playing ? 0x02 : 0x03)); // Play/Stop

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        emit soundpadTriggered(pad);
    }
    return ok;
}

bool Mixcast4HID::setMasterMute(bool mute)
{
    m_globalState.masterMute = mute;

    QByteArray data;
    data.append(static_cast<char>(CMD_MASTER));
    data.append(static_cast<char>(0x01)); // Mute sub-command
    data.append(static_cast<char>(mute ? 0 : 1)); // Inverted

    bool ok = writeCommand(REPORT_ID_COMMAND, data);
    if (ok) {
        emit globalStateChanged();
    }
    return ok;
}

bool Mixcast4HID::setMasterGain(float gain)
{
    gain = qBound(0.0f, gain, 2.0f);
    m_globalState.masterGain = gain;

    QByteArray data;
    data.append(static_cast<char>(CMD_MASTER));
    data.append(static_cast<char>(0x02)); // Gain sub-command
    uint16_t gainValue = static_cast<uint16_t>(gain * 32767);
    data.append(static_cast<char>(gainValue & 0xFF));
    data.append(static_cast<char>((gainValue >> 8) & 0xFF));

    return writeCommand(REPORT_ID_COMMAND, data);
}

bool Mixcast4HID::setHeadphoneLevel(int hp, float level)
{
    if (hp < 0 || hp >= 4)
        return false;

    level = qBound(0.0f, level, 1.0f);
    switch (hp) {
        case 0: m_globalState.hp1Level = level; break;
        case 1: m_globalState.hp2Level = level; break;
        case 2: m_globalState.hp3Level = level; break;
        case 3: m_globalState.hp4Level = level; break;
    }

    QByteArray data;
    data.append(static_cast<char>(CMD_HEADPHONE));
    data.append(static_cast<char>(hp));
    data.append(static_cast<char>(0x01)); // Level
    uint16_t levelValue = static_cast<uint16_t>(level * 32767);
    data.append(static_cast<char>(levelValue & 0xFF));
    data.append(static_cast<char>((levelValue >> 8) & 0xFF));

    return writeCommand(REPORT_ID_COMMAND, data);
}

bool Mixcast4HID::setHeadphoneMute(int hp, bool mute)
{
    if (hp < 0 || hp >= 4)
        return false;

    switch (hp) {
        case 0: m_globalState.hp1Mute = mute; break;
        case 1: m_globalState.hp2Mute = mute; break;
        case 2: m_globalState.hp3Mute = mute; break;
        case 3: m_globalState.hp4Mute = mute; break;
    }

    QByteArray data;
    data.append(static_cast<char>(CMD_HEADPHONE));
    data.append(static_cast<char>(hp));
    data.append(static_cast<char>(0x02)); // Mute
    data.append(static_cast<char>(mute ? 0 : 1)); // Inverted

    return writeCommand(REPORT_ID_COMMAND, data);
}

bool Mixcast4HID::setMonitorLevel(float level)
{
    level = qBound(0.0f, level, 1.0f);
    m_globalState.monitorLevel = level;

    QByteArray data;
    data.append(static_cast<char>(CMD_MONITOR));
    data.append(static_cast<char>(0x01)); // Level
    uint16_t levelValue = static_cast<uint16_t>(level * 32767);
    data.append(static_cast<char>(levelValue & 0xFF));
    data.append(static_cast<char>((levelValue >> 8) & 0xFF));

    return writeCommand(REPORT_ID_COMMAND, data);
}

bool Mixcast4HID::setMonitorMute(bool mute)
{
    m_globalState.monitorMute = mute;

    QByteArray data;
    data.append(static_cast<char>(CMD_MONITOR));
    data.append(static_cast<char>(0x02)); // Mute
    data.append(static_cast<char>(mute ? 0 : 1));

    return writeCommand(REPORT_ID_COMMAND, data);
}

bool Mixcast4HID::setMonitorMono(bool mono)
{
    m_globalState.monitorMono = mono;

    QByteArray data;
    data.append(static_cast<char>(CMD_MONITOR));
    data.append(static_cast<char>(0x03)); // Mono
    data.append(static_cast<char>(mono ? 1 : 0));

    return writeCommand(REPORT_ID_COMMAND, data);
}

bool Mixcast4HID::setMonitorDim(bool dim)
{
    m_globalState.monitorDim = dim;

    QByteArray data;
    data.append(static_cast<char>(CMD_MONITOR));
    data.append(static_cast<char>(0x04)); // Dim
    data.append(static_cast<char>(dim ? 1 : 0));

    return writeCommand(REPORT_ID_COMMAND, data);
}

void Mixcast4HID::refreshState()
{
    readState();
}