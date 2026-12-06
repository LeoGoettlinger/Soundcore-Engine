#include "SpotifyManager.h"
#include "core/settings/SettingsManager.h"
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>
#include <QDebug>

// SpotifyAuth implementation
SpotifyAuth::SpotifyAuth(QObject* parent)
    : QObject(parent), m_networkManager(new QNetworkAccessManager(this))
{
    reloadCredentials();
}

SpotifyAuth::~SpotifyAuth()
{
    stopLocalServer();
}

void SpotifyAuth::reloadCredentials()
{
    auto& sm = SettingsManager::instance();
    m_clientId = sm.spotifyClientId().trimmed();
    m_clientSecret = sm.spotifyClientSecret().trimmed();
    QString savedRedirect = sm.value("streaming/spotify/redirectUri").toString().trimmed();
    if (!savedRedirect.isEmpty()) {
        m_redirectUri = savedRedirect;
    }
}

QString SpotifyAuth::generateCodeVerifier()
{
    static const char charset[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    QString verifier;
    verifier.reserve(64);
    for (int i = 0; i < 64; ++i) {
        quint32 idx = QRandomGenerator::global()->bounded(static_cast<quint32>(sizeof(charset) - 1));
        verifier.append(QLatin1Char(charset[idx]));
    }
    return verifier;
}

QString SpotifyAuth::generateCodeChallenge(const QString& verifier)
{
    QByteArray digest = QCryptographicHash::hash(verifier.toUtf8(), QCryptographicHash::Sha256);
    return QString::fromLatin1(digest.toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals));
}

void SpotifyAuth::authenticate()
{
    reloadCredentials();
    if (m_clientId.isEmpty()) {
        emit authenticationFailed("Spotify Client ID not configured. Enter your Spotify Client ID in Settings -> Streaming.");
        return;
    }

    stopLocalServer();
    startLocalServer();
    if (!m_localServer || !m_localServer->isListening()) {
        emit authenticationFailed("Failed to start local OAuth callback server on port 8888.");
        return;
    }

    m_codeVerifier = generateCodeVerifier();
    m_oauthState = generateCodeVerifier().left(16);

    QUrl authUrl("https://accounts.spotify.com/authorize");
    QUrlQuery query;
    query.addQueryItem("client_id", m_clientId);
    query.addQueryItem("response_type", "code");
    query.addQueryItem("redirect_uri", m_redirectUri);
    query.addQueryItem("state", m_oauthState);
    query.addQueryItem("code_challenge_method", "S256");
    query.addQueryItem("code_challenge", generateCodeChallenge(m_codeVerifier));
    query.addQueryItem("scope", "user-read-playback-state user-modify-playback-state user-read-currently-playing streaming playlist-read-private playlist-read-collaborative");
    query.addQueryItem("show_dialog", "true");
    authUrl.setQuery(query);

    qInfo() << "Opening Spotify PKCE auth URL:" << authUrl.toString();
    QDesktopServices::openUrl(authUrl);
}

void SpotifyAuth::stopLocalServer()
{
    if (m_localServer) {
        m_localServer->close();
        m_localServer->deleteLater();
        m_localServer = nullptr;
    }
}

void SpotifyAuth::startLocalServer()
{
    m_localServer = new QTcpServer(this);
    connect(m_localServer, &QTcpServer::newConnection, this, [this]() {
        QTcpSocket* socket = m_localServer->nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
            QString requestStr = QString::fromUtf8(socket->readAll());
            int firstLineEnd = requestStr.indexOf("\r\n");
            QString firstLine = (firstLineEnd != -1) ? requestStr.left(firstLineEnd) : requestStr;
            QStringList parts = firstLine.split(' ');
            if (parts.size() >= 2 && parts[1].startsWith("/callback")) {
                QUrl reqUrl("http://127.0.0.1" + parts[1]);
                QUrlQuery q(reqUrl.query());
                QString code = q.queryItemValue("code");
                QString error = q.queryItemValue("error");

                QString html;
                if (!code.isEmpty()) {
                    html = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n"
                           "<html><body style='font-family:sans-serif;text-align:center;padding:40px;'>"
                           "<h1>Spotify Authentication Successful</h1>"
                           "<p>You can close this browser tab and return to Soundcore Engine.</p></body></html>";
                } else {
                    html = "HTTP/1.1 400 Bad Request\r\nContent-Type: text/html\r\nConnection: close\r\n\r\n"
                           "<html><body><h1>Authentication Failed</h1><p>" + error.toHtmlEscaped() + "</p></body></html>";
                }
                socket->write(html.toUtf8());
                socket->flush();
                socket->disconnectFromHost();

                stopLocalServer();
                if (!code.isEmpty()) {
                    exchangeCodeForToken(code);
                } else {
                    emit authenticationFailed(error.isEmpty() ? "Authorization cancelled" : error);
                }
            }
        });
    });

    QUrl rUrl(m_redirectUri);
    quint16 port = static_cast<quint16>(rUrl.port(8888));
    if (!m_localServer->listen(QHostAddress::LocalHost, port)) {
        qWarning() << "Failed to start Spotify auth server on port" << port << ":" << m_localServer->errorString();
    }
}

void SpotifyAuth::exchangeCodeForToken(const QString& code)
{
    QUrl url("https://accounts.spotify.com/api/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    QUrlQuery query;
    query.addQueryItem("grant_type", "authorization_code");
    query.addQueryItem("code", code);
    query.addQueryItem("redirect_uri", m_redirectUri);
    query.addQueryItem("client_id", m_clientId);
    if (!m_codeVerifier.isEmpty()) {
        query.addQueryItem("code_verifier", m_codeVerifier);
    }
    if (!m_clientSecret.isEmpty()) {
        QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
        request.setRawHeader("Authorization", "Basic " + credentials);
    }

    QNetworkReply* reply = m_networkManager->post(request, query.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        onTokenResponse(reply);
    });
}

void SpotifyAuth::onTokenResponse(QNetworkReply* reply)
{
    QByteArray body = reply->readAll();
    if (reply->error() != QNetworkReply::NoError) {
        qWarning() << "Spotify token exchange failed:" << body;
        emit authenticationFailed("Token exchange failed: " + QString::fromUtf8(body));
        reply->deleteLater();
        return;
    }

    QJsonDocument doc = QJsonDocument::fromJson(body);
    QJsonObject obj = doc.object();

    m_accessToken = obj["access_token"].toString();
    if (!obj["refresh_token"].toString().isEmpty()) {
        m_refreshToken = obj["refresh_token"].toString();
    }
    int expiresIn = obj["expires_in"].toInt(3600);
    m_tokenExpiry = QDateTime::currentDateTime().addSecs(std::max(60, expiresIn - 60));

    auto& sm = SettingsManager::instance();
    sm.setValue("streaming/spotify/accessToken", m_accessToken);
    sm.setValue("streaming/spotify/refreshToken", m_refreshToken);
    sm.setValue("streaming/spotify/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));
    sm.save();

    setupRefreshTimer(std::max(30000, (expiresIn - 60) * 1000));
    stopLocalServer();

    qInfo() << "Spotify authentication successful";
    emit authenticated();
    reply->deleteLater();
}

void SpotifyAuth::onRefreshToken()
{
    reloadCredentials();
    if (m_refreshToken.isEmpty() || m_clientId.isEmpty())
        return;

    QUrl url("https://accounts.spotify.com/api/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    if (!m_clientSecret.isEmpty()) {
        QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
        request.setRawHeader("Authorization", "Basic " + credentials);
    }

    QUrlQuery query;
    query.addQueryItem("grant_type", "refresh_token");
    query.addQueryItem("refresh_token", m_refreshToken);
    query.addQueryItem("client_id", m_clientId);

    QNetworkReply* reply = m_networkManager->post(request, query.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            QJsonObject obj = doc.object();

            m_accessToken = obj["access_token"].toString();
            if (!obj["refresh_token"].toString().isEmpty()) {
                m_refreshToken = obj["refresh_token"].toString();
            }
            int expiresIn = obj["expires_in"].toInt(3600);
            m_tokenExpiry = QDateTime::currentDateTime().addSecs(std::max(60, expiresIn - 60));

            auto& sm = SettingsManager::instance();
            sm.setValue("streaming/spotify/accessToken", m_accessToken);
            sm.setValue("streaming/spotify/refreshToken", m_refreshToken);
            sm.setValue("streaming/spotify/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));
            sm.save();

            setupRefreshTimer(std::max(30000, (expiresIn - 60) * 1000));
            emit tokenRefreshed();
        } else {
            QString err = QString::fromUtf8(reply->readAll());
            qWarning() << "Spotify token refresh failed:" << err;
            emit authenticationFailed("Session expired; please log in again.");
        }
        reply->deleteLater();
    });
}

void SpotifyAuth::clearToken()
{
    m_accessToken.clear();
    m_refreshToken.clear();
    m_tokenExpiry = QDateTime();

    auto& sm = SettingsManager::instance();
    sm.setValue("streaming/spotify/accessToken", "");
    sm.setValue("streaming/spotify/refreshToken", "");
    sm.setValue("streaming/spotify/tokenExpiry", "");
    sm.save();

    if (m_refreshTimer) {
        m_refreshTimer->stop();
    }
    stopLocalServer();
    emit loggedOut();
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
    m_refreshTimer->setInterval(std::max(5000, msUntilExpiry));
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
        emit errorOccurred("Not authenticated with Spotify");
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

QVector<SpotifySearch::Track> SpotifySearch::parseSearchResponse(const QByteArray& json)
{
    QJsonDocument doc = QJsonDocument::fromJson(json);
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
        track.previewUrl = trackObj["preview_url"].toString();
        track.durationMs = trackObj["duration_ms"].toInt();
        track.popularity = trackObj["popularity"].toInt();

        QJsonArray artists = trackObj["artists"].toArray();
        QStringList artistNames;
        for (const QJsonValue& av : artists) {
            artistNames << av.toObject()["name"].toString();
        }
        track.artist = artistNames.join(", ");

        QJsonObject albumObj = trackObj["album"].toObject();
        track.album = albumObj["name"].toString();
        QJsonArray images = albumObj["images"].toArray();
        if (!images.isEmpty()) {
            track.albumArtUrl = images.last().toObject()["url"].toString();
        }

        tracks.append(track);
    }

    return tracks;
}

void SpotifySearch::onSearchResponse(QNetworkReply* reply)
{
    if (reply->error() != QNetworkReply::NoError) {
        emit errorOccurred(reply->errorString() + ": " + QString::fromUtf8(reply->readAll()));
        reply->deleteLater();
        return;
    }

    QVector<Track> tracks = parseSearchResponse(reply->readAll());
    emit searchResults(tracks);
    reply->deleteLater();
}

void SpotifySearch::getTrack(const QString& trackId)
{
    if (!SpotifyManager::instance().auth()->isAuthenticated()) {
        emit errorOccurred("Not authenticated with Spotify");
        return;
    }
    m_accessToken = SpotifyManager::instance().auth()->accessToken();
    QUrl url(QString("https://api.spotify.com/v1/tracks/%1").arg(trackId));
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonObject trackObj = QJsonDocument::fromJson(reply->readAll()).object();
            Track track;
            track.id = trackObj["id"].toString();
            track.name = trackObj["name"].toString();
            track.uri = trackObj["uri"].toString();
            track.previewUrl = trackObj["preview_url"].toString();
            track.durationMs = trackObj["duration_ms"].toInt();
            track.popularity = trackObj["popularity"].toInt();
            QJsonArray artists = trackObj["artists"].toArray();
            if (!artists.isEmpty()) track.artist = artists.first().toObject()["name"].toString();
            QJsonObject albumObj = trackObj["album"].toObject();
            track.album = albumObj["name"].toString();
            emit trackLoaded(track);
        } else {
            emit errorOccurred(reply->errorString());
        }
        reply->deleteLater();
    });
}

void SpotifySearch::getUserPlaylists(int limit)
{
    if (!SpotifyManager::instance().auth()->isAuthenticated()) {
        emit errorOccurred("Not authenticated with Spotify");
        return;
    }
    m_accessToken = SpotifyManager::instance().auth()->accessToken();
    QUrl url(QString("https://api.spotify.com/v1/me/playlists?limit=%1").arg(limit));
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonArray items = QJsonDocument::fromJson(reply->readAll()).object()["items"].toArray();
            QVector<QPair<QString, QString>> list;
            for (const auto& v : items) {
                QJsonObject o = v.toObject();
                list.append({o["id"].toString(), o["name"].toString()});
            }
            emit playlistsLoaded(list);
        }
        reply->deleteLater();
    });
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

void SpotifyPlayback::fetchDevices()
{
    if (m_accessToken.isEmpty()) {
        emit errorOccurred("No Spotify access token");
        return;
    }

    QUrl url("https://api.spotify.com/v1/me/player/devices");
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonArray arr = QJsonDocument::fromJson(reply->readAll()).object()["devices"].toArray();
            m_devices.clear();
            for (const auto& v : arr) {
                QJsonObject o = v.toObject();
                Device d;
                d.id = o["id"].toString();
                d.name = o["name"].toString();
                d.type = o["type"].toString();
                d.isActive = o["is_active"].toBool();
                m_devices.append(d);
                if (d.isActive || m_deviceId.isEmpty()) {
                    m_deviceId = d.id;
                }
            }
            emit devicesUpdated(m_devices);
        } else {
            emit errorOccurred(reply->errorString());
        }
        reply->deleteLater();
    });
}

void SpotifyPlayback::play(const QString& trackUri)
{
    if (m_accessToken.isEmpty()) {
        emit errorOccurred("No Spotify access token");
        return;
    }

    QUrl url("https://api.spotify.com/v1/me/player/play");
    if (!m_deviceId.isEmpty()) {
        QUrlQuery q;
        q.addQueryItem("device_id", m_deviceId);
        url.setQuery(q);
    }

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QByteArray payload;
    if (!trackUri.isEmpty()) {
        QJsonObject body;
        body["uris"] = QJsonArray::fromStringList({trackUri});
        payload = QJsonDocument(body).toJson();
    }

    QNetworkReply* reply = m_networkManager->put(request, payload);
    connect(reply, &QNetworkReply::finished, this, [this, reply, trackUri]() {
        if (reply->error() == QNetworkReply::NoError) {
            emit playbackStarted(trackUri);
        } else {
            QString err = QString::fromUtf8(reply->readAll());
            if (err.contains("NO_ACTIVE_DEVICE")) {
                emit errorOccurred("No active Spotify Connect device found. Open Spotify on this computer/phone or pick a device.");
            } else {
                emit errorOccurred(err.isEmpty() ? reply->errorString() : err);
            }
        }
        reply->deleteLater();
    });
}

void SpotifyPlayback::playPreviewUrl(const QString& previewUrl, const QString& title, const QString& requestId)
{
    if (previewUrl.isEmpty()) {
        emit errorOccurred("This Spotify track does not provide a 30s preview URL. Use Spotify Connect playback.");
        emit previewDownloadFailed(requestId);
        return;
    }
    QNetworkRequest req{QUrl(previewUrl)};
    QNetworkReply* reply = m_networkManager->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, title, requestId]() {
        QString error;
        if (reply->error() != QNetworkReply::NoError) {
            error = "Preview download failed: " + reply->errorString();
        } else {
            QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/soundcore_cache";
            QDir().mkpath(cacheDir);
            QTemporaryFile file(cacheDir + "/spotify_preview_XXXXXX.mp3");
            QByteArray data = reply->readAll();
            if (!file.open() || file.write(data) != data.size() || !file.flush()) {
                error = "Unable to save Spotify preview: " + file.errorString();
            } else {
                QString path = file.fileName();
                file.setAutoRemove(false);
                file.close();
                emit previewDownloaded(path, title, requestId);
            }
        }
        if (!error.isEmpty()) {
            emit errorOccurred(error);
            emit previewDownloadFailed(requestId);
        }
        reply->deleteLater();
    });
}

void SpotifyPlayback::pause()
{
    if (m_accessToken.isEmpty()) return;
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
    play("");
}

void SpotifyPlayback::stop()
{
    pause();
    emit playbackStopped();
}

void SpotifyPlayback::seek(int positionMs)
{
    if (m_accessToken.isEmpty()) return;
    QUrl url("https://api.spotify.com/v1/me/player/seek");
    QUrlQuery query;
    query.addQueryItem("position_ms", QString::number(positionMs));
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->put(request, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [reply]() {
        reply->deleteLater();
    });
}

void SpotifyPlayback::setVolume(float volume)
{
    if (m_accessToken.isEmpty()) return;
    volume = qBound(0.0f, volume, 1.0f);
    int volumePercent = static_cast<int>(volume * 100);

    QUrl url("https://api.spotify.com/v1/me/player/volume");
    QUrlQuery query;
    query.addQueryItem("volume_percent", QString::number(volumePercent));
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->put(request, QByteArray());
    connect(reply, &QNetworkReply::finished, this, [reply]() {
        reply->deleteLater();
    });
}

// SpotifyManager implementation
SpotifyManager& SpotifyManager::instance()
{
    static SpotifyManager manager;
    return manager;
}

SpotifyManager::SpotifyManager()
{
    connect(&m_auth, &SpotifyAuth::authenticated, this, [this]() {
        m_playback.setAccessToken(m_auth.accessToken());
        m_playback.fetchDevices();
        emit authenticated();
    });
    connect(&m_auth, &SpotifyAuth::tokenRefreshed, this, [this]() {
        m_playback.setAccessToken(m_auth.accessToken());
    });
    connect(&m_auth, &SpotifyAuth::authenticationFailed, this, &SpotifyManager::authenticationFailed);
    connect(&m_auth, &SpotifyAuth::loggedOut, this, [this]() {
        m_playback.setAccessToken(QString());
    });
}

void SpotifyManager::initialize()
{
    qInfo() << "Initializing Spotify Manager...";

    auto& sm = SettingsManager::instance();
    QString accessToken = sm.value("streaming/spotify/accessToken").toString();
    QString refreshToken = sm.value("streaming/spotify/refreshToken").toString();
    QString expiryStr = sm.value("streaming/spotify/tokenExpiry").toString();

    if (!accessToken.isEmpty() && !refreshToken.isEmpty()) {
        QDateTime expiry = QDateTime::fromString(expiryStr, Qt::ISODate);
        m_auth.setTokens(accessToken, refreshToken, expiry);
        m_playback.setAccessToken(accessToken);

        if (expiry.isValid() && expiry > QDateTime::currentDateTime().addSecs(60)) {
            int msUntilExpiry = static_cast<int>(QDateTime::currentDateTime().msecsTo(expiry));
            m_auth.setupRefreshTimer(msUntilExpiry);
            emit authenticated();
        } else {
            m_auth.onRefreshToken();
        }
    }
}

void SpotifyManager::shutdown()
{
    // Do NOT clear persisted tokens on app exit; just stop timers/server
    qInfo() << "Spotify Manager shutdown";
}
