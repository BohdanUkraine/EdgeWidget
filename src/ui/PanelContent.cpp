#include "ui/PanelContent.h"

#include "app/AppSettings.h"
#include "device/DeviceController.h"
#include "device/FirmwareUpdater.h"
#include "spotify/SpotifyLauncher.h"
#include "ui/ErrorToasts.h"
#include "ui/library/LibraryCard.h"
#include "ui/library/LibraryView.h"
#include "playback/MediaController.h"
#include "playback/MusicLibrary.h"
#include "ui/NowPlayingPopup.h"
#include "ui/PanelLayout.h"
#include "ui/PlayerView.h"
#include "ui/PlaylistScrubPopup.h"
#include "ui/VolumeOverlay.h"
#include "ui/SettingsPage.h"
#include "ui/TabStrip.h"
#include "ui/library/TrackListPopup.h"
#include "youtube/YouTubeMusicClient.h"
#include "youtube/YouTubeMusicPlayer.h"
#include "youtube/YtmLink.h"

#include <QClipboard>
#include <QCoreApplication>
#include <QCursor>
#include <QDebug>
#include <QGuiApplication>
#include <QDesktopServices>
#include <QTimer>
#include <QToolTip>
#include <QUrl>

#include <algorithm>
#include <cmath>

using namespace PanelLayout;

namespace {
constexpr int kSettingsAnimMs = 260;
}

PanelContent::PanelContent(MediaController *media, MusicLibrary *music, DeviceController *device, QWidget *parent)
    : QWidget(parent)
    , m_media(media)
    , m_music(music)
    , m_spotify(music->spotify())
    , m_covers(new CoverCache(music, this))
    , m_player(new PlayerView(media, m_covers, this))
    , m_library(new LibraryView(music, m_covers, this))
    , m_tracks(new TrackListPopup(music, m_covers, parent ? parent->window() : nullptr))
    , m_card(new LibraryCard(parent ? parent->window() : nullptr))
    , m_scrubPopup(new PlaylistScrubPopup(m_covers, parent ? parent->window() : nullptr))
    , m_nowPlaying(new NowPlayingPopup(music->spotify(), m_covers, parent ? parent->window() : nullptr))
    , m_tabs(new TabStrip(this))
    , m_settingsHost(new QWidget(this))
    , m_settings(new SettingsPage(music, device, m_settingsHost))
    , m_errors(new ErrorToasts(this))
    , m_firmware(device->firmware())
{
    setAttribute(Qt::WA_TranslucentBackground);

    connect(m_spotify, &SpotifyClient::error, m_errors, &ErrorToasts::showError);
    YouTubeMusicClient *ytm = music->youtubeMusic();
    connect(ytm, &YouTubeMusicClient::error, m_errors, &ErrorToasts::showError);
    // signed in, but the project the client is in doesn't have the API on: one click to its page,
    // one to try again once it is on (Google takes a minute or few to apply it)
    connect(ytm, &YouTubeMusicClient::apiDisabled, this, [this, ytm](const QUrl &enableUrl) {
        m_errors->post({ tr("YouTube Data API v3 не увімкнено в проєкті Google Cloud"), ErrorToasts::Kind::Error,
                         { { tr("Увімкнути API"), [enableUrl] { QDesktopServices::openUrl(enableUrl); }, true },
                           { tr("Ще раз"), [ytm] { ytm->refreshLibrary(); }, false, true } } },
                       QStringLiteral("ytm-api"));
    });
    connect(ytm, &YouTubeMusicClient::libraryChanged, this, [this, ytm] {
        if (!ytm->library().isEmpty())
            m_errors->dismiss(QStringLiteral("ytm-api"));
    });
    // YouTube Music is seen and driven only through the widget's extension in the browser:
    // following it without one, the player would stay empty with no word why
    auto showExtension = [this, ytm] {
        const QString key = QStringLiteral("ytm-extension");
        const YouTubeMusicPlayer::Link link = ytm->player()->link();
        if (m_media->source() != MediaSource::YouTubeMusic || link == YouTubeMusicPlayer::Link::Linked
            || link == YouTubeMusicPlayer::Link::Starting) {
            m_errors->dismiss(key);
            return;
        }
        const QString folder = QCoreApplication::applicationDirPath() + QStringLiteral("/browser-extension");
        const ErrorToasts::Action show{ tr("Показати розширення"),
                                        [folder] { QDesktopServices::openUrl(QUrl::fromLocalFile(folder)); }, true };
        if (link == YouTubeMusicPlayer::Link::Outdated)
            m_errors->post({ tr("Розширення віджета у Firefox застаріло: about:debugging → «Перезавантажити», потім "
                                "онови вкладку YouTube Music"),
                             ErrorToasts::Kind::Error },
                           key);
        else
            m_errors->post({ tr("Щоб бачити YouTube Music і керувати ним, віджету потрібне його розширення у Firefox"),
                             ErrorToasts::Kind::Notice, { show } },
                           key);
    };
    connect(ytm->player(), &YouTubeMusicPlayer::linkChanged, this, showExtension);
    connect(media, &MediaController::sourceChanged, this, showExtension);
    showExtension();
    connect(&SpotifyLauncher::instance(), &SpotifyLauncher::failed, m_errors, &ErrorToasts::showError);
    connect(device, &DeviceController::deviceError, m_errors, &ErrorToasts::showError);
    connect(&SpotifyLauncher::instance(), &SpotifyLauncher::notInstalled, this, [this] {
        m_errors->post({ tr("Spotify не встановлено на цьому комп'ютері"), ErrorToasts::Kind::Error,
                         { { tr("Завантажити"),
                             [] { QDesktopServices::openUrl(QUrl(QStringLiteral("https://www.spotify.com/download/"))); },
                             true, true } } });
    });

    m_firmwareDone.setSingleShot(true);
    m_firmwareDone.setInterval(8000);
    connect(&m_firmwareDone, &QTimer::timeout, this, [this] { m_errors->dismiss(QStringLiteral("firmware")); });
    connect(m_firmware, &FirmwareUpdater::changed, this, &PanelContent::showFirmware);
    connect(m_errors, &ErrorToasts::closed, this, [this](const QString &key) {
        if (key == QLatin1String("firmware"))
            m_firmwareClosed = std::make_pair(int(m_firmware->state()), m_firmware->newVersion());
    });

    m_settingsHost->hide();
    m_settingsAnim.setDuration(kSettingsAnimMs);
    m_settingsAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_settingsAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_settings->move(int(std::lround(m_settingsHost->width() * (1.0 - v.toReal()))), 0);
    });
    connect(&m_settingsAnim, &QVariantAnimation::finished, this, [this] {
        if (!m_settingsOpen)
            m_settingsHost->hide();
    });
    connect(m_settings, &SettingsPage::backRequested, this, &PanelContent::closeSettings);
    connect(m_tabs, &TabStrip::tabClicked, this, [this](TabStrip::Tab tab) {
        if (tab == TabStrip::Filters) {
            const bool open = !m_card->filtersOpen() || m_settingsOpen;
            closeSettings();
            m_card->setFiltersOpen(open);
            m_tabs->setFilters(open, filtersApplied());
            return;
        }
        if (tab == TabStrip::Settings && !m_settingsOpen)
            openSettings();
        else
            closeSettings();
    });
    connect(&AppSettings::instance(), &AppSettings::changed, this, &PanelContent::layoutChildren);

    m_player->setRecordColor(device->recordColor());
    connect(device, &DeviceController::recordColorChanged, m_player, &PlayerView::setRecordColor);
    m_player->setBattery(device->battery());
    connect(device, &DeviceController::batteryChanged, m_player, &PlayerView::setBattery);

    connect(device, &DeviceController::playlistScrubMoved, this, [this](const QList<Track> &tracks, int index) {
        if (!m_tracks->openUri().isEmpty() && m_tracks->openUri() == m_music->activeUri())
            m_tracks->previewIndex(index);
        else
            m_scrubPopup->showPreview(tracks, index);
        if (index >= 0 && index < tracks.size()) {
            const Track &t = tracks.at(index);
            m_player->setPreview(t.name, t.artists, t.imageUrl, t.durationMs);
        }
    });
    connect(device, &DeviceController::playlistScrubEnded, this, [this] { m_scrubPopup->hidePreview(); });
    // The player's next/back buttons, panel collapsed: the track they went to, one box bottom right.
    // The new track is reported a moment later (from another device up to a few seconds later), and
    // "back" may only restart this one: after a while, show whatever plays then.
    m_skipWait.setSingleShot(true);
    m_skipWait.setInterval(1500);
    connect(&m_skipWait, &QTimer::timeout, this, [this] { showSkippedTrack(m_media->state()); });
    connect(device, &DeviceController::skipPressed, this, [this] {
        if (m_expanded)
            return;
        m_skipFrom = m_media->state().trackKey();
        m_skipWait.start();
    });
    connect(m_settings, &SettingsPage::scrubPreviewHeld, this, [this](bool held) {
        m_scrubDemoHeld = held;
        if (held)
            showScrubDemo();
        else
            m_scrubPopup->hidePreview();
    });
    connect(device, &DeviceController::recordPlayed, this, [this](const QString &uri, const QColor &color) {
        if (!m_expanded && m_spotify->isConnected() && uri.startsWith(QLatin1String("spotify:")))
            m_nowPlaying->showRecord(uri, color);
    });
    auto *volumeOverlay = new VolumeOverlay(parent ? parent->window() : nullptr);
    connect(device, &DeviceController::spotifyVolumeChanged, volumeOverlay, &VolumeOverlay::showLevel);

    auto updateContextName = [this] {
        const QString uri = m_music->activeUri();
        const auto &lib = m_music->library();
        const auto it = std::find_if(lib.begin(), lib.end(), [&uri](const LibraryItem &i) { return i.uri == uri; });
        if (it != lib.end()) {
            m_player->setContextName(it->name);
            return;
        }
        if (m_media->source() == MediaSource::YouTubeMusic) {
            if (uri.isEmpty()) { // nothing plays, or a song alone, or a mix made for the moment
                m_player->setContextName({});
                return;
            }
            if (uri == m_context.uri) { // someone else's list, an album: fetched already
                m_player->setContextName(m_context.name);
                return;
            }
            m_player->setContextName(QStringLiteral("YouTube Music"));
            m_music->youtubeMusic()->fetchItem(uri, [this, uri](const LibraryItem &item) {
                if (uri != m_music->activeUri() || item.uri.isEmpty())
                    return;
                m_context = item;
                m_player->setContextName(item.name);
            });
            return;
        }
        if (uri.isEmpty()) {
            m_player->setContextName({});
            return;
        }
        if (uri == m_context.uri) { // outside the library (a Spotify mix, radio), fetched already
            m_player->setContextName(m_context.name);
            return;
        }
        m_player->setContextName({});
        m_spotify->fetchItem(uri, [this, uri](const LibraryItem &item) {
            if (uri != m_spotify->activeUri() || item.uri.isEmpty())
                return;
            m_context = item;
            m_player->setContextName(item.name);
        });
    };
    connect(music, &MusicLibrary::activeChanged, this, updateContextName); // also when the source changes
    connect(music, &MusicLibrary::libraryChanged, this, updateContextName);
    updateContextName();
    connect(m_player, &PlayerView::contextClicked, this, [this] {
        const QString uri = m_music->activeUri();
        closeSettings();
        if (m_library->reveal(uri)) {
            m_tracks->revealNowPlaying(uri);
        } else if (!uri.isEmpty() && uri == m_context.uri) {
            // no library row to reveal: open its track list directly
            m_library->openExternal(m_context);
            m_tracks->revealNowPlaying(uri);
        }
    });

    connect(m_library, &LibraryView::togglePlayRequested, media, &MediaController::togglePlayPause);
    connect(m_library, &LibraryView::detailOpened, this, [this](const LibraryItem &item, int rowTop) {
        updatePopupAnchor();
        m_tracks->open(item, rowTop);
        m_detailOpen = true;
        updateCard();
    });
    connect(m_library, &LibraryView::detailClosed, m_tracks, &TrackListPopup::close);
    connect(m_library, &LibraryView::detailClosed, this, [this] {
        m_detailOpen = false;
        updateCard();
    });

    connect(m_library, &LibraryView::pageChanged, this, [this] { m_card->setTitle(m_library->folderTitle()); });
    connect(m_library, &LibraryView::filterChanged, this, [this] {
        m_card->setFilter(m_library->filter());
        m_card->setPlatform(m_library->platform());
        m_tabs->setFilters(m_card->filtersOpen(), filtersApplied());
    });
    connect(m_card, &LibraryCard::backClicked, m_library, &LibraryView::goBack);
    connect(m_card, &LibraryCard::filterClicked, this, [this](LibraryView::Filter filter) {
        m_library->setFilter(m_library->filter() == filter ? LibraryView::Filter::All : filter);
    });
    connect(m_card, &LibraryCard::platformClicked, this, [this](LibraryView::Platform platform) {
        m_library->setPlatform(m_library->platform() == platform ? LibraryView::Platform::All : platform);
    });
    connect(m_tracks, &TrackListPopup::closeRequested, m_library, [this] { m_library->closeDetail(); });
    connect(m_tracks, &TrackListPopup::togglePlayRequested, media, &MediaController::togglePlayPause);

    auto writeRecord = [device](const LibraryItem &item) {
        if (!device->isConnected())
            QToolTip::showText(QCursor::pos(), tr("Програвач не підключено"));
        else if (device->firmware()->state() == FirmwareUpdater::State::Sending)
            QToolTip::showText(QCursor::pos(), tr("Зачекай: оновлюється прошивка програвача"));
        else if (!device->writeRecord(item.uri))
            QToolTip::showText(QCursor::pos(), tr("Спершу поклади платівку на програвач"));
        else
            QToolTip::showText(QCursor::pos(), tr("Записую «%1» на платівку").arg(item.name));
    };
    connect(m_library, &LibraryView::writeRecordRequested, this, writeRecord);
    connect(m_tracks, &TrackListPopup::writeRecordRequested, this, writeRecord);

    // A YouTube Music or Spotify link copied anywhere (Share -> Copy link): a card offers to write
    // it on the record lying on the player, or to play it. The clipboard is looked at only for such
    // a link, and nothing of it is kept but the link itself.
    connect(QGuiApplication::clipboard(), &QClipboard::dataChanged, this, [this, writeRecord] {
        const QString text = QGuiApplication::clipboard()->text().trimmed();
        if (text.isEmpty() || text.size() > 400 || text == m_copiedLink)
            return;
        const QString ytm = YtmLink::normalize(text);
        const QString spotify = ytm.isEmpty() && text.contains(QLatin1String("open.spotify.com/"))
                                    ? SpotifyClient::contextUri(text)
                                    : QString();
        if (ytm.isEmpty() && !spotify.startsWith(QLatin1String("spotify:")))
            return;
        m_copiedLink = text;
        const QString uri = ytm.isEmpty() ? spotify : ytm;
        const bool single = uri.startsWith(QLatin1String("ytm:track:")) || uri.startsWith(QLatin1String("spotify:track:"));
        const QString service = ytm.isEmpty() ? QStringLiteral("Spotify") : QStringLiteral("YouTube Music");
        LibraryItem item;
        item.uri = uri;
        item.name = single ? tr("трек з посилання") : tr("плейлист з посилання");
        ErrorToasts::Toast toast{ single ? tr("Скопійовано посилання на трек %1").arg(service)
                                         : tr("Скопійовано посилання на плейлист %1").arg(service),
                                  ErrorToasts::Kind::Notice };
        toast.actions = { { tr("Записати на платівку"), [writeRecord, item] { writeRecord(item); }, true, true },
                          { tr("Грати"), [this, uri] { m_music->play(uri); }, false, true } };
        qDebug().noquote() << "[link] copied" << uri;
        m_errors->post(toast, QStringLiteral("copied-link"));
    });

    connect(media, &MediaController::stateChanged, this, [this](const MediaState &state) {
        m_library->setPlaying(state.available && state.playing);
        m_tracks->setNowPlaying(state.available ? state.trackUri : QString(), state.available ? state.title : QString(),
                                state.available && state.playing);
        if (m_skipWait.isActive() && state.trackKey() != m_skipFrom) {
            m_skipWait.stop();
            showSkippedTrack(state);
        } else if (m_scrubPopup->showingTrack() && state.trackKey() != m_skipShown) {
            showSkippedTrack(state); // still up and the track moved on: a late report, another press
        } else if (m_scrubPopup->showingTrack() && state.cover.cacheKey() != m_skipShownCover) {
            m_skipShownCover = state.cover.cacheKey();
            m_scrubPopup->setTrackCover(state.cover);
        }
        if (state.trackKey() != m_trackKey) {
            m_trackKey = state.trackKey();
            // what Spotify plays from: asked of its API, so only while it is Spotify that plays
            if (state.available && !state.title.isEmpty() && state.source == MediaSource::Spotify
                && m_spotify->isConnected())
                QTimer::singleShot(700, m_spotify, [this, title = state.title] { m_spotify->updateNowPlaying(title); });
        }
    });
}

bool PanelContent::filtersApplied() const
{
    return m_library->filter() != LibraryView::Filter::All || m_library->platform() != LibraryView::Platform::All;
}

void PanelContent::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    layoutChildren();
}

void PanelContent::layoutChildren()
{
    const qreal s = uiScale();
    auto scaled = [s](qreal x, qreal y, qreal w, qreal h) { return QRectF(x * s, y * s, w * s, h * s).toRect(); };

    m_player->setGeometry(scaled(0, 0, kWidth - kTabsW, kHeight));
    m_library->setGeometry(scaled(kRightX, kLibraryTop, kRightEnd - kRightX, kLibraryH));
    m_tabs->setGeometry(scaled(kWidth - kTabsW, 0, kTabsW, kHeight));
    const QRect errors = scaled(kErrorsInset, kErrorsTop, kWidth - kTabsW - 2 * kErrorsInset, 0);
    m_errors->setAnchor(errors.topLeft(), errors.width());

    const int pageW = m_player->width();
    m_settingsHost->setGeometry(0, 0, pageW, height());
    m_settings->setFixedSize(pageW, height());
    if (m_settingsAnim.state() != QAbstractAnimation::Running)
        m_settings->move(m_settingsOpen ? 0 : pageW, 0);
}

void PanelContent::updatePopupAnchor()
{
    const QRect column(m_library->mapToGlobal(QPoint(0, 0)), m_library->size());
    m_tracks->setArea(column, mapToGlobal(QPoint(0, 0)).y(), mapToGlobal(QPoint(0, height())).y());
    m_card->setArea(column, mapToGlobal(QPoint(0, 0)).y(), mapToGlobal(QPoint(0, height())).y());
    m_scrubPopup->setAnchor(QRect(window()->mapToGlobal(QPoint(0, 0)), window()->size()),
                            AppSettings::instance().rightSide(), isVisible());
}

void PanelContent::closeTrackList(bool fadeHeader)
{
    m_library->closeDetail(fadeHeader);
}

void PanelContent::showFirmware()
{
    using State = FirmwareUpdater::State;
    const QString key = QStringLiteral("firmware");
    FirmwareUpdater *fw = m_firmware;
    const State state = fw->state();
    if (state != State::Updated)
        m_firmwareDone.stop();
    if (state == State::Sending)
        m_firmwareClosed.reset();
    // Closed: not again for that version until something new happens (an update, a new version).
    if (m_firmwareClosed && *m_firmwareClosed == std::make_pair(int(state), fw->newVersion()))
        return;

    // TODO: open the page about this firmware on the site, once there is one.
    const ErrorToasts::Action learnMore{ tr("Дізнатись більше"), [] {} };
    switch (state) {
    case State::Idle:
        m_errors->dismiss(key);
        break;
    case State::Available:
        m_errors->post({ tr("Доступна нова прошивка програвача: %1").arg(fw->newVersion()), ErrorToasts::Kind::Notice,
                         { { tr("Оновити"), [fw] { fw->start(); }, true }, learnMore } },
                       key);
        break;
    case State::Sending:
        m_errors->post({ tr("Оновлюю прошивку програвача… %1%").arg(int(fw->progress() * 100)),
                         ErrorToasts::Kind::Notice, { { tr("Скасувати"), [fw] { fw->cancel(); } } }, fw->progress(),
                         false },
                       key);
        break;
    case State::Restarting:
        m_errors->post({ tr("Програвач перезапускається з новою прошивкою…"), ErrorToasts::Kind::Notice, {}, 1.0, false },
                       key);
        break;
    case State::Updated:
        m_errors->post({ tr("Прошивку програвача оновлено до %1").arg(fw->newVersion()), ErrorToasts::Kind::Notice }, key);
        m_firmwareDone.start();
        break;
    case State::Failed: {
        QList<ErrorToasts::Action> actions;
        if (fw->canStart())
            actions.append({ tr("Ще раз"), [fw] { fw->start(); }, true });
        m_errors->post({ tr("Не вдалося оновити прошивку: %1").arg(fw->error()), ErrorToasts::Kind::Error, actions }, key);
        break;
    }
    }
}

// Real tracks if there are any (what plays now, else the first playlist or album of the library),
// placeholders until they come; the popup follows the size as it changes.
void PanelContent::showScrubDemo()
{
    QList<Track> tracks = m_scrubDemo;
    if (tracks.isEmpty()) {
        for (int i = 0; i < 3; ++i)
            tracks.append({ {}, tr("Назва треку"), tr("Виконавець"), 0, {} });
    }
    m_scrubPopup->showPreview(tracks, std::min<int>(1, int(tracks.size()) - 1));
    if (!m_scrubDemo.isEmpty() || m_scrubDemoFetching)
        return;

    const QList<LibraryItem> &library = m_music->library();
    auto it = std::find_if(library.begin(), library.end(),
                           [this](const LibraryItem &i) { return i.uri == m_music->activeUri(); });
    if (it == library.end() || it->kind == LibraryItem::Folder) {
        it = std::find_if(library.begin(), library.end(), [](const LibraryItem &i) {
            return i.kind == LibraryItem::Playlist || i.kind == LibraryItem::Album;
        });
    }
    if (it == library.end())
        return;
    m_scrubDemoFetching = true;
    m_music->fetchTracks(*it, [this](const QList<Track> &fetched, bool ok) {
        m_scrubDemoFetching = false;
        if (!ok || fetched.isEmpty())
            return;
        m_scrubDemo = fetched.mid(0, 3);
        if (m_scrubDemoHeld)
            showScrubDemo();
    });
}

void PanelContent::setExpanded(bool expanded)
{
    m_expanded = expanded;
    if (expanded) {
        m_nowPlaying->dismiss();
        m_skipWait.stop();
        if (m_scrubPopup->showingTrack())
            m_scrubPopup->hidePreview(); // the panel itself shows the track now
    }
    updateCard();
}

void PanelContent::showSkippedTrack(const MediaState &state)
{
    if (m_expanded || !state.available || state.title.isEmpty())
        return;
    Track track;
    track.name = state.title;
    track.artists = state.artist;
    track.durationMs = state.durationMs;
    m_skipShown = state.trackKey();
    m_skipShownCover = state.cover.cacheKey();
    m_scrubPopup->showTrack(track, state.cover);
}

// Folder name and filters stay as they are; the card just steps away while something
// covers its spot or the panel is collapsed.
void PanelContent::updateCard()
{
    m_card->setSuppressed(!m_expanded || m_settingsOpen || m_detailOpen);
}

void PanelContent::openSettings()
{
    closeTrackList(true);
    m_settingsOpen = true;
    updateCard();
    m_tabs->setCurrent(TabStrip::Settings);
    layoutChildren();
    m_settings->move(m_settingsHost->width(), 0);
    m_settingsHost->show();
    m_settingsHost->raise();
    m_errors->raise();
    m_settingsAnim.stop();
    m_settingsAnim.setStartValue(0.0);
    m_settingsAnim.setEndValue(1.0);
    m_settingsAnim.start();
}

void PanelContent::closeSettings()
{
    if (!m_settingsOpen)
        return;
    m_settingsOpen = false;
    updateCard();
    m_tabs->setCurrent(TabStrip::Library);
    m_settingsAnim.stop();
    m_settingsAnim.setStartValue(1.0 - qreal(m_settings->x()) / std::max(1, m_settingsHost->width()));
    m_settingsAnim.setEndValue(0.0);
    m_settingsAnim.start();
}
