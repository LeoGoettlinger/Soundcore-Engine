#include "SettingsManager.h"
#include <QStandardPaths>
#include <QDir>
#include <QDebug>

SettingsManager& SettingsManager::instance()
{
    static SettingsManager manager;
    return manager;
}

SettingsManager::SettingsManager()
{
    QString configDir = QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation);
    QDir().mkpath(configDir);
    QString configFile = configDir + "/settings.ini";
    m_settings = std::make_unique<QSettings>(configFile, QSettings::IniFormat);
}

void SettingsManager::load()
{
    QMutexLocker locker(&m_mutex);
    // Settings are loaded on-demand via QSettings
    qInfo() << "Settings loaded from" << m_settings->fileName();
}

void SettingsManager::save()
{
    QMutexLocker locker(&m_mutex);
    m_settings->sync();
    qInfo() << "Settings saved to" << m_settings->fileName();
}

QString SettingsManager::audioBackend() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kAudioBackend, "PortAudio").toString();
}

void SettingsManager::setAudioBackend(const QString& backend)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kAudioBackend, backend);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kAudioBackend, backend);
    emit audioSettingsChanged();
}

QString SettingsManager::inputDeviceId() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kInputDevice).toString();
}

void SettingsManager::setInputDeviceId(const QString& id)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kInputDevice, id);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kInputDevice, id);
    emit audioSettingsChanged();
}

QString SettingsManager::outputDeviceId() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kOutputDevice).toString();
}

void SettingsManager::setOutputDeviceId(const QString& id)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kOutputDevice, id);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kOutputDevice, id);
    emit audioSettingsChanged();
}

double SettingsManager::sampleRate() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kSampleRate, 48000.0).toDouble();
}

void SettingsManager::setSampleRate(double rate)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kSampleRate, rate);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kSampleRate, rate);
    emit audioSettingsChanged();
}

int SettingsManager::bufferSize() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kBufferSize, 256).toInt();
}

void SettingsManager::setBufferSize(int size)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kBufferSize, size);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kBufferSize, size);
    emit audioSettingsChanged();
}

QString SettingsManager::midiInputDevice() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kMidiInput).toString();
}

void SettingsManager::setMidiInputDevice(const QString& device)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kMidiInput, device);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kMidiInput, device);
    emit midiSettingsChanged();
}

QString SettingsManager::midiOutputDevice() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kMidiOutput).toString();
}

void SettingsManager::setMidiOutputDevice(const QString& device)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kMidiOutput, device);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kMidiOutput, device);
    emit midiSettingsChanged();
}

bool SettingsManager::mixcastAutoConnect() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kMixcastAutoConnect, true).toBool();
}

void SettingsManager::setMixcastAutoConnect(bool enabled)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kMixcastAutoConnect, enabled);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kMixcastAutoConnect, enabled);
    emit mixcastSettingsChanged();
}

QMap<QString, QVariant> SettingsManager::mixcastRouting() const
{
    QMutexLocker locker(&m_mutex);
    QVariant value = m_settings->value(kMixcastRouting);
    if (value.typeId() == QMetaType::QVariantMap) {
        return value.toMap();
    }
    return QMap<QString, QVariant>();
}

void SettingsManager::setMixcastRouting(const QMap<QString, QVariant>& routing)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kMixcastRouting, routing);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kMixcastRouting, QVariant::fromValue(routing));
    emit mixcastSettingsChanged();
}

QString SettingsManager::spotifyClientId() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kSpotifyClientId).toString();
}

void SettingsManager::setSpotifyClientId(const QString& id)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kSpotifyClientId, id);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kSpotifyClientId, id);
    emit streamingSettingsChanged();
}

QString SettingsManager::spotifyClientSecret() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kSpotifyClientSecret).toString();
}

void SettingsManager::setSpotifyClientSecret(const QString& secret)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kSpotifyClientSecret, secret);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kSpotifyClientSecret, secret);
    emit streamingSettingsChanged();
}

QString SettingsManager::tidalClientId() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kTidalClientId).toString();
}

void SettingsManager::setTidalClientId(const QString& id)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kTidalClientId, id);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kTidalClientId, id);
    emit streamingSettingsChanged();
}

QString SettingsManager::tidalClientSecret() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kTidalClientSecret).toString();
}

void SettingsManager::setTidalClientSecret(const QString& secret)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kTidalClientSecret, secret);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kTidalClientSecret, secret);
    emit streamingSettingsChanged();
}

QStringList SettingsManager::musicLibraryPaths() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kMusicPaths).toStringList();
}

void SettingsManager::setMusicLibraryPaths(const QStringList& paths)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kMusicPaths, paths);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kMusicPaths, paths);
}

bool SettingsManager::startInDjMode() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kStartInDjMode, true).toBool();
}

void SettingsManager::setStartInDjMode(bool djMode)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kStartInDjMode, djMode);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kStartInDjMode, djMode);
}

QString SettingsManager::theme() const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(kTheme, "dark").toString();
}

void SettingsManager::setTheme(const QString& theme)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(kTheme, theme);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(kTheme, theme);
}

QVariant SettingsManager::value(const QString& key, const QVariant& defaultValue) const
{
    QMutexLocker locker(&m_mutex);
    return m_settings->value(key, defaultValue);
}

void SettingsManager::setValue(const QString& key, const QVariant& value)
{
    QMutexLocker locker(&m_mutex);
    m_settings->setValue(key, value);
    locker.unlock(); // Direct signal handlers may read or update settings.
    emit settingsChanged(key, value);
}