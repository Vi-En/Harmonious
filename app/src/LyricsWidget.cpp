#include "LyricsWidget.h"
#include "Motion.h"
#include "Theme.h"

#include <QEvent>
#include <QFontMetricsF>
#include <QPainter>
#include <QScrollBar>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

// Custom delegate so QWidget { font-size: 13px; } QSS never overrides lyric hierarchy.
class LyricLineDelegate : public QStyledItemDelegate {
public:
    explicit LyricLineDelegate(bool focusMode, QObject* parent = nullptr)
        : QStyledItemDelegate(parent), focusMode_(focusMode) {}

    void setActiveRow(int row) { activeRow_ = row; }
    void setSynced(bool synced) { synced_ = synced; }
    void setEmpty(bool empty) { empty_ = empty; }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const QString text = index.data(Qt::DisplayRole).toString();
        const int w = std::max(140, option.rect.width() > 0 ? option.rect.width() : 320);
        if (empty_) {
            const QFont f = makeUiFont(focusMode_ ? 14 : 13, QFont::Normal);
            const QRect br = QFontMetrics(f).boundingRect(QRect(0, 0, w - 24, 2000),
                                                          Qt::TextWordWrap | Qt::AlignCenter, text);
            return QSize(w, std::max(60, br.height() + 28));
        }
        const bool isActive = (index.row() == activeRow_);
        const int px = focusMode_ ? (isActive ? 22 : 17) : (isActive ? 16 : 14);
        const QFont f = makeUiFont(px, isActive ? QFont::DemiBold : QFont::Normal);
        const int horizPad = focusMode_ ? 24 : 18;
        const QRect br = QFontMetrics(f).boundingRect(QRect(0, 0, std::max(80, w - horizPad), 1000),
                                                      Qt::TextWordWrap | Qt::AlignLeft, text);
        const int vertPad = focusMode_ ? 14 : 10;
        return QSize(w, std::max(px + vertPad * 2, br.height() + vertPad));
    }

    void paint(QPainter* painter, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        painter->save();
        painter->setRenderHint(QPainter::Antialiasing, true);
        painter->setRenderHint(QPainter::TextAntialiasing, true);

        const auto& pal = themePalette();
        const QString text = index.data(Qt::DisplayRole).toString();
        const bool isHovered = (option.state & QStyle::State_MouseOver) && synced_ && !empty_;

        if (empty_) {
            const QFont f = makeUiFont(focusMode_ ? 14 : 13, QFont::Normal);
            painter->setFont(f);
            painter->setPen(pal.textMuted);
            painter->drawText(option.rect.adjusted(12, 8, -12, -8),
                              Qt::TextWordWrap | Qt::AlignCenter, text);
            painter->restore();
            return;
        }

        const bool isActive = synced_ && (index.row() == activeRow_);
        const int px = focusMode_ ? (isActive ? 22 : 17) : (isActive ? 16 : 14);
        const QFont f = makeUiFont(px, isActive ? QFont::DemiBold : QFont::Normal);
        painter->setFont(f);

        if (isActive && !focusMode_) {
            painter->setPen(Qt::NoPen);
            painter->setBrush(pal.accent);
            painter->drawRoundedRect(QRectF(option.rect.left() + 1.0,
                                            option.rect.top() + 7.0,
                                            2.5,
                                            std::max(12.0, option.rect.height() - 14.0)),
                                     1.25, 1.25);
        }

        const QColor inactiveColor = lerpColor(pal.textSecondary, pal.textMuted, 0.32);
        const QColor fg = isActive ? pal.textPrimary
                        : !synced_ ? pal.textPrimary
                        : isHovered ? pal.textPrimary
                                    : inactiveColor;
        painter->setPen(fg);

        const QRect textRect = focusMode_
            ? option.rect.adjusted(16, 4, -16, -4)
            : option.rect.adjusted(14, 4, -8, -4);
        const int align = focusMode_ ? (Qt::AlignCenter | Qt::TextWordWrap)
                                     : (Qt::AlignLeft | Qt::AlignVCenter | Qt::TextWordWrap);
        painter->drawText(textRect, align, text);
        painter->restore();
    }

private:
    bool focusMode_ = false;
    int activeRow_ = -1;
    bool synced_ = false;
    bool empty_ = true;
};

LyricsWidget::LyricsWidget(bool focusMode, QWidget* parent)
    : QWidget(parent), focusMode_(focusMode) {
    auto* lay = new QVBoxLayout(this);
    lay->setContentsMargins(focusMode ? 32 : 0, focusMode ? 12 : 0, focusMode ? 32 : 0, 0);
    lay->setSpacing(focusMode ? 12 : 6);

    headerLabel_ = new QLabel();
    headerLabel_->setObjectName("sectionLabel");
    headerLabel_->setAlignment(focusMode ? Qt::AlignCenter : Qt::AlignLeft);
    lay->addWidget(headerLabel_);

    listWidget_ = new QListWidget();
    listWidget_->setWordWrap(true);
    listWidget_->setVerticalScrollMode(QAbstractItemView::ScrollPerPixel);
    listWidget_->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    listWidget_->setSelectionMode(QAbstractItemView::NoSelection);
    listWidget_->setFocusPolicy(Qt::NoFocus);
    listWidget_->setMouseTracking(true);
    listWidget_->setFrameShape(QFrame::NoFrame);
    listWidget_->viewport()->installEventFilter(this);

    delegate_ = new LyricLineDelegate(focusMode, listWidget_);
    listWidget_->setItemDelegate(delegate_);

    SmoothScrollFilter::attach(listWidget_);
    connect(listWidget_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!doc_.synced || !item) return;
        const double t = item->data(Qt::UserRole).toDouble();
        manualScrollSeen_ = false;
        if (t >= 0.0) emit seekRequested(t);
    });
    lay->addWidget(listWidget_, 1);
    clearLyrics();
}

bool LyricsWidget::eventFilter(QObject* watched, QEvent* event) {
    if (watched == listWidget_->viewport() && event->type() == QEvent::Wheel) {
        manualScrollClock_.restart();
        manualScrollSeen_ = true;
        if (scrollSub_ != 0) {
            MotionClock::instance().unsubscribe(scrollSub_);
            scrollSub_ = 0;
        }
    }
    return QWidget::eventFilter(watched, event);
}

void LyricsWidget::setLyrics(const LyricsDocument& doc, const QString& trackTitle) {
    doc_ = doc;
    lastActive_ = -1;
    manualScrollSeen_ = false;
    listWidget_->clear();

    if (doc.empty()) {
        delegate_->setEmpty(true);
        delegate_->setSynced(false);
        delegate_->setActiveRow(-1);
        headerLabel_->setText(trackTitle.isEmpty() ? QString("LYRICS") : QString("LYRICS"));
        auto* empty = new QListWidgetItem(
            "No lyrics loaded.\nUse Lyrics above to fetch synced .lrc lyrics or add a local sidecar.");
        listWidget_->addItem(empty);
        listWidget_->doItemsLayout();
        return;
    }

    delegate_->setEmpty(false);
    delegate_->setSynced(doc.synced);
    delegate_->setActiveRow(-1);

    const QString kind = doc.synced ? "SYNCED LYRICS" : "LYRICS";
    headerLabel_->setText(QString("%1 · %2").arg(kind, QString::fromStdString(doc.source).toUpper()));

    for (const auto& line : doc.lines) {
        auto* item = new QListWidgetItem(line.text.empty() ? " " : QString::fromStdString(line.text));
        item->setData(Qt::UserRole, line.timeSec);
        listWidget_->addItem(item);
    }
    listWidget_->verticalScrollBar()->setValue(0);
    scrollSpring_.snap(0.0);
    listWidget_->doItemsLayout();
}

void LyricsWidget::clearLyrics() {
    doc_ = {};
    lastActive_ = -1;
    manualScrollSeen_ = false;
    listWidget_->clear();
    delegate_->setEmpty(true);
    delegate_->setSynced(false);
    delegate_->setActiveRow(-1);
    headerLabel_->setText("LYRICS");
    auto* empty = new QListWidgetItem("No lyrics loaded.\nUse Lyrics above to fetch synced .lrc lyrics.");
    listWidget_->addItem(empty);
}

void LyricsWidget::applyThemeRefresh() {
    listWidget_->viewport()->update();
}

void LyricsWidget::smoothScrollToRow(int row) {
    if (row < 0 || row >= listWidget_->count()) return;
    if (manualScrollSeen_ && manualScrollClock_.elapsed() < 3000) return;

    auto* item = listWidget_->item(row);
    auto* sb = listWidget_->verticalScrollBar();
    if (!item || !sb) return;

    const QRect r = listWidget_->visualItemRect(item);
    const int viewH = listWidget_->viewport()->height();
    const int desired = std::clamp(sb->value() + r.center().y() - (viewH / 2),
                                   sb->minimum(), sb->maximum());
    if (MotionClock::instantMode()) {
        scrollSpring_.snap(desired);
        sb->setValue(desired);
        return;
    }
    scrollSpring_.snap(sb->value());
    scrollSpring_.setTarget(desired);
    if (scrollSub_ != 0) return;
    scrollSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        auto* bar = listWidget_->verticalScrollBar();
        if (!bar) { scrollSub_ = 0; return false; }
        const bool alive = scrollSpring_.step(dt);
        bar->setValue(std::clamp(static_cast<int>(std::round(scrollSpring_.value())),
                                 bar->minimum(), bar->maximum()));
        if (!alive) scrollSub_ = 0;
        return alive;
    });
}

void LyricsWidget::updatePosition(double posSec) {
    if (!doc_.synced || doc_.empty()) return;
    const int active = doc_.activeLineIndex(posSec);
    if (active == lastActive_) return;

    lastActive_ = active;
    delegate_->setActiveRow(active);
    listWidget_->doItemsLayout();
    listWidget_->viewport()->update();
    smoothScrollToRow(active);
}

} // namespace harmonious::ui
