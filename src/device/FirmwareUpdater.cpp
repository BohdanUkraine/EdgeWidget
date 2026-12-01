#include "device/FirmwareUpdater.h"

#include "device/BleLink.h"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QVersionNumber>

#include <algorithm>

using MediaSpin::Command;

namespace {
constexpr quint32 kWindow = 12 * 1024; // the player buffers 16 KB
constexpr int kStallMs = 4000;         // no progress by then: send again from what's confirmed
constexpr int kMaxStalls = 5;
constexpr int kAnswerMs = 5000;        // FW_BEGIN -> "0", FW_END -> "done" (the MD5 of it all)
constexpr int kRestartMs = 45000;      // back with the new version by then

QString firmwareDir()
{
    const QString dir = qEnvironmentVariable("EW_FIRMWARE_DIR");
    return dir.isEmpty() ? QCoreApplication::applicationDirPath() + QStringLiteral("/firmware") : dir;
}
}

FirmwareUpdater::FirmwareUpdater(BleLink *link, QObject *parent)
    : QObject(parent)
    , m_link(link)
{
    m_timer.setSingleShot(true);
    connect(&m_timer, &QTimer::timeout, this, &FirmwareUpdater::onTimeout);
    connect(link, &BleLink::messageReceived, this, &FirmwareUpdater::onMessage);
    connect(link, &BleLink::connectedChanged, this, &FirmwareUpdater::onConnectedChanged);
}

qreal FirmwareUpdater::progress() const
{
    return m_image && !m_image->bytes.isEmpty() ? qreal(m_acked) / m_image->bytes.size() : 0.0;
}

bool FirmwareUpdater::canStart() const
{
    return (m_state == State::Available || m_state == State::Failed) && m_link->isConnected() && m_image
           && !m_deviceVersion.isEmpty();
}

// Read again every time the player connects: a new build is picked up without a restart.
std::optional<FirmwareUpdater::Image> FirmwareUpdater::loadImage()
{
    const QDir dir(firmwareDir());
    QFile manifestFile(dir.filePath(QStringLiteral("firmware.json")));
    if (!manifestFile.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QJsonObject manifest = QJsonDocument::fromJson(manifestFile.readAll()).object();
    Image image;
    image.version = manifest["version"].toString();
    QFile bin(dir.filePath(manifest["file"].toString(QStringLiteral("firmware.bin"))));
    if (QVersionNumber::fromString(image.version).isNull() || !bin.open(QIODevice::ReadOnly)) {
        qDebug().noquote() << "[firmware] no usable firmware.json in" << dir.path();
        return std::nullopt;
    }
    image.bytes = bin.readAll();
    image.md5 = QCryptographicHash::hash(image.bytes, QCryptographicHash::Md5).toHex();
    const QString md5 = manifest["md5"].toString();
    const bool sizeOk = !manifest.contains("size") || manifest["size"].toInteger() == image.bytes.size();
    if (image.bytes.isEmpty() || !sizeOk || (!md5.isEmpty() && md5.compare(QLatin1String(image.md5), Qt::CaseInsensitive))) {
        qDebug().noquote() << "[firmware]" << bin.fileName() << "doesn't match firmware.json";
        return std::nullopt;
    }
    return image;
}

void FirmwareUpdater::start()
{
    if (!canStart())
        return;
    m_target = m_image->version;
    m_sent = m_acked = 0;
    m_stalls = 0;
    m_percent = -1;
    m_waitingBegin = true;
    m_finishing = false;
    m_error.clear();
    setState(State::Sending);
    qDebug().noquote() << "[firmware] updating" << m_deviceVersion << "->" << m_target << m_image->bytes.size()
                       << "bytes, chunks of" << m_link->chunkCapacity();
    m_link->send({ Command::FwBegin, QStringLiteral("%1 %2").arg(m_image->bytes.size()).arg(QLatin1String(m_image->md5)),
                   std::nullopt });
    m_timer.start(kAnswerMs);
}

void FirmwareUpdater::cancel()
{
    if (m_state != State::Sending)
        return;
    qDebug() << "[firmware] cancelled at" << m_acked;
    m_timer.stop();
    m_link->send({ Command::FwEnd, QStringLiteral("0"), std::nullopt });
    evaluate();
}

void FirmwareUpdater::onMessage(const MediaSpin::Message &message)
{
    if (message.command == Command::FwStatus) {
        if (m_state == State::Sending)
            onStatus(message.data);
        return;
    }
    if (message.command != Command::FwVersion)
        return;
    m_deviceVersion = message.data.trimmed();
    qDebug().noquote() << "[firmware] the player has" << m_deviceVersion;
    if (m_state == State::Restarting) {
        m_timer.stop();
        if (m_deviceVersion == m_target) {
            qDebug().noquote() << "[firmware] updated to" << m_target;
            setState(State::Updated);
        } else {
            fail(tr("нова прошивка не запустилась, у програвачі лишилась %1").arg(m_deviceVersion));
        }
        return;
    }
    if (m_state == State::Sending)
        return;
    m_image = loadImage();
    evaluate();
}

void FirmwareUpdater::onStatus(const QString &data)
{
    if (data == QLatin1String("done")) {
        qDebug().noquote() << "[firmware] the player has it all and restarts;" << m_image->bytes.size() << "bytes in"
                           << m_clock.elapsed() << "ms";
        setState(State::Restarting);
        m_timer.start(kRestartMs);
        return;
    }
    bool number = false;
    const quint32 n = data.toUInt(&number);
    if (!number) {
        fail(data); // the player's own words
        return;
    }
    if (m_waitingBegin) {
        if (n != 0)
            return;
        m_waitingBegin = false;
        m_clock.start();
        pump();
        return;
    }
    if (n <= m_acked)
        return;
    m_acked = std::min<quint32>(n, quint32(m_image->bytes.size()));
    m_stalls = 0;
    if (m_acked < quint32(m_image->bytes.size())) {
        pump();
    } else if (!m_finishing) {
        m_finishing = true;
        m_link->send({ Command::FwEnd, QStringLiteral("1"), std::nullopt });
        m_timer.start(kAnswerMs);
    }
    const int percent = int(progress() * 100);
    if (percent != m_percent) {
        m_percent = percent;
        emit changed();
    }
}

void FirmwareUpdater::pump()
{
    const quint32 size = quint32(m_image->bytes.size());
    const int capacity = m_link->chunkCapacity();
    while (m_sent < size && m_sent - m_acked < kWindow) {
        const int n = int(std::min<quint32>(quint32(capacity), size - m_sent));
        m_link->sendChunk(m_sent, m_image->bytes.mid(int(m_sent), n));
        m_sent += quint32(n);
    }
    m_timer.start(kStallMs);
}

void FirmwareUpdater::onTimeout()
{
    if (m_state == State::Restarting) {
        fail(tr("програвач не повернувся після оновлення"));
        return;
    }
    if (m_state != State::Sending)
        return;
    if (m_waitingBegin) {
        fail(tr("програвач не відповідає"));
        return;
    }
    if (m_finishing) {
        fail(tr("програвач не підтвердив прошивку"));
        return;
    }
    if (++m_stalls > kMaxStalls) {
        fail(tr("зв'язок із програвачем надто поганий"));
        return;
    }
    // Pieces went missing (it puts them together in any order, but not ones never arrived): from what it has.
    qDebug() << "[firmware] stalled at" << m_acked << "of" << m_image->bytes.size() << "- sending again from there";
    m_sent = m_acked;
    pump();
}

void FirmwareUpdater::onConnectedChanged(bool connected)
{
    if (connected)
        return; // the player says its version first thing
    m_deviceVersion.clear();
    switch (m_state) {
    case State::Sending:
        fail(tr("зв'язок із програвачем обірвався"));
        break;
    case State::Restarting:
        break; // that's it restarting
    case State::Available:
    case State::Updated:
        setState(State::Idle);
        break;
    case State::Failed:
        emit changed(); // can't start again now
        break;
    case State::Idle:
        break;
    }
}

void FirmwareUpdater::evaluate()
{
    const bool newer = m_link->isConnected() && m_image && !m_deviceVersion.isEmpty()
                       && QVersionNumber::fromString(m_image->version) > QVersionNumber::fromString(m_deviceVersion);
    if (m_image && !newer && !m_deviceVersion.isEmpty())
        qDebug().noquote() << "[firmware] up to date (this widget has" << m_image->version << ")";
    setState(newer ? State::Available : State::Idle);
}

void FirmwareUpdater::fail(const QString &why)
{
    qDebug().noquote() << "[firmware] failed:" << why;
    m_timer.stop();
    if (m_state == State::Sending && m_link->isConnected())
        m_link->send({ Command::FwEnd, QStringLiteral("0"), std::nullopt }); // drop what it got
    m_error = why;
    setState(State::Failed);
}

void FirmwareUpdater::setState(State state)
{
    const bool wasSending = m_state == State::Sending;
    m_state = state;
    emit changed();
    if (wasSending != (state == State::Sending))
        emit sendingChanged(state == State::Sending);
}
