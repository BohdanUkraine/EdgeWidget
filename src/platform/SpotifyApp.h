#pragma once

#include <QStringList>

namespace SpotifyApp {
bool isRunning();
bool isInstalled(); // the desktop app, any kind (Store, Flatpak, ...)
bool launchQuietly();
QStringList dataDirs(); // where the desktop app may keep Users/<id>-user/
}
