#pragma once

#include <QString>
#include <QtGlobal>

// What a library lists and what a track list holds, the same for every service: a uri says whose
// it is ("spotify:…", "ytm:…").
struct LibraryItem
{
    enum Kind { Liked, Playlist, Album, Artist, Folder }; // stored as numbers: append only

    Kind kind = Album;
    QString uri;
    QString name;
    QString owner;
    QString imageUrl;
    int pin = -1;         // place among the pins of the desktop app's "Your Library"; -1 not pinned
    QString snapshot;     // playlists: changes whenever the contents do
    int total = -1;       // playlists: items, tracks or not; -1 unknown
    QString folder;       // uri of the folder it sits in (desktop app's library); empty: top level
    QString label;        // shown instead of the kind, e.g. "Сингл"; not cached
};

struct Track
{
    QString uri;
    QString name;
    QString artists;
    qint64 durationMs = 0;
    QString imageUrl;
};
