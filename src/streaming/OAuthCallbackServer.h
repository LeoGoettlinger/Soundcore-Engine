#pragma once

#include <QObject>
#include <QTcpServer>
#include <QUrl>

// One-shot OAuth loopback listener. Invalid requests are rejected without
// consuming the pending authorization attempt.
class OAuthCallbackServer : public QObject
{
    Q_OBJECT
public:
    explicit OAuthCallbackServer(QObject* parent = nullptr);
    bool listen(const QUrl& redirectUri, const QString& state, QString* error = nullptr);
    void close();

signals:
    void codeReceived(const QString& code);
    void authorizationFailed(const QString& error);

private:
    QTcpServer m_server;
    QString m_path;
    QString m_state;
};
