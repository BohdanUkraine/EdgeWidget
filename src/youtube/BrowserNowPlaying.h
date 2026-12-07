#pragma once

#include "app/MediaState.h"
#include "youtube/FirefoxSession.h"

#include <QDateTime>
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <optional>

class BrowserLink;
class MediaController;

// What the browser plays while the widget follows YouTube Music there: Windows says only "Firefox
// plays <title>". The widget's extension, when it is in Firefox, says exactly which song of which
// list YouTube Music's tab plays. Without it Firefox's own session file says which tab that is: a
// YouTube Music tab gives the list it plays (list=) and the song (v=), a while late. A YouTube
// video, or no YouTube Music tab at all, means what plays is not YouTube Music. Firefox only so far.
class BrowserNowPlaying : public QObject
{
    Q_OBJECT

public:
    enum class Presence { Unknown, Here, Gone };

    BrowserNowPlaying(MediaController *media, BrowserLink *link, QObject *parent = nullptr);

    Presence presence() const { return m_presence; }
    QString listUri() const { return m_list; } // "ytm:playlist:…"; empty: none, or a mix made for the moment
    QString videoId() const { return m_video; } // the song, when the file already shows it

signals:
    void changed();

private:
    void onState(const MediaState &state);
    void check();
    void read();
    void onTabs(const std::optional<QList<FirefoxSession::Tab>> &tabs, const QDateTime &written);
    void evaluate();
    bool evaluateLinked();
    void setResult(Presence presence, const QString &list, const QString &video);

    MediaController *m_media;
    BrowserLink *m_link;
    QTimer m_timer;
    bool m_active = false; // following a Firefox session for YouTube Music

    QString m_file;
    QElapsedTimer m_sinceLookup; // the profile in use is looked for again now and then
    QElapsedTimer m_mismatch;    // since the extension's tab and the system disagree on what plays
    QDateTime m_written;         // the file's time when it was read last
    bool m_reading = false;
    std::optional<QList<FirefoxSession::Tab>> m_tabs;

    QString m_title;
    QDateTime m_titleSince; // a file written before this can't show this song yet

    Presence m_presence = Presence::Unknown;
    QString m_list;
    QString m_video;
};
