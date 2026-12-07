#pragma once

#include <QByteArray>
#include <QObject>
#include <QString>

#include <memory>
#include <optional>
#include <vector>

class QJsonObject;
class QTcpServer;
class QTcpSocket;

// The widget's extension in the browser (widget/browser-extension), linked over a WebSocket on
// this computer only: what YouTube Music's tab plays, and the commands for it. Only an extension's
// own pages may connect (their Origin), not a web page. Transport only: YouTubeMusicPlayer makes
// sense of it.
class BrowserLink : public QObject
{
    Q_OBJECT

public:
    static constexpr quint16 kPort = 47821;
    static constexpr int kProtocol = 2; // an extension older than this is told apart, not used

    struct Tab
    {
        QString videoId;
        QString list; // the playlist id as YouTube Music has it ("PL…", "LM", "OLAK5uy_…", "RD…")
        QString title;
        QString artist;
        QString album;
        QString artworkUrl;
        bool playing = false;
        qint64 positionMs = 0;
        qint64 durationMs = 0;
        int repeat = 0; // 0 off, 1 the song, 2 the list
        qint64 sampledAtMs = 0; // MediaState::nowMs() when the extension said so
    };

    explicit BrowserLink(QObject *parent = nullptr);
    ~BrowserLink() override;

    bool isLinked() const;   // an extension of this widget's protocol is connected
    bool isOutdated() const; // only an older one is
    // What YouTube Music's tab plays (the one that plays, else the one that played last); none: no
    // tab, or no song loaded in it.
    std::optional<Tab> tab() const;

    // The song and/or list in the tab already open, else in a new one the extension opens, from
    // startMs on. False when no extension is linked.
    bool open(const QString &videoId, const QString &listId, qint64 startMs);
    // "play", "pause", "next", "previous", "seek" (value: ms), "shuffle", "repeat" (value: mode).
    // False when no tab has a song to do it to.
    bool control(const QString &action, qint64 value = 0);

signals:
    void changed();

private:
    struct Client;

    void onConnection();
    void onReadyRead(Client &client);
    bool handshake(Client &client);
    void readFrames(Client &client);
    void onMessage(Client &client, const QByteArray &text);
    void send(const Client &client, const QJsonObject &message);
    void sendFrame(QTcpSocket *socket, quint8 opcode, const QByteArray &payload);
    void drop(QTcpSocket *socket);
    const Client *target(bool withSong) const;

    QTcpServer *m_server;
    std::vector<std::unique_ptr<Client>> m_clients;
};
