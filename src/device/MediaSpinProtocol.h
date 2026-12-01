#pragma once

#include <QByteArray>
#include <QString>

#include <optional>

namespace MediaSpin {
enum class Command : quint32 {
    Unknown = 0,
    Pause = 1,
    Resume = 2,
    GoBack = 3,
    GoForth = 4,
    LoopAlbum = 5,
    LoopSong = 6,
    Remix = 7,
    Bind = 8,
    MoveTo = 9,
    SetVolume = 10,
    SwitchTo = 11,
    Unbind = 12,
    TrackLen = 13,
    Error = 14,
    Ack = 15,
    SetMode = 16,
    FaderTouch = 17,
    RequestSync = 18,
    PlatterSpeed = 19, // percent
    PlatterTest = 20,  // seconds, "0" stops
    // Firmware update over BLE: FirmwareUpdater
    FwVersion = 21, // device: its firmware version, once we've subscribed
    FwBegin = 22,   // "<size> <md5 hex>"
    FwChunk = 23,   // offset + chunk, written without response, outside the seq / ACK queue
    FwEnd = 24,     // "1" all sent, check it and restart; "0" cancel
    FwStatus = 25,  // device: "<n>" bytes in flash / "done" / why it failed
    // Power and diagnostics (the DiagnosticsTool; the widget only names them in logs)
    Battery = 26,   // device: "<percent> <volts>", "-1 0.00" unknown
    DbgStream = 27,
    DbgCmd = 28,
    DbgLog = 29,
    DbgState = 30,
    Restart = 31,
};

struct Record
{
    QString uri;
    quint32 color = 0;
};

struct Message
{
    Command command = Command::Unknown;
    QString data;
    std::optional<Record> record;
    quint32 seq = 0;
    quint32 offset = 0; // FwChunk
    QByteArray chunk;   // FwChunk
};

QByteArray encode(const Message &message);
std::optional<Message> decode(const QByteArray &bytes);
QString describe(const Message &message);

}
