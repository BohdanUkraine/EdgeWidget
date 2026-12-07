#include "playback/MusicLibrary.h"

#include "playback/MediaController.h"
#include "spotify/SpotifyClient.h"
#include "youtube/YouTubeMusicClient.h"
#include "youtube/YtmLink.h"

#include <algorithm>

MusicLibrary::MusicLibrary(MediaController *media, SpotifyClient *spotify, YouTubeMusicClient *youtubeMusic,
                           QObject *parent)
    : QObject(parent)
    , m_media(media)
    , m_spotify(spotify)
    , m_ytm(youtubeMusic)
{
    media->setYouTubeMusic(youtubeMusic->player());
    connect(spotify, &SpotifyClient::libraryChanged, this, &MusicLibrary::rebuild);
    connect(youtubeMusic, &YouTubeMusicClient::libraryChanged, this, &MusicLibrary::rebuild);
    connect(spotify, &SpotifyClient::activeChanged, this, &MusicLibrary::activeChanged);
    connect(youtubeMusic, &YouTubeMusicClient::activeChanged, this, &MusicLibrary::activeChanged);
    connect(spotify, &SpotifyClient::connectedChanged, this, [this] {
        rebuild();
        emit connectedChanged();
    });
    connect(youtubeMusic, &YouTubeMusicClient::connectedChanged, this, [this] {
        rebuild();
        emit connectedChanged();
    });
    connect(media, &MediaController::sourceChanged, this, &MusicLibrary::activeChanged);
    rebuild();
}

MediaSource MusicLibrary::sourceOf(const QString &uri)
{
    return YtmLink::isYtm(uri) ? MediaSource::YouTubeMusic : MediaSource::Spotify;
}

bool MusicLibrary::isConnected() const
{
    return m_spotify->isConnected() || m_ytm->isConnected();
}

bool MusicLibrary::isConnected(MediaSource source) const
{
    return source == MediaSource::YouTubeMusic ? m_ytm->isConnected() : m_spotify->isConnected();
}

bool MusicLibrary::isLoading() const
{
    return (m_spotify->isConnected() && m_spotify->isLoading()) || (m_ytm->isConnected() && m_ytm->isLoading());
}

void MusicLibrary::rebuild()
{
    const QList<LibraryItem> spotify = m_spotify->isConnected() ? m_spotify->library() : QList<LibraryItem>();
    const QList<LibraryItem> ytm = m_ytm->isConnected() ? m_ytm->library() : QList<LibraryItem>();
    m_library.clear();
    m_library.reserve(spotify.size() + ytm.size());
    // Spotify keeps its pins first (then what played last); YouTube Music's lists go after the pins
    const auto firstUnpinned = std::find_if(spotify.begin(), spotify.end(), [](const LibraryItem &i) {
        return i.pin < 0 && i.folder.isEmpty();
    });
    m_library.append(QList<LibraryItem>(spotify.begin(), firstUnpinned));
    m_library += ytm;
    m_library.append(QList<LibraryItem>(firstUnpinned, spotify.end()));
    emit libraryChanged();
}

QString MusicLibrary::activeUri() const
{
    return m_media->source() == MediaSource::YouTubeMusic ? m_ytm->activeUri() : m_spotify->activeUri();
}

void MusicLibrary::switchTo(MediaSource source)
{
    const MediaState &state = m_media->state();
    // YouTube Music to YouTube Music: its tab switches to the new list by itself
    if (m_media->source() != source && state.available && state.playing)
        m_media->setPlaying(false);
    m_media->setSource(source);
}

bool MusicLibrary::play(const QString &link)
{
    const QString ytm = YtmLink::normalize(link);
    const QString spotify = ytm.isEmpty() ? SpotifyClient::contextUri(link) : QString();
    if (ytm.isEmpty() && !spotify.startsWith(QLatin1String("spotify:")))
        return false;
    switchTo(ytm.isEmpty() ? MediaSource::Spotify : MediaSource::YouTubeMusic);
    if (!ytm.isEmpty())
        return m_ytm->play(ytm);
    m_spotify->play(spotify);
    return true;
}

void MusicLibrary::playTrack(const LibraryItem &context, const QList<Track> &tracks, int index)
{
    const MediaSource source = sourceOf(context.uri);
    switchTo(source);
    if (source == MediaSource::YouTubeMusic)
        m_ytm->playTrack(context, tracks, index);
    else
        m_spotify->playTrack(context, tracks, index);
}

void MusicLibrary::fetchTracks(const LibraryItem &item, std::function<void(const QList<Track> &, bool)> done,
                               std::function<void(const QList<Track> &)> progress)
{
    if (sourceOf(item.uri) == MediaSource::YouTubeMusic)
        m_ytm->fetchTracks(item, std::move(done), std::move(progress));
    else
        m_spotify->fetchTracks(item, std::move(done), std::move(progress));
}

void MusicLibrary::fetchImage(const QString &url, QObject *context, std::function<void(const QImage &)> done)
{
    m_spotify->fetchImage(url, context, std::move(done)); // any https image: no account needed
}
