#pragma once

#include "app/MediaState.h"
#include "spotify/SpotifyClient.h"

#include <QTimer>
#include <QVariantAnimation>
#include <QWidget>

#include <optional>

class CoverCache;
class DeviceController;
class ErrorToasts;
class FirmwareUpdater;
class LibraryCard;
class LibraryView;
class MediaController;
class MusicLibrary;
class NowPlayingPopup;
class PlayerView;
class PlaylistScrubPopup;
class SettingsPage;
class SpotifyClient;
class TabStrip;
class TrackListPopup;

class PanelContent : public QWidget
{
    Q_OBJECT

public:
    PanelContent(MediaController *media, MusicLibrary *music, DeviceController *device, QWidget *parent = nullptr);

    void closeTrackList(bool fadeHeader = false);
    void closeSettings();
    void updatePopupAnchor();
    void setExpanded(bool expanded); // the library card shows only on an expanded panel

protected:
    void resizeEvent(QResizeEvent *event) override;

private:
    void openSettings();
    void layoutChildren();
    void updateCard();
    bool filtersApplied() const; // a kind or a service picked: the filters tab shows a dot
    void showFirmware(); // the yellow card: an update for the player, its progress, how it went
    void showScrubDemo(); // the playlist preview, while its size slider is held
    void showSkippedTrack(const MediaState &state); // one box bottom right: where next/back went

    MediaController *m_media;
    MusicLibrary *m_music;
    SpotifyClient *m_spotify; // what only Spotify has: its mixes and radios, records, now playing
    CoverCache *m_covers;
    PlayerView *m_player;
    LibraryView *m_library;
    TrackListPopup *m_tracks;
    LibraryCard *m_card;
    PlaylistScrubPopup *m_scrubPopup;
    NowPlayingPopup *m_nowPlaying;
    TabStrip *m_tabs;
    QWidget *m_settingsHost;
    SettingsPage *m_settings;
    ErrorToasts *m_errors;
    FirmwareUpdater *m_firmware;
    std::optional<std::pair<int, QString>> m_firmwareClosed; // state and version the user closed the card at
    QTimer m_firmwareDone;
    bool m_scrubDemoHeld = false;
    bool m_scrubDemoFetching = false;
    QList<Track> m_scrubDemo; // a few real tracks for it, fetched once
    bool m_settingsOpen = false;
    bool m_expanded = false;
    bool m_detailOpen = false;
    QVariantAnimation m_settingsAnim;
    QString m_trackKey;
    QTimer m_skipWait;  // after next/back: waiting for the new track to be reported
    QString m_skipFrom; // the track playing when next/back was pressed
    QString m_skipShown; // the track the box shows now
    qint64 m_skipShownCover = 0; // and its cover (QImage::cacheKey): it often comes after the title
    LibraryItem m_context{}; // the playing context when it is not in the library (a Spotify mix, radio)
    QString m_copiedLink; // the last link copied that the card was shown for
};
