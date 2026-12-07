#include "playback/MediaController.h"

#include "platform/LocalPlayer.h"
#include "spotify/SpotifyClient.h"
#include "spotify/SpotifyLauncher.h"
#include "youtube/YouTubeMusicPlayer.h"

#include <QSettings>

#include <algorithm>

namespace {
constexpr int kFallbackPollMs = 1000;
constexpr int kOptimisticMs = 2500;
constexpr int kSourceSettleMs = 5000;
const QString kSourceKey = QStringLiteral("media/source");
}

MediaController::MediaController(QObject *parent)
    : QObject(parent)
{
    m_source = QSettings().value(kSourceKey).toInt() == int(MediaSource::YouTubeMusic) ? MediaSource::YouTubeMusic
                                                                                      : MediaSource::Spotify;
    m_worker = new QObject;
    m_worker->moveToThread(&m_thread);
    connect(&m_thread, &QThread::finished, m_worker, &QObject::deleteLater);
    m_thread.start();

    QMetaObject::invokeMethod(m_worker, [this] {
        m_player = LocalPlayer::create([this] { scheduleRefresh(); });
        auto *timer = new QTimer(m_worker);
        connect(timer, &QTimer::timeout, m_worker, [this] { refresh(); });
        timer->start(kFallbackPollMs);
        refresh();
    });
}

MediaController::~MediaController()
{
    QMetaObject::invokeMethod(m_worker, [this] { m_player.reset(); }, Qt::BlockingQueuedConnection);
    m_thread.quit();
    m_thread.wait();
}

void MediaController::scheduleRefresh()
{
    if (m_refreshQueued.exchange(true))
        return;
    QMetaObject::invokeMethod(m_worker, [this] {
        m_refreshQueued = false;
        refresh();
    });
}

void MediaController::refresh()
{
    if (!m_player)
        return;
    MediaState st;
    try {
        st = m_player->poll();
    } catch (...) {
        m_player->reset();
    }
    QMetaObject::invokeMethod(this, [this, st] { onLocalState(st); });
}

void MediaController::publish(MediaState st)
{
    Pending &p = m_pending;
    if (p.until.hasExpired()) {
        p = {};
    } else {
        if (p.playing) {
            if (st.playing == *p.playing)
                p.playing.reset();
            else
                st.playing = *p.playing;
        }
        if (p.shuffle) {
            if (st.shuffle == *p.shuffle)
                p.shuffle.reset();
            else
                st.shuffle = *p.shuffle;
        }
        if (p.repeat) {
            if (st.repeat == *p.repeat)
                p.repeat.reset();
            else
                st.repeat = *p.repeat;
        }
        if (p.positionMs) {
            const qint64 now = MediaState::nowMs();
            const qint64 expected = *p.positionMs + (st.playing ? now - p.positionSetAtMs : 0);
            if (st.trackKey() != p.trackKey || std::abs(st.positionNow() - expected) < 1500) {
                p.positionMs.reset();
            } else {
                st.positionMs = expected;
                st.sampledAtMs = now;
            }
        }
    }
    m_state = st;
    emit stateChanged(m_state);
}

void MediaController::publishOptimistic()
{
    m_pending.until = QDeadlineTimer(kOptimisticMs);
    emit stateChanged(m_state);
}

void MediaController::command(std::function<void(LocalPlayer &)> fn)
{
    QMetaObject::invokeMethod(m_worker, [this, fn = std::move(fn)] {
        if (!m_player)
            return;
        try {
            fn(*m_player);
        } catch (...) {
            m_player->reset();
        }
        scheduleRefresh();
    });
}

void MediaController::setRemote(SpotifyClient *spotify)
{
    m_remote = spotify;
    m_remotePoll.setInterval(3000);
    connect(&m_remotePoll, &QTimer::timeout, this, &MediaController::pollRemote);
}

void MediaController::setYouTubeMusic(YouTubeMusicPlayer *player)
{
    m_ytm = player;
    connect(player, &YouTubeMusicPlayer::changed, this, &MediaController::onYouTubeMusic);
    onYouTubeMusic();
}

void MediaController::setSource(MediaSource source)
{
    if (source == m_source)
        return;
    m_source = source;
    QSettings().setValue(kSourceKey, int(source));
    m_sourceSettling = QDeadlineTimer(kSourceSettleMs);
    m_pending = {};
    if (source != MediaSource::Spotify) {
        m_remotePoll.stop();
        m_remoteState = {};
    }
    emit sourceChanged(source);
    if (followingYouTubeMusic())
        onYouTubeMusic();
    else
        scheduleRefresh();
}

void MediaController::onYouTubeMusic()
{
    if (!followingYouTubeMusic())
        return;
    const YouTubeMusicPlayer::Now &now = m_ytm->now();
    if (now.artworkUrl != m_ytmArtworkUrl) {
        m_ytmArtworkUrl = now.artworkUrl;
        if (now.videoId != m_ytmCoverVideo)
            m_ytmCover = {}; // another song: not its cover (the same song's better one replaces it once here)
        m_ytmCoverVideo = now.videoId;
        if (!now.artworkUrl.isEmpty() && m_remote) {
            const QString url = now.artworkUrl;
            m_remote->fetchImage(url, this, [this, url](const QImage &image) {
                if (url != m_ytmArtworkUrl)
                    return;
                m_ytmCover = image;
                onYouTubeMusic();
            });
        }
    }
    MediaState st;
    st.source = MediaSource::YouTubeMusic;
    st.available = now.available;
    if (now.available) {
        st.trackUri = QStringLiteral("ytm:track:") + now.videoId;
        st.title = now.title;
        st.artist = now.artist;
        st.album = now.album;
        st.cover = m_ytmCover;
        st.playing = now.playing;
        st.repeat = now.repeat;
        st.positionMs = now.positionMs;
        st.durationMs = now.durationMs;
        st.sampledAtMs = now.sampledAtMs;
    }
    publish(st);
}

// The system's media sessions: Spotify's app only.
void MediaController::onLocalState(const MediaState &state)
{
    const bool spotifyPlaying = state.available && state.playing;
    const bool started = spotifyPlaying && !m_spotifyWasPlaying;
    m_spotifyWasPlaying = spotifyPlaying;
    m_localAvailable = state.available;
    if (followingYouTubeMusic()) {
        // Spotify started by itself (its own button, its library): it takes the widget along and
        // YouTube Music's tab pauses, one player at a time. Not just after the widget went over to
        // YouTube Music: Spotify is still being paused then.
        if (!started || !m_sourceSettling.hasExpired())
            return;
        if (m_ytm->now().playing)
            m_ytm->setPlaying(false);
        qInfo("[media] Spotify started playing: following it");
        m_source = MediaSource::Spotify;
        QSettings().setValue(kSourceKey, int(m_source));
        m_pending = {};
        emit sourceChanged(m_source);
    }
    if (state.available) {
        m_remotePoll.stop();
        m_remoteState = {};
        if (!state.title.isEmpty())
            SpotifyLauncher::instance().finished();
        if (m_afterLaunch != AfterLaunch::None) {
            const AfterLaunch action = std::exchange(m_afterLaunch, AfterLaunch::None);
            QTimer::singleShot(700, this, [this, action] { runAfterLaunch(action); });
        }
        publish(state);
        return;
    }
    if (m_remote && m_remote->isConnected() && !m_remotePoll.isActive()) {
        m_remotePoll.start();
        pollRemote();
    }
    publish(m_remoteState.available ? m_remoteState : state);
}

void MediaController::pollRemote()
{
    if (!m_remote || !m_remote->isConnected() || m_localAvailable || m_source != MediaSource::Spotify)
        return;
    m_remote->fetchPlayback([this](MediaState st, const QString &coverUrl) {
        if (m_localAvailable || m_source != MediaSource::Spotify)
            return;
        if (coverUrl != m_remoteImageUrl) {
            m_remoteImageUrl = coverUrl;
            m_remoteCover = {};
            if (!coverUrl.isEmpty()) {
                m_remote->fetchImage(coverUrl, this, [this, coverUrl](const QImage &img) {
                    if (coverUrl != m_remoteImageUrl || m_localAvailable)
                        return;
                    m_remoteCover = img;
                    m_remoteState.cover = img;
                    publish(m_remoteState);
                });
            }
        }
        st.cover = m_remoteCover;
        m_remoteState = st;
        publish(st);
    });
}
void MediaController::scheduleRemotePoll()
{
    QTimer::singleShot(600, this, &MediaController::pollRemote);
}

bool MediaController::remoteActive() const
{
    return m_source == MediaSource::Spotify && !m_localAvailable && m_remote && m_remote->isConnected()
           && m_remoteState.available;
}

bool MediaController::needsLaunch(AfterLaunch then)
{
    if (m_localAvailable || remoteActive() || m_source != MediaSource::Spotify)
        return false;
    if (SpotifyLauncher::instance().launch())
        m_afterLaunch = then;
    return true;
}

void MediaController::runAfterLaunch(AfterLaunch action)
{
    command([action](LocalPlayer &p) {
        switch (action) {
        case AfterLaunch::Play: p.play(); break;
        case AfterLaunch::Next: p.next(); break;
        case AfterLaunch::Previous: p.previous(); break;
        case AfterLaunch::None: break;
        }
    });
}

void MediaController::togglePlayPause()
{
    if (followingYouTubeMusic() && !m_state.available) {
        m_ytm->resume(); // its tab closed: the song that played, from where it stopped
        return;
    }
    if (needsLaunch(AfterLaunch::Play))
        return;
    m_state.positionMs = m_state.positionNow();
    m_state.sampledAtMs = MediaState::nowMs();
    m_state.playing = !m_state.playing;
    m_pending.playing = m_state.playing;
    publishOptimistic();
    if (followingYouTubeMusic()) {
        m_ytm->setPlaying(m_state.playing);
        return;
    }
    if (remoteActive()) {
        m_remote->playerCommand("PUT", m_state.playing ? "/me/player/play" : "/me/player/pause");
        scheduleRemotePoll();
        return;
    }
    command([](LocalPlayer &p) { p.togglePlayPause(); });
}

void MediaController::next()
{
    if (needsLaunch(AfterLaunch::Next) || (followingYouTubeMusic() && !m_state.available))
        return;
    m_state.positionMs = 0;
    m_state.sampledAtMs = MediaState::nowMs();
    emit stateChanged(m_state);
    if (followingYouTubeMusic()) {
        m_ytm->next();
        return;
    }
    if (remoteActive()) {
        m_remote->playerCommand("POST", "/me/player/next");
        scheduleRemotePoll();
        return;
    }
    command([](LocalPlayer &p) { p.next(); });
}

void MediaController::previous()
{
    if (needsLaunch(AfterLaunch::Previous) || (followingYouTubeMusic() && !m_state.available))
        return;
    m_state.positionMs = 0;
    m_state.sampledAtMs = MediaState::nowMs();
    emit stateChanged(m_state);
    if (followingYouTubeMusic()) {
        m_ytm->previous();
        return;
    }
    if (remoteActive()) {
        m_remote->playerCommand("POST", "/me/player/previous");
        scheduleRemotePoll();
        return;
    }
    command([](LocalPlayer &p) { p.previous(); });
}

void MediaController::toggleShuffle()
{
    if (followingYouTubeMusic()) {
        if (m_state.available)
            m_ytm->shuffle(); // YouTube Music shuffles what's queued: an action, no state to show
        return;
    }
    if (!m_localAvailable && !remoteActive())
        return;
    const bool shuffle = !m_state.shuffle;
    m_state.shuffle = shuffle;
    m_pending.shuffle = shuffle;
    publishOptimistic();
    if (remoteActive()) {
        m_remote->playerCommand("PUT", QStringLiteral("/me/player/shuffle?state=%1").arg(shuffle ? "true" : "false"));
        scheduleRemotePoll();
        return;
    }
    command([shuffle](LocalPlayer &p) { p.setShuffle(shuffle); });
}

void MediaController::cycleRepeat()
{
    static constexpr int nextMode[] = { 2, 0, 1 };
    setRepeat(nextMode[std::clamp(m_state.repeat, 0, 2)]);
}

void MediaController::setRepeat(int mode)
{
    if (followingYouTubeMusic() ? !m_state.available : !m_localAvailable && !remoteActive())
        return;
    m_state.repeat = mode;
    m_pending.repeat = mode;
    publishOptimistic();
    if (followingYouTubeMusic()) {
        m_ytm->setRepeat(mode);
        return;
    }
    if (remoteActive()) {
        static const char *names[] = { "off", "track", "context" };
        m_remote->playerCommand("PUT", QStringLiteral("/me/player/repeat?state=%1").arg(names[mode]));
        scheduleRemotePoll();
        return;
    }
    command([mode](LocalPlayer &p) { p.setRepeat(mode); });
}

void MediaController::seek(qint64 positionMs)
{
    if (followingYouTubeMusic() ? !m_state.available : !m_localAvailable && !remoteActive())
        return;
    m_state.positionMs = positionMs;
    m_state.sampledAtMs = MediaState::nowMs();
    m_pending.positionMs = positionMs;
    m_pending.positionSetAtMs = m_state.sampledAtMs;
    m_pending.trackKey = m_state.trackKey();
    publishOptimistic();
    if (followingYouTubeMusic()) {
        m_ytm->seek(positionMs);
        return;
    }
    if (remoteActive()) {
        m_remote->playerCommand("PUT", QStringLiteral("/me/player/seek?position_ms=%1").arg(positionMs));
        scheduleRemotePoll();
        return;
    }
    command([positionMs](LocalPlayer &p) { p.seek(positionMs); });
}

void MediaController::setPlaying(bool playing)
{
    if (m_state.available ? playing != m_state.playing : playing)
        togglePlayPause();
}

void MediaController::setShuffle(bool on)
{
    if (on != m_state.shuffle)
        toggleShuffle();
}
