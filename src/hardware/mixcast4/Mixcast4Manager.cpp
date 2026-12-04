#include "Mixcast4Manager.h"
#include "Mixcast4HID.h"
#include <QDebug>
#include <QTimer>
#include <QSettings>
#include <QStandardPaths>
#include <QDir>

Mixcast4Manager& Mixcast4Manager::instance()
{
    static Mixcast4Manager manager;
    return manager;
}

Mixcast4Manager::Mixcast4Manager()
    : m_hid(std::make_unique<Mixcast4HID>())
{
    connect(m_hid.get(), &Mixcast4HID::deviceConnected, this, &Mixcast4Manager::deviceConnected);
    connect(m_hid.get(), &Mixcast4HID::deviceDisconnected, this, &Mixcast4Manager::deviceDisconnected);
    connect(m_hid.get(), &Mixcast4HID::stateChanged, this, &Mixcast4Manager::onHidStateChanged);
    connect(m_hid.get(), &Mixcast4HID::channelStateChanged, this, &Mixcast4Manager::onHidChannelStateChanged);
    connect(m_hid.get(), &Mixcast4HID::globalStateChanged, this, &Mixcast4Manager::onHidGlobalStateChanged);
    connect(m_hid.get(), &Mixcast4HID::faderChanged, this, &Mixcast4Manager::onHidFaderChanged);
    connect(m_hid.get(), &Mixcast4HID::muteChanged, this, &Mixcast4Manager::onHidMuteChanged);
    connect(m_hid.get(), &Mixcast4HID::soundpadTriggered, this, &Mixcast4Manager::onHidSoundpadTriggered);
    connect(m_hid.get(), &Mixcast4HID::errorOccurred, this, &Mixcast4Manager::onHidError);
}

Mixcast4Manager::~Mixcast4Manager()
{
    shutdown();
}

bool Mixcast4Manager::initialize()
{
    qInfo() << "Initializing Mixcast 4 Manager...";

    // Load settings
    QSettings settings;
    m_autoConnect = settings.value("mixcast/autoConnect", true).toBool();

    // Load presets
    QString presetDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/mixcast_presets";
    QDir dir(presetDir);
    if (dir.exists()) {
        for (const QString& file : dir.entryList(QStringList() << "*.json", QDir::Files)) {
            QString name = file;
            name.chop(5); // Remove .json
            m_presets[name] = QMap<QString, QVariant>(); // Would load from file
        }
    }

    if (m_autoConnect) {
        QTimer::singleShot(1000, this, &Mixcast4Manager::autoDetectAndConnect);
    }

    return true;
}

void Mixcast4Manager::shutdown()
{
    m_hid->close();
    qInfo() << "Mixcast 4 Manager shutdown";
}

bool Mixcast4Manager::setChannelStrip(int channel, const QString& parameter, const QVariant& value)
{
    if (!m_hid->isOpen())
        return false;

    bool ok = false;
    if (parameter == "mute") {
        ok = m_hid->setChannelMute(channel, value.toBool());
    } else if (parameter == "gain") {
        ok = m_hid->setChannelGain(channel, value.toFloat());
    } else if (parameter == "eqHigh") {
        auto eq = m_hid->channelState(channel);
        ok = m_hid->setChannelEQ(channel, value.toFloat(), eq.eqMid, eq.eqLow);
    } else if (parameter == "eqMid") {
        auto eq = m_hid->channelState(channel);
        ok = m_hid->setChannelEQ(channel, eq.eqHigh, value.toFloat(), eq.eqLow);
    } else if (parameter == "eqLow") {
        auto eq = m_hid->channelState(channel);
        ok = m_hid->setChannelEQ(channel, eq.eqHigh, eq.eqMid, value.toFloat());
    } else if (parameter == "pan") {
        ok = m_hid->setChannelPan(channel, value.toFloat());
    }

    if (ok) {
        emit channelChanged(channel, parameter, value);
    }
    return ok;
}

QVariant Mixcast4Manager::getChannelStrip(int channel, const QString& parameter) const
{
    if (channel < 0 || channel >= 14)
        return QVariant();

    const auto& state = m_hid->channelState(channel);

    if (parameter == "fader") return state.fader;
    if (parameter == "mute") return state.mute;
    if (parameter == "gain") return state.gain;
    if (parameter == "eqHigh") return state.eqHigh;
    if (parameter == "eqMid") return state.eqMid;
    if (parameter == "eqLow") return state.eqLow;
    if (parameter == "hpEnabled") return state.hpEnabled;
    if (parameter == "hpFreq") return state.hpFreq;
    if (parameter == "compEnabled") return state.compEnabled;
    if (parameter == "compThreshold") return state.compThreshold;
    if (parameter == "compRatio") return state.compRatio;
    if (parameter == "compAttack") return state.compAttack;
    if (parameter == "compRelease") return state.compRelease;
    if (parameter == "gateEnabled") return state.gateEnabled;
    if (parameter == "gateThreshold") return state.gateThreshold;
    if (parameter == "deesserEnabled") return state.deesserEnabled;
    if (parameter == "aphexEnabled") return state.aphexEnabled;
    if (parameter == "pan") return state.pan;

    return QVariant();
}

bool Mixcast4Manager::savePreset(const QString& name)
{
    QMap<QString, QVariant> preset;
    for (int ch = 0; ch < 14; ++ch) {
        const auto& state = m_hid->channelState(ch);
        QString prefix = QString("ch%1_").arg(ch);
        preset[prefix + "gain"] = state.gain;
        preset[prefix + "mute"] = state.mute;
        preset[prefix + "eqHigh"] = state.eqHigh;
        preset[prefix + "eqMid"] = state.eqMid;
        preset[prefix + "eqLow"] = state.eqLow;
        preset[prefix + "pan"] = state.pan;
        preset[prefix + "hpEnabled"] = state.hpEnabled;
        preset[prefix + "hpFreq"] = state.hpFreq;
        preset[prefix + "compEnabled"] = state.compEnabled;
        preset[prefix + "compThreshold"] = state.compThreshold;
        preset[prefix + "compRatio"] = state.compRatio;
        preset[prefix + "gateEnabled"] = state.gateEnabled;
    }

    // Global
    const auto& g = m_hid->globalState();
    preset["masterGain"] = g.masterGain;
    preset["masterMute"] = g.masterMute;
    for (int i = 0; i < 4; ++i) {
        preset[QString("hp%1Level").arg(i + 1)] = g.soundpads[i].level;
    }
    preset["monitorLevel"] = g.monitorLevel;
    preset["monitorMute"] = g.monitorMute;
    preset["monitorMono"] = g.monitorMono;
    preset["monitorDim"] = g.monitorDim;

    m_presets[name] = preset;

    // Save to file
    QString presetDir = QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/mixcast_presets";
    QDir().mkpath(presetDir);
    QFile file(presetDir + "/" + name + ".json");
    if (file.open(QIODevice::WriteOnly)) {
        // TODO: Write JSON
        file.close();
    }

    return true;
}

bool Mixcast4Manager::loadPreset(const QString& name)
{
    if (!m_presets.contains(name))
        return false;

    const auto& preset = m_presets[name];

    // For now, just emit change signals
    for (int ch = 0; ch < 14; ++ch) {
        emit channelChanged(ch, "gain", preset.value(QString("ch%1_gain").arg(ch), 1.0f));
        emit channelChanged(ch, "mute", preset.value(QString("ch%1_mute").arg(ch), false));
        // ... etc
    }

    return true;
}

QStringList Mixcast4Manager::availablePresets() const
{
    return m_presets.keys();
}

void Mixcast4Manager::setAutoConnect(bool enabled)
{
    m_autoConnect = enabled;
    QSettings settings;
    settings.setValue("mixcast/autoConnect", enabled);
}

bool Mixcast4Manager::autoConnect() const
{
    return m_autoConnect;
}

void Mixcast4Manager::onHidStateChanged()
{
    // Full state refresh - emit individual changes
    for (int ch = 0; ch < 14; ++ch) {
        const auto& state = m_hid->channelState(ch);
        emit channelChanged(ch, "fader", state.fader);
        emit channelChanged(ch, "mute", state.mute);
        emit channelChanged(ch, "gain", state.gain);
        emit channelChanged(ch, "eqHigh", state.eqHigh);
        emit channelChanged(ch, "eqMid", state.eqMid);
        emit channelChanged(ch, "eqLow", state.eqLow);
        emit channelChanged(ch, "pan", state.pan);
    }

    const auto& g = m_hid->globalState();
    emit globalChanged("masterGain", g.masterGain);
    emit globalChanged("masterMute", g.masterMute);
    emit globalChanged("monitorLevel", g.monitorLevel);
    emit globalChanged("monitorMute", g.monitorMute);
}

void Mixcast4Manager::onHidChannelStateChanged(int channel)
{
    const auto& state = m_hid->channelState(channel);
    emit channelChanged(channel, "fader", state.fader);
    emit channelChanged(channel, "mute", state.mute);
    emit channelChanged(channel, "gain", state.gain);
    emit channelChanged(channel, "eqHigh", state.eqHigh);
    emit channelChanged(channel, "eqMid", state.eqMid);
    emit channelChanged(channel, "eqLow", state.eqLow);
    emit channelChanged(channel, "pan", state.pan);
}

void Mixcast4Manager::onHidGlobalStateChanged()
{
    const auto& g = m_hid->globalState();
    emit globalChanged("masterGain", g.masterGain);
    emit globalChanged("masterMute", g.masterMute);
    emit globalChanged("monitorLevel", g.monitorLevel);
    emit globalChanged("monitorMute", g.monitorMute);
    emit globalChanged("monitorMono", g.monitorMono);
    emit globalChanged("monitorDim", g.monitorDim);
}

void Mixcast4Manager::onHidFaderChanged(int channel, int value)
{
    emit channelChanged(channel, "fader", value);
}

void Mixcast4Manager::onHidMuteChanged(int channel, bool mute)
{
    emit channelChanged(channel, "mute", mute);
}

void Mixcast4Manager::onHidSoundpadTriggered(int pad)
{
    emit globalChanged(QString("soundpad%1").arg(pad), true);
}

void Mixcast4Manager::onHidError(const QString& message)
{
    emit errorOccurred(message);
}

void Mixcast4Manager::autoDetectAndConnect()
{
    auto devices = Mixcast4HID::enumerateDevices();
    for (const auto& dev : devices) {
        if (dev.product.contains("Mixcast", Qt::CaseInsensitive) ||
            dev.product.contains("TASCAM", Qt::CaseInsensitive) ||
            (dev.vendorId == 0x16d0)) {
            qInfo() << "Found Mixcast 4:" << dev.product << "at" << dev.path;
            if (m_hid->open(dev.path)) {
                return;
            }
        }
    }
    qWarning() << "Mixcast 4 not found. Please connect device.";
}