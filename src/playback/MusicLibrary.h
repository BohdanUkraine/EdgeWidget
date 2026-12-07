#pragma once

#include "app/LibraryTypes.h"
#include "app/MediaState.h"

#include <QImage>
#include <QList>
#include <QObject>

#include <functional>

class MediaController;
class SpotifyClient;
class YouTubeMusicClient;

// Spotify and YouTube Music as one library: the lists of both in one, and each call goes to the
// service the uri belongs to ("spotify:…" / "ytm:…"). What only Spotify has (artists' albums,
// devices, volume, what plays elsewhere) stays on SpotifyClient.
class MusicLibrary : public QObject
{
    Q_OBJECT

public:
    MusicLibrary(MediaController *media, SpotifyClient *spotify, YouTubeMusicClient *youtubeMusic,
                 QObject *parent = nullptr);

    SpotifyClient *spotify() const { return m_spotify; }
    YouTubeMusicClient *youtubeMusic() const { return m_ytm; }
    static MediaSource sourceOf(const QString &uri);

    bool isConnected() const; // either of them
    bool isConnected(MediaSource source) const;
    bool isLoading() const;
    // Spotify's pins first, then YouTube Music's lists, then the rest of Spotify's.
    const QList<LibraryItem> &library() const { return m_library; }
    // What plays now, in the service the widget follows.
    QString activeUri() const;

    // Plays it in its own service, pausing the other service first when that one plays: one
    // player at a time. False when it is no link either service knows.
    bool play(const QString &uri);
    void playTrack(const LibraryItem &context, const QList<Track> &tracks, int index);
    void fetchTracks(const LibraryItem &item, std::function<void(const QList<Track> &tracks, bool ok)> done,
                     std::function<void(const QList<Track> &tracks)> progress = {});
    void fetchImage(const QString &url, QObject *context, std::function<void(const QImage &)> done);

signals:
    void connectedChanged();
    void libraryChanged();
    void activeChanged();

private:
    void rebuild();
    void switchTo(MediaSource source);

    MediaController *m_media;
    SpotifyClient *m_spotify;
    YouTubeMusicClient *m_ytm;
    QList<LibraryItem> m_library;
};
