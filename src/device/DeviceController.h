#pragma once

#include "app/AppSettings.h"
#include "app/MediaState.h"
#include "device/MediaSpinProtocol.h"
#include "spotify/SpotifyClient.h"

#include <QColor>
#include <QElapsedTimer>
#include <QList>
#include <QObject>
#include <QTimer>

#include <optional>

class BleLink;
class FirmwareUpdater;
class MediaController;
class VolumeController;

class DeviceController : public QObject
{
    Q_OBJECT

public:
    DeviceController(MediaController *media, SpotifyClient *spotify, QObject *parent = nullptr);

    bool isConnected() const;
    bool hasRecord() const { return m_hasRecord; }
    QColor recordColor() const { return m_recordColor; }
    bool writeRecord(const QString &uri);
    int battery() const { return m_battery; } // відсотки заряду програвача; -1 — невідомо
    FirmwareUpdater *firmware() const { return m_firmware; }

signals:
    void connectedChanged(bool connected);
    void recordColorChanged(const QColor &color);
    void batteryChanged(int percent); // -1 — невідомо (нема програвача чи виміряти не вдалось)
    void recordPlayed(const QString &contextUri, const QColor &color); // a record put on the player starts
    void deviceError(const QString &message);
    void playlistScrubMoved(const QList<Track> &tracks, int index);
    void playlistScrubEnded();
    void spotifyVolumeChanged(int percent);
    void skipPressed(); // the player's next/back button: the track is about to change

private:
    void onMessage(const MediaSpin::Message &message);
    void handle(const MediaSpin::Message &message);
    bool playsElsewhere() const;
    void onState(const MediaState &state);
    void setRecord(bool present, const QColor &color);
    void applyPendingColor();
    void syncDevice();
    void forgetSent(); // the player starts from scratch: everything goes again
    void setBattery(int percent);
    void send(MediaSpin::Command command, const QString &data = {});
    void sendPlaying(bool playing);
    void sendModes(const MediaState &state);

    void sendPlaylistFaderState();
    void playlistTouchStart();
    void playlistTouchEnd();
    void playlistScrub(int index);
    void playlistJumpTo(int index);
    int playlistIndexOf(const QString &title) const;

    MediaController *m_media;
    SpotifyClient *m_spotify;
    BleLink *m_link;
    FirmwareUpdater *m_firmware;
    VolumeController *m_volume;
    bool m_hasRecord = false;
    QElapsedTimer m_sinceConnected;
    QString m_sentTrack;
    std::optional<bool> m_sentPlaying;
    std::optional<bool> m_sentShuffle;
    std::optional<int> m_sentRepeat;
    QColor m_recordColor;
    int m_battery = -1;
    std::optional<QColor> m_pendingColor;
    QString m_pendingFromTrack;
    qint64 m_pendingFromMs = 0;
    QTimer m_pendingTimeout;

    MediaState m_last;
    QElapsedTimer m_sinceFromDevice;

    bool m_transferring = false;
    QList<MediaSpin::Message> m_waiting; // arrived while playback was moving here
    QElapsedTimer m_sinceTransfer;

    QString m_playlistContextUri;
    QList<Track> m_playlistTracks;
    int m_playlistRequestId = 0;
    AppSettings::FaderMode m_lastFaderMode;

    QTimer m_scrubTimer;
    int m_scrubIndex = -1;
    int m_lastJumpIndex = -1;
    bool m_faderTouched = false;

    int m_pendingPlaylistIndex = -1;
    QString m_pendingPlaylistFromTrack;
};
