#include "platform/SpotifyApp.h"

#include <QDir>
#include <QFile>
#include <QProcess>
#include <QStandardPaths>

namespace {
QString executable()
{
    const QString exe = QStandardPaths::findExecutable(QStringLiteral("spotify"));
    if (!exe.isEmpty())
        return exe;
    for (const QString &other : { QDir::homePath() + QStringLiteral("/.local/share/flatpak/exports/bin/com.spotify.Client"),
                                  QStringLiteral("/var/lib/flatpak/exports/bin/com.spotify.Client"),
                                  QStringLiteral("/snap/bin/spotify") }) {
        if (QFile::exists(other))
            return other;
    }
    return {};
}
}

namespace SpotifyApp {
bool isRunning()
{
    const QStringList pids = QDir(QStringLiteral("/proc")).entryList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QString &pid : pids) {
        QFile comm(QStringLiteral("/proc/%1/comm").arg(pid));
        if (comm.open(QIODevice::ReadOnly) && comm.readAll().trimmed() == "spotify")
            return true;
    }
    return false;
}

bool isInstalled()
{
    return !executable().isEmpty();
}

bool launchQuietly()
{
    const QString exe = executable();
    return !exe.isEmpty() && QProcess::startDetached(exe, { QStringLiteral("--minimized") });
}

QStringList dataDirs()
{
    const QString home = QDir::homePath();
    return { home + "/.cache/spotify", home + "/.var/app/com.spotify.Client/cache/spotify",
             home + "/snap/spotify/common/.cache/spotify" };
}

}
