#pragma once

#include "app/AppSettings.h"
#include "app/LibraryTypes.h"
#include "playback/MusicLibrary.h"

#include <QColor>
#include <QHash>
#include <QImage>
#include <QObject>
#include <QSet>

class QPainter;
class QWheelEvent;

namespace LibraryStyle {
constexpr int kRowH = 44;
constexpr int kArt = 40;
constexpr int kNfcSize = 28;
constexpr int kTrackH = 40;

inline Theme th() { return Theme::current(); }

enum class RowPart { None, Art, Text, Nfc };

QString itemName(const LibraryItem &item);
QString itemSubtitle(const LibraryItem &item); // "Плейлист • owner"
// Cover, or Liked's heart, or a placeholder; artists round.
void paintArt(QPainter &p, const QFont &base, const QRectF &r, const LibraryItem &item, const QImage &cover);

// The service's own mark, simplified: Spotify's three waves on green, YouTube Music's ring and
// play button on red. A badge on covers, a logo on the connect tiles.
void paintServiceMark(QPainter &p, const QRectF &r, MediaSource source);

QRectF artRect(const QRect &row);
QRect nfcRect(const QRect &row);
RowPart partAt(const QRect &row, const QPoint &pos);

struct RowState
{
    bool hovered = false;
    RowPart hoverPart = RowPart::None;
    bool active = false;
    bool playing = false;
};

void paintRow(QPainter &p, const QFont &base, const QRect &row, const LibraryItem &item, const QImage &cover,
              const RowState &state);
void paintTrack(QPainter &p, const QFont &base, const QRect &row, const QImage &cover, const Track &track,
                bool hovered, bool current, bool playing, bool drawBorder = true);
// "‹ Title", thin; the arrow only when there is somewhere to go back to.
void paintHeader(QPainter &p, const QFont &base, const QRect &r, const QString &title, bool back, bool hovered);
void paintScrollbar(QPainter &p, const QRectF &track, int contentH, int scroll, int maxScroll);
void paintEdgeFades(QPainter &p, const QRectF &area, int scroll, int maxScroll);
QString formatTime(qint64 ms);

QString nfcTooltip();

struct ScrollGesture
{
    int offset = 0;
    bool pressed = false;
    bool dragged = false;

    void press(int y);
    bool drag(int y, int maxOffset);
    bool release();
    void wheel(const QWheelEvent *event, int step, int maxOffset);
    void clamp(int maxOffset);

private:
    int m_pressY = 0;
    int m_pressOffset = 0;
};

}

class CoverCache : public QObject
{
    Q_OBJECT

public:
    explicit CoverCache(MusicLibrary *music, QObject *parent = nullptr);

    QImage get(const QString &url);

signals:
    void coverReady();

private:
    MusicLibrary *m_music;
    QHash<QString, QImage> m_covers;
    QSet<QString> m_requested;
};
