#pragma once

#include <QDateTime>
#include <QObject>

#include <functional>

class QNetworkAccessManager;
class QTcpServer;
class QTcpSocket;

// Google sign-in for a desktop app: the browser opens Google's consent page, which comes back to
// a one-off port on 127.0.0.1 (PKCE, with the client's secret, which Google issues to desktop
// clients too and wants at every token request). Read-only YouTube access; the refresh token
// stays in the system's secret store, the client secret too.
class GoogleAuth : public QObject
{
    Q_OBJECT

public:
    GoogleAuth(QNetworkAccessManager *nam, QObject *parent = nullptr);

    QString clientId() const { return m_clientId; }
    QString clientSecret() const { return m_clientSecret; }
    bool hasClient() const { return !m_clientId.isEmpty() && !m_clientSecret.isEmpty(); }
    // Another client signs out of the old one first.
    void setClient(const QString &id, const QString &secret);
    bool isConnected() const { return !m_refreshToken.isEmpty(); }

    void login();
    void logout();

    void withToken(std::function<void(const QString &token)> fn); // empty token: offline or signed out
    void invalidateToken() { m_accessToken.clear(); }

signals:
    void loggedIn();
    void loggedOut(bool wasConnected);
    void error(const QString &message);

private:
    void onCallback(QTcpSocket *socket);
    void postToken(const QList<QPair<QString, QString>> &form, std::function<void(bool)> done);
    void stopServer();

    QNetworkAccessManager *m_nam;
    QTcpServer *m_server = nullptr;
    QString m_redirectUri; // the port of this sign-in; the token request repeats it exactly
    QString m_verifier;
    QString m_state;

    QString m_clientId;
    QString m_clientSecret;
    QString m_refreshToken;
    QString m_accessToken;
    QDateTime m_expires;
    bool m_refreshing = false;
    QList<std::function<void(bool)>> m_tokenWaiters;
};
