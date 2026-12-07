#pragma once

#include <QString>
#include <QUrl>

// YouTube Music links. Inside the widget a list or a song is "ytm:playlist:<id>" /
// "ytm:track:<videoId>" (safe in a cache file name, no query to strip); on a record it is the
// canonical https link, which a phone held to the record opens in YouTube Music too.
namespace YtmLink {
// "ytm:…" from any YouTube Music / YouTube link to a playlist, an album (OLAK5uy_… lists) or a
// song, or a "ytm:…" as is; empty when it is none of them.
QString normalize(const QString &link);
inline bool isYtm(const QString &uri) { return uri.startsWith(QLatin1String("ytm:")); }
bool isPlaylist(const QString &uri);
QString id(const QString &uri); // the playlist or video id
QString recordUrl(const QString &uri); // https://music.youtube.com/playlist?list=… / watch?v=…
// What starts it playing. A playlist plays from firstVideo when it is known (watch?v=…&list=…),
// else from its own start (watch?list=…).
QUrl playUrl(const QString &uri, const QString &firstVideo = {});
QUrl trackUrl(const QString &videoId, const QString &playlistUri = {});
}
