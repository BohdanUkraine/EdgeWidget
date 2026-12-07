#include "youtube/BrowserNowPlaying.h"

#include "playback/MediaController.h"
#include "youtube/BrowserLink.h"
#include "youtube/YtmLink.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFileInfo>
#include <QPointer>
#include <QThreadPool>
#include <QUrlQuery>

namespace {
constexpr int kCheckMs = 3000;            // the file's time: cheap, looked at this often
constexpr qint64 kLookupMs = 60 * 1000;   // which profile is in use: rarely changes
constexpr qsizetype kMinTitle = 4;        // shorter titles match too much by accident
constexpr int kSettleMs = 2000;           // as a song changes, the tab's word may lag the system's

bool isMusic(const QUrl &url)
{
    return url.host().compare(QLatin1String("music.youtube.com"), Qt::CaseInsensitive) == 0;
}
}

BrowserNowPlaying::BrowserNowPlaying(MediaController *media, BrowserLink *link, QObject *parent)
    : QObject(parent)
    , m_media(media)
    , m_link(link)
{
    m_timer.setInterval(kCheckMs);
    connect(&m_timer, &QTimer::timeout, this, &BrowserNowPlaying::check);
    connect(media, &MediaController::stateChanged, this, &BrowserNowPlaying::onState);
    connect(link, &BrowserLink::changed, this, &BrowserNowPlaying::evaluate);
}

void BrowserNowPlaying::onState(const MediaState &state)
{
    const bool active = state.available && state.source == MediaSource::YouTubeMusic
                        && state.appId.contains(QLatin1String("firefox"), Qt::CaseInsensitive);
    if (!active) {
        if (m_active) {
            m_active = false;
            m_timer.stop();
            m_title.clear();
            setResult(Presence::Unknown, {}, {});
        }
        return;
    }
    if (!m_active) {
        m_active = true;
        m_timer.start();
        m_written = {}; // read once now whatever its time
    }
    if (state.title != m_title) {
        // first seen mid-song (the widget just started, or just turned here): it began that long
        // ago. Later the title changes as a song starts, its position maybe still the old one's.
        const qint64 playedMs = m_title.isEmpty() ? state.positionNow() : 0;
        m_title = state.title;
        m_titleSince = QDateTime::currentDateTime().addMSecs(-playedMs);
        evaluate();
        check();
    }
}

void BrowserNowPlaying::check()
{
    if (!m_active || m_reading || m_link->browser(QStringLiteral("firefox")))
        return; // the extension says it all: no file to read
    if (m_file.isEmpty() || !m_sinceLookup.isValid() || m_sinceLookup.elapsed() > kLookupMs) {
        m_file = FirefoxSession::sessionFile();
        m_sinceLookup.start();
    }
    if (m_file.isEmpty())
        return;
    const QDateTime written = QFileInfo(m_file).lastModified();
    if (written.isValid() && written != m_written)
        read();
}

void BrowserNowPlaying::read()
{
    m_reading = true;
    const QString file = m_file;
    const QDateTime written = QFileInfo(file).lastModified();
    QPointer<BrowserNowPlaying> self(this);
    // decompressing and parsing a session of many tabs takes a moment: not on the UI's thread
    QThreadPool::globalInstance()->start([self, file, written] {
        const std::optional<QList<FirefoxSession::Tab>> tabs = FirefoxSession::youtubeTabs(file);
        QMetaObject::invokeMethod(qApp, [self, tabs, written] {
            if (self)
                self->onTabs(tabs, written);
        });
    });
}

void BrowserNowPlaying::onTabs(const std::optional<QList<FirefoxSession::Tab>> &tabs, const QDateTime &written)
{
    m_reading = false;
    m_written = written;
    if (!tabs) {
        qDebug("[ytm] browser: Firefox's session file could not be read");
        m_tabs.reset();
        return;
    }
    m_tabs = tabs;
    evaluate();
}

// The extension, when it is in Firefox: says exactly, no titles matched against a file.
bool BrowserNowPlaying::evaluateLinked()
{
    const std::optional<BrowserLink::Browser> firefox = m_link->browser(QStringLiteral("firefox"));
    if (!firefox)
        return false;
    if (firefox->tabs == 0) {
        setResult(Presence::Gone, {}, {}); // no YouTube Music open: what plays is something else
        return true;
    }
    // its tab plays this, or holds it paused; none: nothing played there yet (its home page)
    const std::optional<BrowserLink::Tab> &tab = firefox->tab;
    const bool here = tab && (tab->playing || FirefoxSession::plainTitle(tab->title) == FirefoxSession::plainTitle(m_title));
    if (!here) {
        // the browser plays another thing — once that holds a moment
        if (!m_mismatch.isValid()) {
            m_mismatch.start();
            QTimer::singleShot(kSettleMs + 100, this, &BrowserNowPlaying::evaluate);
        }
        if (m_mismatch.elapsed() >= kSettleMs)
            setResult(Presence::Gone, {}, {});
        return true;
    }
    m_mismatch.invalidate();
    const QString uri =
        tab->list.isEmpty() ? QString() : YtmLink::normalize(QStringLiteral("https://music.youtube.com/playlist?list=") + tab->list);
    setResult(Presence::Here, YtmLink::isPlaylist(uri) ? uri : QString(), tab->videoId);
    return true;
}

void BrowserNowPlaying::evaluate()
{
    if (!m_active || evaluateLinked() || !m_tabs)
        return;
    const QString playing = FirefoxSession::plainTitle(m_title);
    const FirefoxSession::Tab *match = nullptr;
    bool exact = false;
    QList<const FirefoxSession::Tab *> music;
    for (const FirefoxSession::Tab &tab : *m_tabs) {
        if (isMusic(tab.url))
            music.append(&tab);
        const QString title = FirefoxSession::plainTitle(tab.title);
        if (playing.size() < kMinTitle || title.size() < kMinTitle)
            continue;
        if ((title.contains(playing) || playing.contains(title)) && (!match || isMusic(tab.url))) {
            match = &tab; // a YouTube Music tab wins over a video with the same name
            exact = title == playing;
        }
    }
    // the file shows the moment it was written; a song that began after can't be in it yet
    const bool fresh = m_written.isValid() && m_written >= m_titleSince;

    const FirefoxSession::Tab *tab = nullptr;
    if (match && isMusic(match->url))
        tab = match;
    else if (match && (fresh || exact)) {
        // a YouTube video plays, not YouTube Music. Its very title: so also when the file is older
        // (the YouTube Music tab just closed, Firefox went on to the video left paused in another)
        setResult(Presence::Gone, {}, {});
        return;
    } else if (music.size() == 1)
        tab = music.first(); // the only one: it plays, the file just hasn't the new song yet
    else if (music.isEmpty() && fresh) {
        setResult(Presence::Gone, {}, {}); // no YouTube Music tab left
        return;
    }
    if (!tab)
        return; // can't tell yet: what was known stays

    const QString uri = YtmLink::normalize(tab->url.toString());
    const QString video = tab == match ? QUrlQuery(tab->url).queryItemValue(QStringLiteral("v")) : QString();
    setResult(Presence::Here, YtmLink::isPlaylist(uri) ? uri : QString(), video);
}

void BrowserNowPlaying::setResult(Presence presence, const QString &list, const QString &video)
{
    if (presence == m_presence && list == m_list && video == m_video)
        return;
    m_presence = presence;
    m_list = list;
    m_video = video;
    static const char *names[] = { "unknown", "YouTube Music", "not YouTube Music" };
    qDebug().noquote() << "[ytm] browser plays:" << names[int(presence)] << (list.isEmpty() ? QString() : list)
                       << (video.isEmpty() ? QString() : QStringLiteral("v=") + video);
    emit changed();
}
