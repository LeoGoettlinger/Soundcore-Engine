#include "TidalManager.h"
#include "streaming/OAuthCallbackServer.h"
#include "core/settings/SettingsManager.h"
#include "streaming/spotify/SpotifyManager.h" // for PKCE helpers
#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStandardPaths>
#include <QTemporaryFile>
#include <QUrlQuery>
#include <QDebug>

TidalManager& TidalManager::instance()
{
    static TidalManager manager;
    return manager;
}

TidalManager::~TidalManager()
{
    stopLocalServer();
}

void TidalManager::reloadCredentials()
{
    auto& sm = SettingsManager::instance();
    m_clientId = sm.tidalClientId().trimmed();
    m_clientSecret = sm.tidalClientSecret().trimmed();
    QString savedRedirect = sm.value("streaming/tidal/redirectUri").toString().trimmed();
    if (!savedRedirect.isEmpty()) {
        m_redirectUri = savedRedirect;
    }
    m_countryCode = sm.value("streaming/tidal/countryCode", "US").toString();
}

void TidalManager::initialize()
{
    qInfo() << "Initializing Tidal Manager...";

    reloadCredentials();
    auto& sm = SettingsManager::instance();
    m_accessToken = sm.value("streaming/tidal/accessToken").toString();
    m_refreshToken = sm.value("streaming/tidal/refreshToken").toString();
    m_userId = sm.value("streaming/tidal/userId").toString();

    QString expiryStr = sm.value("streaming/tidal/tokenExpiry").toString();
    if (!expiryStr.isEmpty()) {
        m_tokenExpiry = QDateTime::fromString(expiryStr, Qt::ISODate);
    }

    if (!m_networkManager) {
        m_networkManager = new QNetworkAccessManager(this);
    }

    if (!m_accessToken.isEmpty() && !m_refreshToken.isEmpty()) {
        if (m_tokenExpiry.isValid() && m_tokenExpiry > QDateTime::currentDateTime().addSecs(60)) {
            int msUntilExpiry = static_cast<int>(QDateTime::currentDateTime().msecsTo(m_tokenExpiry));
            if (m_refreshTimer) m_refreshTimer->deleteLater();
            m_refreshTimer = new QTimer(this);
            m_refreshTimer->setSingleShot(true);
            m_refreshTimer->setInterval(std::max(5000, msUntilExpiry));
            connect(m_refreshTimer, &QTimer::timeout, this, &TidalManager::refreshToken);
            m_refreshTimer->start();

            emit authenticated();
        } else {
            refreshToken();
        }
    }
}

void TidalManager::shutdown()
{
    ++m_authGeneration;
    stopLocalServer();
    if (m_refreshTimer) {
        m_refreshTimer->stop();
    }
    qInfo() << "Tidal Manager shutdown";
}

void TidalManager::logout()
{
    ++m_authGeneration;
    m_accessToken.clear();
    m_refreshToken.clear();
    m_userId.clear();
    m_tokenExpiry = QDateTime();

    auto& sm = SettingsManager::instance();
    sm.setValue("streaming/tidal/accessToken", "");
    sm.setValue("streaming/tidal/refreshToken", "");
    sm.setValue("streaming/tidal/userId", "");
    sm.setValue("streaming/tidal/tokenExpiry", "");
    sm.save();

    if (m_refreshTimer) m_refreshTimer->stop();
    stopLocalServer();
    emit loggedOut();
}

void TidalManager::stopLocalServer()
{
    if (m_localServer) {
        m_localServer->close();
        m_localServer->deleteLater();
        m_localServer = nullptr;
    }
}

void TidalManager::authenticate()
{
    ++m_authGeneration;
    stopLocalServer();
    if (m_refreshTimer) m_refreshTimer->stop();
    reloadCredentials();
    if (m_clientId.isEmpty()) {
        emit authenticationFailed("Tidal Client ID not configured. Enter your Tidal Client ID in Settings -> Streaming.");
        return;
    }

    if (!m_networkManager) {
        m_networkManager = new QNetworkAccessManager(this);
    }

    m_codeVerifier = SpotifyAuth::generateCodeVerifier();
    m_oauthState = SpotifyAuth::generateCodeVerifier();
    m_localServer = new OAuthCallbackServer(this);
    connect(m_localServer, &OAuthCallbackServer::codeReceived, this, [this](const QString& code) {
        stopLocalServer();
        exchangeCodeForToken(code);
    });
    connect(m_localServer, &OAuthCallbackServer::authorizationFailed, this, [this](const QString& error) {
        stopLocalServer();
        emit authenticationFailed(error);
    });
    QString error;
    if (!m_localServer->listen(QUrl(m_redirectUri), m_oauthState, &error)) {
        stopLocalServer();
        emit authenticationFailed("Could not start Tidal OAuth callback: " + error);
        return;
    }

    QUrl authUrl("https://login.tidal.com/authorize");
    QUrlQuery query;
    query.addQueryItem("client_id", m_clientId);
    query.addQueryItem("response_type", "code");
    query.addQueryItem("redirect_uri", m_redirectUri);
    query.addQueryItem("state", m_oauthState);
    query.addQueryItem("code_challenge_method", "S256");
    query.addQueryItem("code_challenge", SpotifyAuth::generateCodeChallenge(m_codeVerifier));
    query.addQueryItem("scope", "user.read playback");
    authUrl.setQuery(query);

    qInfo() << "Opening Tidal authorization page";
    QDesktopServices::openUrl(authUrl);
}

void TidalManager::exchangeCodeForToken(const QString& code)
{
    QUrl url("https://auth.tidal.com/v1/oauth2/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    if (!m_clientSecret.isEmpty()) {
        QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
        request.setRawHeader("Authorization", "Basic " + credentials);
    }

    QUrlQuery postData;
    postData.addQueryItem("grant_type", "authorization_code");
    postData.addQueryItem("client_id", m_clientId);
    postData.addQueryItem("code", code);
    postData.addQueryItem("redirect_uri", m_redirectUri);
    if (!m_codeVerifier.isEmpty()) {
        postData.addQueryItem("code_verifier", m_codeVerifier);
    }

    QNetworkReply* reply = m_networkManager->post(request, postData.toString(QUrl::FullyEncoded).toUtf8());
    const quint64 generation = m_authGeneration;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() {
        if (generation != m_authGeneration) { reply->deleteLater(); return; }
        QByteArray body = reply->readAll();
        if (reply->error() == QNetworkReply::NoError) {
            QJsonDocument doc = QJsonDocument::fromJson(body);
            QJsonObject obj = doc.object();

            m_accessToken = obj["access_token"].toString();
            if (!obj["refresh_token"].toString().isEmpty()) {
                m_refreshToken = obj["refresh_token"].toString();
            }
            m_userId = obj["user_id"].toVariant().toString();
            int expiresIn = obj["expires_in"].toInt(3600);
            m_tokenExpiry = QDateTime::currentDateTime().addSecs(std::max(60, expiresIn - 60));

            auto& sm = SettingsManager::instance();
            sm.setValue("streaming/tidal/accessToken", m_accessToken);
            sm.setValue("streaming/tidal/refreshToken", m_refreshToken);
            sm.setValue("streaming/tidal/userId", m_userId);
            sm.setValue("streaming/tidal/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));
            sm.save();

            if (m_refreshTimer) m_refreshTimer->deleteLater();
            m_refreshTimer = new QTimer(this);
            m_refreshTimer->setSingleShot(true);
            m_refreshTimer->setInterval(std::max(30000, (expiresIn - 60) * 1000));
            connect(m_refreshTimer, &QTimer::timeout, this, &TidalManager::refreshToken);
            m_refreshTimer->start();

            emit authenticated();
        } else {
            emit authenticationFailed(QString::fromUtf8(body));
        }
        reply->deleteLater();
    });
}

void TidalManager::refreshToken()
{
    reloadCredentials();
    if (m_refreshToken.isEmpty() || m_clientId.isEmpty())
        return;

    if (!m_networkManager) {
        m_networkManager = new QNetworkAccessManager(this);
    }

    QUrl url("https://auth.tidal.com/v1/oauth2/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    if (!m_clientSecret.isEmpty()) {
        QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
        request.setRawHeader("Authorization", "Basic " + credentials);
    }

    QUrlQuery postData;
    postData.addQueryItem("grant_type", "refresh_token");
    postData.addQueryItem("refresh_token", m_refreshToken);
    postData.addQueryItem("client_id", m_clientId);

    QNetworkReply* reply = m_networkManager->post(request, postData.toString(QUrl::FullyEncoded).toUtf8());
    const quint64 generation = m_authGeneration;
    connect(reply, &QNetworkReply::finished, this, [this, reply, generation]() {
        if (generation != m_authGeneration) { reply->deleteLater(); return; }
        if (reply->error() == QNetworkReply::NoError) {
            QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            QJsonObject obj = doc.object();

            m_accessToken = obj["access_token"].toString();
            int expiresIn = obj["expires_in"].toInt(3600);
            m_tokenExpiry = QDateTime::currentDateTime().addSecs(std::max(60, expiresIn - 60));

            auto& sm = SettingsManager::instance();
            sm.setValue("streaming/tidal/accessToken", m_accessToken);
            sm.setValue("streaming/tidal/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));
            sm.save();

            if (m_refreshTimer) {
                m_refreshTimer->setInterval(std::max(30000, (expiresIn - 60) * 1000));
                m_refreshTimer->start();
            }
        } else {
            qWarning() << "Tidal token refresh failed:" << reply->readAll();
            emit authenticationFailed("Tidal session expired; please log in again.");
        }
        reply->deleteLater();
    });
}

QVector<TidalManager::Track> TidalManager::parseSearchResponse(const QByteArray& json)
{
    QJsonDocument doc = QJsonDocument::fromJson(json);
    QJsonObject obj = doc.object();

    QJsonArray items;
    if (obj.contains("tracks") && obj["tracks"].isObject()) {
        items = obj["tracks"].toObject()["items"].toArray();
    } else {
        items = obj["items"].toArray();
    }

    QVector<Track> tracks;
    tracks.reserve(items.size());

    for (const QJsonValue& val : items) {
        QJsonObject trackObj = val.toObject();
        // Handle both direct v1 track objects and JSON:API resource wrappers
        QJsonObject attrs = trackObj.contains("attributes") ? trackObj["attributes"].toObject() : trackObj;

        Track track;
        track.id = trackObj["id"].toVariant().toString();
        track.title = attrs["title"].toString();
        track.duration = attrs["duration"].toInt();
        track.explicitContent = attrs["explicit"].toBool();
        track.audioQuality = attrs["audioQuality"].toString();

        if (attrs.contains("artist")) {
            track.artist = attrs["artist"].toObject()["name"].toString();
        } else if (attrs.contains("artists")) {
            QStringList names;
            for (const auto& av : attrs["artists"].toArray()) {
                names << av.toObject()["name"].toString();
            }
            track.artist = names.join(", ");
        }

        if (attrs.contains("album")) {
            QJsonObject albumObj = attrs["album"].toObject();
            track.album = albumObj["title"].toString();
            if (albumObj["cover"].isString()) {
                QString uuid = albumObj["cover"].toString();
                uuid.replace('-', '/');
                track.albumArtUrl = QString("https://resources.tidal.com/images/%1/320x320.jpg").arg(uuid);
            } else if (albumObj["cover"].isArray()) {
                QJsonArray images = albumObj["cover"].toArray();
                if (!images.isEmpty()) track.albumArtUrl = images.last().toObject()["url"].toString();
            }
        }

        tracks.append(track);
    }

    return tracks;
}

void TidalManager::search(const QString& query, int limit, int offset)
{
    if (!isAuthenticated()) {
        emit errorOccurred("Not authenticated with Tidal");
        return;
    }

    QUrl url("https://api.tidal.com/v1/search/tracks");
    QUrlQuery queryParams;
    queryParams.addQueryItem("query", query);
    queryParams.addQueryItem("limit", QString::number(limit));
    queryParams.addQueryItem("offset", QString::number(offset));
    queryParams.addQueryItem("countryCode", m_countryCode);
    url.setQuery(queryParams);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QVector<Track> tracks = parseSearchResponse(reply->readAll());
            emit searchResults(tracks);
        } else {
            emit errorOccurred(reply->errorString() + ": " + QString::fromUtf8(reply->readAll()));
        }
        reply->deleteLater();
    });
}

void TidalManager::getTrack(const QString& trackId)
{
    if (!isAuthenticated()) return;

    QUrl url(QString("https://api.tidal.com/v1/tracks/%1").arg(trackId));
    QUrlQuery query;
    query.addQueryItem("countryCode", m_countryCode);
    url.setQuery(query);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonObject trackObj = QJsonDocument::fromJson(reply->readAll()).object();

            Track track;
            track.id = trackObj["id"].toVariant().toString();
            track.title = trackObj["title"].toString();
            track.duration = trackObj["duration"].toInt();
            track.explicitContent = trackObj["explicit"].toBool();
            track.audioQuality = trackObj["audioQuality"].toString();
            track.artist = trackObj["artist"].toObject()["name"].toString();
            track.album = trackObj["album"].toObject()["title"].toString();

            emit trackLoaded(track);
        } else {
            emit errorOccurred(reply->errorString());
        }
        reply->deleteLater();
    });
}

void TidalManager::play(const QString& trackId, const QString& title, const QString& requestId)
{
    if (!isAuthenticated()) {
        emit errorOccurred("Not authenticated with Tidal");
        emit streamFailed(requestId);
        return;
    }

    QUrl url(QString("https://api.tidal.com/v1/tracks/%1/playbackinfopostpaywall").arg(trackId));
    QUrlQuery q;
    q.addQueryItem("audioquality", "HIGH");
    q.addQueryItem("playbackmode", "STREAM");
    q.addQueryItem("assetpresentation", "FULL");
    q.addQueryItem("countryCode", m_countryCode);
    url.setQuery(q);

    QNetworkRequest req(url);
    req.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(req);
    connect(reply, &QNetworkReply::finished, this, [this, reply, title, requestId]() {
        if (reply->error() != QNetworkReply::NoError) {
            emit errorOccurred("Tidal stream lookup failed: " + reply->errorString());
            emit streamFailed(requestId);
            reply->deleteLater();
            return;
        }
        QJsonObject obj = QJsonDocument::fromJson(reply->readAll()).object();
        QString manifestB64 = obj["manifest"].toString();
        QJsonObject manifest = QJsonDocument::fromJson(QByteArray::fromBase64(manifestB64.toUtf8())).object();
        QJsonArray urls = manifest["urls"].toArray();
        if (urls.isEmpty()) {
            emit errorOccurred("No playable stream URL returned by Tidal for this track.");
            emit streamFailed(requestId);
            reply->deleteLater();
            return;
        }
        QString streamUrl = urls.first().toString();
        QNetworkReply* dlReply = m_networkManager->get(QNetworkRequest(QUrl(streamUrl)));
        connect(dlReply, &QNetworkReply::finished, this, [this, dlReply, title, requestId]() {
            QString error;
            if (dlReply->error() != QNetworkReply::NoError) {
                error = "Tidal audio download failed: " + dlReply->errorString();
            } else {
                QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation) + "/soundcore_cache";
                QDir().mkpath(cacheDir);
                QTemporaryFile file(cacheDir + "/tidal_XXXXXX.m4a");
                QByteArray data = dlReply->readAll();
                if (!file.open() || file.write(data) != data.size() || !file.flush()) {
                    error = "Unable to save Tidal audio: " + file.errorString();
                } else {
                    QString path = file.fileName();
                    file.setAutoRemove(false);
                    file.close();
                    // This only makes a file available. Playback begins later
                    // when a caller successfully loads it into a deck.
                    emit streamReady(path, title, requestId);
                }
            }
            if (!error.isEmpty()) {
                emit errorOccurred(error);
                emit streamFailed(requestId);
            }
            dlReply->deleteLater();
        });
        reply->deleteLater();
    });
}

void TidalManager::pause()
{
    emit errorOccurred(tr("Tidal playback is controlled by the deck, not the Tidal service."));
}

void TidalManager::stop()
{
    emit errorOccurred(tr("Tidal playback is controlled by the deck, not the Tidal service."));
}

void TidalManager::seek(int position)
{
    Q_UNUSED(position);
    emit errorOccurred(tr("Tidal playback is controlled by the deck, not the Tidal service."));
}

void TidalManager::setVolume(float volume)
{
    Q_UNUSED(volume);
    emit errorOccurred(tr("Tidal playback is controlled by the deck, not the Tidal service."));
}
