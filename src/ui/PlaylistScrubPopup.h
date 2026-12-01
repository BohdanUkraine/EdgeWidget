#pragma once

#include "spotify/SpotifyClient.h"
#include "ui/ScaledWidget.h"

#include <QImage>
#include <QList>
#include <QRect>
#include <QTimer>
#include <QVariantAnimation>

class CoverCache;

class PlaylistScrubPopup : public ScaledWidget
{
    Q_OBJECT

public:
    PlaylistScrubPopup(CoverCache *covers, QWidget *owner);

    void showPreview(const QList<Track> &tracks, int index);
    void hidePreview();
    // One box, no neighbours: the track the player's next/back buttons went to. Fades out by itself;
    // a scrub takes the popup over, and a track shown again keeps it up longer.
    void showTrack(const Track &track, const QImage &cover);
    void setTrackCover(const QImage &cover); // the cover came later: no longer on screen for it
    bool showingTrack() const { return m_open && m_single; }

    void setAnchor(const QRect &panelGlobalRect, bool rightSide, bool panelExpanded);

protected:
    void paintEvent(QPaintEvent *event) override;

private:
    void applyGeometry();
    void paintBox(QPainter &p, const QRectF &box, const Track &track, const QImage &cover, bool current,
                  qreal opacity);

    CoverCache *m_covers;

    QList<Track> m_tracks;
    bool m_open = false;
    bool m_single = false; // showTrack()'s one box instead of the scrub's three
    Track m_track;
    QImage m_trackCover;
    QTimer m_holdTimer;
    qreal m_t = 0.0;
    qreal m_centerIndex = 0.0;
    QVariantAnimation m_fadeAnim;
    QVariantAnimation m_indexAnim;

    QRect m_panelRect;
    bool m_rightSide = true;
    bool m_panelExpanded = false;
    bool m_haveAnchor = false;
};
