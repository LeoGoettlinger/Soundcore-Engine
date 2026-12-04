#include "SpotifyManager.h"
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUrlQuery>
#include <QDesktopServices>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QSettings>
#include <QDebug>
#include <QEventLoop>

// SpotifyAuth implementation
SpotifyAuth::SpotifyAuth(QObject* parent)
    : QObject(parent), m_networkManager(new QNetworkAccessManager(this))
{
    // Load credentials from settings
    QSettings settings;
    m_clientId = settings.value("streaming/spotify/clientId").toString();
    m_clientSecret = settings.value("streaming/spotify/clientSecret").toString();
}

void SpotifyAuth::authenticate()
{
    if (m_clientId.isEmpty() || m_clientSecret.isEmpty()) {
        emit authenticationFailed("Spotify credentials not configured. Set client ID and secret in settings.");
        return;
    }

    startLocalServer();

    // Build authorization URL
    QUrl authUrl("https://accounts.spotify.com/authorize");
    QUrlQuery query;
    query.addQueryItem("client_id", m_clientId);
    query.addQueryItem("response_type", "code");
    query.addQueryItem("redirect_uri", m_redirectUri);
    query.addQueryItem("scope", "user-read-playback-state user-modify-playback-state user-read-currently-playing streaming playlist-read-private playlist-read-collaborative");
    query.addQueryItem("show_dialog", "true");
    authUrl.setQuery(query);

    qInfo() << "Opening Spotify auth URL:" << authUrl.toString();
    QDesktopServices::openUrl(authUrl);
}

void SpotifyAuth::startLocalServer()
{
    m_localServer = new QTcpServer(this);
    connect(m_localServer, &QTcpServer::newConnection, this, [this]() {
        QTcpSocket* socket = m_localServer->nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
            QByteArray request = socket->readAll();
            QString requestStr = QString::fromUtf8(request);

            // Parse GET request for callback
            if (requestStr.contains("GET /callback")) {
                int codeStart = requestStr.indexOf("code=");
                if (codeStart != -1) {
                    codeStart += 5;
                    int codeEnd = requestStr.indexOf('&', codeStart);
                    if (codeEnd == -1) codeEnd = requestStr.indexOf(' ', codeStart);
                    QString code = requestStr.mid(codeStart, codeEnd - codeStart);

                    // Send response
                    QString response = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                                       "<html><body><h1>Authentication successful!</h1>"
                                       "<p>You can close this window.</p></body></html>";
                    socket->write(response.toUtf8());
                    socket->disconnectFromHost();

                    // Exchange code for token
                    exchangeCodeForToken(code);
                }
            }
        });
    });

    if (!m_localServer->listen(QHostAddress::LocalHost, 8888)) {
        qWarning() << "Failed to start local auth server:" << m_localServer->errorString();
    }
}

void SpotifyAuth::exchangeCodeForToken(const QString& code)
{
    QUrl url("https://accounts.spotify.com/api/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
    request.setRawHeader("Authorization", "Basic " + credentials);

    QUrlQuery query;
    query.addQueryItem("grant_type", "authorization_code");
    query.addQueryItem("code", code);
    query.addQueryItem("redirect_uri", m_redirectUri);

    QNetworkReply* reply = m_networkManager->post(request, query.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        onTokenResponse(reply);
    });
}

void SpotifyAuth::onTokenResponse(QNetworkReply* reply)
{
    if (reply->error() != QNetworkReply::NoError) {
        QString error = reply->readAll();
        qWarning() << "Token exchange failed:" << error;
        emit authenticationFailed("Token exchange failed: " + error);
        reply->deleteLater();
        return;
    }

    QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    QJsonObject obj = doc.object();

    m_accessToken = obj["access_token"].toString();
    m_refreshToken = obj["refresh_token"].toString();
    int expiresIn = obj["expires_in"].toInt(3600);
    m_tokenExpiry = QDateTime::currentDateTime().addSecs(expiresIn - 60); // Refresh 1 min early

    // Save tokens
    QSettings settings;
    settings.setValue("streaming/spotify/accessToken", m_accessToken);
    settings.setValue("streaming/spotify/refreshToken", m_refreshToken);
    settings.setValue("streaming/spotify/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));

    // Setup refresh timer
    if (m_refreshTimer) m_refreshTimer->deleteLater();
    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(expiresIn * 1000 - 60000);
    connect(m_refreshTimer, &QTimer::timeout, this, &SpotifyAuth::onRefreshToken);
    m_refreshTimer->start();

    if (m_localServer) {
        m_localServer->close();
        m_localServer->deleteLater();
        m_localServer = nullptr;
    }

    qInfo() << "Spotify authentication successful";
    emit authenticated();
    reply->deleteLater();
}

void SpotifyAuth::onRefreshToken()
{
    if (m_refreshToken.isEmpty())
        return;

    QUrl url("https://accounts.spotify.com/api/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
    request.setRawHeader("Authorization", "Basic " + credentials);

    QUrlQuery query;
    query.addQueryItem("grant_type", "refresh_token");
    query.addQueryItem("refresh_token", m_refreshToken);

    QNetworkReply* reply = m_networkManager->post(request, query.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            QJsonObject obj = doc.object();

            m_accessToken = obj["access_token"].toString();
            int expiresIn = obj["expires_in"].toInt(3600);
            m_tokenExpiry = QDateTime::currentDateTime().addSecs(expiresIn - 60);

            QSettings settings;
            settings.setValue("streaming/spotify/accessToken", m_accessToken);
            settings.setValue("streaming/spotify/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));

            if (m_refreshTimer) {
                m_refreshTimer->setInterval(expiresIn * 1000 - 60000);
                m_refreshTimer->start();
            }

            emit tokenRefreshed();
        } else {
            qWarning() << "Token refresh failed:" << reply->readAll();
            // Try re-authentication
            authenticate();
        }
        reply->deleteLater();
    });
}

void SpotifyAuth::clearToken()
{
    m_accessToken.clear();
    m_refreshToken.clear();
    m_tokenExpiry = QDateTime();

    QSettings settings;
    settings.remove("streaming/spotify/accessToken");
    settings.remove("streaming/spotify/refreshToken");
    settings.remove("streaming/spotify/tokenExpiry");

    if (m_refreshTimer) {
        m_refreshTimer->stop();
    }
}

void SpotifyAuth::setTokens(const QString& accessToken, const QString& refreshToken, const QDateTime& expiry)
{
    m_accessToken = accessToken;
    m_refreshToken = refreshToken;
    m_tokenExpiry = expiry;
}

void SpotifyAuth::setupRefreshTimer(int msUntilExpiry)
{
    if (m_refreshTimer) m_refreshTimer->deleteLater();
    m_refreshTimer = new QTimer(this);
    m_refreshTimer->setSingleShot(true);
    m_refreshTimer->setInterval(msUntilExpiry);
    connect(m_refreshTimer, &QTimer::timeout, this, &SpotifyAuth::onRefreshToken);
    m_refreshTimer->start();
}

// SpotifySearch implementation
SpotifySearch::SpotifySearch(QObject* parent)
    : QObject(parent), m_networkManager(new QNetworkAccessManager(this))
{
}

void SpotifySearch::search(const QString& query, int limit, int offset)
{
    if (!SpotifyManager::instance().auth()->isAuthenticated()) {
        emit errorOccurred("Not authenticated");
        return;
    }

    m_accessToken = SpotifyManager::instance().auth()->accessToken();

    QUrl url("https://api.spotify.com/v1/search");
    QUrlQuery queryParams;
    queryParams.addQueryItem("q", query);
    queryParams.addQueryItem("type", "track");
    queryParams.addQueryItem("limit", QString::number(limit));
    queryParams.addQueryItem("offset", QString::number(offset));
    url.setQuery(queryParams);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        onSearchResponse(reply);
    });
}

void SpotifySearch::onSearchResponse(QNetworkReply* reply)
{
    if (reply->error() != QNetworkReply::NoError) {
        emit errorOccurred(reply->errorString());
        reply->deleteLater();
        return;
    }

    QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
    QJsonObject obj = doc.object();
    QJsonObject tracksObj = obj["tracks"].toObject();
    QJsonArray items = tracksObj["items"].toArray();

    QVector<Track> tracks;
    tracks.reserve(items.size());

    for (const QJsonValue& val : items) {
        QJsonObject trackObj = val.toObject();
        Track track;
        track.id = trackObj["id"].toString();
        track.name = trackObj["name"].toString();
        track.uri = trackObj["uri"].toString();
        track.durationMs = trackObj["duration_ms"].toInt();
        track.popularity = trackObj["popularity"].toInt();

        QJsonArray artists = trackObj["artists"].toArray();
        if (!artists.isEmpty()) {
            track.artist = artists.first().toObject()["name"].toString();
        }

        QJsonObject albumObj = trackObj["album"].toObject();
        track.album = albumObj["name"].toString();
        QJsonArray images = albumObj["images"].toArray();
        if (!images.isEmpty()) {
            track.albumArtUrl = images.last().toObject()["url"].toString(); // Smallest image
        }

        tracks.append(track);
    }

    emit searchResults(tracks);
    reply->deleteLater();
}

void SpotifySearch::getTrack(const QString& trackId)
{
    // Similar to search but for single track
    Q_UNUSED(trackId);
}

// SpotifyPlayback implementation
SpotifyPlayback::SpotifyPlayback(QObject* parent)
    : QObject(parent), m_networkManager(new QNetworkAccessManager(this))
{
}

void SpotifyPlayback::setAccessToken(const QString& token)
{
    m_accessToken = token;
}

void SpotifyPlayback::play(const QString& trackUri)
{
    if (m_accessToken.isEmpty()) {
        emit errorOccurred("No access token");
        return;
    }

    // Use Spotify Web API to start playback
    QUrl url("https://api.spotify.com/v1/me/player/play");
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QJsonObject body;
    body["uris"] = QJsonArray::fromStringList({trackUri});
    QJsonDocument doc(body);

    QNetworkReply* reply = m_networkManager->put(request, doc.toJson());
    connect(reply, &QNetworkReply::finished, this, [this, reply, trackUri]() {
        if (reply->error() == QNetworkReply::NoError) {
            emit playbackStarted(trackUri);
        } else {
            emit errorOccurred(reply->readAll());
        }
        reply->deleteLater();
    });
}

void SpotifyPlayback::pause()
{
    QUrl url("https://api.spotify.com/v1/me/player/pause");
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->put(request, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            emit playbackPaused();
        }
        reply->deleteLater();
    });
}

void SpotifyPlayback::resume()
{
    play(""); // Resume current
}

void SpotifyPlayback::stop()
{
    pause(); // Spotify API doesn't have explicit stop, just pause
}

void SpotifyPlayback::seek(int positionMs)
{
    QUrl url("https://api.spotify.com/v1/me/player/seek");
    QUrlQuery query;
    query.addQueryItem("position_ms", QString::number(positionMs));
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->put(request, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
    });
}

void SpotifyPlayback::setVolume(float volume)
{
    volume = qBound(0.0f, volume, 1.0f);
    int volumePercent = static_cast<int>(volume * 100);

    QUrl url("https://api.spotify.com/v1/me/player/volume");
    QUrlQuery query;
    query.addQueryItem("volume_percent", QString::number(volumePercent));
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->put(request, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        reply->deleteLater();
    });
}

void SpotifyPlayback::initializeWebPlayback()
{
    // This would initialize the Spotify Web Playback SDK
    // Requires a web view (QtWebEngine) to run the SDK
    qInfo() << "Web Playback SDK initialization not yet implemented";
}

// SpotifyManager implementation
SpotifyManager& SpotifyManager::instance()
{
    static SpotifyManager manager;
    return manager;
}

void SpotifyManager::initialize()
{
    qInfo() << "Initializing Spotify Manager...";

    // Load saved tokens
    QSettings settings;
    QString accessToken = settings.value("streaming/spotify/accessToken").toString();
    QString refreshToken = settings.value("streaming/spotify/refreshToken").toString();
    QString expiryStr = settings.value("streaming/spotify/tokenExpiry").toString();

    if (!accessToken.isEmpty() && !refreshToken.isEmpty()) {
        m_auth.setTokens(accessToken, refreshToken, QDateTime::fromString(expiryStr, Qt::ISODate));

        // Check if token is still valid
        if (m_auth.accessToken().isEmpty() || QDateTime::fromString(expiryStr, Qt::ISODate) > QDateTime::currentDateTime().addSecs(60)) {
            // Setup refresh timer
            int msUntilExpiry = QDateTime::currentDateTime().msecsTo(QDateTime::fromString(expiryStr, Qt::ISODate));
            if (msUntilExpiry > 0) {
                m_auth.setupRefreshTimer(msUntilExpiry);
            }

            emit authenticated();
        } else {
            // Token expired, refresh
            m_auth.onRefreshToken();
        }
    }
}

void SpotifyManager::shutdown()
{
    m_auth.clearToken();
    qInfo() << "Spotify Manager shutdown";
}