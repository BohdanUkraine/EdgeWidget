#pragma once

#include <QDateTime>
#include <QList>
#include <QString>
#include <QUrl>

#include <optional>

// Firefox keeps its open tabs in a file of its profile (sessionstore-backups/recovery.jsonlz4),
// rewritten every 15 seconds while it is used, less often while the user is idle. Read here only
// for YouTube: which YouTube Music page plays, with its list= and v=. Nothing else is kept.
namespace FirefoxSession {

struct Tab
{
    QString title;
    QUrl url; // music.youtube.com or www.youtube.com, the page the tab shows now
};

// The session file of the profile in use (the one written last); empty when there is none.
QString sessionFile();

// The YouTube tabs of the open windows; nullopt when the file can't be read. Slow for a big
// session (it is all decompressed and parsed): call it off the main thread.
std::optional<QList<Tab>> youtubeTabs(const QString &file);

// "Song - YouTube Music", "(3) Video - YouTube" -> "song", "video": to compare with what the
// system says plays.
QString plainTitle(QString title);

}
