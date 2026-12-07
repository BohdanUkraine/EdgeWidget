#include "youtube/GoogleAuth.h"

#include "platform/SecretStore.h"

#include <QCryptographicHash>
#include <QDebug>
#include <QDesktopServices>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QRandomGenerator>
#include <QSettings>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrlQuery>

#include <utility>

// A client built in (cmake -DEDGEWIDGET_GOOGLE_CLIENT_ID=… -DEDGEWIDGET_GOOGLE_CLIENT_SECRET=…):
// then nobody has to make their own in Google Cloud. Empty: the setup dialog asks for one.
#ifndef EDGEWIDGET_GOOGLE_CLIENT_ID
#define EDGEWIDGET_GOOGLE_CLIENT_ID ""
#endif
#ifndef EDGEWIDGET_GOOGLE_CLIENT_SECRET
#define EDGEWIDGET_GOOGLE_CLIENT_SECRET ""
#endif

namespace {
const char kScope[] = "https://www.googleapis.com/auth/youtube.readonly";
const QString kAuthorize = QStringLiteral("https://accounts.google.com/o/oauth2/v2/auth");
const QString kToken = QStringLiteral("https://oauth2.googleapis.com/token");
const QString kRevoke = QStringLiteral("https://oauth2.googleapis.com/revoke");
constexpr int kLoginTimeoutMs = 5 * 60 * 1000;
const QString kClientIdKey = QStringLiteral("youtube/clientId");
const QString kClientSecretKey = QStringLiteral("youtube/clientSecret");
const QString kRefreshTokenKey = QStringLiteral("youtube/refreshToken");

QString randomString(int length)
{
    static const char chars[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-._~";
    QString s;
    s.reserve(length);
    for (int i = 0; i < length; ++i)
        s += QLatin1Char(chars[QRandomGenerator::system()->bounded(int(sizeof(chars) - 1))]);
    return s;
}

QByteArray formBody(const QList<QPair<QString, QString>> &form)
{
    QByteArray body;
    for (const auto &[key, value] : form) {
        if (!body.isEmpty())
            body += '&';
        body += QUrl::toPercentEncoding(key) + '=' + QUrl::toPercentEncoding(value);
    }
    return body;
}
}

GoogleAuth::GoogleAuth(QNetworkAccessManager *nam, QObject *parent)
    : QObject(parent)
    , m_nam(nam)
{
    m_clientId = QSettings().value(kClientIdKey).toString();
    m_clientSecret = SecretStore::load(kClientSecretKey);
    if (m_clientId.isEmpty()) {
        m_clientId = QString::fromUtf8(EDGEWIDGET_GOOGLE_CLIENT_ID);
        m_clientSecret = QString::fromUtf8(EDGEWIDGET_GOOGLE_CLIENT_SECRET);
    }
    m_refreshToken = SecretStore::load(kRefreshTokenKey);
}

void GoogleAuth::setClient(const QString &id, const QString &secret)
{
    if (id == m_clientId && secret == m_clientSecret)
        return;
    if (id != m_clientId)
        logout(); // a token belongs to the client that got it
    m_clientId = id;
    m_clientSecret = secret;
    QSettings().setValue(kClientIdKey, id);
    SecretStore::save(kClientSecretKey, secret);
}

void GoogleAuth::logout()
{
    const bool was = isConnected();
    if (was) { // best effort: the grant goes from the account's "third-party access" list too
        QNetworkRequest req{ QUrl(kRevoke) };
        req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
        QNetworkReply *reply = m_nam->post(req, formBody({ { "token", m_refreshToken } }));
        connect(reply, &QNetworkReply::finished, reply, &QObject::deleteLater);
    }
    m_refreshToken.clear();
    m_accessToken.clear();
    SecretStore::save(kRefreshTokenKey, {});
    emit loggedOut(was);
}

void GoogleAuth::login()
{
    if (!hasClient()) {
        emit error(tr("Спершу вкажи Client ID і Client secret від Google"));
        return;
    }

    stopServer();
    m_server = new QTcpServer(this);
    if (!m_server->listen(QHostAddress::LocalHost, 0)) { // any free port: Google takes it for desktop clients
        emit error(tr("Не вдалося відкрити локальний порт для входу через Google"));
        stopServer();
        return;
    }
    m_redirectUri = QStringLiteral("http://127.0.0.1:%1").arg(m_server->serverPort());
    connect(m_server, &QTcpServer::newConnection, this, [this] {
        while (QTcpSocket *socket = m_server ? m_server->nextPendingConnection() : nullptr) {
            connect(socket, &QTcpSocket::readyRead, this, [this, socket] { onCallback(socket); });
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
        }
    });

    m_verifier = randomString(64);
    m_state = randomString(16);
    const QByteArray challenge = QCryptographicHash::hash(m_verifier.toLatin1(), QCryptographicHash::Sha256)
                                     .toBase64(QByteArray::Base64UrlEncoding | QByteArray::OmitTrailingEquals);

    QUrlQuery q;
    q.addQueryItem("client_id", m_clientId);
    q.addQueryItem("response_type", "code");
    q.addQueryItem("redirect_uri", m_redirectUri);
    q.addQueryItem("scope", QString::fromLatin1(kScope));
    q.addQueryItem("code_challenge_method", "S256");
    q.addQueryItem("code_challenge", QString::fromLatin1(challenge));
    q.addQueryItem("state", m_state);
    q.addQueryItem("access_type", "offline");
    q.addQueryItem("prompt", "consent"); // a refresh token every time, also for an account that agreed before
    QUrl url(kAuthorize);
    url.setQuery(q);
    qDebug().noquote() << "[google] sign-in opened, waiting on port" << m_server->serverPort();
    QDesktopServices::openUrl(url);

    QTimer::singleShot(kLoginTimeoutMs, m_server, [this] { stopServer(); });
}

void GoogleAuth::stopServer()
{
    if (m_server) {
        m_server->close();
        m_server->deleteLater();
        m_server = nullptr;
    }
}

void GoogleAuth::onCallback(QTcpSocket *socket)
{
    const QByteArray head = socket->peek(8192);
    if (!head.contains("\r\n"))
        return;
    const QList<QByteArray> requestLine = head.left(head.indexOf("\r\n")).split(' ');
    socket->readAll();

    const QUrl url(QStringLiteral("http://127.0.0.1") + QString::fromLatin1(requestLine.value(1)));
    const QUrlQuery q(url);
    // fully decoded: Google's codes hold a "/" (4/0A…), which comes percent-encoded
    const QString code = q.queryItemValue("code", QUrl::FullyDecoded);
    const QString err = q.queryItemValue("error", QUrl::FullyDecoded);
    // the browser asks for /favicon.ico and such too: only Google's answer to this sign-in counts
    if ((code.isEmpty() && err.isEmpty()) || q.queryItemValue("state", QUrl::FullyDecoded) != m_state) {
        socket->write("HTTP/1.1 404 Not Found\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        socket->disconnectFromHost();
        return;
    }

    const bool ok = !code.isEmpty();
    const QByteArray page = QStringLiteral(
        "<!doctype html><meta charset=utf-8><title>EdgeWidget</title>"
        "<body style='font-family:sans-serif;background:#000;color:#ff4e45;text-align:center;padding-top:80px'>"
        "<h2>%1</h2><p style='color:#ccc'>%2</p>")
        .arg(ok ? tr("YouTube Music підключено") : tr("Не вдалося підключити YouTube Music"),
             ok ? tr("Цю вкладку можна закрити.") : err.toHtmlEscaped())
        .toUtf8();
    socket->write("HTTP/1.1 200 OK\r\nContent-Type: text/html; charset=utf-8\r\nConnection: close\r\nContent-Length: "
                  + QByteArray::number(page.size()) + "\r\n\r\n" + page);
    socket->disconnectFromHost();
    stopServer();

    if (!ok) {
        qDebug().noquote() << "[google] sign-in refused:" << err;
        emit error(tr("Вхід через Google скасовано"));
        return;
    }
    postToken({ { "grant_type", "authorization_code" },
                { "code", code },
                { "redirect_uri", m_redirectUri },
                { "client_id", m_clientId },
                { "client_secret", m_clientSecret },
                { "code_verifier", m_verifier } },
              [this](bool success) {
                  if (success)
                      emit loggedIn();
              });
}

void GoogleAuth::postToken(const QList<QPair<QString, QString>> &form, std::function<void(bool)> done)
{
    QNetworkRequest req{ QUrl(kToken) };
    req.setHeader(QNetworkRequest::ContentTypeHeader, "application/x-www-form-urlencoded");
    req.setAttribute(QNetworkRequest::CacheSaveControlAttribute, false);
    QNetworkReply *reply = m_nam->post(req, formBody(form));
    connect(reply, &QNetworkReply::finished, this, [this, reply, done] {
        reply->deleteLater();
        const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QJsonObject o = QJsonDocument::fromJson(reply->readAll()).object();
        if (status != 200 || !o.contains("access_token")) {
            const QString code = o.value("error").toString();
            const QString reason = o.value("error_description").toString(code);
            qDebug().noquote() << "[google] token request ->" << status << code;
            if (code == QLatin1String("invalid_grant")) { // revoked, expired (7 days in Testing), password changed
                logout();
                emit error(tr("Вхід у YouTube Music більше не дійсний — увійди ще раз (налаштування → Сервіси)"));
            } else {
                emit error(tr("Google: не вдалося отримати токен (%1)")
                               .arg(reason.isEmpty() ? reply->errorString() : reason));
            }
            done(false);
            return;
        }
        m_accessToken = o["access_token"].toString();
        m_expires = QDateTime::currentDateTimeUtc().addSecs(o["expires_in"].toInt(3600) - 60);
        if (o.contains("refresh_token")) { // a refresh answer leaves it out: the old one stays good
            m_refreshToken = o["refresh_token"].toString();
            SecretStore::save(kRefreshTokenKey, m_refreshToken);
        }
        done(true);
    });
}

void GoogleAuth::withToken(std::function<void(const QString &)> fn)
{
    if (!m_accessToken.isEmpty() && QDateTime::currentDateTimeUtc() < m_expires) {
        fn(m_accessToken);
        return;
    }
    if (m_refreshToken.isEmpty()) {
        fn({});
        return;
    }
    m_tokenWaiters.append([this, fn](bool ok) { fn(ok ? m_accessToken : QString()); });
    if (m_refreshing)
        return;
    m_refreshing = true;
    postToken({ { "grant_type", "refresh_token" },
                { "refresh_token", m_refreshToken },
                { "client_id", m_clientId },
                { "client_secret", m_clientSecret } },
              [this](bool ok) {
                  m_refreshing = false;
                  for (const auto &waiter : std::exchange(m_tokenWaiters, {}))
                      waiter(ok);
              });
}
