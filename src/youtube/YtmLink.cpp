#include "youtube/YtmLink.h"

#include <QRegularExpression>
#include <QUrlQuery>

namespace {
const QString kPlaylist = QStringLiteral("ytm:playlist:");
const QString kTrack = QStringLiteral("ytm:track:");
const QString kSite = QStringLiteral("https://music.youtube.com");

bool validId(const QString &id)
{
    static const QRegularExpression re(QStringLiteral("^[A-Za-z0-9_-]{2,64}$"));
    return re.match(id).hasMatch();
}
}

namespace YtmLink {

QString normalize(const QString &link)
{
    const QString text = link.trimmed();
    if (text.startsWith(kPlaylist) || text.startsWith(kTrack))
        return validId(text.section(QLatin1Char(':'), 2)) ? text : QString();

    QUrl url(text.contains(QLatin1String("://")) ? text : QStringLiteral("https://") + text);
    const QString host = url.host().toLower();
    const bool youtube = host == QLatin1String("music.youtube.com") || host == QLatin1String("youtube.com")
                         || host == QLatin1String("www.youtube.com") || host == QLatin1String("m.youtube.com");
    const bool short_ = host == QLatin1String("youtu.be");
    if (!youtube && !short_)
        return {};

    const QUrlQuery q(url);
    const QString list = q.queryItemValue(QStringLiteral("list"));
    // A list wins over the song it was opened at: a record holds the list. RD… radio mixes are
    // made up for one listener and one moment, so the song alone is what can be played again.
    if (validId(list) && !list.startsWith(QLatin1String("RD")))
        return kPlaylist + list;
    const QString video = short_ ? url.path().mid(1) : q.queryItemValue(QStringLiteral("v"));
    if (validId(video))
        return kTrack + video;
    return {};
}

bool isPlaylist(const QString &uri)
{
    return uri.startsWith(kPlaylist);
}

QString id(const QString &uri)
{
    return isYtm(uri) ? uri.section(QLatin1Char(':'), 2) : QString();
}

QString recordUrl(const QString &uri)
{
    if (isPlaylist(uri))
        return kSite + QStringLiteral("/playlist?list=") + id(uri);
    if (uri.startsWith(kTrack))
        return kSite + QStringLiteral("/watch?v=") + id(uri);
    return {};
}

QUrl playUrl(const QString &uri, const QString &firstVideo)
{
    if (uri.startsWith(kTrack))
        return trackUrl(id(uri));
    if (!isPlaylist(uri))
        return {};
    QUrlQuery q;
    if (!firstVideo.isEmpty())
        q.addQueryItem(QStringLiteral("v"), firstVideo);
    q.addQueryItem(QStringLiteral("list"), id(uri));
    QUrl url(kSite + QStringLiteral("/watch"));
    url.setQuery(q);
    return url;
}

QUrl trackUrl(const QString &videoId, const QString &playlistUri)
{
    QUrlQuery q;
    q.addQueryItem(QStringLiteral("v"), videoId);
    if (isPlaylist(playlistUri))
        q.addQueryItem(QStringLiteral("list"), id(playlistUri));
    QUrl url(kSite + QStringLiteral("/watch"));
    url.setQuery(q);
    return url;
}

}
