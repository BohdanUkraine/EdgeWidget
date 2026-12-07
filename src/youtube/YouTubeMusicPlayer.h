#pragma once

#include <QElapsedTimer>
#include <QObject>
#include <QString>
#include <QTimer>

class BrowserLink;

// YouTube Music as the widget sees and drives it: through its extension in the browser, and
// nothing else. A YouTube video playing in some other tab is not YouTube Music and never shows up
// here. What the extension last said is the one record everything reads: the player on screen,
// the list marked in the library, the song (and where in it) to go back to.
class YouTubeMusicPlayer : public QObject
{
    Q_OBJECT

public:
    struct Now
    {
        bool available = false; // a YouTube Music tab with a song in it, seen through the extension
        QString videoId;
        QString listUri; // "ytm:playlist:…"; empty: a song alone, or a mix made for the moment
        QString title;
        QString artist;
        QString album;
        QString artworkUrl;
        bool playing = false;
        int repeat = 0;
        qint64 positionMs = 0;
        qint64 durationMs = 0;
        qint64 sampledAtMs = 0; // MediaState::nowMs() when the extension said positionMs
    };

    enum class Link { Starting, Linked, Outdated, Missing };

    explicit YouTubeMusicPlayer(QObject *parent = nullptr);
    ~YouTubeMusicPlayer() override;

    const Now &now() const { return m_now; }
    Link link() const;

    // The song and/or the list ("ytm:…"), from startMs on: in the tab already open, else in a new
    // one (the extension's, or the system browser's without it). False when it couldn't open.
    bool open(const QString &videoId, const QString &listUri, qint64 startMs = 0);
    // Nothing loaded (its tab closed): the song that played last, from where it stopped. True when
    // it took care of play (also while what it opened is still on its way).
    bool resume();

    void setPlaying(bool playing);
    void next();
    void previous();
    void seek(qint64 positionMs);
    void shuffle();
    void setRepeat(int mode);

signals:
    void changed();     // now() changed
    void linkChanged(); // link() changed

private:
    void update();
    void remember(const Now &now);
    void save();

    BrowserLink *m_link;
    Now m_now;
    Link m_lastLink = Link::Starting;
    QTimer m_missing; // unlinked this long: not a moment's reconnect, the extension isn't there

    // what the widget just opened, on its way: until the tab shows it, its list stands for what
    // plays (the tab still says the old song for a moment)
    QElapsedTimer m_opening;
    QString m_openedVideo;
    QString m_openedList;

    // the song to go back to: one record, all three together
    QString m_lastVideo;
    QString m_lastList;
    qint64 m_lastPositionMs = 0;
    QElapsedTimer m_saved;
};
