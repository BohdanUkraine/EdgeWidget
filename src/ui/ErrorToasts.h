#pragma once

#include "ui/ScaledWidget.h"

#include <QElapsedTimer>
#include <QList>
#include <QTimer>

#include <functional>

// Cards over the top of the panel: errors in red, notices (a firmware update for the player) in
// yellow, each with optional buttons and a progress bar. A card posted with a key is changed in
// place by the next post with that key, and only goes when closed or dismissed.
class ErrorToasts : public ScaledWidget
{
    Q_OBJECT

public:
    enum class Kind { Error, Notice };

    struct Action
    {
        QString label;
        std::function<void()> run;
        bool primary = false; // filled, the card's colour
        bool closes = false;  // the card goes once it's clicked
    };

    struct Toast
    {
        QString text;
        Kind kind = Kind::Error;
        QList<Action> actions;
        qreal progress = -1.0; // 0..1: a bar along the bottom; < 0: none
        bool closable = true;
    };

    explicit ErrorToasts(QWidget *parent);

    void setAnchor(const QPoint &topLeft, int width);
    void showError(const QString &message) { post(Toast{ message }); }
    void post(const Toast &toast, const QString &key = {});
    void dismiss(const QString &key);

signals:
    void closed(const QString &key); // the user closed it (×)

protected:
    void paintEvent(QPaintEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void enterEvent(QEnterEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    struct Card
    {
        Toast toast;
        QString key;
        int count = 1;
        bool closing = false;
        qreal y = 0.0;
        qreal inset = 0.0;
        qreal opacity = 0.0;
    };
    struct Target
    {
        qreal y;
        qreal inset;
        qreal opacity;
    };

    Target target(int index) const;
    void animate();
    void tick();
    void fitToCards();
    void setExpanded(bool expanded);
    void updateHover(const QPoint &pos);
    void evictOldest();
    int cardAt(const QPoint &pos) const;
    int actionAt(int card, const QPoint &pos) const;
    QRectF cardRect(const Card &card) const;
    QRectF closeRect(const QRectF &card) const;
    QList<QRectF> actionRects(const Card &card, const QRectF &rect) const;
    QRectF textRect(const Card &card, const QRectF &rect, const QFont &font) const;
    QFont textFont() const;
    QFont actionFont() const;

    QList<Card> m_cards;
    bool m_expanded = false;
    int m_hover = -1;
    bool m_hoverClose = false;
    int m_hoverAction = -1;
    QTimer m_tick;
    QElapsedTimer m_clock;
    QPoint m_anchor;
    int m_width = 0;
};
