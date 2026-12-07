#include "youtube/YouTubeMusicPlayer.h"

#include "app/MediaState.h"
#include "youtube/BrowserLink.h"
#include "youtube/YtmLink.h"

#include <QDebug>
#include <QDesktopServices>
#include <QSettings>
#include <QUrl>

#include <optional>

namespace {
const QString kLastListKey = QStringLiteral("youtube/lastList");
const QString kLastVideoKey = QStringLiteral("youtube/lastVideo");
const QString kLastPositionKey = QStringLiteral("youtube/lastPositionMs");
constexpr qint64 kOpeningMs = 15 * 1000;  // a page opened shows its song by then
constexpr int kMissingMs = 15 * 1000;     // the extension reconnects within 10 s of the widget starting
constexpr qint64 kSaveEveryMs = 5 * 1000; // where in the song, while it plays (a closed tab says nothing)
constexpr qint64 kNearEndMs = 5 * 1000;   // stopped this close to its end: next time from its start

QString listUriOf(const QString &id)
{
    if (id.isEmpty())
        return {};
    const QString uri = YtmLink::normalize(QStringLiteral("https://music.youtube.com/playlist?list=") + id);
    return YtmLink::isPlaylist(uri) ? uri : QString();
}

const char *linkName(YouTubeMusicPlayer::Link link)
{
    switch (link) {
    case YouTubeMusicPlayer::Link::Starting: return "waiting for it";
    case YouTubeMusicPlayer::Link::Linked: return "linked";
    case YouTubeMusicPlayer::Link::Outdated: return "outdated, has to be reloaded";
    case YouTubeMusicPlayer::Link::Missing: return "not there";
    }
    return "";
}
}

YouTubeMusicPlayer::YouTubeMusicPlayer(QObject *parent)
    : QObject(parent)
    , m_link(new BrowserLink(this))
{
    const QSettings s;
    m_lastList = s.value(kLastListKey).toString();
    m_lastVideo = s.value(kLastVideoKey).toString();
    m_lastPositionMs = s.value(kLastPositionKey).toLongLong();
    m_missing.setSingleShot(true);
    m_missing.setInterval(kMissingMs);
    connect(&m_missing, &QTimer::timeout, this, &YouTubeMusicPlayer::update);
    m_missing.start();
    connect(m_link, &BrowserLink::changed, this, &YouTubeMusicPlayer::update);
}

YouTubeMusicPlayer::~YouTubeMusicPlayer()
{
    save(); // where the song was, also when the widget quits in the middle of it
}

YouTubeMusicPlayer::Link YouTubeMusicPlayer::link() const
{
    if (m_link->isLinked())
        return Link::Linked;
    if (m_link->isOutdated())
        return Link::Outdated;
    return m_missing.isActive() ? Link::Starting : Link::Missing;
}

void YouTubeMusicPlayer::update()
{
    if (!m_link->isLinked() && m_lastLink == Link::Linked)
        m_missing.start(); // the browser or the extension restarting: back in a moment
    const Link link = this->link();
    if (link != m_lastLink) {
        m_lastLink = link;
        qInfo("[ytm] extension: %s", linkName(link));
        emit linkChanged();
    }

    Now now;
    if (const std::optional<BrowserLink::Tab> tab = m_link->tab()) {
        now.available = true;
        now.videoId = tab->videoId;
        now.listUri = listUriOf(tab->list);
        now.title = tab->title;
        now.artist = tab->artist;
        now.album = tab->album;
        now.artworkUrl = tab->artworkUrl;
        now.playing = tab->playing;
        now.repeat = tab->repeat;
        now.positionMs = tab->positionMs;
        now.durationMs = tab->durationMs;
        now.sampledAtMs = tab->sampledAtMs;
    }
    if (m_opening.isValid()) {
        const bool arrived = now.available && (m_openedVideo.isEmpty() ? now.listUri == m_openedList
                                                                         : now.videoId == m_openedVideo);
        if (arrived || m_opening.elapsed() > kOpeningMs)
            m_opening.invalidate();
        else
            now.listUri = m_openedList;
    }
    if (now.videoId != m_now.videoId || now.listUri != m_now.listUri)
        qDebug().noquote() << "[ytm] plays:" << (now.available ? QString() : QStringLiteral("nothing"))
                           << now.listUri << (now.videoId.isEmpty() ? QString() : QStringLiteral("v=") + now.videoId);
    if (!m_opening.isValid())
        remember(now);
    m_now = now;
    emit changed();
}

void YouTubeMusicPlayer::remember(const Now &now)
{
    if (!now.available)
        return;
    const qint64 position = now.durationMs > 0 && now.positionMs > now.durationMs - kNearEndMs ? 0 : now.positionMs;
    const bool song = now.videoId != m_lastVideo || now.listUri != m_lastList;
    m_lastVideo = now.videoId;
    m_lastList = now.listUri;
    m_lastPositionMs = position;
    if (song || !now.playing || !m_saved.isValid() || m_saved.elapsed() >= kSaveEveryMs)
        save();
}

void YouTubeMusicPlayer::save()
{
    if (m_lastVideo.isEmpty() && m_lastList.isEmpty())
        return;
    QSettings s;
    s.setValue(kLastListKey, m_lastList);
    s.setValue(kLastVideoKey, m_lastVideo);
    s.setValue(kLastPositionKey, m_lastPositionMs);
    m_saved.start();
}

bool YouTubeMusicPlayer::open(const QString &videoId, const QString &listUri, qint64 startMs)
{
    const QString list = YtmLink::isPlaylist(listUri) ? listUri : QString();
    if (videoId.isEmpty() && list.isEmpty())
        return false;
    bool opened = m_link->open(videoId, list.isEmpty() ? QString() : YtmLink::id(list), startMs);
    if (opened) {
        qDebug().noquote() << "[ytm] open in the browser's tab:" << (list.isEmpty() ? QStringLiteral("-") : list)
                           << (videoId.isEmpty() ? QString() : QStringLiteral("v=") + videoId)
                           << (startMs > 0 ? QStringLiteral("from %1 s").arg(startMs / 1000) : QString());
    } else {
        const QUrl url = videoId.isEmpty() ? YtmLink::playUrl(list) : YtmLink::trackUrl(videoId, list);
        qDebug().noquote() << "[ytm] no extension: a new page" << url.toString();
        opened = QDesktopServices::openUrl(url);
    }
    if (!opened)
        return false;
    m_opening.start();
    m_openedVideo = videoId;
    m_openedList = list;
    m_lastVideo = videoId;
    m_lastList = list;
    m_lastPositionMs = startMs;
    save();
    QTimer::singleShot(kOpeningMs + 100, this, &YouTubeMusicPlayer::update); // gone by then, arrived or not
    update();
    return true;
}

bool YouTubeMusicPlayer::resume()
{
    if (m_now.available)
        return false; // a song is loaded: play is its tab's own play
    if (m_opening.isValid() && m_opening.elapsed() < kOpeningMs)
        return true; // the one opened is on its way: not another page
    // without the extension nothing says whether a page is open already: none piled up blindly
    if (link() != Link::Linked || (m_lastVideo.isEmpty() && m_lastList.isEmpty()))
        return false;
    qDebug("[ytm] resume");
    return open(m_lastVideo, m_lastList, m_lastPositionMs);
}

void YouTubeMusicPlayer::setPlaying(bool playing)
{
    if (!m_link->control(playing ? QStringLiteral("play") : QStringLiteral("pause")))
        qDebug("[ytm] no tab to %s", playing ? "play" : "pause");
}

void YouTubeMusicPlayer::next()
{
    m_link->control(QStringLiteral("next"));
}

void YouTubeMusicPlayer::previous()
{
    m_link->control(QStringLiteral("previous"));
}

void YouTubeMusicPlayer::seek(qint64 positionMs)
{
    m_link->control(QStringLiteral("seek"), positionMs);
}

void YouTubeMusicPlayer::shuffle()
{
    m_link->control(QStringLiteral("shuffle"));
}

void YouTubeMusicPlayer::setRepeat(int mode)
{
    m_link->control(QStringLiteral("repeat"), mode);
}
