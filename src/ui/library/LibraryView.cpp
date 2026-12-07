#include "ui/library/LibraryView.h"

#include "spotify/SpotifyClient.h"
#include "ui/SpotifySetup.h"
#include "ui/YouTubeSetup.h"
#include "youtube/YtmLink.h"

#include <QMouseEvent>
#include <QPainterPath>
#include <QToolTip>

#include <algorithm>
#include <utility>

using namespace LibraryStyle;

namespace {
constexpr int kDetailAnimMs = 260;
constexpr int kRevealScrollMs = 240;
constexpr int kSlideMs = 260;
}

LibraryView::LibraryView(MusicLibrary *music, CoverCache *covers, QWidget *parent)
    : ScaledWidget(parent)
    , m_music(music)
    , m_covers(covers)
{
    setAttribute(Qt::WA_TranslucentBackground);
    setMouseTracking(true);

    m_detailAnim.setDuration(kDetailAnimMs);
    m_detailAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_detailAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_detailT = v.toReal();
        update();
    });
    connect(&m_detailAnim, &QVariantAnimation::finished, this, [this] {
        if (!m_detailOpen) {
            m_detail = false;
            update();
        }
    });

    m_slideAnim.setDuration(kSlideMs);
    m_slideAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_slideAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_slideT = v.toReal();
        update();
    });

    m_scrollAnim.setDuration(kRevealScrollMs);
    m_scrollAnim.setEasingCurve(QEasingCurve::OutCubic);
    connect(&m_scrollAnim, &QVariantAnimation::valueChanged, this, [this](const QVariant &v) {
        m_scroll.offset = v.toInt();
        update();
    });
    connect(&m_scrollAnim, &QVariantAnimation::finished, this, [this] {
        const QString uri = std::exchange(m_revealUri, {});
        const int row = rowOf(folder(), uri);
        if (row >= 0)
            activate(items(folder()).at(row), row);
    });

    connect(m_music, &MusicLibrary::libraryChanged, this, [this] {
        m_hover = {};
        // a folder that is gone (emptied, or no longer in the cache): back to what still exists
        while (!m_path.isEmpty() && pathTo(m_path.last()) != m_path) {
            m_path.removeLast();
            m_scroll.offset = m_pathOffsets.takeLast();
        }
        emit pageChanged(); // also covers a renamed folder
        m_scroll.clamp(maxScroll());
        if (m_detail && !m_detailExternal && rowOf(folder(), m_detailUri) < 0)
            closeDetail();
        update();
    });
    connect(m_music, &MusicLibrary::activeChanged, this, qOverload<>(&QWidget::update));
    connect(m_music, &MusicLibrary::connectedChanged, this, qOverload<>(&QWidget::update));
    connect(m_covers, &CoverCache::coverReady, this, qOverload<>(&QWidget::update));
    connect(&AppSettings::instance(), &AppSettings::changed, this, [this] {
        m_scroll.clamp(maxScroll());
        update();
    });
}

void LibraryView::setPlaying(bool playing)
{
    if (playing == m_playing)
        return;
    m_playing = playing;
    update();
}

QList<LibraryItem> LibraryView::items(const QString &page) const
{
    if (isArtist(page))
        return m_artistAlbums.value(page); // the artist's own page: no filter
    QList<LibraryItem> out;
    for (const LibraryItem &i : m_music->library()) {
        if (i.folder == page && passes(i))
            out.append(i);
    }
    return out;
}

int LibraryView::rowOf(const QString &page, const QString &uri) const
{
    const QList<LibraryItem> shown = items(page);
    for (int row = 0; row < shown.size(); ++row) {
        if (shown.at(row).uri == uri)
            return row;
    }
    return -1;
}

bool LibraryView::passes(const LibraryItem &item) const
{
    if (m_platform != Platform::All
        && YtmLink::isYtm(item.uri) != (m_platform == Platform::YouTubeMusic))
        return false;
    switch (m_filter) {
    case Filter::All: return true;
    case Filter::Playlists:
        return item.kind == LibraryItem::Playlist || item.kind == LibraryItem::Liked
            || item.kind == LibraryItem::Folder;
    case Filter::Albums: return item.kind == LibraryItem::Album;
    case Filter::Artists: return item.kind == LibraryItem::Artist;
    }
    return true;
}

QString LibraryView::folderTitle() const
{
    const QString f = folder();
    for (const LibraryItem &i : m_music->library()) {
        if (!f.isEmpty() && i.uri == f)
            return i.name;
    }
    return {};
}

void LibraryView::setFilter(Filter filter)
{
    if (filter == m_filter)
        return;
    m_filter = filter;
    m_hover = {};
    m_scrollAnim.stop();
    m_scroll = {};
    update();
    emit filterChanged();
}

void LibraryView::setPlatform(Platform platform)
{
    if (platform == m_platform)
        return;
    m_platform = platform;
    // a folder or an artist is Spotify's: from YouTube Music's list, back to the top
    if (platform == Platform::YouTubeMusic && !m_path.isEmpty()) {
        m_path.clear();
        m_pathOffsets.clear();
        m_slideAnim.stop();
        m_slideT = 1.0;
        emit pageChanged();
    }
    m_hover = {};
    m_scrollAnim.stop();
    m_scroll = {};
    update();
    emit filterChanged();
}

bool LibraryView::contains(const QString &folder, const QString &uri) const
{
    if (uri.isEmpty())
        return false;
    for (const LibraryItem &i : m_music->library()) {
        if (i.uri == uri)
            return pathTo(i.folder).contains(folder);
    }
    return false;
}

// Folders from the top level down to `folder` (an artist's page is the last); empty when it is
// not in the library.
QStringList LibraryView::pathTo(const QString &folder) const
{
    QStringList path;
    QString f = folder;
    while (!f.isEmpty() && path.size() < 32) {
        const auto &lib = m_music->library();
        const auto it = std::find_if(lib.begin(), lib.end(), [&f](const LibraryItem &i) {
            return i.uri == f && (i.kind == LibraryItem::Folder || i.kind == LibraryItem::Artist);
        });
        if (it == lib.end())
            return {};
        path.prepend(f);
        f = it->folder;
    }
    return path;
}

QRect LibraryView::rowRect(int position, int offset) const
{
    return QRect(0, position * kRowH - offset, int(lw()), kRowH);
}

int LibraryView::maxScroll() const
{
    return std::max(0, int(items(folder()).size()) * kRowH - int(lh()));
}

void LibraryView::openDetail(const LibraryItem &item, int row)
{
    m_detail = true;
    m_detailExternal = false;
    m_detailUri = item.uri;
    m_detailOpen = true;
    m_hover = {};
    m_detailAnim.stop();
    m_detailAnim.setStartValue(m_detailT);
    m_detailAnim.setEndValue(1.0);
    m_detailAnim.start();
    const int top = row >= 0 ? rowRect(row, m_scroll.offset).top() : 0;
    emit detailOpened(item, mapToGlobal(QPointF(0, top * uiScale()).toPoint()).y());
}

void LibraryView::closeDetail(bool fadeHeader)
{
    if (!m_detailOpen)
        return;
    m_detailOpen = false;
    m_hover = {};
    m_detailAnim.stop();
    m_detailAnim.setStartValue(m_detailT);
    m_detailAnim.setEndValue(0.0);
    m_detailAnim.start();
    emit detailClosed(fadeHeader);
}

void LibraryView::slide(const QString &fromFolder, int fromOffset, bool forward)
{
    m_slideFrom = fromFolder;
    m_slideFromOffset = fromOffset;
    m_slideForward = forward;
    m_hover = {};
    m_slideAnim.stop();
    m_slideAnim.setStartValue(0.0);
    m_slideAnim.setEndValue(1.0);
    m_slideAnim.start();
    emit pageChanged();
}

void LibraryView::openFolder(const QString &uri)
{
    const QString from = folder();
    const int fromOffset = m_scroll.offset;
    m_path.append(uri);
    m_pathOffsets.append(fromOffset);
    m_scroll = {};
    slide(from, fromOffset, true);
}

void LibraryView::openArtist(const QString &uri)
{
    if (m_artistState.value(uri, Albums::Failed) == Albums::Failed) { // not asked yet, or try again
        m_artistState.insert(uri, Albums::Loading);
        m_music->spotify()->fetchArtistAlbums(uri, [this, uri](const QList<LibraryItem> &albums, bool ok) {
            m_artistAlbums.insert(uri, albums);
            m_artistState.insert(uri, ok ? Albums::Ready : Albums::Failed);
            if (folder() == uri)
                m_scroll.clamp(maxScroll());
            update();
        });
    }
    openFolder(uri);
}

void LibraryView::activate(const LibraryItem &item, int row)
{
    if (item.kind == LibraryItem::Artist)
        openArtist(item.uri);
    else
        openDetail(item, row);
}

void LibraryView::goBack()
{
    if (m_path.isEmpty())
        return;
    const QString from = folder();
    const int fromOffset = m_scroll.offset;
    m_path.removeLast();
    m_scroll = {};
    m_scroll.offset = m_pathOffsets.takeLast();
    m_scroll.clamp(maxScroll());
    slide(from, fromOffset, false);
}

bool LibraryView::reveal(const QString &uri)
{
    const auto &lib = m_music->library();
    const auto it = std::find_if(lib.begin(), lib.end(), [&uri](const LibraryItem &i) { return i.uri == uri; });
    if (uri.isEmpty() || it == lib.end())
        return false;
    const LibraryItem item = *it;
    if (!passes(item)) {
        setFilter(Filter::All);
        setPlatform(Platform::All);
    }
    const QStringList path = pathTo(item.folder);
    if (path != m_path) {
        // straight to its folder: the way back still goes up level by level
        m_path = path;
        m_pathOffsets = QList<int>(path.size(), 0);
        m_scroll = {};
        m_slideAnim.stop();
        m_slideT = 1.0;
        emit pageChanged();
    }
    if (m_detailOpen) {
        if (item.kind != LibraryItem::Artist) {
            if (m_detailUri != uri)
                openDetail(item, rowOf(folder(), uri)); // the list is covered: just switch what the popup shows
            return true;
        }
        closeDetail();
    }
    const int top = rowOf(folder(), uri) * kRowH;
    const int listH = int(lh());
    int target = m_scroll.offset;
    if (top < m_scroll.offset || top + kRowH > m_scroll.offset + listH)
        target = std::clamp(top - (listH - kRowH) / 2, 0, maxScroll());
    m_revealUri = uri;
    m_scrollAnim.stop();
    m_scrollAnim.setStartValue(m_scroll.offset);
    m_scrollAnim.setEndValue(target);
    m_scrollAnim.start();
    return true;
}

void LibraryView::openExternal(const LibraryItem &item)
{
    if (m_detailOpen && m_detailUri == item.uri)
        return;
    openDetail(item, rowOf(folder(), item.uri)); // no row: anchored at the top of the list
    m_detailExternal = true;
}

LibraryView::Hover LibraryView::hitTest(const QPoint &pos) const
{
    if (!setupTiles().isEmpty() || m_detail || m_slideT < 1.0 || !logicalRect().contains(pos))
        return {};
    Hover h;
    const int row = (pos.y() + m_scroll.offset) / kRowH;
    if (row < 0 || row >= items(folder()).size())
        return {};
    h.row = row;
    h.part = partAt(rowRect(row, m_scroll.offset), pos);
    return h;
}

void LibraryView::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    prepare(p);

    if (!setupTiles().isEmpty() || (m_path.isEmpty() && items({}).isEmpty())) {
        paintPlaceholder(p);
        return;
    }

    if (!m_detail || m_detailT < 1.0) {
        p.save();
        p.setOpacity(std::max(0.0, 1.0 - 2.0 * m_detailT));
        if (m_slideT < 1.0) {
            // the new page comes in from the right going in, from the left going back
            const qreal w = lw();
            const qreal dir = m_slideForward ? 1.0 : -1.0;
            paintPage(p, m_slideFrom, m_slideFromOffset, -dir * w * m_slideT, false);
            paintPage(p, folder(), m_scroll.offset, dir * w * (1.0 - m_slideT), false);
        } else {
            paintPage(p, folder(), m_scroll.offset, 0, true);
        }
        p.restore();
    }
    if (m_detail || m_slideT < 1.0)
        return;

    const int contentH = int(items(folder()).size()) * kRowH;
    paintEdgeFades(p, logicalRect(), m_scroll.offset, maxScroll());
    if (m_hover.row >= 0 || m_scroll.dragged)
        paintScrollbar(p, QRectF(logicalRect()).adjusted(0, 0, -1, 0), contentH, m_scroll.offset, maxScroll());
}

void LibraryView::paintPage(QPainter &p, const QString &folder, int offset, qreal dx, bool interactive)
{
    const QList<LibraryItem> shown = items(folder);
    p.save();
    p.setClipRect(logicalRect());
    p.translate(dx, 0);
    if (shown.isEmpty() && isArtist(folder)) {
        const Albums state = m_artistState.value(folder, Albums::Loading);
        QFont f = font();
        f.setPixelSize(12);
        p.setFont(f);
        p.setPen(th().subText);
        p.drawText(logicalRect(), Qt::AlignCenter,
                   state == Albums::Loading  ? tr("Завантажую альбоми…")
                   : state == Albums::Failed ? tr("Не вдалося завантажити альбоми")
                                             : tr("Тут порожньо"));
        p.restore();
        return;
    }
    const int listH = int(lh());
    const int first = offset / kRowH;
    const int last = std::min(int(shown.size()) - 1, (offset + listH) / kRowH);
    for (int pos = std::max(0, first); pos <= last; ++pos) {
        const LibraryItem &item = shown.at(pos);
        if (m_detail && item.uri == m_detailUri)
            continue;
        RowState state;
        state.hovered = interactive && m_hover.row == pos && !m_scroll.dragged;
        state.hoverPart = state.hovered ? m_hover.part : RowPart::None;
        state.active = item.kind == LibraryItem::Folder ? contains(item.uri, m_music->activeUri())
                                                        : item.uri == m_music->activeUri();
        state.playing = m_playing;
        paintRow(p, font(), rowRect(pos, offset), item, m_covers->get(item.imageUrl), state);
    }
    p.restore();
}

QList<MediaSource> LibraryView::setupTiles() const
{
    if (!m_music->isConnected())
        return { MediaSource::Spotify, MediaSource::YouTubeMusic };
    if (m_platform == Platform::Spotify && !m_music->isConnected(MediaSource::Spotify))
        return { MediaSource::Spotify };
    if (m_platform == Platform::YouTubeMusic && !m_music->isConnected(MediaSource::YouTubeMusic))
        return { MediaSource::YouTubeMusic };
    return {};
}

namespace {
constexpr int kTileTop = 28;
constexpr int kTileH = 76;
constexpr int kTileGap = 10;
constexpr int kTileMaxW = 150;
}

QRect LibraryView::tileRect(int index, int count) const
{
    const int area = int(lw());
    const int w = std::min(kTileMaxW, (area - (count - 1) * kTileGap) / std::max(1, count));
    const int left = (area - count * w - (count - 1) * kTileGap) / 2;
    return QRect(left + index * (w + kTileGap), kTileTop, w, kTileH);
}

int LibraryView::tileAt(const QPoint &pos) const
{
    const QList<MediaSource> tiles = setupTiles();
    for (int i = 0; i < tiles.size(); ++i) {
        if (tileRect(i, int(tiles.size())).contains(pos))
            return i;
    }
    return -1;
}

void LibraryView::paintTiles(QPainter &p, const QList<MediaSource> &tiles)
{
    const QRect area = logicalRect();
    QFont f = font();
    f.setPixelSize(13);
    f.setBold(true);
    p.setFont(f);
    p.setPen(th().text);
    p.drawText(QRect(0, 2, area.width(), 22), Qt::AlignCenter,
               tiles.size() > 1 ? tr("Підключи свою музику") : tr("Цей сервіс ще не підключено"));

    for (int i = 0; i < tiles.size(); ++i) {
        const QRect r = tileRect(i, int(tiles.size()));
        const bool hovered = i == m_hoverTile;
        p.setPen(QPen(hovered ? th().accent : th().line, 1));
        p.setBrush(th().hover);
        p.drawRoundedRect(QRectF(r).adjusted(0.5, 0.5, -0.5, -0.5), 10, 10);
        paintServiceMark(p, QRectF(r.center().x() - 16, r.top() + 10, 32, 32), tiles.at(i));
        f.setPixelSize(12);
        p.setFont(f);
        p.setPen(th().text);
        p.drawText(QRect(r.left(), r.top() + 46, r.width(), 22), Qt::AlignCenter,
                   tiles.at(i) == MediaSource::Spotify ? QStringLiteral("Spotify") : QStringLiteral("YouTube Music"));
    }

    f.setPixelSize(11);
    f.setBold(false);
    p.setFont(f);
    p.setPen(th().subText);
    p.drawText(QRect(0, kTileTop + kTileH + 4, area.width(), 20), Qt::AlignCenter,
               tr("Натисни, щоб увійти й побачити свою бібліотеку"));
}

void LibraryView::paintPlaceholder(QPainter &p)
{
    const QList<MediaSource> tiles = setupTiles();
    if (!tiles.isEmpty()) {
        paintTiles(p, tiles);
        return;
    }
    QString head;
    QString hint;
    if (m_music->isLoading())
        head = tr("Завантажую бібліотеку…");
    else if (m_music->library().isEmpty())
        head = tr("Бібліотека порожня");
    else
        head = tr("Тут порожньо"); // a filter leaves nothing
    const QRect area = logicalRect();
    QFont f = font();
    f.setPixelSize(13);
    f.setBold(true);
    p.setFont(f);
    p.setPen(th().text);
    p.drawText(area.adjusted(0, 0, 0, -18), Qt::AlignCenter, head);
    f.setPixelSize(11);
    f.setBold(false);
    p.setFont(f);
    p.setPen(th().subText);
    p.drawText(area.adjusted(0, 22, 0, 0), Qt::AlignCenter, hint);
}

void LibraryView::wheelEvent(QWheelEvent *event)
{
    if (m_detail) {
        event->ignore();
        return;
    }
    m_scroll.wheel(event, kRowH, maxScroll());
    m_hover = hitTest(logical(event->position()));
    update();
    event->accept();
}

void LibraryView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::LeftButton)
        m_scroll.press(logical(event->position()).y());
}

void LibraryView::mouseMoveEvent(QMouseEvent *event)
{
    const QPoint pos = logical(event->position());
    if (!m_detail && m_slideT >= 1.0 && m_scroll.drag(pos.y(), maxScroll())) {
        update();
        return;
    }

    const Hover hover = hitTest(pos);
    const int tile = tileAt(pos);
    setCursor(hover.row >= 0 || tile >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
    if (tile != m_hoverTile) {
        m_hoverTile = tile;
        update();
    }
    if (hover.row != m_hover.row || hover.part != m_hover.part) {
        const LibraryItem::Kind kind = hover.row >= 0 ? items(folder()).at(hover.row).kind : LibraryItem::Album;
        if (hover.part == RowPart::Nfc && kind != LibraryItem::Folder && kind != LibraryItem::Artist)
            QToolTip::showText(event->globalPosition().toPoint(), nfcTooltip(), this);
        else if (m_hover.part == RowPart::Nfc)
            QToolTip::hideText();
        m_hover = hover;
        update();
    }
}

void LibraryView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton || !m_scroll.pressed)
        return;
    if (m_scroll.release()) {
        update();
        return;
    }
    const QList<MediaSource> tiles = setupTiles();
    if (!tiles.isEmpty()) {
        const int tile = tileAt(logical(event->position()));
        if (tile < 0)
            return;
        if (tiles.at(tile) == MediaSource::Spotify)
            runSpotifySetup(m_music->spotify(), window());
        else
            runYouTubeSetup(m_music->youtubeMusic(), window());
        return;
    }

    const Hover hit = hitTest(logical(event->position()));
    if (hit.row < 0)
        return;
    const LibraryItem item = items(folder()).at(hit.row);
    if (item.kind == LibraryItem::Folder) {
        openFolder(item.uri);
        return;
    }
    switch (hit.part) {
    case RowPart::Art:
        if (item.uri == m_music->activeUri())
            emit togglePlayRequested();
        else
            m_music->play(item.uri);
        break;
    case RowPart::Nfc:
        if (item.kind == LibraryItem::Artist)
            openArtist(item.uri); // its arrow
        else
            emit writeRecordRequested(item);
        break;
    case RowPart::Text:
        activate(item, hit.row);
        break;
    case RowPart::None:
        break;
    }
}

void LibraryView::leaveEvent(QEvent *event)
{
    QWidget::leaveEvent(event);
    m_hover = {};
    m_hoverTile = -1;
    update();
}
