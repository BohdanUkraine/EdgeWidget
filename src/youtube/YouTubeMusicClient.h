#pragma once

#include "app/LibraryTypes.h"

#include <QHash>
#include <QList>
#include <QNetworkAccessManager>
#include <QObject>
#include <QString>
#include <QUrl>

#include <functional>

class GoogleAuth;
class YouTubeMusicPlayer;

// YouTube Music through the YouTube Data API (read-only Google sign-in): the account's Liked
// music and its own playlists, with their tracks. Only music: a video YouTube doesn't file under
// music is no song YouTube Music plays, so it isn't listed, and a playlist with no music in it
// isn't either. Playing and what plays go through player() (the widget's extension in the browser).
class YouTubeMusicClient : public QObject
{
    Q_OBJECT

public:
    explicit YouTubeMusicClient(QObject *parent = nullptr);

    QString clientId() const;
    QString clientSecret() const;
    bool hasClient() const;
    void setClient(const QString &id, const QString &secret);
    bool isConnected() const;
    void login();
    void logout();
    QString userName() const { return m_userName; }

    bool isLoading() const { return m_loading; }
    const QList<LibraryItem> &library() const { return m_library; }
    void refreshLibrary();
    void fetchTracks(const LibraryItem &item, std::function<void(const QList<Track> &tracks, bool ok)> done,
                     std::function<void(const QList<Track> &tracks)> progress = {});
    // From the library, else the playlist's own page in the API (anyone's public list, an album);
    // an empty uri when neither knows it.
    void fetchItem(const QString &uri, std::function<void(const LibraryItem &item)> done);

    // uri: "ytm:…" (YtmLink::normalize). False when it is not a YouTube Music link.
    bool play(const QString &uri);
    void playTrack(const LibraryItem &context, const QList<Track> &tracks, int index);
    QString activeUri() const; // the list playing, as player() has it
    // What plays and its commands, through the widget's extension in the browser.
    YouTubeMusicPlayer *player() const { return m_player; }

signals:
    void connectedChanged(bool connected);
    void libraryChanged();
    void activeChanged();
    void error(const QString &message);
    // YouTube Data API v3 is off in the client's Google Cloud project; enableUrl turns it on there.
    void apiDisabled(const QUrl &enableUrl);

private:
    using Reply = std::function<void(int status, const QByteArray &body)>;

    void get(const QString &path, Reply done, int attempt = 0);
    void fetchUser();
    void fetchPlaylists(const QString &pageToken, QList<LibraryItem> collected,
                        std::function<void(QList<LibraryItem>, bool ok)> done);
    void fetchLikedPage(const QString &pageToken, QList<Track> collected, int gen,
                        std::function<void(const QList<Track> &, bool)> done,
                        std::function<void(const QList<Track> &)> progress);
    void fetchItemsPage(const QString &playlistId, const QString &pageToken, QList<Track> collected, int gen,
                        std::function<void(const QList<Track> &, bool)> done,
                        std::function<void(const QList<Track> &)> progress);
    // Of one page of tracks (50 at most, one videos.list), the music, with durations.
    void keepMusic(QList<Track> tracks, int gen, std::function<void(const QList<Track> &, bool)> done);
    bool isMusicless(const LibraryItem &item) const;
    void checkMusic(); // the next of m_toCheck: has it any music at all
    void saveMusicless() const;

    void loadLibraryCache();
    void saveLibraryCache() const;
    void onLoggedOut(bool wasConnected);

    QNetworkAccessManager m_nam;
    GoogleAuth *m_auth;
    YouTubeMusicPlayer *m_player;
    int m_accountGen = 0; // moves on at logout: answers still under way are dropped

    QList<LibraryItem> m_library;
    bool m_loading = false;
    QString m_userName;
    QString m_activeUri; // as last told: activeChanged when the player's list changes

    struct CachedTracks
    {
        QString snapshot; // the playlist's etag when fetched; Liked: empty (fetched once a run)
        QList<Track> tracks;
    };
    QHash<QString, CachedTracks> m_tracks;
    struct TrackFetch // one page chain per uri; everyone who asked meanwhile shares it
    {
        QList<std::function<void(const QList<Track> &, bool)>> done;
        QList<std::function<void(const QList<Track> &)>> progress;
    };
    QHash<QString, TrackFetch> m_trackFetches;

    QHash<QString, QPair<QString, bool>> m_musicless; // playlist uri -> etag checked, no music in it
    QStringList m_toCheck;
    bool m_checking = false; // one check at a time, also across a refresh
};
