#include "OAuthCallbackServer.h"
#include <QHostAddress>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

OAuthCallbackServer::OAuthCallbackServer(QObject* parent) : QObject(parent)
{
    connect(&m_server, &QTcpServer::newConnection, this, [this]() {
        while (m_server.hasPendingConnections()) {
            QTcpSocket* socket = m_server.nextPendingConnection();
            socket->setReadBufferSize(8193);
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            QTimer::singleShot(15000, socket, [socket]() { socket->disconnectFromHost(); });
            connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                if (!m_server.isListening()) return;
                QByteArray request = socket->property("oauthRequest").toByteArray() + socket->readAll();
                socket->setProperty("oauthRequest", request);
                if (request.size() <= 8192 && !request.contains("\r\n\r\n")) return;

                auto respond = [socket](bool accepted) {
                    QByteArray body = accepted
                        ? "Authorization response received. You can return to Soundcore Engine."
                        : "Invalid authorization response.";
                    socket->write(QByteArray(accepted ? "HTTP/1.1 200 OK\r\n" : "HTTP/1.1 400 Bad Request\r\n") +
                                  "Content-Type: text/plain; charset=utf-8\r\nConnection: close\r\nContent-Length: " +
                                  QByteArray::number(body.size()) + "\r\n\r\n" + body);
                    socket->disconnectFromHost();
                };

                const QList<QByteArray> parts = request.left(request.indexOf("\r\n")).split(' ');
                if (request.size() > 8192 || parts.size() != 3 || parts[0] != "GET" ||
                    (parts[2] != "HTTP/1.1" && parts[2] != "HTTP/1.0") ||
                    !parts[1].startsWith('/') || parts[1].startsWith("//")) {
                    respond(false);
                    return;
                }
                const QUrl target = QUrl::fromEncoded(parts[1], QUrl::StrictMode);
                const QUrlQuery query(target);
                const auto states = query.allQueryItemValues("state", QUrl::FullyDecoded);
                const auto codes = query.allQueryItemValues("code", QUrl::FullyDecoded);
                const auto errors = query.allQueryItemValues("error", QUrl::FullyDecoded);
                if (!target.isValid() || target.hasFragment() || target.path() != m_path ||
                    states.size() != 1 || states.first() != m_state ||
                    !((codes.size() == 1 && !codes.first().isEmpty() && errors.isEmpty()) ||
                      (errors.size() == 1 && !errors.first().isEmpty() && codes.isEmpty()))) {
                    respond(false);
                    return;
                }
                respond(true);
                m_server.close();
                if (!codes.isEmpty()) emit codeReceived(codes.first());
                else emit authorizationFailed(errors.first());
            });
        }
    });
}

bool OAuthCallbackServer::listen(const QUrl& redirectUri, const QString& state, QString* error)
{
    const QString host = redirectUri.host().toLower();
    const int port = redirectUri.port(-1);
    if (!redirectUri.isValid() || redirectUri.scheme() != "http" ||
        (host != "127.0.0.1" && host != "localhost") || port < 1 || port > 65535 ||
        !redirectUri.userInfo().isEmpty() || redirectUri.hasQuery() || redirectUri.hasFragment() || state.isEmpty()) {
        if (error) *error = "OAuth redirect URI must be an HTTP loopback URL with an explicit port and no query or fragment.";
        return false;
    }
    m_path = redirectUri.path().isEmpty() ? QStringLiteral("/") : redirectUri.path();
    m_state = state;
    if (!m_server.listen(QHostAddress::LocalHost, static_cast<quint16>(port))) {
        if (error) *error = m_server.errorString();
        return false;
    }
    return true;
}

void OAuthCallbackServer::close()
{
    m_server.close();
    m_state.clear();
}
