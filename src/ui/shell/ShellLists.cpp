#include "include/ui/shell/ShellLists.h"

#include <QCoreApplication>
#include <QDate>
#include <QDateTime>
#include <QDesktopServices>
#include <QFrame>
#include <QHBoxLayout>
#include <QHash>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <climits>

#include "include/configs/sub/GroupUpdater.hpp"
#include "include/database/GroupsRepo.h"
#include "include/database/ProfilesRepo.h"
#include "include/engine/EngineHost.h"
#include "include/engine/services/GroupService.h"
#include "include/engine/services/ProfileService.h"
#include "include/engine/tests/TestRunner.h"
#include "include/global/Brand.hpp"
#include "include/global/Configs.hpp"
#include "include/global/Utils.hpp"
#include "include/ui/shell/ShellController.h"
#include "include/ui/shell/ShellDialogs.h"
#include "include/ui/mainwindow.h"
#include "include/ui/shell/ShellWidgets.h"
#include "include/ui/utils/GuiUtils.hpp"

namespace {
    constexpr int kRoleId = Qt::UserRole + 1;
    constexpr int kRoleHeader = Qt::UserRole + 2;
    constexpr int kRoleSubtitle = Qt::UserRole + 3;
    constexpr int kRoleRight = Qt::UserRole + 4;
    constexpr int kRoleRightColor = Qt::UserRole + 5;
    constexpr int kRoleBadge = Qt::UserRole + 6;
    constexpr int kRoleBadgeColor = Qt::UserRole + 7;
    constexpr int kRoleCurrent = Qt::UserRole + 8;
    constexpr int kRoleActions = Qt::UserRole + 9;
    constexpr int kRoleCountry = Qt::UserRole + 10;
    constexpr int kRoleGlyph = Qt::UserRole + 11;
    constexpr int kRoleLatency = Qt::UserRole + 12;
    constexpr int kRoleHeaderNote = Qt::UserRole + 13;

    constexpr int kHeaderHeight = 38;
    constexpr int kItemHeight = 58;
    constexpr int kActionSize = 28;
    constexpr int kRadioSize = 18;
    constexpr int kSideInset = 14;
    constexpr qreal kCardRadius = 16.0;

    QColor shellListAlpha(QColor color, qreal alpha) {
        color.setAlphaF(float(alpha));
        return color;
    }

    // A rounded rectangle with only some corners rounded.
    QPainterPath shellCardShape(const QRectF &rect, bool roundTop, bool roundBottom, qreal radius) {
        QPainterPath path;
        const qreal top = roundTop ? radius : 0.0;
        const qreal bottom = roundBottom ? radius : 0.0;
        path.moveTo(rect.left(), rect.top() + top);
        if (top > 0) path.quadTo(rect.topLeft(), QPointF(rect.left() + top, rect.top()));
        path.lineTo(rect.right() - top, rect.top());
        if (top > 0) path.quadTo(rect.topRight(), QPointF(rect.right(), rect.top() + top));
        path.lineTo(rect.right(), rect.bottom() - bottom);
        if (bottom > 0) path.quadTo(rect.bottomRight(), QPointF(rect.right() - bottom, rect.bottom()));
        path.lineTo(rect.left() + bottom, rect.bottom());
        if (bottom > 0) path.quadTo(rect.bottomLeft(), QPointF(rect.left(), rect.bottom() - bottom));
        path.closeSubpath();
        return path;
    }

    class ShellItemDelegate : public QStyledItemDelegate {
    public:
        explicit ShellItemDelegate(ShellItemList *list) : QStyledItemDelegate(list), m_list(list) {}

        QSize sizeHint(const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            return {option.rect.width(), index.data(kRoleHeader).toBool() ? kHeaderHeight : kItemHeight};
        }

        void paint(QPainter *painter, const QStyleOptionViewItem &option, const QModelIndex &index) const override {
            const ShellPalette &p = m_list->shellPalette();
            painter->save();
            painter->setRenderHint(QPainter::Antialiasing);
            const QRect r = option.rect;
            const QFont base = m_list->font();
            if (index.data(kRoleHeader).toBool()) {
                paintHeader(painter, r, index, p, base);
            } else {
                paintItem(painter, r, index, p, base);
            }
            painter->restore();
        }

    private:
        // The neighbour shown above or below (-1 / +1), skipping filtered rows: an item, a header, or none.
        enum class Neighbour { None, Header, Item };

        Neighbour neighbour(int row, int step) const {
            for (int i = row + step; i >= 0 && i < m_list->count(); i += step) {
                if (m_list->isRowHidden(i)) continue;
                return m_list->item(i)->data(kRoleHeader).toBool() ? Neighbour::Header : Neighbour::Item;
            }
            return Neighbour::None;
        }

        void paintHeader(QPainter *painter, const QRect &r, const QModelIndex &index, const ShellPalette &p, const QFont &base) const {
            QFont font = base;
            font.setPixelSize(13);
            font.setBold(true);
            const QRect textRect = r.adjusted(6, 0, -6, -8);
            qreal right = textRect.right();
            const int actions = index.data(kRoleActions).toInt();
            for (const auto action : {ShellListRow::RefreshAction, ShellListRow::DeleteGroupAction}) {
                if ((actions & action) == 0) continue;
                const QRect button = ShellItemList::actionRect(r, action, actions);
                ShellDrawGlyph(painter, action == ShellListRow::RefreshAction ? ShellGlyph::Refresh : ShellGlyph::Delete,
                               QRectF(button).adjusted(6, 6, -6, -6), p.textSecondary);
                right = qMin<qreal>(right, button.left() - 4);
            }
            const QString note = index.data(kRoleHeaderNote).toString();
            if (!note.isEmpty()) {
                QFont noteFont = base;
                noteFont.setPixelSize(12);
                painter->setFont(noteFont);
                painter->setPen(p.textSecondary);
                const QFontMetrics metrics(noteFont);
                const int width = metrics.horizontalAdvance(note);
                painter->drawText(QRectF(right - width, textRect.top(), width, textRect.height()), Qt::AlignRight | Qt::AlignBottom, note);
                right -= width + 12;
            }
            painter->setFont(font);
            painter->setPen(p.text);
            const int width = qMax(20, int(right) - textRect.left());
            painter->drawText(QRect(textRect.left(), textRect.top(), width, textRect.height()), Qt::AlignLeft | Qt::AlignBottom,
                              QFontMetrics(font).elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, width));
        }

        void paintItem(QPainter *painter, const QRect &r, const QModelIndex &index, const ShellPalette &p, const QFont &base) const {
            const bool hovered = m_list->hoveredRow() == index.row();
            const bool current = index.data(kRoleCurrent).toBool();
            const Neighbour above = neighbour(index.row(), -1);
            const Neighbour below = neighbour(index.row(), +1);
            const QRectF card = QRectF(r).adjusted(1, 0, -1, 0);

            // The group's card: its first row rounds the top, its last the bottom; rows between are split by a line.
            const QPainterPath shape = shellCardShape(card, above != Neighbour::Item, below != Neighbour::Item, kCardRadius);
            painter->setPen(Qt::NoPen);
            painter->setBrush(p.glass);
            painter->drawPath(shape);
            if (hovered) {
                painter->setBrush(shellListAlpha(p.glassStrong, p.glassStrong.alphaF() * 0.8));
                painter->drawPath(shape);
            }
            if (above == Neighbour::Item) {
                QColor line = p.textSecondary;
                line.setAlpha(p.dark ? 60 : 40);
                painter->setPen(QPen(line, 1));
                painter->drawLine(QPointF(card.left() + kSideInset, card.top() + 0.5), QPointF(card.right() - kSideInset, card.top() + 0.5));
                painter->setPen(Qt::NoPen);
            }

            // Flag (or glyph).
            const QRectF circle(card.left() + kSideInset, card.center().y() - 16, 32, 32);
            const QString country = index.data(kRoleCountry).toString();
            if (country.isEmpty() || !ShellDrawCountryFlag(painter, country, circle)) {
                ShellDrawGlyph(painter, static_cast<ShellGlyph>(index.data(kRoleGlyph).toInt()), circle.adjusted(5, 5, -5, -5), p.textSecondary);
            }

            // Right side: radio, edit, delete on hover, ping with bars, badge.
            const int actions = index.data(kRoleActions).toInt();
            const QRectF radio = ShellItemList::actionRect(r, static_cast<ShellListRow::Action>(0), actions);
            painter->setPen(Qt::NoPen);
            if (current) {
                painter->setBrush(p.accent);
                painter->drawEllipse(radio);
                painter->setBrush(Qt::white);
                painter->drawEllipse(radio.center(), 3.6, 3.6);
            } else {
                painter->setPen(QPen(hovered ? p.accent : shellListAlpha(p.textSecondary, 0.45), 1.6));
                painter->setBrush(Qt::NoBrush);
                painter->drawEllipse(radio.adjusted(1, 1, -1, -1));
                painter->setPen(Qt::NoPen);
            }
            qreal right = radio.left() - 10;
            for (const auto action : {ShellListRow::EditAction, ShellListRow::DeleteAction}) {
                if ((actions & action) == 0) continue;
                const bool shown = action == ShellListRow::EditAction || hovered;
                const QRectF button = ShellItemList::actionRect(r, action, actions);
                if (shown) {
                    ShellDrawGlyph(painter, action == ShellListRow::DeleteAction ? ShellGlyph::Delete : ShellGlyph::Edit, button.adjusted(6, 6, -6, -6),
                                   action == ShellListRow::DeleteAction ? p.error : p.textSecondary);
                }
                right = qMin(right, button.left() - 6);
            }
            const int latency = index.data(kRoleLatency).toInt();
            if (latency > 0) {
                const QRectF bars(right - 16, card.center().y() - 6, 16, 12);
                ShellDrawSignalBars(painter, bars, latency, p);
                right = bars.left() - 6;
            }
            const QString value = index.data(kRoleRight).toString();
            if (!value.isEmpty()) {
                QFont font = base;
                font.setPixelSize(12);
                font.setBold(true);
                const QFontMetrics metrics(font);
                const int width = metrics.horizontalAdvance(value);
                painter->setFont(font);
                const QColor color = index.data(kRoleRightColor).value<QColor>();
                painter->setPen(color.isValid() ? color : p.text);
                painter->drawText(QRectF(right - width, card.top(), width, card.height()), Qt::AlignRight | Qt::AlignVCenter, value);
                right -= width + 12;
            }
            const QString badge = index.data(kRoleBadge).toString();
            if (!badge.isEmpty()) {
                QFont font = base;
                font.setPixelSize(11);
                font.setBold(true);
                const QFontMetrics metrics(font);
                const qreal width = metrics.horizontalAdvance(badge) + 14;
                const QRectF pill(right - width, card.center().y() - 10, width, 20);
                QColor color = index.data(kRoleBadgeColor).value<QColor>();
                if (!color.isValid()) color = p.accent;
                painter->setPen(Qt::NoPen);
                painter->setBrush(shellListAlpha(color, p.dark ? 0.24 : 0.14));
                painter->drawRoundedRect(pill, 10, 10);
                painter->setFont(font);
                painter->setPen(color);
                painter->drawText(pill, Qt::AlignCenter, badge);
                right = pill.left() - 8;
            }

            // Title and subtitle.
            const qreal left = circle.right() + 12;
            const qreal width = qMax<qreal>(20, right - left);
            QFont titleFont = base;
            titleFont.setPixelSize(14);
            titleFont.setBold(true);
            QFont subtitleFont = base;
            subtitleFont.setPixelSize(12);
            const QFontMetrics titleMetrics(titleFont);
            const QFontMetrics subtitleMetrics(subtitleFont);
            const QString subtitle = index.data(kRoleSubtitle).toString();
            const qreal block = titleMetrics.height() + (subtitle.isEmpty() ? 0 : subtitleMetrics.height() + 1);
            const qreal top = card.center().y() - block / 2.0;
            painter->setFont(titleFont);
            painter->setPen(p.text);
            painter->drawText(QRectF(left, top, width, titleMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                              titleMetrics.elidedText(index.data(Qt::DisplayRole).toString(), Qt::ElideRight, int(width)));
            if (!subtitle.isEmpty()) {
                painter->setFont(subtitleFont);
                painter->setPen(p.textSecondary);
                painter->drawText(QRectF(left, top + titleMetrics.height() + 1, width, subtitleMetrics.height()), Qt::AlignLeft | Qt::AlignVCenter,
                                  subtitleMetrics.elidedText(subtitle, Qt::ElideRight, int(width)));
            }
        }

        ShellItemList *m_list;
    };

    // Working results first by latency, then connect-only tunnels, then untested, then failed.
    int shellLatencyRank(const std::shared_ptr<Configs::Profile> &profile) {
        if (profile->latency > 0) return profile->latency;
        if (profile->latency == Configs::kLatencyConnectOnly) return INT_MAX - 2;
        if (!profile->HasLatencyResult()) return INT_MAX - 1;
        return INT_MAX;
    }

    // role: "primary" (the main action) or "pill" (secondary).
    QPushButton *shellListButton(const QString &text, ShellGlyph glyph, const ShellPalette &palette, QWidget *parent, bool accent = false) {
        auto *button = new QPushButton(text, parent);
        ShellNoFocus(button);
        button->setCursor(Qt::PointingHandCursor);
        ShellSetRole(button, accent ? "primary" : "pill");
        button->setIcon(ShellGlyphIcon(glyph, accent ? palette.primaryButtonText : palette.text, accent ? palette.primaryButtonText : palette.text, 16));
        button->setIconSize(QSize(16, 16));
        return button;
    }

    QLabel *shellListTitle(const QString &text, QWidget *parent) {
        auto *title = new QLabel(text, parent);
        ShellSetFontPx(title, 24, true);
        return title;
    }

    QWidget *shellListEmpty(const QString &text, QPushButton *action, QWidget *parent) {
        auto *empty = new QWidget(parent);
        auto *layout = new QVBoxLayout(empty);
        layout->setContentsMargins(20, 30, 20, 30);
        layout->setSpacing(14);
        layout->addStretch(1);
        auto *label = new QLabel(text, empty);
        label->setWordWrap(true);
        label->setAlignment(Qt::AlignCenter);
        ShellSetRole(label, "secondary");
        ShellSetFontPx(label, 13);
        layout->addWidget(label);
        auto *row = new QHBoxLayout;
        row->addStretch(1);
        action->setParent(empty);
        row->addWidget(action);
        row->addStretch(1);
        layout->addLayout(row);
        layout->addStretch(2);
        return empty;
    }

    // "updated today at 09:12"
    QString shellUpdatedText(qint64 secondsSinceEpoch) {
        if (secondsSinceEpoch <= 0) return {};
        const QDateTime when = QDateTime::fromSecsSinceEpoch(secondsSinceEpoch);
        const QString time = when.toString(QStringLiteral("HH:mm"));
        const QDate today = QDate::currentDate();
        if (when.date() == today) return QCoreApplication::translate("ShellServerBrowser", "updated today at %1").arg(time);
        if (when.date() == today.addDays(-1)) return QCoreApplication::translate("ShellServerBrowser", "updated yesterday at %1").arg(time);
        return QCoreApplication::translate("ShellServerBrowser", "updated %1").arg(when.toString(QStringLiteral("dd.MM.yyyy HH:mm")));
    }

    // The Node Proxy offer under the proxy list: the mark, two lines and "Buy".
    QFrame *shellShopCard(const QString &place, QWidget *parent) {
        auto *card = new QFrame(parent);
        ShellSetRole(card, "card");
        auto *row = new QHBoxLayout(card);
        row->setContentsMargins(16, 12, 14, 12);
        row->setSpacing(12);
        auto *mark = new QLabel(card);
        const QPixmap pixmap(QStringLiteral(":/brand/mark-gradient@3x.png"));
        if (!pixmap.isNull()) {
            QPixmap scaled = pixmap.scaledToHeight(48, Qt::SmoothTransformation);
            scaled.setDevicePixelRatio(2.0);
            mark->setPixmap(scaled);
        }
        auto *texts = new QVBoxLayout;
        texts->setSpacing(1);
        auto *title = new QLabel(QCoreApplication::translate("ShellProxyBrowser", "Need a reliable proxy?"), card);
        ShellSetFontPx(title, 14, true);
        auto *sub = new QLabel(QCoreApplication::translate("ShellProxyBrowser", "Residential, ISP and IPv4"), card);
        ShellSetRole(sub, "secondary");
        ShellSetFontPx(sub, 12);
        texts->addWidget(title);
        texts->addWidget(sub);
        auto *buy = new QPushButton(QCoreApplication::translate("ShellProxyBrowser", "Buy  ↗"), card);
        ShellSetRole(buy, "pill");
        ShellNoFocus(buy);
        buy->setCursor(Qt::PointingHandCursor);
        QObject::connect(buy, &QPushButton::clicked, card, [place] { QDesktopServices::openUrl(QUrl(Brand::proxyShopUrl(place))); });
        row->addWidget(mark);
        row->addLayout(texts, 1);
        row->addWidget(buy);
        return card;
    }
} // namespace

// ---------------------------------------------------------------------------------------------------------------------
// ShellItemList

ShellItemList::ShellItemList(QWidget *parent) : QListWidget(parent), m_palette(ShellPalette::current()) {
    setFrameShape(QFrame::NoFrame);
    setSelectionMode(QAbstractItemView::NoSelection);
    setMouseTracking(true);
    setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFocusPolicy(Qt::NoFocus);
    setItemDelegate(new ShellItemDelegate(this));
    ShellSetRole(this, "list");
    viewport()->setCursor(Qt::PointingHandCursor);
}

void ShellItemList::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    viewport()->update();
}

void ShellItemList::setFitContent(bool fit) {
    m_fitContent = fit;
    // Shrinks (and scrolls) when the page is short, never grows past its rows.
    setSizePolicy(QSizePolicy::Expanding, fit ? QSizePolicy::Maximum : QSizePolicy::Expanding);
    updateGeometry();
}

QSize ShellItemList::sizeHint() const {
    if (!m_fitContent) return QListWidget::sizeHint();
    int height = 2;
    for (int i = 0; i < count(); ++i) {
        if (isRowHidden(i)) continue;
        height += item(i)->data(kRoleHeader).toBool() ? kHeaderHeight : kItemHeight;
    }
    return {QListWidget::sizeHint().width(), height};
}

void ShellItemList::setRows(const QList<ShellListRow> &rows) {
    const int scroll = verticalScrollBar()->value();
    clear();
    for (const auto &row : rows) {
        auto *item = new QListWidgetItem(row.title, this);
        item->setData(kRoleId, row.id);
        item->setData(kRoleHeader, row.header);
        item->setData(kRoleSubtitle, row.subtitle);
        item->setData(kRoleRight, row.right);
        item->setData(kRoleRightColor, row.rightColor);
        item->setData(kRoleBadge, row.badge);
        item->setData(kRoleBadgeColor, row.badgeColor);
        item->setData(kRoleCurrent, row.current);
        item->setData(kRoleActions, row.actions);
        item->setData(kRoleCountry, row.country);
        item->setData(kRoleGlyph, static_cast<int>(row.glyph));
        item->setData(kRoleLatency, row.latency);
        item->setData(kRoleHeaderNote, row.headerNote);
        item->setFlags(row.header ? Qt::NoItemFlags : Qt::ItemIsEnabled);
    }
    setFilter(m_filter);
    verticalScrollBar()->setValue(scroll);
}

void ShellItemList::setFilter(const QString &text) {
    m_filter = text.trimmed();
    QListWidgetItem *header = nullptr;
    bool headerHasItems = false;
    const auto closeHeader = [&header, &headerHasItems] {
        if (header != nullptr) header->setHidden(!headerHasItems);
    };
    for (int i = 0; i < count(); ++i) {
        auto *it = item(i);
        if (it->data(kRoleHeader).toBool()) {
            closeHeader();
            header = it;
            headerHasItems = false;
            continue;
        }
        const bool match = m_filter.isEmpty() || it->text().contains(m_filter, Qt::CaseInsensitive) ||
                           it->data(kRoleSubtitle).toString().contains(m_filter, Qt::CaseInsensitive);
        it->setHidden(!match);
        headerHasItems = headerHasItems || match;
    }
    closeHeader();
    if (m_fitContent) updateGeometry();
    viewport()->update();
}

int ShellItemList::visibleItemCount() const {
    int visible = 0;
    for (int i = 0; i < count(); ++i) {
        if (!item(i)->isHidden() && !item(i)->data(kRoleHeader).toBool()) ++visible;
    }
    return visible;
}

QRect ShellItemList::actionRect(const QRect &itemRect, ShellListRow::Action action, int actions) {
    const int top = itemRect.center().y() - kActionSize / 2;
    // A header's buttons sit on its text line, from the right: refresh, delete.
    if (action == ShellListRow::RefreshAction || action == ShellListRow::DeleteGroupAction) {
        int x = itemRect.right() - 6 - kActionSize;
        if (action == ShellListRow::DeleteGroupAction && (actions & ShellListRow::RefreshAction) != 0) x -= kActionSize + 2;
        return {x, itemRect.bottom() - 8 - kActionSize + 6, kActionSize, kActionSize};
    }
    // From the right: the radio mark, edit, delete.
    const int radioLeft = itemRect.right() - kSideInset - kRadioSize;
    if (action == ShellListRow::NoActions) return {radioLeft, itemRect.center().y() - kRadioSize / 2, kRadioSize, kRadioSize};
    int x = radioLeft - 10;
    if (action == ShellListRow::EditAction) return {x - kActionSize, top, kActionSize, kActionSize};
    if ((actions & ShellListRow::EditAction) != 0) x -= kActionSize + 2;
    return {x - kActionSize, top, kActionSize, kActionSize};
}

void ShellItemList::mouseMoveEvent(QMouseEvent *event) {
    const QModelIndex index = indexAt(event->position().toPoint());
    const int row = index.isValid() && !index.data(kRoleHeader).toBool() ? index.row() : -1;
    if (row != m_hovered) {
        m_hovered = row;
        viewport()->update();
    }
    QListWidget::mouseMoveEvent(event);
}

void ShellItemList::mousePressEvent(QMouseEvent *event) {
    QListWidget::mousePressEvent(event);
}

void ShellItemList::mouseReleaseEvent(QMouseEvent *event) {
    QListWidget::mouseReleaseEvent(event);
    if (event->button() != Qt::LeftButton) return;
    const QPoint pos = event->position().toPoint();
    const QModelIndex index = indexAt(pos);
    if (!index.isValid()) return;
    const int id = index.data(kRoleId).toInt();
    const int actions = index.data(kRoleActions).toInt();
    const QRect rect = visualRect(index);
    if (index.data(kRoleHeader).toBool()) {
        for (const auto action : {ShellListRow::RefreshAction, ShellListRow::DeleteGroupAction}) {
            if ((actions & action) != 0 && actionRect(rect, action, actions).contains(pos)) {
                emit actionTriggered(id, action);
                return;
            }
        }
        return;
    }
    for (const auto action : {ShellListRow::EditAction, ShellListRow::DeleteAction}) {
        if ((actions & action) != 0 && actionRect(rect, action, actions).contains(pos)) {
            emit actionTriggered(id, action);
            return;
        }
    }
    emit chosen(id);
}

void ShellItemList::leaveEvent(QEvent *event) {
    if (m_hovered >= 0) {
        m_hovered = -1;
        viewport()->update();
    }
    QListWidget::leaveEvent(event);
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellServerBrowser

ShellServerBrowser::ShellServerBrowser(ShellController *controller, bool picker, QWidget *parent, const QString &title)
    : QWidget(parent), m_controller(controller), m_picker(picker), m_palette(ShellPalette::current()) {
    setObjectName(QStringLiteral("ShellPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    m_search = new QLineEdit(this);
    m_search->setPlaceholderText(tr("Search by name or country"));
    m_search->setClearButtonEnabled(true);
    m_search->addAction(ShellGlyphIcon(ShellGlyph::Search, m_palette.textSecondary, m_palette.textSecondary, 16), QLineEdit::LeadingPosition);
    connect(m_search, &QLineEdit::textChanged, this, [this](const QString &text) { m_list->setFilter(text); });

    m_test = shellListButton(tr("Ping"), ShellGlyph::Refresh, m_palette, this);
    connect(m_test, &QPushButton::clicked, this, &ShellServerBrowser::testAll);
    m_add = shellListButton(tr("Add"), ShellGlyph::Plus, m_palette, this, true);
    connect(m_add, &QPushButton::clicked, this, &ShellServerBrowser::addServers);

    if (picker) {
        layout->addWidget(m_search);
        auto *buttons = new QHBoxLayout;
        buttons->setSpacing(8);
        buttons->addWidget(m_test);
        buttons->addStretch(1);
        buttons->addWidget(m_add);
        layout->addLayout(buttons);
    } else {
        // Title, search, ping, add in one row.
        auto *row = new QHBoxLayout;
        row->setSpacing(8);
        if (!title.isEmpty()) row->addWidget(shellListTitle(title, this));
        row->addStretch(1);
        m_search->setFixedWidth(250);
        row->addWidget(m_search);
        row->addWidget(m_test);
        row->addWidget(m_add);
        layout->addLayout(row);
        layout->addSpacing(4);
    }

    m_list = new ShellItemList(this);
    m_list->setFitContent(!picker);
    connect(m_list, &ShellItemList::chosen, this, [this](int id) {
        if (m_pickMode) {
            if (m_pickExcluded.contains(id)) return;
            m_pickCurrent = id;
            reload();
            emit serverChosen(id);
            return;
        }
        m_controller->setSelectedVpn(id);
        reload();
        emit serverChosen(id);
    });
    connect(m_list, &ShellItemList::actionTriggered, this, [this](int id, int action) {
        if (action == ShellListRow::DeleteAction) {
            deleteServer(id);
        } else if (action == ShellListRow::RefreshAction) {
            updateSubscriptions();
        } else if (action == ShellListRow::DeleteGroupAction) {
            deleteSubscription(id);
        }
    });
    layout->addWidget(m_list, picker ? 1 : 0);

    auto *emptyAdd = shellListButton(tr("Add VPN"), ShellGlyph::Plus, m_palette, this, true);
    connect(emptyAdd, &QPushButton::clicked, this, &ShellServerBrowser::addServers);
    m_empty = shellListEmpty(tr("No VPN servers yet. Add the subscription link or the server key from your VPN provider."), emptyAdd, this);
    layout->addWidget(m_empty, 1);

    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    ShellSetRole(m_note, "secondary");
    ShellSetFontPx(m_note, 12);
    m_note->hide();
    layout->addWidget(m_note);
    if (!picker) layout->addStretch(1);

    connect(controller, &ShellController::listsChanged, this, &ShellServerBrowser::reload);
    connect(controller, &ShellController::stateChanged, this, &ShellServerBrowser::reload);
    reload();
}

void ShellServerBrowser::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    QList<int> ids;
    for (const auto &profile : ShellController::vpnProfiles()) ids << profile->id;
    m_controller->checkProfiles(ids);
}

void ShellServerBrowser::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    m_list->setShellPalette(palette);
    m_test->setIcon(ShellGlyphIcon(ShellGlyph::Refresh, palette.text, palette.text, 16));
    m_add->setIcon(ShellGlyphIcon(ShellGlyph::Plus, palette.primaryButtonText, palette.primaryButtonText, 16));
    reload();
}

void ShellServerBrowser::reload() {
    const auto servers = ShellController::vpnProfiles();
    m_list->setVisible(!servers.isEmpty());
    m_empty->setVisible(servers.isEmpty());
    m_search->setEnabled(!servers.isEmpty());
    m_test->setEnabled(!servers.isEmpty() && !m_testing);
    m_note->setVisible(!m_note->text().isEmpty());

    QList<int> groupOrder;
    QHash<int, QList<std::shared_ptr<Configs::Profile>>> byGroup;
    for (const auto &profile : servers) {
        if (!byGroup.contains(profile->gid)) groupOrder << profile->gid;
        byGroup[profile->gid] << profile;
    }

    const int selected = m_pickMode ? m_pickCurrent : m_controller->selectedVpn();
    QList<ShellListRow> rows;
    for (const int gid : groupOrder) {
        auto members = byGroup.value(gid);
        const bool subscription = ShellController::isSubscriptionGroup(gid);
        if (groupOrder.size() > 1 || subscription) {
            ShellListRow header;
            header.header = true;
            header.id = gid;
            header.title = ShellController::groupName(gid);
            if (subscription) {
                const auto group = Configs::dataManager->groupsRepo->GetGroup(gid);
                header.headerNote = m_updating ? tr("updating…") : shellUpdatedText(group != nullptr ? group->sub_last_update : 0);
                if (!m_updating) header.actions = ShellListRow::RefreshAction | ShellListRow::DeleteGroupAction;
            }
            rows << header;
        }
        if (m_picker) {
            std::stable_sort(members.begin(), members.end(),
                             [](const auto &a, const auto &b) { return shellLatencyRank(a) < shellLatencyRank(b); });
        }
        for (const auto &profile : members) {
            ShellListRow row;
            row.id = profile->id;
            row.title = ShellController::plainName(profile);
            row.country = profile->test_country;
            row.glyph = ShellGlyph::Shield;
            QStringList parts;
            if (const QString country = ShellController::countryName(profile->test_country); !country.isEmpty()) parts << country;
            parts << ShellController::profileDetails(profile);
            parts.removeAll(QString());
            if (m_pickMode && m_pickExcluded.contains(profile->id)) parts.prepend(tr("Already in the chain"));
            row.subtitle = parts.join(QStringLiteral(" · "));
            if (profile->latency > 0) {
                row.right = tr("%1 ms").arg(profile->latency);
                row.latency = profile->latency;
            } else if (profile->HasLatencyResult()) {
                row.right = profile->DisplayLatency();
                row.rightColor = profile->DisplayLatencyColor();
            }
            row.current = profile->id == selected;
            row.actions = subscription ? ShellListRow::NoActions : ShellListRow::DeleteAction;
            rows << row;
        }
    }
    m_list->setRows(rows);
}

void ShellServerBrowser::setPickMode(int currentId, const QSet<int> &excluded) {
    m_pickMode = true;
    m_pickCurrent = currentId;
    m_pickExcluded = excluded;
    reload();
}

void ShellServerBrowser::testAll() {
    if (m_testing) return;
    QList<int> ids;
    for (const auto &profile : ShellController::vpnProfiles()) ids << profile->id;
    if (ids.isEmpty()) return;
    m_testing = true;
    m_test->setEnabled(false);
    m_test->setText(tr("Checking…"));
    QPointer<ShellServerBrowser> self(this);
    // onFinished may run on a test thread, or at once when the runner refuses.
    Engine::host()->tests()->runUrlTests(ids, [self] {
        runOnUiThread([self] {
            if (self.isNull()) return;
            self->m_testing = false;
            self->m_test->setText(tr("Ping"));
            self->reload();
            // Then the countries still unknown (one exit IP test each).
            QList<int> all;
            for (const auto &profile : ShellController::vpnProfiles()) all << profile->id;
            self->m_controller->checkProfiles(all);
        });
    });
}

void ShellServerBrowser::updateSubscriptions() {
    if (m_updating) return;
    m_updating = true;
    m_note->clear();
    reload();
    QPointer<ShellServerBrowser> self(this);
    const auto queued = Engine::GroupService::UpdateAll([self](const QList<Subscription::UpdateOutcome> &outcomes) {
        if (self.isNull()) return;
        self->m_updating = false;
        int failed = 0;
        for (const auto &outcome : outcomes) {
            if (!outcome.ok()) ++failed;
        }
        if (failed > 0) {
            self->m_note->setText(tr("Some subscriptions could not be updated. Check the internet connection and try again."));
        } else {
            self->m_note->clear();
        }
        self->reload();
    });
    Q_UNUSED(queued)
}

void ShellServerBrowser::addServers() {
    ShellAddVpnDialog dialog(m_controller, window());
    dialog.exec();
    reload();
}

void ShellServerBrowser::deleteServer(int profileId) {
    const auto profile = Configs::dataManager->profilesRepo->GetProfile(profileId);
    if (profile == nullptr) return;
    const auto runningProfile = m_controller->running();
    const bool inUse = runningProfile != nullptr && runningProfile->id == profileId;
    QString text = tr("Delete the server \"%1\"?").arg(ShellController::plainName(profile));
    if (inUse) text += QStringLiteral("\n\n") + tr("You are connected through this server: the internet stays blocked until you connect again.");
    if (!ShellConfirm(window(), tr("Delete server"), text, tr("Delete"), true)) return;
    if (const auto refusal = Engine::ProfileService::CheckDelete({profileId})) {
        ShellAlert(window(), tr("Delete server"), refusal->message);
        return;
    }
    Engine::ProfileService::DeleteOptions options;
    options.stopRunning = true;
    if (const auto refusal = Engine::ProfileService::Delete({profileId}, nullptr, options)) {
        ShellAlert(window(), tr("Delete server"), refusal->message);
        return;
    }
    reload();
}

void ShellServerBrowser::deleteSubscription(int groupId) {
    const auto group = Configs::dataManager->groupsRepo->GetGroup(groupId);
    if (group == nullptr) return;
    int servers = 0;
    for (const auto &profile : ShellController::vpnProfiles()) {
        if (profile->gid == groupId) ++servers;
    }
    const auto runningProfile = m_controller->running();
    const bool inUse = runningProfile != nullptr && runningProfile->gid == groupId;
    QString text = tr("Delete the subscription \"%1\" and its servers (%2)? You can add it again with its link.")
                       .arg(ShellController::groupName(groupId))
                       .arg(servers);
    if (inUse) text += QStringLiteral("\n\n") + tr("You are connected through this subscription: the internet stays blocked until you connect again.");
    if (!ShellConfirm(window(), tr("Delete subscription"), text, tr("Delete"), true)) return;
    // Checked before the stop, so a refused delete leaves the connection alone.
    auto refusal = Engine::GroupService::CheckDelete(groupId);
    if (refusal && refusal->code == QLatin1String("last_group")) {
        // The app keeps at least one group: an empty one takes the subscription's place.
        Engine::GroupService::NewGroup spec;
        spec.name = QStringLiteral("Default");
        int added = -1;
        if (!Engine::GroupService::Add(spec, &added)) refusal = Engine::GroupService::CheckDelete(groupId);
    }
    if (refusal) {
        ShellAlert(window(), tr("Delete subscription"), GroupDeleteRefusalText(*refusal));
        return;
    }
    if (const auto running = m_controller->running(); running != nullptr && running->gid == groupId) {
        m_controller->mainWindow()->profile_stop(false, true, false);
    }
    if (const auto refusal = Engine::GroupService::Delete(groupId)) {
        ShellAlert(window(), tr("Delete subscription"), GroupDeleteRefusalText(*refusal));
        return;
    }
    reload();
}

// ---------------------------------------------------------------------------------------------------------------------
// ShellProxyBrowser

ShellProxyBrowser::ShellProxyBrowser(ShellController *controller, bool picker, QWidget *parent, const QString &title)
    : QWidget(parent), m_controller(controller), m_picker(picker), m_palette(ShellPalette::current()) {
    setObjectName(QStringLiteral("ShellPage"));
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(10);

    m_add = shellListButton(tr("Add"), ShellGlyph::Plus, m_palette, this, true);
    connect(m_add, &QPushButton::clicked, this, &ShellProxyBrowser::addProxy);
    m_checkUdp = shellListButton(tr("Check UDP"), ShellGlyph::Speed, m_palette, this);
    connect(m_checkUdp, &QPushButton::clicked, this, [this] {
        if (!m_controller->checkUdp()) m_note->setText(tr("Connect first: the check runs through your protected connection."));
        m_note->setVisible(!m_note->text().isEmpty());
    });
    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    if (!picker && !title.isEmpty()) buttons->addWidget(shellListTitle(title, this));
    buttons->addStretch(1);
    buttons->addWidget(m_checkUdp);
    buttons->addWidget(m_add);
    layout->addLayout(buttons);
    if (!picker) layout->addSpacing(4);

    m_list = new ShellItemList(this);
    m_list->setFitContent(!picker);
    connect(m_list, &ShellItemList::chosen, this, &ShellProxyBrowser::useProxy);
    connect(m_list, &ShellItemList::actionTriggered, this, [this](int id, int action) {
        if (action == ShellListRow::EditAction) {
            editProxy(id);
        } else if (action == ShellListRow::DeleteAction) {
            deleteProxy(id);
        }
    });
    layout->addWidget(m_list, picker ? 1 : 0);

    auto *emptyAdd = shellListButton(tr("Add proxy"), ShellGlyph::Plus, m_palette, this, true);
    connect(emptyAdd, &QPushButton::clicked, this, &ShellProxyBrowser::addProxy);
    m_empty = shellListEmpty(tr("No proxies yet. Add the HTTP or SOCKS5 proxy your traffic should leave through."), emptyAdd, this);
    layout->addWidget(m_empty, picker ? 1 : 0);

    m_note = new QLabel(this);
    m_note->setWordWrap(true);
    ShellSetRole(m_note, "secondary");
    ShellSetFontPx(m_note, 12);
    m_note->hide();
    layout->addWidget(m_note);

    layout->addWidget(shellShopCard(picker ? QStringLiteral("proxy-picker") : QStringLiteral("proxies"), this));
    if (!picker) layout->addStretch(1);

    connect(controller, &ShellController::listsChanged, this, &ShellProxyBrowser::reload);
    connect(controller, &ShellController::stateChanged, this, &ShellProxyBrowser::reload);
    reload();
}

void ShellProxyBrowser::showEvent(QShowEvent *event) {
    QWidget::showEvent(event);
    QList<int> ids;
    for (const auto &profile : ShellController::proxyProfiles()) ids << profile->id;
    m_controller->checkProfiles(ids, true);
}

void ShellProxyBrowser::setShellPalette(const ShellPalette &palette) {
    m_palette = palette;
    m_list->setShellPalette(palette);
    m_add->setIcon(ShellGlyphIcon(ShellGlyph::Plus, palette.primaryButtonText, palette.primaryButtonText, 16));
    m_checkUdp->setIcon(ShellGlyphIcon(ShellGlyph::Speed, palette.text, palette.text, 16));
    reload();
}

void ShellProxyBrowser::reload() {
    using Udp = ShellController::UdpSupport;
    const auto proxies = ShellController::proxyProfiles();
    const int landingId = m_pickMode ? m_pickCurrent : m_controller->landingProxyId();
    m_list->setVisible(!proxies.isEmpty());
    m_empty->setVisible(proxies.isEmpty());
    m_add->setVisible(!proxies.isEmpty());

    QList<ShellListRow> rows;
    for (const auto &profile : proxies) {
        ShellListRow row;
        row.id = profile->id;
        const QString address = ShellController::proxyAddress(profile);
        row.title = address.isEmpty() ? ShellController::plainName(profile) : address;
        row.country = profile->test_country;
        row.glyph = ShellGlyph::Server;
        QStringList parts{ShellController::profileProtocol(profile)};
        if (const QString country = ShellController::countryName(profile->test_country); !country.isEmpty()) parts << country;
        switch (m_controller->udpSupport(profile->id)) {
            case Udp::Supported:
                parts << tr("UDP");
                break;
            case Udp::NotSupported:
                parts << tr("no UDP");
                break;
            case Udp::Checking:
                parts << tr("checking UDP…");
                break;
            case Udp::Unknown:
            case Udp::NeedsConnection:
                break;
        }
        parts.removeAll(QString());
        row.subtitle = parts.join(QStringLiteral(" · "));
        if (profile->latency > 0) {
            row.right = tr("%1 ms").arg(profile->latency);
            row.latency = profile->latency;
        }
        row.current = profile->id == landingId;
        row.actions = ShellListRow::EditAction | ShellListRow::DeleteAction;
        rows << row;
    }
    m_list->setRows(rows);

    const auto landing = m_controller->landingProxy();
    const bool socks = landing != nullptr && landing->type == QLatin1String("socks");
    const Udp udp = landing != nullptr ? m_controller->udpSupport(landing->id) : Udp::Unknown;
    m_checkUdp->setVisible(socks && udp != Udp::Supported && udp != Udp::NotSupported);
    m_checkUdp->setEnabled(udp != Udp::Checking);
    m_checkUdp->setText(udp == Udp::Checking ? tr("Checking UDP…") : tr("Check UDP"));
    if (udp != Udp::NeedsConnection) m_note->clear();
    m_note->setVisible(!m_note->text().isEmpty());
}

void ShellProxyBrowser::addProxy() {
    // The first proxy becomes the one in use.
    const bool makeActive = m_controller->landingProxy() == nullptr || m_picker;
    ShellProxyDialog dialog(m_controller, -1, makeActive, window());
    if (dialog.exec() == QDialog::Accepted && makeActive && dialog.savedProfileId() >= 0) emit proxyChosen(dialog.savedProfileId());
    reload();
}

void ShellProxyBrowser::editProxy(int profileId) {
    ShellProxyDialog dialog(m_controller, profileId, profileId == m_controller->landingProxyId(), window());
    dialog.exec();
    reload();
}

void ShellProxyBrowser::deleteProxy(int profileId) {
    const auto profile = Configs::dataManager->profilesRepo->GetProfile(profileId);
    if (profile == nullptr) return;
    const bool inUse = profileId == m_controller->landingProxyId();
    const auto status = m_controller->status();
    const bool connected = status == ShellController::Status::Protected || status == ShellController::Status::Connecting;
    QString question = tr("Delete the proxy \"%1\"?").arg(ShellController::proxyAddress(profile));
    if (inUse && connected) question += QStringLiteral("\n\n") + tr("You are connected through this proxy, so you will be disconnected.");
    if (!ShellConfirm(window(), tr("Delete proxy"), question, tr("Delete"), true)) return;

    if (const auto refusal = Engine::ProfileService::CheckDelete({profileId})) {
        ShellAlert(window(), tr("Delete proxy"), refusal->message);
        return;
    }
    if (inUse && connected) m_controller->disconnectVpn();
    Engine::ProfileService::DeleteOptions options;
    options.stopRunning = true;
    if (const auto refusal = Engine::ProfileService::Delete({profileId}, nullptr, options)) {
        ShellAlert(window(), tr("Delete proxy"), refusal->message);
        return;
    }
    if (inUse && m_controller->landingProxyId() == profileId) m_controller->setLandingProxy(-1);
    reload();
}

void ShellProxyBrowser::setPickMode(int currentId) {
    m_pickMode = true;
    m_pickCurrent = currentId;
    reload();
}

void ShellProxyBrowser::useProxy(int profileId) {
    if (m_pickMode) {
        m_pickCurrent = profileId;
        reload();
        emit proxyChosen(profileId);
        return;
    }
    if (profileId != m_controller->landingProxyId()) {
        QString error;
        if (!m_controller->setLandingProxy(profileId, &error)) {
            ShellAlert(window(), tr("Use this proxy"), error);
            return;
        }
    }
    reload();
    emit proxyChosen(profileId);
}
