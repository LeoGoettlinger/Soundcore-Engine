#pragma once

#include <QObject>
#include <QMap>
#include <QString>
#include <QStringList>
#include <QVariant>
#include <memory>
#include "Mixcast4HID.h"

class Mixcast4Manager : public QObject
{
    Q_OBJECT
public:
    static Mixcast4Manager& instance();

    bool initialize();
    void shutdown();

    Mixcast4HID* hid() const { return m_hid.get(); }
    bool isConnected() const { return m_hid && m_hid->isOpen(); }
    void refreshDevices();

    // High-level control
    bool setChannelStrip(int channel, const QString& parameter, const QVariant& value);
    QVariant getChannelStrip(int channel, const QString& parameter) const;

    // Presets
    bool savePreset(const QString& name);
    bool loadPreset(const QString& name);
    QStringList availablePresets() const;

    // Auto-connect
    void setAutoConnect(bool enabled);
    bool autoConnect() const;

signals:
    void deviceConnected();
    void deviceDisconnected();
    void channelChanged(int channel, const QString& parameter, const QVariant& value);
    void globalChanged(const QString& parameter, const QVariant& value);
    void errorOccurred(const QString& message);

private:
    Mixcast4Manager();
    ~Mixcast4Manager();

    std::unique_ptr<Mixcast4HID> m_hid;
    bool m_autoConnect = true;
    QMap<QString, QMap<QString, QVariant>> m_presets;

    void onHidStateChanged();
    void onHidChannelStateChanged(int channel);
    void onHidGlobalStateChanged();
    void onHidFaderChanged(int channel, int value);
    void onHidMuteChanged(int channel, bool mute);
    void onHidSoundpadTriggered(int pad);
    void onHidError(const QString& message);
    void autoDetectAndConnect();
};