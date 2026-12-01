#include "ui/ErrorToasts.h"

#include <QCursor>
#include <QMouseEvent>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>
#include <cmath>

namespace {
constexpr int kCardH = 24;
constexpr int kGap = 4;
constexpr qreal kRadius = 8.0;
constexpr qreal kBorder = 1.5;
constexpr int kPeek = 4;
constexpr int kPeekInset = 8;
constexpr int kStackLayers = 2;
constexpr int kMaxCards = 6;
constexpr qreal kTauMs = 55.0;
constexpr qreal kButtonH = 18.0;
constexpr qreal kButtonPad = 9.0;
constexpr qreal kButtonGap = 6.0;
constexpr qreal kBarH = 3.0;
const QColor kRed(0xE5, 0x48, 0x4D);
const QColor kAmber(0xF2, 0xA9, 0x1E);

QColor kindColor(ErrorToasts::Kind kind)
{
    return kind == ErrorToasts::Kind::Notice ? kAmber : kRed;
}

// The glyph in the badge and the label of a primary button, on the card's colour.
QColor onKindColor(ErrorToasts::Kind kind)
{
    return kind == ErrorToasts::Kind::Notice ? QColor(0x2B, 0x1F, 0x00) : QColor(Qt::white);
}

QColor cardFill(const Theme &t, const QColor &tint)
{
    const qreal a = t.dark ? 0.14 : 0.07;
    auto mix = [a](qreal bg, qreal c) { return bg + (c - bg) * a; };
    return QColor::fromRgbF(mix(t.bg.redF(), tint.redF()), mix(t.bg.greenF(), tint.greenF()),
                            mix(t.bg.blueF(), tint.blueF()));
}
}

ErrorToasts::ErrorToasts(QWidget *parent)
    : ScaledWidget(parent)
{
    setMouseTracking(true);
    hide();
    m_tick.setInterval(16);
    connect(&m_tick, &QTimer::timeout, this, &ErrorToasts::tick);
    connect(&AppSettings::instance(), &AppSettings::changed, this, qOverload<>(&QWidget::update));
}

void ErrorToasts::setAnchor(const QPoint &topLeft, int width)
{
    m_anchor = topLeft;
    m_width = width;
    fitToCards();
}

void ErrorToasts::post(const Toast &toast, const QString &key)
{
    Toast t = toast;
    t.text = toast.text.simplified();
    if (t.text.isEmpty())
        return;

    if (!key.isEmpty()) {
        for (Card &c : m_cards) {
            if (c.closing || c.key != key)
                continue;
            c.toast = t;
            m_hover = -1;
            if (underMouse())
                updateHover(logical(mapFromGlobal(QCursor::pos())));
            update();
            return;
        }
    }

    Card card{ t, key };
    card.y = -kCardH;
    if (key.isEmpty()) {
        for (int i = 0; i < m_cards.size(); ++i) {
            const Card &c = m_cards.at(i);
            if (!c.closing && c.key.isEmpty() && c.toast.text == t.text) {
                card = m_cards.takeAt(i);
                card.toast = t;
                ++card.count;
                break;
            }
        }
    }
    m_cards.prepend(card);
    evictOldest();
    m_hover = -1;
    show();
    raise();
    animate();
}

void ErrorToasts::dismiss(const QString &key)
{
    bool found = false;
    for (Card &c : m_cards) {
        if (!c.closing && !key.isEmpty() && c.key == key) {
            c.closing = true;
            found = true;
        }
    }
    if (!found)
        return;
    m_hover = -1;
    QToolTip::hideText();
    animate();
}

// Errors beyond kMaxCards go, oldest first; a keyed card stays until it's closed or dismissed.
void ErrorToasts::evictOldest()
{
    int alive = 0;
    for (Card &c : m_cards) {
        if (!c.closing && c.key.isEmpty() && ++alive > kMaxCards)
            c.closing = true;
    }
}

ErrorToasts::Target ErrorToasts::target(int index) const
{
    const Card &card = m_cards.at(index);
    if (card.closing)
        return { card.y, card.inset, 0.0 };
    int rank = 0;
    for (int i = 0; i < index; ++i)
        rank += m_cards.at(i).closing ? 0 : 1;
    if (m_expanded)
        return { rank * qreal(kCardH + kGap), 0.0, 1.0 };
    const int layer = std::min(rank, kStackLayers);
    return { qreal(layer * kPeek), qreal(layer * kPeekInset), rank > kStackLayers ? 0.0 : 1.0 };
}

void ErrorToasts::animate()
{
    if (!m_tick.isActive()) {
        m_clock.start();
        m_tick.start();
    }
    fitToCards();
    update();
}

void ErrorToasts::tick()
{
    const qreal dt = qreal(std::min<qint64>(m_clock.restart(), 50));
    const qreal k = 1.0 - std::exp(-dt / kTauMs);
    bool moving = false;
    auto step = [&](qreal &value, qreal to, qreal eps) {
        value += (to - value) * k;
        if (std::abs(to - value) < eps)
            value = to;
        else
            moving = true;
    };
    for (int i = 0; i < m_cards.size(); ++i) {
        const Target t = target(i);
        Card &c = m_cards[i];
        step(c.y, t.y, 0.2);
        step(c.inset, t.inset, 0.2);
        step(c.opacity, t.opacity, 0.01);
    }
    if (m_cards.removeIf([](const Card &c) { return c.closing && c.opacity <= 0.0; }) > 0) {
        m_hover = -1;
        if (underMouse())
            updateHover(logical(mapFromGlobal(QCursor::pos())));
    }
    if (!moving)
        m_tick.stop();
    fitToCards();
    update();
}

// Covers only the cards, so the panel under them stays clickable.
void ErrorToasts::fitToCards()
{
    if (m_cards.isEmpty()) {
        hide();
        return;
    }
    qreal bottom = 0.0;
    for (const Card &c : m_cards) {
        if (c.opacity > 0.0)
            bottom = std::max(bottom, c.y + kCardH);
    }
    setGeometry(m_anchor.x(), m_anchor.y(), m_width, std::max(1, int(std::ceil(bottom * uiScale()))));
}

void ErrorToasts::setExpanded(bool expanded)
{
    if (expanded == m_expanded)
        return;
    m_expanded = expanded;
    animate();
}

QRectF ErrorToasts::cardRect(const Card &card) const
{
    return QRectF(card.inset, card.y, lw() - 2 * card.inset, kCardH);
}

QRectF ErrorToasts::closeRect(const QRectF &card) const
{
    return QRectF(card.right() - kCardH, card.top(), kCardH, kCardH);
}

// Right-aligned, before the ×; in the order of the actions.
QList<QRectF> ErrorToasts::actionRects(const Card &card, const QRectF &rect) const
{
    const QFontMetricsF fm(actionFont());
    qreal right = card.toast.closable ? closeRect(rect).left() : rect.right() - 4;
    QList<QRectF> rects;
    for (int i = int(card.toast.actions.size()) - 1; i >= 0; --i) {
        const qreal w = fm.horizontalAdvance(card.toast.actions.at(i).label) + 2 * kButtonPad;
        rects.prepend(QRectF(right - w, rect.center().y() - kButtonH / 2, w, kButtonH));
        right -= w + kButtonGap;
    }
    return rects;
}

// The count (×N) sits between this and the buttons / the ×.
QRectF ErrorToasts::textRect(const Card &card, const QRectF &rect, const QFont &font) const
{
    qreal right = card.toast.closable ? closeRect(rect).left() : rect.right() - 8;
    if (!card.toast.actions.isEmpty())
        right = actionRects(card, rect).first().left() - 8;
    if (card.count > 1)
        right -= QFontMetricsF(font).horizontalAdvance(QStringLiteral("×%1").arg(card.count)) + 6;
    const qreal left = rect.left() + 26;
    return QRectF(left, rect.top(), std::max<qreal>(0, right - left), rect.height());
}

QFont ErrorToasts::textFont() const
{
    QFont f = font();
    f.setPixelSize(11);
    return f;
}

QFont ErrorToasts::actionFont() const
{
    QFont f = textFont();
    f.setWeight(QFont::DemiBold);
    return f;
}

int ErrorToasts::cardAt(const QPoint &pos) const
{
    for (int i = 0; i < m_cards.size(); ++i) {
        if (m_cards.at(i).closing)
            continue;
        if (cardRect(m_cards.at(i)).contains(pos))
            return i;
        if (!m_expanded)
            return -1;
    }
    return -1;
}

int ErrorToasts::actionAt(int card, const QPoint &pos) const
{
    if (card < 0)
        return -1;
    const Card &c = m_cards.at(card);
    const QList<QRectF> rects = actionRects(c, cardRect(c));
    for (int i = 0; i < rects.size(); ++i) {
        if (rects.at(i).contains(pos))
            return i;
    }
    return -1;
}

void ErrorToasts::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    prepare(p);
    const Theme t = Theme::current();
    const QFont f = textFont();
    p.setFont(f);

    for (int i = int(m_cards.size()) - 1; i >= 0; --i) {
        const Card &c = m_cards.at(i);
        if (c.opacity <= 0.0)
            continue;
        p.setOpacity(c.opacity);
        const QRectF r = cardRect(c);
        const qreal depth = std::clamp(c.inset / kPeekInset, 0.0, qreal(kStackLayers));
        const QColor color = kindColor(c.toast.kind);
        const qreal half = kBorder / 2.0;
        const QRectF outline = r.adjusted(half, half, -half, -half);

        p.setPen(Qt::NoPen);
        p.setBrush(cardFill(t, color));
        p.drawRoundedRect(outline, kRadius, kRadius);
        if (c.toast.progress >= 0.0) {
            QPainterPath clip;
            clip.addRoundedRect(outline, kRadius, kRadius);
            p.save();
            p.setClipPath(clip);
            QColor track = color;
            track.setAlphaF(0.25);
            const QRectF bar(r.left(), r.bottom() - kBarH - half, r.width(), kBarH);
            p.fillRect(bar, track);
            p.fillRect(QRectF(bar.left(), bar.top(), bar.width() * std::clamp(c.toast.progress, 0.0, 1.0), kBarH), color);
            p.restore();
        }
        QColor border = color;
        border.setAlphaF(1.0 - 0.3 * depth);
        p.setPen(QPen(border, kBorder));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(outline, kRadius, kRadius);

        const qreal content = std::clamp(1.0 - depth, 0.0, 1.0);
        if (content <= 0.0)
            continue;
        p.setOpacity(c.opacity * content);

        const QRectF badge(r.left() + 8, r.center().y() - 6, 12, 12);
        p.setPen(Qt::NoPen);
        p.setBrush(color);
        p.drawEllipse(badge);
        p.setPen(QPen(onKindColor(c.toast.kind), 1.6, Qt::SolidLine, Qt::RoundCap));
        const qreal bx = badge.center().x();
        p.drawLine(QPointF(bx, badge.top() + 3.0), QPointF(bx, badge.center().y() + 1.0));
        p.drawPoint(QPointF(bx, badge.bottom() - 3.0));

        const QRectF x = closeRect(r);
        if (c.toast.closable) {
            const bool hot = i == m_hover && m_hoverClose;
            if (hot) {
                p.setPen(Qt::NoPen);
                p.setBrush(t.hover);
                p.drawEllipse(x.adjusted(3, 3, -3, -3));
            }
            p.setPen(QPen(hot ? t.text : t.subText, 1.5, Qt::SolidLine, Qt::RoundCap));
            const QPointF cc = x.center();
            constexpr qreal a = 3.5;
            p.drawLine(cc + QPointF(-a, -a), cc + QPointF(a, a));
            p.drawLine(cc + QPointF(a, -a), cc + QPointF(-a, a));
        }

        const QList<QRectF> buttons = actionRects(c, r);
        p.setFont(actionFont());
        for (int b = 0; b < buttons.size(); ++b) {
            const Action &action = c.toast.actions.at(b);
            const QRectF br = buttons.at(b).adjusted(0.5, 0.5, -0.5, -0.5);
            const bool hot = i == m_hover && b == m_hoverAction;
            if (action.primary) {
                p.setPen(Qt::NoPen);
                p.setBrush(hot ? color.lighter(112) : color);
                p.drawRoundedRect(br, kButtonH / 2, kButtonH / 2);
                p.setPen(onKindColor(c.toast.kind));
            } else {
                QColor edge = color;
                edge.setAlphaF(0.7);
                p.setPen(QPen(edge, 1.0));
                p.setBrush(hot ? QBrush(t.hover) : QBrush(Qt::NoBrush));
                p.drawRoundedRect(br, kButtonH / 2, kButtonH / 2);
                p.setPen(t.text);
            }
            p.drawText(br, Qt::AlignCenter, action.label);
        }
        p.setFont(f);

        const QRectF tr = textRect(c, r, f);
        if (c.count > 1) {
            const qreal right = buttons.isEmpty() ? (c.toast.closable ? x.left() : r.right() - 8)
                                                  : buttons.first().left() - 8;
            p.setPen(t.subText);
            p.drawText(QRectF(tr.right(), r.top(), right - tr.right(), r.height()), Qt::AlignCenter,
                       QStringLiteral("×%1").arg(c.count));
        }
        p.setPen(t.text);
        p.drawText(tr, Qt::AlignVCenter | Qt::AlignLeft, QFontMetricsF(f).elidedText(c.toast.text, Qt::ElideRight, tr.width()));
    }
}

void ErrorToasts::updateHover(const QPoint &pos)
{
    const int hover = cardAt(pos);
    const int action = actionAt(hover, pos);
    const bool onClose = hover >= 0 && action < 0 && m_cards.at(hover).toast.closable
                         && closeRect(cardRect(m_cards.at(hover))).contains(pos);
    if (hover == m_hover && onClose == m_hoverClose && action == m_hoverAction)
        return;
    m_hover = hover;
    m_hoverClose = onClose;
    m_hoverAction = action;
    setCursor(onClose || action >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);

    const QFont f = textFont();
    if (hover >= 0 && !onClose && action < 0) {
        const Card &c = m_cards.at(hover);
        const QRectF tr = textRect(c, cardRect(c), f);
        if (QFontMetricsF(f).horizontalAdvance(c.toast.text) > tr.width()) {
            QToolTip::showText(QCursor::pos(), c.toast.text, this);
            update();
            return;
        }
    }
    QToolTip::hideText();
    update();
}

void ErrorToasts::mousePressEvent(QMouseEvent *event)
{
    event->accept();
}

void ErrorToasts::mouseMoveEvent(QMouseEvent *event)
{
    updateHover(logical(event->position()));
}

void ErrorToasts::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    const QPoint pos = logical(event->position());
    const int hit = cardAt(pos);
    if (hit < 0)
        return;
    Card &card = m_cards[hit];
    const int a = actionAt(hit, pos);
    if (a >= 0) {
        const Action action = card.toast.actions.at(a);
        if (action.closes) {
            card.closing = true;
            m_hover = -1;
            QToolTip::hideText();
            animate();
        }
        if (action.run)
            QTimer::singleShot(0, this, action.run); // it may post or dismiss cards
        return;
    }
    if (!card.toast.closable || !closeRect(cardRect(card)).contains(pos))
        return;
    card.closing = true;
    const QString key = card.key;
    m_hover = -1;
    QToolTip::hideText();
    animate();
    emit closed(key);
}

void ErrorToasts::enterEvent(QEnterEvent *event)
{
    ScaledWidget::enterEvent(event);
    setExpanded(true);
}

void ErrorToasts::leaveEvent(QEvent *event)
{
    ScaledWidget::leaveEvent(event);
    m_hover = -1;
    m_hoverClose = false;
    m_hoverAction = -1;
    QToolTip::hideText();
    setExpanded(false);
}

void ErrorToasts::hideEvent(QHideEvent *event)
{
    ScaledWidget::hideEvent(event);
    m_hover = -1;
    setExpanded(false);
}
