#pragma once

#include <QObject>
#include <QVector>
#include <QDateTime>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUrl>
#include <QUrlQuery>
#include <QDesktopServices>
#include <QSettings>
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
    bool isAuthenticated() const { return !m_accessToken.isEmpty(); }
    QString accessToken() const { return m_accessToken; }

    void search(const QString& query, int limit = 20, int offset = 0);
    void getTrack(const QString& trackId);
    void play(const QString& trackId);
    void pause();
    void stop();
    void seek(int position);
    void setVolume(float volume);

signals:
    void authenticated();
    void authenticationFailed(const QString& error);
    void searchResults(const QVector<Track>& tracks);
    void trackLoaded(const Track& track);
    void playbackStarted(const QString& trackId);
    void playbackPaused();
    void playbackStopped();
    void positionChanged(int position);
    void errorOccurred(const QString& error);

private:
    TidalManager() = default;
    ~TidalManager() = default;

    void exchangeCodeForToken(const QString& code);
    void refreshToken();
    void makeAuthenticatedRequest(const QUrl& url, const QByteArray& data = QByteArray(), const QString& method = "GET");

    QString m_clientId;
    QString m_clientSecret;
    QString m_accessToken;
    QString m_refreshToken;
    QString m_userId;
    QString m_countryCode;
    QDateTime m_tokenExpiry;
    QNetworkAccessManager* m_networkManager = nullptr;
    QTimer* m_refreshTimer = nullptr;
};