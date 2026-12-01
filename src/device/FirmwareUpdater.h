#pragma once

#include "device/MediaSpinProtocol.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QObject>
#include <QTimer>

#include <optional>

class BleLink;

// Offers and runs a firmware update of the player over BLE (embeded/README.md, «Оновлення прошивки»).
//
// The player says its version once connected (FW_VERSION). The firmware this widget can install is
// firmware.json + firmware.bin in the "firmware" folder next to the app, or in EW_FIRMWARE_DIR
// (the firmware build's .pio/build/esp32s3 has both). Newer than the player's: Available.
//
// start(): FW_BEGIN "<size> <md5>"; once the player answers FW_STATUS "0", the image goes in
// FW_CHUNKs, at most kWindow bytes past what it has confirmed in flash (FW_STATUS "<n>"), and from
// that point again if it stalls; FW_END "1" once all is confirmed. The player checks the MD5,
// answers "done" and restarts in the new firmware, which says its version once it's back.
class FirmwareUpdater : public QObject
{
    Q_OBJECT

public:
    enum class State {
        Idle,       // nothing to offer: no player, it doesn't say its version, or it's up to date
        Available,  // newVersion() is newer than deviceVersion()
        Sending,    // progress()
        Restarting, // the image is in; waiting for the player to come back with it
        Updated,    // it did
        Failed,     // error(); start() again if canStart()
    };

    explicit FirmwareUpdater(BleLink *link, QObject *parent = nullptr);

    State state() const { return m_state; }
    QString deviceVersion() const { return m_deviceVersion; }
    QString newVersion() const { return m_image ? m_image->version : QString(); }
    qreal progress() const;
    QString error() const { return m_error; }
    bool canStart() const;

    void start();
    void cancel();

signals:
    void changed(); // state, progress, versions
    void sendingChanged(bool sending);

private:
    struct Image
    {
        QString version;
        QByteArray bytes;
        QByteArray md5; // hex
    };

    static std::optional<Image> loadImage();
    void onMessage(const MediaSpin::Message &message);
    void onConnectedChanged(bool connected);
    void onStatus(const QString &data);
    void onTimeout();
    void pump();
    void evaluate();
    void fail(const QString &why);
    void setState(State state);

    BleLink *m_link;
    State m_state = State::Idle;
    QString m_deviceVersion;
    std::optional<Image> m_image;
    QString m_target; // the version being installed
    QString m_error;

    quint32 m_sent = 0;  // next offset to send
    quint32 m_acked = 0; // in the player's flash
    bool m_waitingBegin = false;
    bool m_finishing = false;
    int m_stalls = 0;
    int m_percent = -1;
    QTimer m_timer; // the answer, the progress or the player's return, whichever is awaited
    QElapsedTimer m_clock;
};
