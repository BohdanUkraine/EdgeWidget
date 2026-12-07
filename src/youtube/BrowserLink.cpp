#include "youtube/BrowserLink.h"

#include "app/MediaState.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QHostAddress>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTcpServer>
#include <QTcpSocket>

#include <algorithm>
#include <utility>

namespace {
constexpr qsizetype kMaxRequest = 16 * 1024;  // the opening request, headers and all
constexpr qsizetype kMaxMessage = 256 * 1024; // what the extension sends is a few hundred bytes
constexpr qsizetype kMaxText = 1000;          // a title, an id

enum Opcode : quint8 { Continuation = 0x0, Text = 0x1, Binary = 0x2, Close = 0x8, Ping = 0x9, Pong = 0xA };

QString textOf(const QJsonObject &o, const char *key)
{
    return o.value(QLatin1String(key)).toString().left(kMaxText);
}

// An extension's own page; a web page can't claim to be one (the browser sets Origin, not the page).
bool fromExtension(const QByteArray &origin)
{
    return origin.startsWith("moz-extension://") || origin.startsWith("chrome-extension://");
}

// One that plays, else the one that played last, else one with a tab at all.
template<typename C>
bool better(const C &a, const C &b)
{
    const bool aPlays = a.tab && a.tab->playing;
    const bool bPlays = b.tab && b.tab->playing;
    if (aPlays != bPlays)
        return aPlays;
    if (a.playedAt != b.playedAt)
        return a.playedAt > b.playedAt;
    return a.tabs > b.tabs;
}
}

struct BrowserLink::Client
{
    QTcpSocket *socket = nullptr;
    QByteArray buffer;
    bool upgraded = false;
    bool closing = false; // said goodbye (or was refused): nothing more is read
    bool removed = false;
    QString browser;
    int version = 0;
    int tabs = 0;           // YouTube Music's tabs open in its browser
    std::optional<Tab> tab; // what the one it means plays
    qint64 playedAt = 0;    // when its tab was last seen playing

    bool current() const { return upgraded && !closing && version >= kProtocol; }
    QByteArray message;  // a text message coming in pieces
    bool inText = false;
};

BrowserLink::BrowserLink(QObject *parent)
    : QObject(parent)
    , m_server(new QTcpServer(this))
{
    connect(m_server, &QTcpServer::newConnection, this, &BrowserLink::onConnection);
    if (!m_server->listen(QHostAddress::LocalHost, kPort))
        qWarning().noquote() << "[ytm] extension link: can't listen on port" << kPort << "-" << m_server->errorString();
}

BrowserLink::~BrowserLink() = default;

void BrowserLink::onConnection()
{
    while (QTcpSocket *socket = m_server->nextPendingConnection()) {
        auto client = std::make_unique<Client>();
        client->socket = socket;
        Client *c = client.get();
        m_clients.push_back(std::move(client));
        connect(socket, &QTcpSocket::readyRead, this, [this, c] { onReadyRead(*c); });
        connect(socket, &QTcpSocket::disconnected, this, [this, socket] { drop(socket); });
    }
}

void BrowserLink::onReadyRead(Client &c)
{
    if (c.closing)
        return;
    c.buffer += c.socket->readAll();
    if (!c.upgraded && !handshake(c))
        return;
    readFrames(c);
}

bool BrowserLink::handshake(Client &c)
{
    const qsizetype end = c.buffer.indexOf("\r\n\r\n");
    if (end < 0) {
        if (c.buffer.size() > kMaxRequest)
            drop(c.socket);
        return false;
    }
    const QList<QByteArray> lines = c.buffer.left(end).split('\n');
    c.buffer.remove(0, end + 4);
    QByteArray key, origin, upgrade;
    for (qsizetype i = 1; i < lines.size(); ++i) {
        const QByteArray line = lines.at(i).trimmed();
        const qsizetype colon = line.indexOf(':');
        if (colon <= 0)
            continue;
        const QByteArray name = line.left(colon).trimmed().toLower();
        const QByteArray value = line.mid(colon + 1).trimmed();
        if (name == "sec-websocket-key")
            key = value;
        else if (name == "origin")
            origin = value;
        else if (name == "upgrade")
            upgrade = value.toLower();
    }
    const bool get = !lines.isEmpty() && lines.first().startsWith("GET ");
    if (!get || upgrade != "websocket" || key.isEmpty() || !fromExtension(origin)) {
        // the scheme only: which site tried isn't the log's business
        const QByteArray from = origin.isEmpty() ? QByteArray("no origin") : origin.left(origin.indexOf(':'));
        qDebug().noquote() << "[ytm] extension link: refused a connection from" << from;
        c.socket->write("HTTP/1.1 403 Forbidden\r\nContent-Length: 0\r\nConnection: close\r\n\r\n");
        c.closing = true;
        c.socket->disconnectFromHost();
        return false;
    }
    const QByteArray accept =
        QCryptographicHash::hash(key + "258EAFA5-E914-47DA-95CA-C5AB0DC85B11", QCryptographicHash::Sha1).toBase64();
    c.socket->write("HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                    "Sec-WebSocket-Accept: "
                    + accept + "\r\n\r\n");
    c.upgraded = true;
    return true;
}

void BrowserLink::readFrames(Client &c)
{
    while (!c.closing && !c.removed) {
        const QByteArray &b = c.buffer;
        if (b.size() < 2)
            return;
        const quint8 b0 = quint8(b.at(0));
        const quint8 b1 = quint8(b.at(1));
        const bool fin = b0 & 0x80;
        const quint8 opcode = b0 & 0x0F;
        quint64 length = b1 & 0x7F;
        qsizetype at = 2;
        if (length == 126) {
            if (b.size() < 4)
                return;
            length = (quint64(quint8(b.at(2))) << 8) | quint8(b.at(3));
            at = 4;
        } else if (length == 127) {
            if (b.size() < 10)
                return;
            length = 0;
            for (int i = 0; i < 8; ++i)
                length = (length << 8) | quint8(b.at(2 + i));
            at = 10;
        }
        if (!(b1 & 0x80) || length > quint64(kMaxMessage)) {
            drop(c.socket); // a browser masks all it sends, and never this much
            return;
        }
        if (quint64(b.size()) < quint64(at) + 4 + length)
            return;
        const QByteArray mask = b.mid(at, 4);
        QByteArray payload = b.mid(at + 4, qsizetype(length));
        for (qsizetype i = 0; i < payload.size(); ++i)
            payload[i] = char(payload.at(i) ^ mask.at(i % 4));
        c.buffer.remove(0, at + 4 + qsizetype(length));

        switch (opcode) {
        case Text:
        case Binary:
            c.inText = opcode == Text;
            c.message = c.inText ? payload : QByteArray();
            break;
        case Continuation:
            if (c.inText)
                c.message += payload;
            break;
        case Close:
            sendFrame(c.socket, Close, payload.left(2));
            c.closing = true;
            c.socket->disconnectFromHost();
            return;
        case Ping:
            sendFrame(c.socket, Pong, payload);
            continue;
        case Pong:
            continue;
        default:
            drop(c.socket);
            return;
        }
        if (c.message.size() > kMaxMessage) {
            drop(c.socket);
            return;
        }
        if (fin && c.inText) {
            c.inText = false;
            onMessage(c, std::exchange(c.message, {}));
        }
    }
}

void BrowserLink::onMessage(Client &c, const QByteArray &text)
{
    const QJsonObject o = QJsonDocument::fromJson(text).object();
    const QString type = o.value(QLatin1String("type")).toString();
    if (type == QLatin1String("hello")) {
        c.browser = o.value(QLatin1String("browser")).toString() == QLatin1String("firefox") ? QStringLiteral("firefox")
                                                                                             : QStringLiteral("chromium");
        c.version = o.value(QLatin1String("version")).toInt();
        if (c.version < kProtocol)
            qInfo().noquote() << "[ytm] extension in" << c.browser << "is outdated (protocol" << c.version
                              << "), not used: it has to be reloaded";
        else
            qInfo().noquote() << "[ytm] extension linked:" << c.browser;
        emit changed();
    } else if (type == QLatin1String("state") && c.current()) {
        c.tabs = std::max(0, o.value(QLatin1String("tabs")).toInt());
        c.tab.reset();
        const QJsonValue tab = o.value(QLatin1String("tab"));
        if (tab.isObject()) {
            const QJsonObject t = tab.toObject();
            Tab s;
            s.videoId = textOf(t, "videoId");
            s.list = textOf(t, "list");
            s.title = textOf(t, "title");
            s.artist = textOf(t, "artist");
            s.album = textOf(t, "album");
            s.artworkUrl = textOf(t, "artwork");
            s.playing = t.value(QLatin1String("playing")).toBool();
            s.positionMs = std::max<qint64>(0, qint64(t.value(QLatin1String("positionMs")).toDouble()));
            s.durationMs = std::max<qint64>(0, qint64(t.value(QLatin1String("durationMs")).toDouble()));
            s.repeat = std::clamp(t.value(QLatin1String("repeat")).toInt(), 0, 2);
            s.sampledAtMs = MediaState::nowMs();
            if (!s.videoId.isEmpty())
                c.tab = s;
        }
        if (c.tab && c.tab->playing)
            c.playedAt = QDateTime::currentMSecsSinceEpoch();
        emit changed();
    } else if (type == QLatin1String("event")) {
        qDebug().noquote() << "[ytm] extension:" << textOf(o, "what").left(64);
    }
}

void BrowserLink::send(const Client &client, const QJsonObject &message)
{
    sendFrame(client.socket, Text, QJsonDocument(message).toJson(QJsonDocument::Compact));
}

void BrowserLink::sendFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload)
{
    QByteArray frame;
    frame.append(char(0x80 | opcode)); // whole, never in pieces; a server doesn't mask
    const quint64 n = quint64(payload.size());
    if (n < 126) {
        frame.append(char(n));
    } else if (n < 65536) {
        frame.append(char(126));
        frame.append(char(n >> 8));
        frame.append(char(n & 0xFF));
    } else {
        frame.append(char(127));
        for (int i = 7; i >= 0; --i)
            frame.append(char((n >> (8 * i)) & 0xFF));
    }
    frame += payload;
    socket->write(frame);
}

void BrowserLink::drop(QTcpSocket *socket)
{
    const auto it = std::find_if(m_clients.begin(), m_clients.end(),
                                 [socket](const std::unique_ptr<Client> &c) { return c->socket == socket; });
    if (it == m_clients.end() || (*it)->removed)
        return;
    Client &c = **it;
    c.removed = true;
    c.closing = true;
    socket->disconnect(this);
    socket->abort();
    const bool linked = c.upgraded && !c.browser.isEmpty();
    if (linked)
        qInfo().noquote() << "[ytm] extension unlinked:" << c.browser;
    // gone once whatever called this has returned: it may still hold the client
    QMetaObject::invokeMethod(
        this,
        [this, socket, linked] {
            m_clients.erase(std::remove_if(m_clients.begin(), m_clients.end(),
                                           [socket](const std::unique_ptr<Client> &c) { return c->socket == socket; }),
                            m_clients.end());
            socket->deleteLater();
            if (linked)
                emit changed();
        },
        Qt::QueuedConnection);
}

// The one the widget means: one whose tab plays, else whose tab played last, else one with a tab.
const BrowserLink::Client *BrowserLink::target(bool withSong) const
{
    const Client *best = nullptr;
    for (const auto &c : m_clients) {
        if (!c->current() || (withSong && !c->tab))
            continue;
        if (!best || better(*c, *best))
            best = c.get();
    }
    return best;
}

bool BrowserLink::isLinked() const
{
    return std::any_of(m_clients.begin(), m_clients.end(), [](const std::unique_ptr<Client> &c) { return c->current(); });
}

bool BrowserLink::isOutdated() const
{
    return !isLinked() && std::any_of(m_clients.begin(), m_clients.end(), [](const std::unique_ptr<Client> &c) {
        return c->upgraded && !c->closing && c->version > 0 && c->version < kProtocol;
    });
}

std::optional<BrowserLink::Tab> BrowserLink::tab() const
{
    const Client *c = target(true);
    return c ? c->tab : std::nullopt;
}

bool BrowserLink::open(const QString &videoId, const QString &listId, qint64 startMs)
{
    const Client *c = target(false);
    if (!c || (videoId.isEmpty() && listId.isEmpty()))
        return false;
    QJsonObject o{ { QStringLiteral("type"), QStringLiteral("open") } };
    if (!videoId.isEmpty())
        o.insert(QStringLiteral("videoId"), videoId);
    if (!listId.isEmpty())
        o.insert(QStringLiteral("list"), listId);
    if (startMs > 0)
        o.insert(QStringLiteral("startMs"), double(startMs));
    send(*c, o);
    return true;
}

bool BrowserLink::control(const QString &action, qint64 value)
{
    const Client *c = target(true);
    if (!c)
        return false;
    send(*c, QJsonObject{ { QStringLiteral("type"), QStringLiteral("control") },
                          { QStringLiteral("action"), action },
                          { QStringLiteral("value"), double(value) } });
    return true;
}
