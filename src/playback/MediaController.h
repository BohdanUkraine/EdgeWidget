#pragma once

#include "app/MediaState.h"

#include <QDeadlineTimer>
#include <QObject>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class LocalPlayer;
class SpotifyClient;
class YouTubeMusicPlayer;

class MediaController : public QObject
{
    Q_OBJECT

public:
    explicit MediaController(QObject *parent = nullptr);
    ~MediaController() override;

    const MediaState &state() const { return m_state; }
    void setRemote(SpotifyClient *spotify);
    // YouTube Music's state and commands: only ever through this (its extension in the browser).
    // The system's media sessions are Spotify's app alone.
    void setYouTubeMusic(YouTubeMusicPlayer *player);
    MediaSource source() const { return m_source; }
    // The service to follow and command from now on (remembered across restarts). Pause the one
    // playing first, if it should stop: this only switches over.
    void setSource(MediaSource source);

public slots:
    void togglePlayPause();
    void next();
    void previous();
    void toggleShuffle();
    void cycleRepeat();
    void seek(qint64 positionMs);
    void setPlaying(bool playing);
    void setShuffle(bool on);
    void setRepeat(int mode);

signals:
    void stateChanged(const MediaState &state);
    void sourceChanged(MediaSource source);

private:
    enum class AfterLaunch { None, Play, Next, Previous };

    struct Pending
    {
        std::optional<bool> playing;
        std::optional<bool> shuffle;
        std::optional<int> repeat;
        std::optional<qint64> positionMs;
        qint64 positionSetAtMs = 0;
        QString trackKey;
        QDeadlineTimer until;
    };

    void scheduleRefresh();
    void refresh();
    void command(std::function<void(LocalPlayer &)> fn);
    void publish(MediaState state);
    void onLocalState(const MediaState &state);
    void onYouTubeMusic();
    bool followingYouTubeMusic() const { return m_source == MediaSource::YouTubeMusic && m_ytm; }
    void pollRemote();
    void scheduleRemotePoll();
    bool remoteActive() const;
    bool needsLaunch(AfterLaunch then);
    void runAfterLaunch(AfterLaunch action);
    void publishOptimistic();

    QThread m_thread;
    QObject *m_worker = nullptr;
    std::unique_ptr<LocalPlayer> m_player;
    std::atomic<bool> m_refreshQueued{ false };
    MediaState m_state;
    Pending m_pending;

    MediaSource m_source = MediaSource::Spotify;
    QDeadlineTimer m_sourceSettling; // after setSource: Spotify still being paused isn't it starting

    SpotifyClient *m_remote = nullptr;
    bool m_localAvailable = false;
    MediaState m_remoteState;
    QString m_remoteImageUrl;
    QImage m_remoteCover;
    QTimer m_remotePoll;
    AfterLaunch m_afterLaunch = AfterLaunch::None;
    bool m_spotifyWasPlaying = false;

    YouTubeMusicPlayer *m_ytm = nullptr;
    QString m_ytmArtworkUrl;
    QImage m_ytmCover;
    QString m_ytmCoverVideo; // the song m_ytmCover is (or is on its way) for
};
