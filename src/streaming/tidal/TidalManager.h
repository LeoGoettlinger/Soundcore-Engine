#pragma once

#include <QObject>
#include <QVector>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QUrl>
class OAuthCallbackServer;
#include <QTimer>

class TidalManager : public QObject
{
    Q_OBJECT
public:
    struct Track {
        QString id;
        QString title;
        QString artist;
        QString album;
        QString albumArtUrl;
        int duration = 0;
        bool explicitContent = false;
        QString audioQuality; // "LOW", "HIGH", "LOSSLESS", "HI_RES"
    };

    static TidalManager& instance();

    void initialize();
    void shutdown();

    void authenticate();
    void logout();
    bool isAuthenticated() const { return !m_accessToken.isEmpty(); }
    QString accessToken() const { return m_accessToken; }

    void search(const QString& query, int limit = 20, int offset = 0);
    void getTrack(const QString& trackId);
    void play(const QString& trackId, const QString& title = QString(),
              const QString& requestId = QString());
    void pause();
    void stop();
    void seek(int position);
    void setVolume(float volume);

    static QVector<Track> parseSearchResponse(const QByteArray& json);

signals:
    void authenticated();
    void loggedOut();
    void authenticationFailed(const QString& error);
    void searchResults(const QVector<Track>& tracks);
    void trackLoaded(const Track& track);
    void streamReady(const QString& localAudioPath, const QString& title, const QString& requestId);
    void streamFailed(const QString& requestId);
    void playbackStarted(const QString& trackId);
    void playbackPaused();
    void playbackStopped();
    void positionChanged(int position);
    void errorOccurred(const QString& error);

private:
    TidalManager() = default;
    ~TidalManager() override;

    void reloadCredentials();
    void stopLocalServer();
    void exchangeCodeForToken(const QString& code);
    void refreshToken();

    QString m_clientId;
    QString m_clientSecret;
    QString m_redirectUri = "http://127.0.0.1:8889/callback";
    QString m_codeVerifier;
    QString m_oauthState;
    QString m_accessToken;
    QString m_refreshToken;
    QString m_userId;
    QString m_countryCode = "US";
    QDateTime m_tokenExpiry;
    QNetworkAccessManager* m_networkManager = nullptr;
    OAuthCallbackServer* m_localServer = nullptr;
    quint64 m_authGeneration = 0;
    QTimer* m_refreshTimer = nullptr;
};
