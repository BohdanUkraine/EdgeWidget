#include "youtube/FirefoxSession.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <cstring>

namespace {
constexpr qint64 kMaxFile = 64 * 1024 * 1024;   // compressed: a real session is a few MB
constexpr qint64 kMaxJson = 256 * 1024 * 1024;  // decompressed
const char kMagic[] = "mozLz40"; // and a 0 byte: Mozilla's header before the LZ4 block

QStringList profileRoots()
{
#if defined(Q_OS_WIN)
    return { qEnvironmentVariable("APPDATA") + QStringLiteral("/Mozilla/Firefox/Profiles") };
#elif defined(Q_OS_MACOS)
    return { QDir::homePath() + QStringLiteral("/Library/Application Support/Firefox/Profiles") };
#else
    return { QDir::homePath() + QStringLiteral("/.mozilla/firefox"),
             QDir::homePath() + QStringLiteral("/snap/firefox/common/.mozilla/firefox"),
             QDir::homePath() + QStringLiteral("/.var/app/org.mozilla.firefox/.mozilla/firefox") };
#endif
}

// One LZ4 block (no frame), every read and write bounds-checked: a file half written or damaged
// gives nothing rather than garbage.
std::optional<QByteArray> lz4Block(const QByteArray &in, qsizetype from, qsizetype outSize)
{
    QByteArray out(outSize, Qt::Uninitialized);
    const auto *src = reinterpret_cast<const uchar *>(in.constData()) + from;
    const auto *srcEnd = reinterpret_cast<const uchar *>(in.constData()) + in.size();
    auto *dst = reinterpret_cast<uchar *>(out.data());
    auto *const dstBegin = dst;
    auto *const dstEnd = dst + outSize;
    auto readLength = [&](size_t &length) {
        uint b = 255;
        while (b == 255) {
            if (src >= srcEnd)
                return false;
            b = *src++;
            length += b;
        }
        return true;
    };
    while (src < srcEnd) {
        const uint token = *src++;
        size_t literals = token >> 4;
        if (literals == 15 && !readLength(literals))
            return std::nullopt;
        if (literals > size_t(srcEnd - src) || literals > size_t(dstEnd - dst))
            return std::nullopt;
        std::memcpy(dst, src, literals);
        dst += literals;
        src += literals;
        if (src >= srcEnd)
            break; // the last sequence is literals only
        if (srcEnd - src < 2)
            return std::nullopt;
        const size_t offset = size_t(src[0]) | (size_t(src[1]) << 8);
        src += 2;
        if (offset == 0 || offset > size_t(dst - dstBegin))
            return std::nullopt;
        size_t length = token & 15;
        if (length == 15 && !readLength(length))
            return std::nullopt;
        length += 4;
        if (length > size_t(dstEnd - dst))
            return std::nullopt;
        const uchar *match = dst - offset;
        for (size_t i = 0; i < length; ++i) // byte by byte: a match may overlap what it writes
            dst[i] = match[i];
        dst += length;
    }
    if (dst != dstEnd)
        return std::nullopt;
    return out;
}

bool isYouTube(const QUrl &url)
{
    const QString host = url.host().toLower();
    return host == QLatin1String("music.youtube.com") || host == QLatin1String("www.youtube.com")
           || host == QLatin1String("youtube.com") || host == QLatin1String("m.youtube.com");
}
}

namespace FirefoxSession {

QString sessionFile()
{
    QString newest;
    QDateTime newestTime;
    for (const QString &root : profileRoots()) {
        const QFileInfoList profiles = QDir(root).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
        for (const QFileInfo &profile : profiles) {
            const QFileInfo file(profile.absoluteFilePath() + QStringLiteral("/sessionstore-backups/recovery.jsonlz4"));
            if (file.isFile() && (newest.isEmpty() || file.lastModified() > newestTime)) {
                newest = file.absoluteFilePath();
                newestTime = file.lastModified();
            }
        }
    }
    return newest;
}

std::optional<QList<Tab>> youtubeTabs(const QString &path)
{
    QFile f(path);
    if (f.size() > kMaxFile || !f.open(QIODevice::ReadOnly))
        return std::nullopt;
    const QByteArray raw = f.readAll();
    if (raw.size() < 12 || std::memcmp(raw.constData(), kMagic, sizeof(kMagic)) != 0)
        return std::nullopt;
    quint32 size = 0;
    for (int i = 0; i < 4; ++i)
        size |= quint32(uchar(raw[8 + i])) << (8 * i);
    if (size == 0 || size > kMaxJson)
        return std::nullopt;
    const std::optional<QByteArray> json = lz4Block(raw, 12, qsizetype(size));
    if (!json)
        return std::nullopt;
    const QJsonDocument doc = QJsonDocument::fromJson(*json);
    if (!doc.isObject())
        return std::nullopt;

    QList<Tab> tabs;
    // open windows only: closed tabs and back history hold pages no longer shown
    for (const QJsonValue &w : doc.object().value("windows").toArray()) {
        for (const QJsonValue &t : w.toObject().value("tabs").toArray()) {
            const QJsonObject tab = t.toObject();
            const QJsonArray entries = tab.value("entries").toArray();
            const int index = tab.value("index").toInt(int(entries.size())); // 1-based: the page shown
            if (index < 1 || index > entries.size())
                continue;
            const QJsonObject entry = entries.at(index - 1).toObject();
            const QUrl url(entry.value("url").toString());
            if (isYouTube(url))
                tabs.append({ entry.value("title").toString(), url });
        }
    }
    return tabs;
}

QString plainTitle(QString title)
{
    static const QRegularExpression count(QStringLiteral("^\\(\\d+\\)\\s*"));
    static const QRegularExpression site(QStringLiteral("\\s+-\\s+YouTube( Music)?$"));
    title.remove(count);
    title.remove(site);
    return title.trimmed().toLower();
}

}
