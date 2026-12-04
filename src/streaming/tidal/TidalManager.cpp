#include "TidalManager.h"
#include <QNetworkRequest>
#include <QNetworkReply>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QUrlQuery>
#include <QDesktopServices>
#include <QTcpServer>
#include <QTcpSocket>
#include <QDebug>

TidalManager& TidalManager::instance()
{
    static TidalManager manager;
    return manager;
}

void TidalManager::initialize()
{
    qInfo() << "Initializing Tidal Manager...";

    QSettings settings;
    m_clientId = settings.value("streaming/tidal/clientId").toString();
    m_clientSecret = settings.value("streaming/tidal/clientSecret").toString();
    m_accessToken = settings.value("streaming/tidal/accessToken").toString();
    m_refreshToken = settings.value("streaming/tidal/refreshToken").toString();
    m_userId = settings.value("streaming/tidal/userId").toString();
    m_countryCode = settings.value("streaming/tidal/countryCode", "US").toString();

    QString expiryStr = settings.value("streaming/tidal/tokenExpiry").toString();
    if (!expiryStr.isEmpty()) {
        m_tokenExpiry = QDateTime::fromString(expiryStr, Qt::ISODate);
    }

    m_networkManager = new QNetworkAccessManager(this);

    if (!m_accessToken.isEmpty() && !m_refreshToken.isEmpty()) {
        if (m_tokenExpiry > QDateTime::currentDateTime().addSecs(60)) {
            // Setup refresh timer
            int msUntilExpiry = QDateTime::currentDateTime().msecsTo(m_tokenExpiry);
            m_refreshTimer = new QTimer(this);
            m_refreshTimer->setSingleShot(true);
            m_refreshTimer->setInterval(msUntilExpiry);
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
    m_accessToken.clear();
    m_refreshToken.clear();
    if (m_refreshTimer) {
        m_refreshTimer->stop();
    }
    qInfo() << "Tidal Manager shutdown";
}

void TidalManager::authenticate()
{
    if (m_clientId.isEmpty() || m_clientSecret.isEmpty()) {
        emit authenticationFailed("Tidal credentials not configured");
        return;
    }

    // Start local server for callback
    QTcpServer* server = new QTcpServer(this);
    connect(server, &QTcpServer::newConnection, this, [this, server]() {
        QTcpSocket* socket = server->nextPendingConnection();
        connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
            QByteArray request = socket->readAll();
            QString requestStr = QString::fromUtf8(request);

            if (requestStr.contains("GET /callback")) {
                int codeStart = requestStr.indexOf("code=");
                if (codeStart != -1) {
                    codeStart += 5;
                    int codeEnd = requestStr.indexOf('&', codeStart);
                    if (codeEnd == -1) codeEnd = requestStr.indexOf(' ', codeStart);
                    QString code = requestStr.mid(codeStart, codeEnd - codeStart);

                    QString response = "HTTP/1.1 200 OK\r\nContent-Type: text/html\r\n\r\n"
                                       "<html><body><h1>Tidal Authentication Successful!</h1>"
                                       "<p>You can close this window.</p></body></html>";
                    socket->write(response.toUtf8());
                    socket->disconnectFromHost();

                    exchangeCodeForToken(code);
                }
            }
        });
    });

    if (!server->listen(QHostAddress::LocalHost, 8889)) {
        emit authenticationFailed("Failed to start local server");
        return;
    }

    // Tidal OAuth2 authorization URL
    QUrl authUrl("https://auth.tidal.com/v1/oauth2/authorize");
    QUrlQuery query;
    query.addQueryItem("client_id", m_clientId);
    query.addQueryItem("response_type", "code");
    query.addQueryItem("redirect_uri", "http://localhost:8889/callback");
    query.addQueryItem("scope", "playback streaming user.read");
    authUrl.setQuery(query);

    QDesktopServices::openUrl(authUrl);
}

void TidalManager::exchangeCodeForToken(const QString& code)
{
    QUrl url("https://auth.tidal.com/v1/oauth2/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
    request.setRawHeader("Authorization", "Basic " + credentials);

    QUrlQuery postData;
    postData.addQueryItem("grant_type", "authorization_code");
    postData.addQueryItem("code", code);
    postData.addQueryItem("redirect_uri", "http://localhost:8889/callback");

    QNetworkReply* reply = m_networkManager->post(request, postData.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            QJsonObject obj = doc.object();

            m_accessToken = obj["access_token"].toString();
            m_refreshToken = obj["refresh_token"].toString();
            m_userId = obj["user_id"].toString();
            int expiresIn = obj["expires_in"].toInt(3600);
            m_tokenExpiry = QDateTime::currentDateTime().addSecs(expiresIn - 60);

            QSettings settings;
            settings.setValue("streaming/tidal/accessToken", m_accessToken);
            settings.setValue("streaming/tidal/refreshToken", m_refreshToken);
            settings.setValue("streaming/tidal/userId", m_userId);
            settings.setValue("streaming/tidal/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));

            if (m_refreshTimer) m_refreshTimer->deleteLater();
            m_refreshTimer = new QTimer(this);
            m_refreshTimer->setSingleShot(true);
            m_refreshTimer->setInterval(expiresIn * 1000 - 60000);
            connect(m_refreshTimer, &QTimer::timeout, this, &TidalManager::refreshToken);
            m_refreshTimer->start();

            emit authenticated();
        } else {
            emit authenticationFailed(reply->readAll());
        }
        reply->deleteLater();
    });
}

void TidalManager::refreshToken()
{
    if (m_refreshToken.isEmpty())
        return;

    QUrl url("https://auth.tidal.com/v1/oauth2/token");
    QNetworkRequest request(url);
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");

    QByteArray credentials = QString("%1:%2").arg(m_clientId, m_clientSecret).toUtf8().toBase64();
    request.setRawHeader("Authorization", "Basic " + credentials);

    QUrlQuery postData;
    postData.addQueryItem("grant_type", "refresh_token");
    postData.addQueryItem("refresh_token", m_refreshToken);

    QNetworkReply* reply = m_networkManager->post(request, postData.toString(QUrl::FullyEncoded).toUtf8());
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            QJsonObject obj = doc.object();

            m_accessToken = obj["access_token"].toString();
            int expiresIn = obj["expires_in"].toInt(3600);
            m_tokenExpiry = QDateTime::currentDateTime().addSecs(expiresIn - 60);

            QSettings settings;
            settings.setValue("streaming/tidal/accessToken", m_accessToken);
            settings.setValue("streaming/tidal/tokenExpiry", m_tokenExpiry.toString(Qt::ISODate));

            if (m_refreshTimer) {
                m_refreshTimer->setInterval(expiresIn * 1000 - 60000);
                m_refreshTimer->start();
            }
        } else {
            qWarning() << "Tidal token refresh failed:" << reply->readAll();
            authenticate(); // Re-authenticate
        }
        reply->deleteLater();
    });
}

void TidalManager::makeAuthenticatedRequest(const QUrl& url, const QByteArray& data, const QString& method)
{
    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());
    request.setRawHeader("X-Tidal-Token", m_accessToken.toUtf8());
    request.setHeader(QNetworkRequest::ContentTypeHeader, "application/json");

    QNetworkReply* reply = nullptr;
    if (method == "POST") {
        reply = m_networkManager->post(request, data);
    } else if (method == "PUT") {
        reply = m_networkManager->put(request, data);
    } else if (method == "DELETE") {
        reply = m_networkManager->deleteResource(request);
    } else {
        reply = m_networkManager->get(request);
    }

    // Caller must connect to finished signal
}

void TidalManager::search(const QString& query, int limit, int offset)
{
    if (!isAuthenticated()) {
        emit errorOccurred("Not authenticated");
        return;
    }

    QUrl url("https://api.tidal.com/v1/search");
    QUrlQuery queryParams;
    queryParams.addQueryItem("query", query);
    queryParams.addQueryItem("limit", QString::number(limit));
    queryParams.addQueryItem("offset", QString::number(offset));
    queryParams.addQueryItem("type", "TRACKS");
    queryParams.addQueryItem("countryCode", m_countryCode);
    url.setQuery(queryParams);

    QNetworkRequest request(url);
    request.setRawHeader("Authorization", "Bearer " + m_accessToken.toUtf8());

    QNetworkReply* reply = m_networkManager->get(request);
    connect(reply, &QNetworkReply::finished, this, [this, reply]() {
        if (reply->error() == QNetworkReply::NoError) {
            QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            QJsonObject obj = doc.object();
            QJsonArray items = obj["items"].toArray();

            QVector<Track> tracks;
            for (const QJsonValue& val : items) {
                QJsonObject trackObj = val.toObject();
                Track track;
                track.id = trackObj["id"].toString();
                track.title = trackObj["title"].toString();
                track.duration = trackObj["duration"].toInt();
                track.explicitContent = trackObj["explicit"].toBool();
                track.audioQuality = trackObj["audioQuality"].toString();

                QJsonObject artistObj = trackObj["artist"].toObject();
                track.artist = artistObj["name"].toString();

                QJsonObject albumObj = trackObj["album"].toObject();
                track.album = albumObj["title"].toString();
                QJsonArray images = albumObj["cover"].toArray();
                if (!images.isEmpty()) {
                    track.albumArtUrl = images.last().toObject()["url"].toString();
                }

                tracks.append(track);
            }

            emit searchResults(tracks);
        } else {
            emit errorOccurred(reply->errorString());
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
            QJsonDocument doc = QJsonDocument::fromJson(reply->readAll());
            QJsonObject trackObj = doc.object();

            Track track;
            track.id = trackObj["id"].toString();
            track.title = trackObj["title"].toString();
            track.duration = trackObj["duration"].toInt();
            track.explicitContent = trackObj["explicit"].toBool();
            track.audioQuality = trackObj["audioQuality"].toString();

            QJsonObject artistObj = trackObj["artist"].toObject();
            track.artist = artistObj["name"].toString();

            QJsonObject albumObj = trackObj["album"].toObject();
            track.album = albumObj["title"].toString();

            emit trackLoaded(track);
        }
        reply->deleteLater();
    });
}

void TidalManager::play(const QString& trackId)
{
    // Tidal playback requires their proprietary player SDK
    // This is a placeholder for integration
    qInfo() << "Tidal playback requested for:" << trackId;
    emit playbackStarted(trackId);
}

void TidalManager::pause()
{
    qInfo() << "Tidal pause requested";
    emit playbackPaused();
}

void TidalManager::stop()
{
    pause();
    emit playbackStopped();
}

void TidalManager::seek(int position)
{
    Q_UNUSED(position);
    qInfo() << "Tidal seek requested";
}

void TidalManager::setVolume(float volume)
{
    Q_UNUSED(volume);
    qInfo() << "Tidal volume change requested";
}