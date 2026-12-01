#include "ui/PlaylistScrubPopup.h"

#include "app/AppSettings.h"
#include "ui/VolumeOverlay.h"
#include "ui/library/LibraryStyle.h"

#include <QGuiApplication>
#include <QPainter>
#include <QPainterPath>
#include <QScreen>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kRowH = LibraryStyle::kTrackH;
constexpr int kOuterPad = 6;
constexpr int kPopupW = 240;
constexpr int kSideInset = 10;
constexpr int kRadius = 12;
constexpr int kBorder = 2;
constexpr int kMargin = 10;
constexpr int kBottomMargin = 4;
constexpr int kSideMargin = 22;
constexpr int kAnimMs = 220;
constexpr int kIndexAnimMs = 110;
constexpr int kTrackHoldMs = 2500;

constexpr int kMinPad = 2; // between the row and the box's border
int boxHeight() { return AppSettings::instance().scrubPopupHeight(); }
// The row fits inside the box: a box lower than a track row (36 px of the slider's 36..72) gets
// a row as low as itself, not a full one cut off at the bottom.
int rowHeight() { return std::min(kRowH, boxHeight() - 2 * kMinPad); }
}

PlaylistScrubPopup::PlaylistScrubPopup(CoverCache *covers, QWidget *owner)
    : ScaledWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus)
    , m_covers(covers)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);

    m_fadeAnim.setDuration(kAnimMs);
    m_fadeAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_fadeAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_t = v.toReal();
        update();
    });
    connect(&m_fadeAnim, &QVariantAnimation::finished, this, [this] {
        if (!m_open)
            hide();
    });

    m_indexAnim.setDuration(kIndexAnimMs);
    m_indexAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_indexAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_centerIndex = v.toReal();
        update();
    });

    m_holdTimer.setSingleShot(true);
    connect(&m_holdTimer, &QTimer::timeout, this, &PlaylistScrubPopup::hidePreview);

    if (m_covers)
        connect(m_covers, &CoverCache::coverReady, this, qOverload<>(&QWidget::update));
    connect(&AppSettings::instance(), &AppSettings::changed, this, [this] {
        applyGeometry();
        update();
    });
}

void PlaylistScrubPopup::showPreview(const QList<Track> &tracks, int index)
{
    if (tracks.isEmpty() || index < 0 || index >= tracks.size())
        return;
    m_tracks = tracks;
    const qreal target = index;
    m_holdTimer.stop();
    if (m_single) { // the next/back box is up: the scrub takes the popup over, from where it is now
        m_single = false;
        m_indexAnim.stop();
        m_centerIndex = target;
        applyGeometry();
    }

    if (!m_open) {
        m_open = true;
        m_centerIndex = target;
        applyGeometry();
        show();
        raise();
        m_fadeAnim.stop();
        m_fadeAnim.setStartValue(m_t);
        m_fadeAnim.setEndValue(1.0);
        m_fadeAnim.start();
        update();
        return;
    }
    if (std::abs(m_centerIndex - target) < 0.01) {
        update();
        return;
    }
    m_indexAnim.stop();
    m_indexAnim.setStartValue(m_centerIndex);
    m_indexAnim.setEndValue(target);
    m_indexAnim.start();
}

void PlaylistScrubPopup::showTrack(const Track &track, const QImage &cover)
{
    if (m_open && !m_single)
        return; // a scrub is on: its own boxes say where the playlist is
    m_track = track;
    m_trackCover = cover;
    m_holdTimer.start(kTrackHoldMs);
    if (!m_single) {
        m_single = true;
        applyGeometry();
    }
    if (!m_open) {
        m_open = true;
        applyGeometry();
        show();
        raise();
        m_fadeAnim.stop();
        m_fadeAnim.setStartValue(m_t);
        m_fadeAnim.setEndValue(1.0);
        m_fadeAnim.start();
    }
    update();
}

void PlaylistScrubPopup::setTrackCover(const QImage &cover)
{
    m_trackCover = cover;
    update();
}

void PlaylistScrubPopup::hidePreview()
{
    m_holdTimer.stop();
    if (!m_open)
        return;
    m_open = false;
    m_fadeAnim.stop();
    m_fadeAnim.setStartValue(m_t);
    m_fadeAnim.setEndValue(0.0);
    m_fadeAnim.start();
}

void PlaylistScrubPopup::setAnchor(const QRect &panelGlobalRect, bool rightSide, bool panelExpanded)
{
    m_panelRect = panelGlobalRect;
    m_rightSide = rightSide;
    m_panelExpanded = panelExpanded;
    m_haveAnchor = true;
    applyGeometry();
}

void PlaylistScrubPopup::applyGeometry()
{
    if (!m_haveAnchor)
        return;
    const qreal s = uiScale();
    const int rows = m_single ? 1 : 3;
    const QSize size(int(std::lround((kPopupW + 2 * kOuterPad) * s)),
                      int(std::lround((rows * boxHeight() + 2 * kOuterPad) * s)));
    const int x = m_rightSide ? m_panelRect.right() + 1 - size.width() - kSideMargin
                              : m_panelRect.left() + kSideMargin;

    QScreen *screen = QGuiApplication::screenAt(m_panelRect.center());
    if (!screen)
        screen = QGuiApplication::primaryScreen();
    const QRect area = screen ? screen->availableGeometry() : QRect(0, 0, 1280, 720);

    int y;
    if (!m_panelExpanded) {
        y = area.bottom() + 1 - size.height() - int(std::lround(kBottomMargin * s));
    } else {
        y = m_panelRect.top() - kMargin - size.height();
    }
    y = std::max(y, area.top());

    QRect rect(QPoint(x, y), size);
    if (AppSettings::instance().volumeTarget() == AppSettings::VolumeTarget::Spotify) {
        const QRect volume = VolumeOverlay::slot(parentWidget());
        if (rect.intersects(volume))
            rect.moveRight(volume.left() - 1);
    }
    setGeometry(rect);
}

void PlaylistScrubPopup::paintBox(QPainter &p, const QRectF &box, const Track &track, const QImage &cover,
                                  bool current, qreal opacity)
{
    const Theme theme = Theme::current();
    const int rowH = rowHeight();
    QPainterPath boxPath;
    boxPath.addRoundedRect(box, kRadius, kRadius);
    p.save();
    p.setOpacity(opacity);
    p.setPen(Qt::NoPen);
    p.setBrush(theme.bg);
    p.drawPath(boxPath);
    p.setPen(QPen(current ? theme.accent : theme.line, kBorder));
    p.setBrush(Qt::NoBrush);
    p.drawPath(boxPath);

    p.setClipPath(boxPath);
    const int pad = std::max(kMinPad, (int(box.height()) - rowH) / 2);
    const QRect row(int(box.left()) + pad, int(std::lround(box.top() + (box.height() - rowH) / 2.0)),
                    int(box.width()) - 2 * pad, rowH);
    LibraryStyle::paintTrack(p, font(), row, cover, track, false, false, false);
    p.restore();
}

void PlaylistScrubPopup::paintEvent(QPaintEvent *)
{
    if (m_t <= 0.001)
        return;

    QPainter p(this);
    prepare(p);
    const qreal W = lw();
    const qreal H = lh();
    const qreal centerY = H / 2.0;

    if (m_single) {
        const int boxH = boxHeight();
        const QRectF box(kOuterPad, centerY - boxH / 2.0, W - 2 * kOuterPad, boxH);
        const QImage cover = !m_trackCover.isNull() ? m_trackCover
                             : m_covers ? m_covers->get(m_track.imageUrl) : QImage();
        paintBox(p, box, m_track, cover, true, m_t);
        return;
    }
    if (m_tracks.isEmpty())
        return;

    const int base = int(std::floor(m_centerIndex));
    const qreal frac = m_centerIndex - base;
    const int nearest = int(std::lround(m_centerIndex));
    const int boxH = boxHeight();

    for (int d = -1; d <= 1; ++d) {
        const int idx = base + d;
        if (idx < 0 || idx >= m_tracks.size())
            continue;
        const bool current = idx == nearest;
        const qreal boxCenterY = centerY + (d - frac) * boxH;
        const qreal inset = current ? 0.0 : qreal(kSideInset);
        const QRectF box(kOuterPad + inset, boxCenterY - boxH / 2.0, W - 2 * kOuterPad - 2 * inset, boxH);

        const qreal dy = std::abs(boxCenterY - centerY);
        const qreal edgeFade = std::clamp((1.5 * boxH - dy) / (0.5 * boxH), 0.0, 1.0);
        const qreal opacity = m_t * edgeFade;
        if (opacity <= 0.01)
            continue;

        const Track &track = m_tracks.at(idx);
        paintBox(p, box, track, m_covers ? m_covers->get(track.imageUrl) : QImage(), current, opacity);
    }
}
