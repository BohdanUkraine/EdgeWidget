#include "ui/PlayerView.h"

#include "ui/library/LibraryStyle.h"
#include "playback/MediaController.h"
#include "ui/PanelLayout.h"
#include "spotify/SpotifyLauncher.h"

#include <QMouseEvent>
#include <QPainterPath>

#include <algorithm>
#include <cmath>

using namespace PanelLayout;

namespace {
constexpr int kVinylCx = 91;
constexpr int kVinylCy = 82;
constexpr int kVinylR = 64;
constexpr int kLabelR = 24;
constexpr int kBottomRowY = 176;
constexpr int kButtonStep = 30;
constexpr int kNowPlayingY = 146;
constexpr int kTimeW = 34;
constexpr int kCoverPx = 128;
constexpr qreal kDegPerSec = 200.0;
// Батарейка програвача: праворуч угорі від платівки
constexpr int kBatteryX = 120;
constexpr int kBatteryY = 8;
constexpr int kBatteryLow = 15;
}

PlayerView::PlayerView(MediaController *media, CoverCache *covers, QWidget *parent)
    : ScaledWidget(parent)
    , m_media(media)
    , m_covers(covers)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setMouseTracking(true);

    m_frameTimer.setTimerType(Qt::PreciseTimer);
    connect(&m_frameTimer, &QTimer::timeout, this, &PlayerView::tick);
    connect(m_media, &MediaController::stateChanged, this, &PlayerView::onState);
    connect(&SpotifyLauncher::instance(), &SpotifyLauncher::launchingChanged, this, qOverload<>(&QWidget::update));
    connect(&AppSettings::instance(), &AppSettings::changed, this, qOverload<>(&QWidget::update));
    connect(m_covers, &CoverCache::coverReady, this, qOverload<>(&QWidget::update));
    m_sinceFrame.start();
    onState(m_media->state());
}

void PlayerView::onState(const MediaState &state)
{
    if (state.cover.cacheKey() != m_state.cover.cacheKey() || (m_cover.isNull() && !state.cover.isNull())) {
        m_cover = state.cover.isNull()
            ? QImage()
            : state.cover.scaled(kCoverPx, kCoverPx, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
    }
    m_state = state;
    if (m_previewPinned && state.trackKey() != m_previewBaseTrackKey)
        m_previewPinned = false;
    updateSpin();
    update();
}

void PlayerView::setBattery(int percent)
{
    if (percent == m_battery)
        return;
    m_battery = percent;
    update();
}

void PlayerView::setRecordColor(const QColor &color)
{
    m_recordColor = color;
    update();
}

void PlayerView::setPreview(const QString &title, const QString &artist, const QString &imageUrl, qint64 durationMs)
{
    if (!m_previewPinned)
        m_previewBaseTrackKey = m_state.trackKey();
    m_previewPinned = true;
    m_previewTitle = title;
    m_previewArtist = artist;
    m_previewImageUrl = imageUrl;
    m_previewDurationMs = durationMs;
    update();
}

void PlayerView::setContextName(const QString &name)
{
    if (name == m_contextName)
        return;
    m_contextName = name;
    if (m_hover == Context && name.isEmpty())
        m_hover = None;
    update();
}

void PlayerView::updateSpin()
{
    if (isVisible() && m_state.playing) {
        if (!m_frameTimer.isActive()) {
            m_sinceFrame.restart();
            m_frameTimer.start(16);
        }
    } else {
        m_frameTimer.stop();
    }
}

void PlayerView::tick()
{
    m_angle = std::fmod(m_angle + kDegPerSec * m_sinceFrame.restart() / 1000.0, 360.0);
    update();
}

void PlayerView::showEvent(QShowEvent *event)
{
    QWidget::showEvent(event);
    updateSpin();
}

void PlayerView::hideEvent(QHideEvent *event)
{
    QWidget::hideEvent(event);
    updateSpin();
}

qint64 PlayerView::displayedPosition() const
{
    if (m_previewPinned)
        return 0;
    return m_seeking ? m_seekPreview : m_state.positionNow();
}

QRect PlayerView::buttonRect(Hit button) const
{
    const int index = int(button) - int(Shuffle);
    const int cx = kVinylCx + (index - 2) * kButtonStep;
    const int size = button == Play ? 30 : 26;
    return QRect(cx - size / 2, kBottomRowY - size / 2, size, size);
}

QRect PlayerView::progressRect() const
{
    const int left = kRightX + kTimeW + 6;
    const int right = kRightEnd - kTimeW - 6;
    return QRect(left, kBottomRowY - 8, right - left, 16);
}

QRect PlayerView::nowPlayingRect() const
{
    return QRect(kRightX + 2, kNowPlayingY, kRightEnd - kRightX - 2, 20);
}

// Right-aligned, at most a third of the line.
QRect PlayerView::contextRect() const
{
    if (m_contextName.isEmpty())
        return {};
    const QRect r = nowPlayingRect();
    QFont f = font();
    f.setPixelSize(11);
    const int w = std::min(QFontMetrics(f).horizontalAdvance(m_contextName) + 1, r.width() / 3);
    return QRect(r.right() + 1 - w, r.y(), w, r.height());
}

qint64 PlayerView::positionAt(int x) const
{
    const QRect r = progressRect();
    const qreal t = std::clamp(qreal(x - r.left()) / std::max(1, r.width()), 0.0, 1.0);
    return qint64(t * m_state.durationMs);
}

PlayerView::Hit PlayerView::hitTest(const QPoint &pos) const
{
    const QPointF d = QPointF(pos) - QPointF(kVinylCx, kVinylCy);
    const bool onVinyl = d.x() * d.x() + d.y() * d.y() <= kVinylR * kVinylR;
    if (contextRect().adjusted(-2, -2, 2, 2).contains(pos))
        return Context;
    if (!m_state.available) {
        if (buttonRect(Play).adjusted(-2, -2, 2, 2).contains(pos))
            return Play;
        return onVinyl ? Vinyl : None;
    }
    if (onVinyl)
        return Vinyl;
    for (Hit b : { Shuffle, Prev, Play, Next, Repeat }) {
        if (buttonRect(b).adjusted(-2, -2, 2, 2).contains(pos))
            return b;
    }
    if (m_state.durationMs > 0 && progressRect().adjusted(-4, -4, 4, 4).contains(pos))
        return Progress;
    return None;
}

void PlayerView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    const QPoint pos = logical(event->position());
    switch (hitTest(pos)) {
    case Shuffle: m_media->toggleShuffle(); break;
    case Prev: m_media->previous(); break;
    case Play:
    case Vinyl: m_media->togglePlayPause(); break;
    case Next: m_media->next(); break;
    case Repeat: m_media->cycleRepeat(); break;
    case Context: emit contextClicked(); break;
    case Progress:
        m_seeking = true;
        m_seekPreview = positionAt(pos.x());
        update();
        break;
    case None: break;
    }
}

void PlayerView::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint pos = logical(event->position());
    if (m_seeking) {
        m_seekPreview = positionAt(pos.x());
        update();
        return;
    }
    const Hit hover = hitTest(pos);
    if (hover != m_hover) {
        m_hover = hover;
        setCursor(hover == None ? Qt::ArrowCursor : Qt::PointingHandCursor);
        update();
    }
}

void PlayerView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton && m_seeking) {
        m_seeking = false;
        m_media->seek(m_seekPreview);
        update();
    }
}

void PlayerView::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_hover = None;
    update();
}

void PlayerView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    prepare(p);
    paintVinyl(p);
    paintBattery(p);
    paintNowPlaying(p);
    for (Hit b : { Shuffle, Prev, Play, Next, Repeat })
        paintButton(p, b);
    paintProgress(p);
}

void PlayerView::paintVinyl(QPainter &p)
{
    const Theme th = Theme::current();
    const QPointF c(kVinylCx, kVinylCy);

    p.save();
    p.translate(c);

    QRadialGradient disc(QPointF(), kVinylR);
    disc.setColorAt(0.0, m_recordColor.isValid() ? m_recordColor.darker(130) : QColor(26, 26, 26));
    disc.setColorAt(1.0, m_recordColor.isValid() ? m_recordColor.darker(260) : QColor(8, 8, 8));
    p.setPen(QPen(m_hover == Vinyl ? th.accent : QColor(55, 55, 55), m_hover == Vinyl ? 1.5 : 1));
    p.setBrush(disc);
    p.drawEllipse(QPointF(), kVinylR, kVinylR);

    p.setBrush(Qt::NoBrush);
    for (int r = kLabelR + 4; r < kVinylR - 2; r += 3) {
        p.setPen(QPen(QColor(255, 255, 255, (r / 3) % 2 ? 14 : 6), 1));
        p.drawEllipse(QPointF(), r, r);
    }

    p.rotate(m_angle);
    QPainterPath label;
    label.addEllipse(QPointF(), kLabelR, kLabelR);
    const QImage previewCover = m_previewPinned ? m_covers->get(m_previewImageUrl) : QImage();
    const bool showPreviewCover = m_previewPinned && !previewCover.isNull();
    if (showPreviewCover || (!m_previewPinned && !m_cover.isNull() && m_state.available)) {
        const QImage &cover = showPreviewCover ? previewCover : m_cover;
        p.save();
        p.setClipPath(label);
        const QRectF src = (m_state.remote || showPreviewCover) ? QRectF(cover.rect())
                           // Windows thumbnails have a frame and a logo strip
                           : QRectF(cover.rect()).adjusted(kCoverPx * 0.18, kCoverPx * 0.12, -kCoverPx * 0.18,
                                                            -kCoverPx * 0.24);
        p.drawImage(QRectF(-kLabelR, -kLabelR, 2 * kLabelR, 2 * kLabelR), cover, src);
        p.restore();
    } else {
        p.setPen(Qt::NoPen);
        p.setBrush(th.accent);
        p.drawPath(label);
        p.setBrush(QColor(255, 255, 255, 170));
        p.drawEllipse(QPointF(0, -kLabelR * 0.62), 2.5, 2.5);
    }
    p.setPen(Qt::NoPen);
    p.setBrush(Qt::black);
    p.drawEllipse(QPointF(), 3, 3);
    p.restore();

    QConicalGradient sheen(c, 45);
    const QColor clear(255, 255, 255, 0);
    const QColor shine(255, 255, 255, 30);
    for (qreal at : { 0.0, 0.12, 0.5, 0.62, 1.0 })
        sheen.setColorAt(at, clear);
    sheen.setColorAt(0.06, shine);
    sheen.setColorAt(0.56, shine);
    QPainterPath ring;
    ring.addEllipse(c, kVinylR - 1, kVinylR - 1);
    ring.addEllipse(c, kLabelR + 1, kLabelR + 1);
    p.setPen(Qt::NoPen);
    p.setBrush(sheen);
    p.drawPath(ring);
}

// Заряд акумулятора програвача (BATTERY по BLE): без програвача чи без виміру нічого не малюється.
void PlayerView::paintBattery(QPainter &p)
{
    if (m_battery < 0)
        return;
    const Theme th = Theme::current();
    const QColor color = m_battery <= kBatteryLow ? QColor(0xE5, 0x48, 0x4D) : th.subText;
    const QRectF body(kBatteryX, kBatteryY, 20, 10);
    p.setPen(QPen(color, 1.2));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(body, 2, 2);
    p.setPen(Qt::NoPen);
    p.setBrush(color);
    p.drawRoundedRect(QRectF(body.right() + 1.5, body.top() + 2.5, 2.0, 5.0), 1, 1);
    const QRectF inner = body.adjusted(2.2, 2.2, -2.2, -2.2);
    if (m_battery > 0)
        p.drawRoundedRect(QRectF(inner.left(), inner.top(), inner.width() * m_battery / 100.0, inner.height()), 1, 1);
    QFont f = font();
    f.setPixelSize(10);
    p.setFont(f);
    p.setPen(color);
    p.drawText(QRectF(body.right() + 7, body.top() - 2, 36, 14), Qt::AlignVCenter | Qt::AlignLeft,
               QString::number(m_battery) + QStringLiteral(" %"));
}

void PlayerView::paintNowPlaying(QPainter &p)
{
    const Theme th = Theme::current();
    const QRect context = contextRect();
    const QRect full = nowPlayingRect();
    const QRect r = context.isNull() ? full : full.adjusted(0, 0, -(context.width() + 12), 0);
    QFont title = font();
    title.setPixelSize(12);
    title.setBold(true);
    QFont sub = font();
    sub.setPixelSize(11);

    const bool launching = SpotifyLauncher::instance().isLaunching();
    const QString name = launching ? tr("Запускаю Spotify…")
        : m_previewPinned ? m_previewTitle
        : m_state.available && !m_state.title.isEmpty() ? m_state.title : tr("Нічого не грає");
    QString artist = m_previewPinned && !launching ? m_previewArtist
        : m_state.available && !launching ? m_state.artist : QString();
    if (m_state.remote && !m_state.deviceName.isEmpty() && !launching && !m_previewPinned)
        artist += QStringLiteral("  ·  ") + m_state.deviceName;

    const QFontMetrics tm(title);
    const QString shownTitle = tm.elidedText(name, Qt::ElideRight, std::min(full.width() * 2 / 3, r.width()));
    const int titleW = tm.horizontalAdvance(shownTitle);
    p.setFont(title);
    p.setPen(th.text);
    p.drawText(QRect(r.x(), r.y(), titleW + 1, r.height()), Qt::AlignLeft | Qt::AlignVCenter, shownTitle);

    if (!artist.isEmpty()) {
        const int x = r.x() + titleW;
        const int w = r.right() - x;
        p.setFont(sub);
        p.setPen(th.subText);
        p.drawText(QRect(x, r.y(), w, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                   QFontMetrics(sub).elidedText(QStringLiteral("  •  ") + artist, Qt::ElideRight, w));
    }

    if (!context.isNull()) {
        p.setFont(sub);
        p.setPen(m_hover == Context ? th.accent : th.subText);
        p.drawText(context, Qt::AlignRight | Qt::AlignVCenter,
                   QFontMetrics(sub).elidedText(m_contextName, Qt::ElideRight, context.width()));
    }
}

void PlayerView::paintButton(QPainter &p, Hit button)
{
    const Theme th = Theme::current();
    const bool hovered = m_hover == button;
    const bool active = (button == Shuffle && m_state.shuffle) || (button == Repeat && m_state.repeat != 0);

    QColor color = active ? th.accent : (hovered ? th.text : th.subText);
    if (!m_state.available)
        color.setAlpha(80);

    p.save();
    p.translate(QRectF(buttonRect(button)).center());

    switch (button) {
    case Play: {
        const qreal radius = hovered ? 15.0 : 14.0;
        p.setPen(Qt::NoPen);
        p.setBrush(th.text);
        p.drawEllipse(QPointF(), radius, radius);
        p.setBrush(th.bg);
        if (m_state.playing) {
            p.drawRect(QRectF(-5, -6, 3.5, 12));
            p.drawRect(QRectF(1.5, -6, 3.5, 12));
        } else {
            p.drawPolygon(QPolygonF({ QPointF(-3.5, -6.5), QPointF(-3.5, 6.5), QPointF(6.5, 0) }));
        }
        break;
    }
    case Prev:
    case Next:
        if (button == Next)
            p.scale(-1, 1);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawPolygon(QPolygonF({ QPointF(6, -6), QPointF(6, 6), QPointF(-3, 0) }));
        p.drawRoundedRect(QRectF(-6.5, -6, 2.2, 12), 1, 1);
        break;
    case Shuffle: {
        QPainterPath path;
        path.moveTo(-7, -5);
        path.cubicTo(-1, -5, 1, 5, 7, 5);
        path.moveTo(-7, 5);
        path.cubicTo(-1, 5, 1, -5, 7, -5);
        path.moveTo(4.5, -7.5);
        path.lineTo(7, -5);
        path.lineTo(4.5, -2.5);
        path.moveTo(4.5, 2.5);
        path.lineTo(7, 5);
        path.lineTo(4.5, 7.5);
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawPath(path);
        break;
    }
    case Repeat: {
        p.setPen(QPen(color, 1.6, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(QRectF(-7, -5, 14, 10), 3, 3);
        p.drawPolyline(QPolygonF({ QPointF(-1, -7.5), QPointF(1.5, -5), QPointF(-1, -2.5) }));
        if (m_state.repeat == 1) {
            QFont f = font();
            f.setPixelSize(8);
            f.setBold(true);
            p.setFont(f);
            p.drawText(QRectF(-5, -4, 10, 9), Qt::AlignCenter, QStringLiteral("1"));
        }
        break;
    }
    default:
        break;
    }

    if (active) {
        p.setPen(Qt::NoPen);
        p.setBrush(th.accent);
        p.drawEllipse(QPointF(0, 11), 1.5, 1.5);
    }
    p.restore();
}

void PlayerView::paintProgress(QPainter &p)
{
    const Theme th = Theme::current();
    const QRect r = progressRect();
    const qreal y = r.center().y() + 0.5;
    const qint64 pos = displayedPosition();
    const qint64 durationMs = m_previewPinned ? m_previewDurationMs : m_state.durationMs;
    const qreal ratio = durationMs > 0 ? qreal(pos) / durationMs : 0.0;
    const bool active = m_hover == Progress || m_seeking;
    const bool known = m_previewPinned ? durationMs > 0 : m_state.available && durationMs > 0;

    QFont f = font();
    f.setPixelSize(10);
    p.setFont(f);
    p.setPen(th.subText);
    p.drawText(QRect(kRightX, r.y(), kTimeW, r.height()), Qt::AlignRight | Qt::AlignVCenter,
               known ? LibraryStyle::formatTime(pos) : QStringLiteral("-:--"));
    p.drawText(QRect(r.right() + 7, r.y(), kTimeW, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
               known ? LibraryStyle::formatTime(durationMs) : QStringLiteral("-:--"));

    p.setPen(Qt::NoPen);
    p.setBrush(th.track);
    p.drawRoundedRect(QRectF(r.left(), y - 2, r.width(), 4), 2, 2);
    p.setBrush(active ? th.accent : th.text);
    p.drawRoundedRect(QRectF(r.left(), y - 2, r.width() * ratio, 4), 2, 2);
    if (active) {
        p.setBrush(th.text);
        p.drawEllipse(QPointF(r.left() + r.width() * ratio, y), 6, 6);
    }
}
