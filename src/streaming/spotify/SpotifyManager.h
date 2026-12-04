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
#include <QDesktopServices>
#include <QTcpServer>
#include <QTcpSocket>

class SpotifyAuth : public QObject
{
    Q_OBJECT
public:
    explicit SpotifyAuth(QObject* parent = nullptr);

    void authenticate();
    bool isAuthenticated() const { return !m_accessToken.isEmpty(); }
    QString accessToken() const { return m_accessToken; }
    void clearToken();

    // For token restoration
    void setTokens(const QString& accessToken, const QString& refreshToken, const QDateTime& expiry);
    void setupRefreshTimer(int msUntilExpiry);

signals:
    void authenticated();
    void authenticationFailed(const QString& error);
    void tokenRefreshed();

public slots:
    void onRefreshToken();

private slots:
    void onTokenResponse(QNetworkReply* reply);

private:
    void startLocalServer();
    void exchangeCodeForToken(const QString& code);

    QString m_clientId;
    QString m_clientSecret;
    QString m_redirectUri = "http://localhost:8888/callback";
    QString m_accessToken;
    QString m_refreshToken;
    QDateTime m_tokenExpiry;
    QNetworkAccessManager* m_networkManager = nullptr;
    QTcpServer* m_localServer = nullptr;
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
        int durationMs = 0;
        int popularity = 0;
        QString uri; // spotify:track:...
    };

    explicit SpotifySearch(QObject* parent = nullptr);

    void search(const QString& query, int limit = 20, int offset = 0);
    void getTrack(const QString& trackId);

signals:
    void searchResults(const QVector<Track>& tracks);
    void trackLoaded(const Track& track);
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
    explicit SpotifyPlayback(QObject* parent = nullptr);

    void setAccessToken(const QString& token);
    void play(const QString& trackUri);
    void pause();
    void resume();
    void stop();
    void seek(int positionMs);
    void setVolume(float volume); // 0.0 - 1.0

    // Web Playback SDK integration (requires browser)
    void initializeWebPlayback();

signals:
    void playbackStarted(const QString& trackUri);
    void playbackPaused();
    void playbackStopped();
    void positionChanged(int positionMs);
    void errorOccurred(const QString& error);

private:
    QString m_accessToken;
    QString m_deviceId;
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
    SpotifyManager() = default;
    ~SpotifyManager() = default;

    SpotifyAuth m_auth;
    SpotifySearch m_search;
    SpotifyPlayback m_playback;
};