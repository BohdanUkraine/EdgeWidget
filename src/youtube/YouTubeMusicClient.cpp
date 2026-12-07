#include "youtube/YouTubeMusicClient.h"

#include "youtube/GoogleAuth.h"
#include "youtube/YouTubeMusicPlayer.h"
#include "youtube/YtmLink.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QNetworkReply>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QTimer>
#include <QUrlQuery>

#include <algorithm>

namespace {
const QString kApi = QStringLiteral("https://www.googleapis.com/youtube/v3");
const QString kLikedUri = QStringLiteral("ytm:playlist:LM"); // YouTube Music's own "Liked Music" list
constexpr int kMaxPages = 200; // 10000 items: a sanity ceiling
constexpr int kBatch = 50;     // the API's page size, and its limit of ids per videos.list

QString libraryCachePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/ytm_library.json";
}

QString musiclessPath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) + "/ytm_musicless.json";
}

const QString kMusicCategory = QStringLiteral("10"); // YouTube's "Music": what YouTube Music plays

QString pickThumb(const QJsonObject &thumbnails)
{
    // "medium" is the 16:9 frame itself (CoverCache keeps its square middle); "default" and "high"
    // are 4:3 with black bars above and below
    for (const char *key : { "medium", "high", "default" }) {
        const QString url = thumbnails.value(QLatin1String(key)).toObject().value("url").toString();
        if (!url.isEmpty())
            return url;
    }
    return {};
}

// "Artist - Topic" is the channel YouTube makes for an artist's songs: the artist is the name.
QString artistName(QString channel)
{
    static const QString topic = QStringLiteral(" - Topic");
    if (channel.endsWith(topic))
        channel.chop(topic.size());
    return channel;
}

qint64 parseDuration(const QString &iso) // ISO 8601, e.g. PT3M41S, PT1H2M, P1DT2H
{
    static const QRegularExpression re(
        QStringLiteral("^P(?:(\\d+)D)?(?:T(?:(\\d+)H)?(?:(\\d+)M)?(?:(\\d+)S)?)?$"));
    const QRegularExpressionMatch m = re.match(iso);
    if (!m.hasMatch())
        return 0;
    const qint64 s = m.captured(1).toLongLong() * 86400 + m.captured(2).toLongLong() * 3600
                     + m.captured(3).toLongLong() * 60 + m.captured(4).toLongLong();
    return s * 1000;
}

QString withPage(QString path, const QString &pageToken)
{
    if (!pageToken.isEmpty())
        path += QStringLiteral("&pageToken=") + QString::fromLatin1(QUrl::toPercentEncoding(pageToken));
    return path;
}

// Google's own link to turn the API on, from the error (its ErrorInfo); else the API's page in
// the client's project (a desktop client's id starts with the project number).
QUrl enableApiUrl(const QByteArray &body, const QString &clientId)
{
    const QJsonArray details = QJsonDocument::fromJson(body).object()["error"].toObject()["details"].toArray();
    for (const QJsonValue &d : details) {
        const QString url = d.toObject()["metadata"].toObject()["activationUrl"].toString();
        if (url.startsWith(QLatin1String("https://console.")))
            return QUrl(url);
    }
    QString page = QStringLiteral("https://console.cloud.google.com/apis/library/youtube.googleapis.com");
    const QString project = clientId.section(QLatin1Char('-'), 0, 0);
    static const QRegularExpression digits(QStringLiteral("^[0-9]+$"));
    if (digits.match(project).hasMatch())
        page += QStringLiteral("?project=") + project;
    return QUrl(page);
}

QString apiReason(const QByteArray &body)
{
    const QJsonObject err = QJsonDocument::fromJson(body).object().value("error").toObject();
    const QJsonArray errors = err.value("errors").toArray();
    return errors.isEmpty() ? err.value("status").toString() : errors.first().toObject().value("reason").toString();
}
}

YouTubeMusicClient::YouTubeMusicClient(QObject *parent)
    : QObject(parent)
    , m_auth(new GoogleAuth(&m_nam, this))
    , m_player(new YouTubeMusicPlayer(this))
{
    connect(m_player, &YouTubeMusicPlayer::changed, this, [this] {
        if (m_player->now().listUri != m_activeUri) {
            m_activeUri = m_player->now().listUri;
            emit activeChanged();
        }
    });
    connect(m_auth, &GoogleAuth::error, this, &YouTubeMusicClient::error);
    connect(m_auth, &GoogleAuth::loggedOut, this, &YouTubeMusicClient::onLoggedOut);
    connect(m_auth, &GoogleAuth::loggedIn, this, [this] {
        qInfo("[ytm] signed in");
        emit connectedChanged(true);
        fetchUser();
        refreshLibrary();
    });

    if (isConnected()) {
        loadLibraryCache();
        QTimer::singleShot(0, this, [this] {
            fetchUser();
            refreshLibrary();
        });
    }
}

QString YouTubeMusicClient::clientId() const { return m_auth->clientId(); }
QString YouTubeMusicClient::clientSecret() const { return m_auth->clientSecret(); }
bool YouTubeMusicClient::hasClient() const { return m_auth->hasClient(); }
void YouTubeMusicClient::setClient(const QString &id, const QString &secret) { m_auth->setClient(id, secret); }
bool YouTubeMusicClient::isConnected() const { return m_auth->isConnected(); }
void YouTubeMusicClient::login() { m_auth->login(); }
void YouTubeMusicClient::logout() { m_auth->logout(); }

void YouTubeMusicClient::onLoggedOut(bool wasConnected)
{
    ++m_accountGen;
    m_library.clear();
    m_tracks.clear();
    m_musicless.clear();
    m_toCheck.clear();
    m_checking = false;
    QFile::remove(musiclessPath());
    m_userName.clear();
    m_loading = false;
    for (const TrackFetch &fetch : std::exchange(m_trackFetches, {})) {
        for (const auto &done : fetch.done)
            done({}, false);
    }
    saveLibraryCache();
    if (wasConnected)
        emit connectedChanged(false);
    emit libraryChanged();
}

void YouTubeMusicClient::loadLibraryCache()
{
    QFile checked(musiclessPath());
    if (checked.open(QIODevice::ReadOnly)) {
        const QJsonObject o = QJsonDocument::fromJson(checked.readAll()).object();
        for (auto it = o.begin(); it != o.end(); ++it)
            m_musicless.insert(it.key(), { it->toObject()["etag"].toString(), it->toObject()["none"].toBool() });
    }
    QFile f(libraryCachePath());
    if (!f.open(QIODevice::ReadOnly))
        return;
    const QJsonObject root = QJsonDocument::fromJson(f.readAll()).object();
    m_userName = root.value("user").toString();
    m_library.clear();
    for (const QJsonValue &v : root.value("items").toArray()) {
        const QJsonArray a = v.toArray();
        LibraryItem item;
        item.kind = LibraryItem::Kind(a.at(0).toInt());
        item.uri = a.at(1).toString();
        item.name = a.at(2).toString();
        item.owner = a.at(3).toString();
        item.imageUrl = a.at(4).toString();
        item.snapshot = a.at(5).toString();
        item.total = a.at(6).toInt(-1);
        if (YtmLink::isYtm(item.uri))
            m_library.append(item);
    }
}

void YouTubeMusicClient::saveLibraryCache() const
{
    QDir().mkpath(QFileInfo(libraryCachePath()).absolutePath());
    QJsonArray items;
    for (const LibraryItem &i : m_library)
        items.append(QJsonArray{ int(i.kind), i.uri, i.name, i.owner, i.imageUrl, i.snapshot, i.total });
    QFile f(libraryCachePath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(QJsonObject{ { "user", m_userName }, { "items", items } }).toJson(QJsonDocument::Compact));
}

void YouTubeMusicClient::get(const QString &path, Reply done, int attempt)
{
    const int gen = m_accountGen;
    m_auth->withToken([this, path, done, attempt, gen](const QString &token) {
        if (gen != m_accountGen)
            return;
        if (token.isEmpty()) {
            done(401, {});
            return;
        }
        QNetworkRequest req{ QUrl(kApi + path) };
        req.setRawHeader("Authorization", "Bearer " + token.toUtf8());
        QNetworkReply *reply = m_nam.get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply, path, done, attempt, gen] {
            reply->deleteLater();
            if (gen != m_accountGen)
                return;
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            const QByteArray body = reply->readAll();
            if (status == 401 && attempt == 0) {
                m_auth->invalidateToken();
                get(path, done, 1);
                return;
            }
            if (status != 200) {
                const QString reason = apiReason(body);
                qDebug().noquote() << "[ytm] GET" << path.section('?', 0, 0) << "->" << status << reason;
                if (status == 0)
                    emit error(tr("Немає з'єднання з YouTube: %1").arg(reply->errorString()));
                else if (reason == QLatin1String("quotaExceeded"))
                    emit error(tr("YouTube: денний ліміт запитів вичерпано, спробуй завтра"));
                else if (reason == QLatin1String("accessNotConfigured") || reason == QLatin1String("SERVICE_DISABLED"))
                    emit apiDisabled(enableApiUrl(body, m_auth->clientId()));
            }
            done(status, body);
        });
    });
}

void YouTubeMusicClient::fetchUser()
{
    get(QStringLiteral("/channels?part=snippet&mine=true"), [this](int status, const QByteArray &body) {
        if (status != 200)
            return;
        const QJsonArray items = QJsonDocument::fromJson(body).object().value("items").toArray();
        const QString name = items.isEmpty() ? QString()
                                             : items.first().toObject()["snippet"].toObject()["title"].toString();
        if (name != m_userName) {
            m_userName = name;
            saveLibraryCache();
            emit libraryChanged(); // the settings show the name
        }
    });
}

void YouTubeMusicClient::refreshLibrary()
{
    if (!isConnected() || m_loading)
        return;
    m_loading = true;
    m_tracks.remove(kLikedUri); // Liked has no etag: a refresh is when it is asked again
    emit libraryChanged();
    fetchPlaylists({}, {}, [this](QList<LibraryItem> playlists, bool ok) {
        m_loading = false;
        if (!ok) { // offline, the API off: what was there stays (Liked can't load either)
            emit libraryChanged();
            return;
        }
        LibraryItem liked;
        liked.kind = LibraryItem::Liked;
        liked.uri = kLikedUri;
        liked.name = tr("Улюблені треки");
        liked.owner = QStringLiteral("YouTube Music");
        m_library = { liked };
        m_toCheck.clear();
        int hidden = 0;
        for (const LibraryItem &p : std::as_const(playlists)) {
            if (isMusicless(p)) {
                ++hidden;
                continue;
            }
            m_library.append(p);
            const auto checked = m_musicless.constFind(p.uri);
            if (checked == m_musicless.cend() || checked->first != p.snapshot)
                m_toCheck.append(p.uri);
        }
        qInfo().noquote() << "[ytm] library:" << playlists.size() - hidden << "playlists," << hidden
                          << "without music left out," << m_toCheck.size() << "to check";
        saveLibraryCache();
        emit libraryChanged();
        checkMusic();
    });
}

bool YouTubeMusicClient::isMusicless(const LibraryItem &item) const
{
    if (item.kind != LibraryItem::Playlist)
        return false;
    if (item.total == 0)
        return true;
    const auto it = m_musicless.constFind(item.uri);
    return it != m_musicless.cend() && it->first == item.snapshot && it->second;
}

// One playlist at a time, only those not checked at their current etag yet. Its tracks stay
// fetched: opening it afterwards takes no request.
void YouTubeMusicClient::checkMusic()
{
    while (!m_checking && !m_toCheck.isEmpty()) {
        const QString uri = m_toCheck.takeFirst();
        const auto it = std::find_if(m_library.cbegin(), m_library.cend(),
                                     [&uri](const LibraryItem &i) { return i.uri == uri; });
        if (it == m_library.cend())
            continue;
        const LibraryItem item = *it;
        const int gen = m_accountGen;
        m_checking = true;
        fetchTracks(item, [this, item, gen](const QList<Track> &tracks, bool ok) {
            if (gen != m_accountGen)
                return;
            m_checking = false;
            if (!ok)
                return; // offline, the quota: the rest waits for the next refresh
            m_musicless.insert(item.uri, { item.snapshot, tracks.isEmpty() });
            saveMusicless();
            if (tracks.isEmpty()) {
                qDebug().noquote() << "[ytm] no music in" << item.uri << "- left out";
                m_library.erase(std::remove_if(m_library.begin(), m_library.end(),
                                               [&item](const LibraryItem &i) { return i.uri == item.uri; }),
                                m_library.end());
                saveLibraryCache();
                emit libraryChanged();
            }
            checkMusic();
        });
        return;
    }
}

void YouTubeMusicClient::saveMusicless() const
{
    QJsonObject o;
    for (auto it = m_musicless.cbegin(); it != m_musicless.cend(); ++it)
        o.insert(it.key(), QJsonObject{ { "etag", it->first }, { "none", it->second } });
    QDir().mkpath(QFileInfo(musiclessPath()).absolutePath());
    QFile f(musiclessPath());
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate))
        f.write(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

void YouTubeMusicClient::fetchPlaylists(const QString &pageToken, QList<LibraryItem> collected,
                                        std::function<void(QList<LibraryItem>, bool)> done)
{
    const QString path = withPage(QStringLiteral("/playlists?part=snippet,contentDetails&mine=true&maxResults=%1").arg(kBatch),
                                  pageToken);
    get(path, [this, collected, done](int status, const QByteArray &body) mutable {
        if (status != 200) {
            // 404: an account without a YouTube channel has no playlists of its own; Liked still shows
            if (status >= 400 && status != 401 && status != 403 && status != 404)
                emit error(tr("YouTube: не вдалося завантажити плейлисти (%1)").arg(status));
            done(collected, status == 404);
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(body).object();
        for (const QJsonValue &v : o.value("items").toArray()) {
            const QJsonObject p = v.toObject();
            const QJsonObject snippet = p["snippet"].toObject();
            LibraryItem item;
            item.kind = LibraryItem::Playlist;
            item.uri = QStringLiteral("ytm:playlist:") + p["id"].toString();
            item.name = snippet["title"].toString();
            item.owner = snippet["channelTitle"].toString();
            item.imageUrl = pickThumb(snippet["thumbnails"].toObject());
            item.snapshot = p["etag"].toString();
            item.total = p["contentDetails"].toObject()["itemCount"].toInt(-1);
            collected.append(item);
        }
        const QString next = o.value("nextPageToken").toString();
        if (next.isEmpty() || collected.size() >= kMaxPages * kBatch)
            done(collected, true);
        else
            fetchPlaylists(next, collected, done);
    });
}

void YouTubeMusicClient::fetchTracks(const LibraryItem &item, std::function<void(const QList<Track> &, bool)> done,
                                     std::function<void(const QList<Track> &)> progress)
{
    if (!YtmLink::isPlaylist(item.uri) || !isConnected()) {
        done({}, false);
        return;
    }
    QString snapshot = item.snapshot;
    if (snapshot.isEmpty()) { // asked by uri alone (the record player): the library knows the etag
        const auto it = std::find_if(m_library.begin(), m_library.end(),
                                     [&](const LibraryItem &i) { return i.uri == item.uri; });
        if (it != m_library.end())
            snapshot = it->snapshot;
    }
    const auto cached = m_tracks.constFind(item.uri);
    if (cached != m_tracks.constEnd() && cached->snapshot == snapshot) {
        done(cached->tracks, true);
        return;
    }

    const QString uri = item.uri;
    const bool running = m_trackFetches.contains(uri);
    TrackFetch &fetch = m_trackFetches[uri];
    fetch.done.append(done);
    if (progress)
        fetch.progress.append(progress);
    if (running)
        return;

    const int gen = m_accountGen;
    auto finish = [this, uri, snapshot, gen](const QList<Track> &tracks, bool ok) {
        if (gen != m_accountGen)
            return;
        if (ok)
            m_tracks.insert(uri, { snapshot, tracks });
        for (const auto &d : m_trackFetches.take(uri).done)
            d(tracks, ok);
    };
    auto onPage = [this, uri, gen](const QList<Track> &tracks) {
        if (gen != m_accountGen)
            return;
        for (const auto &p : m_trackFetches.value(uri).progress)
            p(tracks);
    };
    if (uri == kLikedUri)
        fetchLikedPage({}, {}, gen, finish, onPage);
    else
        fetchItemsPage(YtmLink::id(uri), {}, {}, gen, finish, onPage);
}

// The liked videos that are music (category 10): what YouTube Music lists as Liked Music, give or
// take a video liked on YouTube that is filed under music too.
void YouTubeMusicClient::fetchLikedPage(const QString &pageToken, QList<Track> collected, int gen,
                                        std::function<void(const QList<Track> &, bool)> done,
                                        std::function<void(const QList<Track> &)> progress)
{
    const QString path = withPage(
        QStringLiteral("/videos?part=snippet,contentDetails&myRating=like&maxResults=%1").arg(kBatch), pageToken);
    get(path, [this, collected, gen, done, progress](int status, const QByteArray &body) mutable {
        if (gen != m_accountGen)
            return;
        if (status != 200) {
            done(collected, false);
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(body).object();
        for (const QJsonValue &v : o.value("items").toArray()) {
            const QJsonObject video = v.toObject();
            const QJsonObject snippet = video["snippet"].toObject();
            if (snippet["categoryId"].toString() != kMusicCategory)
                continue;
            Track t;
            t.uri = QStringLiteral("ytm:track:") + video["id"].toString();
            t.name = snippet["title"].toString();
            t.artists = artistName(snippet["channelTitle"].toString());
            t.durationMs = parseDuration(video["contentDetails"].toObject()["duration"].toString());
            t.imageUrl = pickThumb(snippet["thumbnails"].toObject());
            collected.append(t);
        }
        const QString next = o.value("nextPageToken").toString();
        if (next.isEmpty() || collected.size() >= kMaxPages * kBatch) {
            done(collected, true);
            return;
        }
        if (progress)
            progress(collected);
        fetchLikedPage(next, collected, gen, done, progress);
    });
}

void YouTubeMusicClient::fetchItemsPage(const QString &playlistId, const QString &pageToken, QList<Track> collected,
                                        int gen, std::function<void(const QList<Track> &, bool)> done,
                                        std::function<void(const QList<Track> &)> progress)
{
    const QString path = withPage(QStringLiteral("/playlistItems?part=snippet,contentDetails&maxResults=%1&playlistId=%2")
                                      .arg(kBatch)
                                      .arg(QString::fromLatin1(QUrl::toPercentEncoding(playlistId))),
                                  pageToken);
    get(path, [this, playlistId, collected, gen, done, progress](int status, const QByteArray &body) {
        if (gen != m_accountGen)
            return;
        if (status != 200) {
            done(collected, false);
            return;
        }
        const QJsonObject o = QJsonDocument::fromJson(body).object();
        QList<Track> page;
        for (const QJsonValue &v : o.value("items").toArray()) {
            const QJsonObject entry = v.toObject();
            const QJsonObject snippet = entry["snippet"].toObject();
            // the owner of the video, not of the playlist (that is channelTitle); a private or
            // deleted video has none and can't be played: left out
            const QString owner = snippet["videoOwnerChannelTitle"].toString();
            const QString videoId = entry["contentDetails"].toObject()["videoId"].toString();
            if (owner.isEmpty() || videoId.isEmpty())
                continue;
            Track t;
            t.uri = QStringLiteral("ytm:track:") + videoId;
            t.name = snippet["title"].toString();
            t.artists = artistName(owner);
            t.imageUrl = pickThumb(snippet["thumbnails"].toObject());
            page.append(t);
        }
        const QString next = o.value("nextPageToken").toString();
        keepMusic(page, gen, [this, playlistId, collected, next, gen, done, progress](const QList<Track> &music, bool ok) mutable {
            if (gen != m_accountGen)
                return;
            collected += music;
            if (!ok) { // what is music among them can't be told: not shown as if it all were
                done(collected, false);
                return;
            }
            if (next.isEmpty() || collected.size() >= kMaxPages * kBatch) {
                done(collected, true);
                return;
            }
            if (progress)
                progress(collected);
            fetchItemsPage(playlistId, next, collected, gen, done, progress);
        });
    });
}

void YouTubeMusicClient::keepMusic(QList<Track> tracks, int gen, std::function<void(const QList<Track> &, bool)> done)
{
    if (tracks.isEmpty()) {
        done({}, true);
        return;
    }
    QStringList ids;
    for (const Track &t : std::as_const(tracks))
        ids.append(YtmLink::id(t.uri));
    get(QStringLiteral("/videos?part=snippet,contentDetails&maxResults=%1&id=%2").arg(kBatch).arg(ids.join(',')),
        [this, tracks, gen, done](int status, const QByteArray &body) {
            if (gen != m_accountGen)
                return;
            if (status != 200) {
                done({}, false);
                return;
            }
            QHash<QString, qint64> music; // video id -> duration; a video it doesn't return is gone
            for (const QJsonValue &v : QJsonDocument::fromJson(body).object().value("items").toArray()) {
                const QJsonObject video = v.toObject();
                if (video["snippet"].toObject()["categoryId"].toString() == kMusicCategory)
                    music.insert(video["id"].toString(),
                                 parseDuration(video["contentDetails"].toObject()["duration"].toString()));
            }
            QList<Track> kept;
            for (Track t : tracks) {
                const auto it = music.constFind(YtmLink::id(t.uri));
                if (it == music.cend())
                    continue;
                t.durationMs = *it;
                kept.append(t);
            }
            done(kept, true);
        });
}

QString YouTubeMusicClient::activeUri() const
{
    return m_player->now().listUri;
}

void YouTubeMusicClient::fetchItem(const QString &uri, std::function<void(const LibraryItem &)> done)
{
    const auto it = std::find_if(m_library.begin(), m_library.end(), [&](const LibraryItem &i) { return i.uri == uri; });
    if (it != m_library.end()) {
        done(*it);
        return;
    }
    if (!YtmLink::isPlaylist(uri) || !isConnected()) {
        done({});
        return;
    }
    get(QStringLiteral("/playlists?part=snippet,contentDetails&id=%1")
            .arg(QString::fromLatin1(QUrl::toPercentEncoding(YtmLink::id(uri)))),
        [uri, done](int status, const QByteArray &body) {
            const QJsonArray items = QJsonDocument::fromJson(body).object().value("items").toArray();
            if (status != 200 || items.isEmpty()) {
                qDebug().noquote() << "[ytm] fetchItem" << uri << "->" << status << "items" << items.size();
                done({});
                return;
            }
            const QJsonObject p = items.first().toObject();
            const QJsonObject snippet = p["snippet"].toObject();
            LibraryItem item;
            // an album's list (OLAK5uy_…) is a playlist to the API: its owner is the artist's channel
            item.kind = YtmLink::id(uri).startsWith(QLatin1String("OLAK5uy_")) ? LibraryItem::Album : LibraryItem::Playlist;
            item.uri = uri;
            item.name = snippet["title"].toString();
            item.owner = artistName(snippet["channelTitle"].toString());
            item.imageUrl = pickThumb(snippet["thumbnails"].toObject());
            item.snapshot = p["etag"].toString();
            item.total = p["contentDetails"].toObject()["itemCount"].toInt(-1);
            done(item);
        });
}

bool YouTubeMusicClient::play(const QString &uri)
{
    if (!YtmLink::isYtm(uri))
        return false;
    qDebug().noquote() << "[ytm] play" << uri;
    if (!YtmLink::isPlaylist(uri))
        return m_player->open(YtmLink::id(uri), {}); // a song alone
    // from its first song (music, so one YouTube Music plays), also when the list itself would
    // open where it was left; its tracks first when they aren't here yet
    const auto cached = m_tracks.constFind(uri);
    if (cached != m_tracks.constEnd() || !isConnected())
        return m_player->open(cached != m_tracks.constEnd() && !cached->tracks.isEmpty()
                                  ? YtmLink::id(cached->tracks.first().uri) : QString(), uri);
    LibraryItem item;
    item.kind = LibraryItem::Playlist;
    item.uri = uri;
    const int gen = m_accountGen;
    fetchTracks(item, [this, uri, gen](const QList<Track> &tracks, bool) {
        if (gen == m_accountGen)
            m_player->open(tracks.isEmpty() ? QString() : YtmLink::id(tracks.first().uri), uri);
    });
    return true;
}

void YouTubeMusicClient::playTrack(const LibraryItem &context, const QList<Track> &tracks, int index)
{
    if (index < 0 || index >= tracks.size())
        return;
    qDebug().noquote() << "[ytm] play track" << index << "of" << context.uri;
    m_player->open(YtmLink::id(tracks.at(index).uri), YtmLink::isPlaylist(context.uri) ? context.uri : QString());
}
