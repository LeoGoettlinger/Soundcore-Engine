#pragma once

#include <QObject>
#include <QSettings>
#include <QMutex>
#include <QVariant>
#include <QString>
#include <QStringList>
#include <QMap>
#include <memory>

class SettingsManager : public QObject
{
    Q_OBJECT
    Q_DISABLE_COPY(SettingsManager)

public:
    static SettingsManager& instance();

    void load();
    void save();

    // Audio settings
    QString audioBackend() const;
    void setAudioBackend(const QString& backend);

    QString inputDeviceId() const;
    void setInputDeviceId(const QString& id);

    QString outputDeviceId() const;
    void setOutputDeviceId(const QString& id);

    double sampleRate() const;
    void setSampleRate(double rate);

    int bufferSize() const;
    void setBufferSize(int size);

    // MIDI settings
    QString midiInputDevice() const;
    void setMidiInputDevice(const QString& device);

    QString midiOutputDevice() const;
    void setMidiOutputDevice(const QString& device);

    // Mixcast 4 settings
    bool mixcastAutoConnect() const;
    void setMixcastAutoConnect(bool enabled);

    QMap<QString, QVariant> mixcastRouting() const;
    void setMixcastRouting(const QMap<QString, QVariant>& routing);

    // Streaming settings
    QString spotifyClientId() const;
    void setSpotifyClientId(const QString& id);

    QString spotifyClientSecret() const;
    void setSpotifyClientSecret(const QString& secret);

    QString tidalClientId() const;
    void setTidalClientId(const QString& id);

    QString tidalClientSecret() const;
    void setTidalClientSecret(const QString& secret);

    // Library paths
    QStringList musicLibraryPaths() const;
    void setMusicLibraryPaths(const QStringList& paths);

    // UI settings
    bool startInDjMode() const;
    void setStartInDjMode(bool djMode);

    QString theme() const; // "dark", "light", "system"
    void setTheme(const QString& theme);

    // Generic getter/setter
    QVariant value(const QString& key, const QVariant& defaultValue = QVariant()) const;
    void setValue(const QString& key, const QVariant& value);

signals:
    void settingsChanged(const QString& key, const QVariant& value);
    void audioSettingsChanged();
    void midiSettingsChanged();
    void mixcastSettingsChanged();
    void streamingSettingsChanged();

private:
    SettingsManager();
    ~SettingsManager() = default;

    std::unique_ptr<QSettings> m_settings;
    mutable QMutex m_mutex;

    // Defaults
    static constexpr const char* kAudioBackend = "audio/backend";
    static constexpr const char* kInputDevice = "audio/inputDevice";
    static constexpr const char* kOutputDevice = "audio/outputDevice";
    static constexpr const char* kSampleRate = "audio/sampleRate";
    static constexpr const char* kBufferSize = "audio/bufferSize";
    static constexpr const char* kMidiInput = "midi/inputDevice";
    static constexpr const char* kMidiOutput = "midi/outputDevice";
    static constexpr const char* kMixcastAutoConnect = "mixcast/autoConnect";
    static constexpr const char* kMixcastRouting = "mixcast/routing";
    static constexpr const char* kSpotifyClientId = "streaming/spotify/clientId";
    static constexpr const char* kSpotifyClientSecret = "streaming/spotify/clientSecret";
    static constexpr const char* kTidalClientId = "streaming/tidal/clientId";
    static constexpr const char* kTidalClientSecret = "streaming/tidal/clientSecret";
    static constexpr const char* kMusicPaths = "library/musicPaths";
    static constexpr const char* kStartInDjMode = "ui/startInDjMode";
    static constexpr const char* kTheme = "ui/theme";
};