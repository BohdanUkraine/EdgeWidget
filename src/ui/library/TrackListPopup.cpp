#include "ui/library/TrackListPopup.h"

#include <QGuiApplication>
#include <QMouseEvent>
#include <QPainterPath>
#include <QScreen>
#include <QToolTip>

#include <algorithm>
#include <cmath>

using namespace LibraryStyle;

namespace {
constexpr int kInset = 10;
constexpr int kPad = 8;
constexpr int kRadius = 14;
constexpr int kBorder = 2;
constexpr int kAnimMs = 260;
constexpr int kPreviewAnimMs = 110;
}

TrackListPopup::TrackListPopup(MusicLibrary *music, CoverCache *covers, QWidget *owner)
    : ScaledWidget(owner, Qt::Tool | Qt::FramelessWindowHint | Qt::WindowStaysOnTopHint | Qt::WindowDoesNotAcceptFocus)
    , m_music(music)
    , m_covers(covers)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setAttribute(Qt::WA_ShowWithoutActivating);
    setAttribute(Qt::WA_MacAlwaysShowToolWindow);
    setMouseTracking(true);

    m_anim.setDuration(kAnimMs);
    m_anim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_anim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_t = v.toReal();
        update();
    });
    connect(&m_anim, &QVariantAnimation::finished, this, [this] {
        if (!m_open) {
            hide();
            m_tracks = {}; // the list can be thousands of tracks: not kept while closed
            m_previewIndex = -1;
            m_boxPositioned = false;
        }
    });

    m_scrollAnim.setDuration(kPreviewAnimMs);
    m_scrollAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_scrollAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_scroll.offset = v.toInt();
        update();
    });

    m_boxAnim.setDuration(kPreviewAnimMs);
    m_boxAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_boxAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_boxY = v.toReal();
        update();
    });

    connect(m_covers, &CoverCache::coverReady, this, qOverload<>(&QWidget::update));
    connect(m_music, &MusicLibrary::activeChanged, this, qOverload<>(&QWidget::update));
    connect(&AppSettings::instance(), &AppSettings::changed, this, [this] {
        applyGeometry();
        update();
    });
}

qreal TrackListPopup::edgeY() const
{
    return m_down ? (m_panelBottom - m_column.top()) / uiScale() : AppSettings::instance().cardHeight();
}

QRect TrackListPopup::headerRect() const
{
    const qreal columnTop = m_down ? 0.0 : edgeY() + (m_column.top() - m_panelTop) / uiScale();
    const qreal start = columnTop + m_rowOffset;
    const qreal end = m_down ? 0.0 : kPad;
    const qreal y = m_fadeHeader ? end : start + (end - start) * m_t;
    return QRect(kInset, int(std::lround(y)), int(lw()) - 2 * kInset, kRowH);
}

QRect TrackListPopup::tracksRect() const
{
    const int top = (m_down ? 0 : kPad) + kRowH + 6;
    const int bottom = int(lh()) - (m_down ? kPad + kBorder : kBorder);
    return QRect(kInset, top, int(lw()) - 2 * kInset, bottom - top);
}

int TrackListPopup::maxScroll() const
{
    // while pages load, one extra row holds the «Завантажую ще…» footer
    const int rows = int(m_tracks.size()) + (m_state == TracksState::Loading && !m_tracks.isEmpty() ? 1 : 0);
    return std::max(0, rows * kTrackH - tracksRect().height());
}

void TrackListPopup::setArea(const QRect &column, int panelTop, int panelBottom)
{
    m_column = column;
    m_panelTop = panelTop;
    m_panelBottom = panelBottom;
    applyGeometry();
}

void TrackListPopup::applyGeometry()
{
    if (m_column.isEmpty())
        return;
    const qreal s = uiScale();
    const int card = int(std::lround(AppSettings::instance().cardHeight() * s));
    const int inset = int(std::lround(kInset * s));
    const int x = m_column.left() - inset;
    const int w = m_column.width() + 2 * inset;
    if (m_down)
        setGeometry(x, m_column.top(), w, (m_panelBottom - m_column.top()) + card);
    else
        setGeometry(x, m_panelTop - card, w, card + (m_column.bottom() + 1 - m_panelTop));
}

TrackListPopup::Hover TrackListPopup::hitTest(const QPoint &pos) const
{
    Hover h;
    if (m_t < 1.0)
        return h;
    h.part = partAt(headerRect(), pos);
    if (h.part != RowPart::None)
        return h;
    const QRect list = tracksRect();
    if (!m_tracks.isEmpty() && list.contains(pos)) {
        const int index = (pos.y() - list.top() + m_scroll.offset) / kTrackH;
        if (index >= 0 && index < m_tracks.size())
            h.track = index;
    }
    return h;
}

void TrackListPopup::open(const LibraryItem &item, int rowTop)
{
    m_item = item;
    m_tracks.clear();
    m_state = TracksState::Loading;
    m_scroll = {};
    m_hover = {};
    m_previewIndex = -1;
    m_previewPinned = false;
    m_boxAnim.stop();
    m_boxPositioned = false;

    const int id = ++m_requestId;
    m_music->fetchTracks(
        item,
        [this, id](const QList<Track> &tracks, bool ok) {
            if (id != m_requestId)
                return;
            m_tracks = tracks;
            m_state = ok ? TracksState::Ready : TracksState::Failed;
            m_scroll.clamp(maxScroll()); // the loading footer is gone
            m_hover = {};
            if (!m_previewPinned) // a track clicked while pages were still coming stays marked
                syncPreviewFromNowTitle();
            applyReveal();
            update();
        },
        [this, id](const QList<Track> &tracks) { // a page arrived; more are coming
            if (id != m_requestId)
                return;
            m_tracks = tracks;
            if (!m_previewPinned)
                syncPreviewFromNowTitle();
            applyReveal();
            update();
        });

    if (!m_open) {
        QScreen *screen = QGuiApplication::screenAt(QPoint(m_column.left(), m_panelTop));
        if (!screen)
            screen = QGuiApplication::primaryScreen();
        const int screenTop = screen ? screen->availableGeometry().top() : 0;
        const int card = int(std::lround(AppSettings::instance().cardHeight() * uiScale()));
        m_down = m_panelTop - card < screenTop;
        m_rowOffset = (rowTop - m_column.top()) / uiScale();

        m_open = true;
        m_fadeHeader = false;
        applyGeometry();
        show();
        raise();
        m_anim.stop();
        m_anim.setStartValue(m_t);
        m_anim.setEndValue(1.0);
        m_anim.start();
    }
    update();
}

void TrackListPopup::close(bool fadeHeader)
{
    if (!m_open)
        return;
    m_open = false;
    m_fadeHeader = fadeHeader;
    m_hover = {};
    m_revealUri.clear();
    ++m_requestId;
    m_anim.stop();
    m_anim.setStartValue(m_t);
    m_anim.setEndValue(0.0);
    m_anim.start();
}

void TrackListPopup::setNowPlaying(const QString &uri, const QString &title, bool playing)
{
    if (uri == m_nowUri && title == m_nowTitle && playing == m_playing)
        return;
    m_nowUri = uri;
    m_nowTitle = title;
    m_playing = playing;
    if (m_previewPinned && m_previewIndex >= 0 && m_previewIndex < m_tracks.size()
        && isNow(m_tracks.at(m_previewIndex)))
        m_previewPinned = false;
    if (!m_previewPinned)
        syncPreviewFromNowTitle();
    update();
}

bool TrackListPopup::isNow(const Track &track) const
{
    if (!m_nowUri.isEmpty())
        return track.uri == m_nowUri;
    return !m_nowTitle.isEmpty() && track.name == m_nowTitle;
}

void TrackListPopup::syncPreviewFromNowTitle()
{
    m_previewIndex = -1;
    if (!m_nowUri.isEmpty() || !m_nowTitle.isEmpty()) {
        for (int i = 0; i < m_tracks.size(); ++i) {
            if (isNow(m_tracks.at(i))) {
                m_previewIndex = i;
                break;
            }
        }
    }
    if (m_previewIndex < 0)
        m_boxPositioned = false;
    else
        animateBoxTo(m_previewIndex * kTrackH);
}

void TrackListPopup::animateBoxTo(qreal target)
{
    if (!m_boxPositioned) {
        m_boxPositioned = true;
        m_boxAnim.stop();
        m_boxY = target;
        update();
        return;
    }
    if (std::abs(m_boxY - target) < 0.5)
        return;
    m_boxAnim.stop();
    m_boxAnim.setStartValue(m_boxY);
    m_boxAnim.setEndValue(target);
    m_boxAnim.start();
}

void TrackListPopup::previewIndex(int index)
{
    if (!m_open || index < 0 || index >= int(m_tracks.size()))
        return;
    m_previewPinned = true;
    if (m_previewIndex != index) {
        m_previewIndex = index;
        update();
    }
    scrollToIndex(index);
}

void TrackListPopup::revealNowPlaying(const QString &uri)
{
    m_revealUri = uri;
    applyReveal();
}

void TrackListPopup::applyReveal()
{
    if (m_revealUri.isEmpty() || !m_open || m_item.uri != m_revealUri)
        return;
    if (!m_previewPinned)
        syncPreviewFromNowTitle();
    // pages are still coming and the song is not among them yet: wait for the next ones
    if (m_state == TracksState::Loading && m_previewIndex < 0)
        return;
    m_revealUri.clear();
    if (m_previewIndex >= 0)
        scrollToIndex(m_previewIndex);
}

// Centres the row where it can. The box sits on the row (list coordinates) and both ease
// together, so while centred it stays still on screen and the list slides under it.
void TrackListPopup::scrollToIndex(int index)
{
    const int raw = index * kTrackH - (tracksRect().height() - kTrackH) / 2;
    const int target = std::clamp(raw, 0, maxScroll());
    if (target != m_scroll.offset) {
        m_scrollAnim.stop();
        m_scrollAnim.setStartValue(m_scroll.offset);
        m_scrollAnim.setEndValue(target);
        m_scrollAnim.start();
    }
    animateBoxTo(index * kTrackH);
}

void TrackListPopup::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    prepare(p);

    const Theme theme = th();
    const qreal W = lw();
    const qreal H = lh();
    const qreal half = kBorder / 2.0;
    const qreal edge = edgeY();
    const qreal card = AppSettings::instance().cardHeight();

    QRectF outer;
    QRectF outerKeep;
    QRectF inside;
    QRectF content;
    if (m_down) {
        const qreal bottom = edge + card * m_t;
        outer = QRectF(half, edge - kBorder - kRadius, W - kBorder, bottom - (edge - kBorder - kRadius) - half);
        outerKeep = QRectF(0, edge - kBorder, W, H);
        inside = QRectF(0, 0, W, edge - kBorder);
        content = QRectF(kBorder, 0, W - 2 * kBorder, bottom - kBorder);
    } else {
        const qreal top = card * (1.0 - m_t);
        outer = QRectF(half, top + half, W - kBorder, (edge - top) + kRadius + kBorder);
        outerKeep = QRectF(0, 0, W, edge + kBorder);
        inside = QRectF(0, edge + kBorder, W, H - edge - kBorder);
        content = QRectF(kBorder, top + kBorder, W - 2 * kBorder, H - top - kBorder);
    }
    const bool outerVisible = m_t > 0.002;

    QPainterPath outerPath;
    outerPath.addRoundedRect(outer, kRadius, kRadius);
    QPainterPath keep;
    keep.addRect(outerKeep);
    if (outerVisible) {
        p.setPen(Qt::NoPen);
        p.setBrush(theme.bg);
        p.drawPath(outerPath.intersected(keep));
    }
    p.fillRect(inside, theme.fade(int(255 * m_t)));

    p.save();
    p.setClipRect(content);
    paintTracks(p, tracksRect());

    RowState header;
    header.hovered = m_hover.part != RowPart::None;
    header.hoverPart = m_hover.part;
    header.active = m_item.uri == m_music->activeUri();
    header.playing = m_playing;
    if (m_fadeHeader)
        p.setOpacity(m_t);
    paintRow(p, font(), headerRect(), m_item, m_covers->get(m_item.imageUrl), header);
    p.restore();

    if (outerVisible) {
        p.setClipRect(m_down ? QRectF(0, edge - half, W, H) : QRectF(0, 0, W, edge + half));
        p.setPen(QPen(theme.accent, kBorder));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(outer, kRadius, kRadius);
    }
}

void TrackListPopup::paintTracks(QPainter &p, const QRect &list)
{
    p.save();
    p.setOpacity(std::clamp((m_t - 0.4) / 0.6, 0.0, 1.0));
    p.setClipRect(list, Qt::IntersectClip);
    p.translate(0, (1.0 - m_t) * 24);
    if (m_tracks.isEmpty()) {
        QFont f = font();
        f.setPixelSize(11);
        p.setFont(f);
        p.setPen(th().subText);
        const QString text = m_state == TracksState::Loading ? tr("Завантажую треки…")
            : m_state == TracksState::Failed                 ? tr("Не вдалося завантажити треки")
                                                             : tr("Тут порожньо");
        p.drawText(QRect(list.left(), list.top(), list.width(), 80), Qt::AlignCenter, text);
    } else {
        const bool active = m_item.uri == m_music->activeUri();
        const bool showBox = active && m_previewIndex >= 0 && m_boxPositioned;
        const int first = m_scroll.offset / kTrackH;
        const int last = std::min(int(m_tracks.size()) - 1, (m_scroll.offset + list.height()) / kTrackH);
        for (int i = first; i <= last; ++i) {
            const Track &t = m_tracks.at(i);
            const QRect row(list.left(), list.top() + i * kTrackH - m_scroll.offset, list.width(), kTrackH);
            const bool current = active && i == m_previewIndex;
            const QImage cover = m_covers->get(t.imageUrl.isEmpty() ? m_item.imageUrl : t.imageUrl);
            paintTrack(p, font(), row, cover, t, m_hover.track == i && !m_scroll.dragged, current, m_playing,
                       !showBox);
        }
        if (m_state == TracksState::Loading) {
            const QRect row(list.left(), list.top() + int(m_tracks.size()) * kTrackH - m_scroll.offset, list.width(),
                            kTrackH);
            if (row.top() < list.bottom()) {
                QFont f = font();
                f.setPixelSize(11);
                p.setFont(f);
                p.setPen(th().subText);
                p.drawText(row, Qt::AlignCenter, tr("Завантажую ще…"));
            }
        }
        if (showBox) {
            const QRect box(list.left(), list.top() + int(std::lround(m_boxY)) - m_scroll.offset, list.width(), kTrackH);
            p.setPen(QPen(th().accent, 2));
            p.setBrush(Qt::NoBrush);
            p.drawRoundedRect(QRectF(box).adjusted(1, 1, -7, -1), 6, 6);
        }
    }
    p.restore();

    if (m_t < 1.0)
        return;
    paintEdgeFades(p, list, m_scroll.offset, maxScroll());
    if (m_hover.track >= 0 || m_scroll.dragged)
        paintScrollbar(p, QRectF(list).adjusted(0, 0, 4, 0), int(m_tracks.size()) * kTrackH, m_scroll.offset,
                       maxScroll());
    p.setPen(th().line);
    p.drawLine(QPointF(list.left() + 4, list.top() - 3.5), QPointF(list.right() - 4, list.top() - 3.5));
}

void TrackListPopup::wheelEvent(QWheelEvent *event)
{
    m_scroll.wheel(event, kTrackH, maxScroll());
    m_hover = hitTest(logical(event->position()));
    update();
    event->accept();
}

void TrackListPopup::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    const QPoint pos = logical(event->position());
    m_scroll.press(pos.y());
    m_pressInList = tracksRect().contains(pos);
}

void TrackListPopup::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint pos = logical(event->position());
    if (m_pressInList && m_scroll.drag(pos.y(), maxScroll())) {
        update();
        return;
    }

    const Hover hover = hitTest(pos);
    setCursor(hover.part != RowPart::None || hover.track >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (hover.part != m_hover.part || hover.track != m_hover.track) {
        if (hover.part == RowPart::Nfc)
            QToolTip::showText(event->globalPosition().toPoint(), nfcTooltip(), this);
        else if (m_hover.part == RowPart::Nfc)
            QToolTip::hideText();
        m_hover = hover;
        update();
    }
}

void TrackListPopup::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_scroll.pressed)
        return;
    if (m_scroll.release()) {
        update();
        return;
    }

    const Hover hit = hitTest(logical(event->position()));
    if (hit.track >= 0) {
        m_music->playTrack(m_item, m_tracks, hit.track);
        m_previewPinned = true;
        if (m_previewIndex != hit.track) {
            m_previewIndex = hit.track;
            update();
        }
        animateBoxTo(hit.track * kTrackH);
        return;
    }
    switch (hit.part) {
    case RowPart::Art:
        if (m_item.uri == m_music->activeUri())
            emit togglePlayRequested();
        else
            m_music->play(m_item.uri);
        break;
    case RowPart::Nfc:
        emit writeRecordRequested(m_item);
        break;
    case RowPart::Text:
        emit closeRequested();
        break;
    case RowPart::None:
        break;
    }
}

void TrackListPopup::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_hover = {};
    update();
}
