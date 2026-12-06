#pragma once

#include <QObject>
#include <QString>
#include <QMap>
#include <QVector>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrl>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QTimer>
class OAuthCallbackServer;

class SpotifyAuth : public QObject
{
    Q_OBJECT
public:
    // An injected network manager must outlive this object.
    explicit SpotifyAuth(QObject* parent = nullptr, QNetworkAccessManager* networkManager = nullptr);
    ~SpotifyAuth() override;

    void authenticate();
    bool isAuthenticated() const { return !m_accessToken.isEmpty(); }
    QString accessToken() const { return m_accessToken; }
    QString redirectUri() const { return m_redirectUri; }
    void setRedirectUri(const QString& uri) { m_redirectUri = uri; }
    void clearToken();

    // For token restoration & testing
    void setTokens(const QString& accessToken, const QString& refreshToken, const QDateTime& expiry);
    void setupRefreshTimer(int msUntilExpiry);

    // PKCE helpers (public for unit testing)
    static QString generateCodeVerifier();
    static QString generateCodeChallenge(const QString& verifier);

signals:
    void authenticated();
    void authenticationFailed(const QString& error);
    void tokenRefreshed();
    void loggedOut();

public slots:
    void onRefreshToken();

private slots:
    void onTokenResponse(QNetworkReply* reply);

private:
    bool startLocalServer();
    void stopLocalServer();
    void exchangeCodeForToken(const QString& code);
    void reloadCredentials();

    QString m_clientId;
    QString m_clientSecret;
    QString m_redirectUri = "http://127.0.0.1:8888/callback";
    QString m_codeVerifier;
    QString m_oauthState;
    QString m_accessToken;
    QString m_refreshToken;
    QDateTime m_tokenExpiry;
    QNetworkAccessManager* m_networkManager = nullptr;
    OAuthCallbackServer* m_localServer = nullptr;
    quint64 m_authGeneration = 0;
    QTimer* m_refreshTimer = nullptr;
};

class SpotifySearch : public QObject
{
    Q_OBJECT
public:
    struct Track {
        QString id;
        QString name;
        QString artist;
        QString album;
        QString albumArtUrl;
        QString previewUrl;
        int durationMs = 0;
        int popularity = 0;
        QString uri; // spotify:track:...
    };

    explicit SpotifySearch(QObject* parent = nullptr);

    void search(const QString& query, int limit = 20, int offset = 0);
    void getTrack(const QString& trackId);
    void getUserPlaylists(int limit = 20);

    static QVector<Track> parseSearchResponse(const QByteArray& json);

signals:
    void searchResults(const QVector<Track>& tracks);
    void trackLoaded(const Track& track);
    void playlistsLoaded(const QVector<QPair<QString, QString>>& playlists); // id, name
    void errorOccurred(const QString& error);

private slots:
    void onSearchResponse(QNetworkReply* reply);

private:
    QNetworkAccessManager* m_networkManager = nullptr;
    QString m_accessToken;
};

class SpotifyPlayback : public QObject
{
    Q_OBJECT
public:
    struct Device {
        QString id;
        QString name;
        QString type;
        bool isActive = false;
    };

    explicit SpotifyPlayback(QObject* parent = nullptr);

    void setAccessToken(const QString& token);
    void fetchDevices();
    void setActiveDevice(const QString& deviceId) { m_deviceId = deviceId; }
    QString activeDeviceId() const { return m_deviceId; }
    QVector<Device> devices() const { return m_devices; }

    void play(const QString& trackUri);
    void playPreviewUrl(const QString& previewUrl, const QString& title = QString(),
                        const QString& requestId = QString());
    void pause();
    void resume();
    void stop();
    void seek(int positionMs);
    void setVolume(float volume); // 0.0 - 1.0

signals:
    void devicesUpdated(const QVector<Device>& devices);
    void playbackStarted(const QString& trackUri);
    void previewDownloaded(const QString& localAudioPath, const QString& title, const QString& requestId);
    void previewDownloadFailed(const QString& requestId);
    void playbackPaused();
    void playbackStopped();
    void positionChanged(int positionMs);
    void errorOccurred(const QString& error);

private:
    QString m_accessToken;
    QString m_deviceId;
    QVector<Device> m_devices;
    QNetworkAccessManager* m_networkManager = nullptr;
};

class SpotifyManager : public QObject
{
    Q_OBJECT
public:
    static SpotifyManager& instance();

    void initialize();
    void shutdown();

    SpotifyAuth* auth() { return &m_auth; }
    SpotifySearch* search() { return &m_search; }
    SpotifyPlayback* playback() { return &m_playback; }

    bool isAuthenticated() const { return m_auth.isAuthenticated(); }

signals:
    void authenticated();
    void authenticationFailed(const QString& error);

private:
    SpotifyManager();
    ~SpotifyManager() = default;

    SpotifyAuth m_auth;
    SpotifySearch m_search;
    SpotifyPlayback m_playback;
};
