#include "TitleBarWidget.h"
#include "IconButton.h"
#include "IconEngine.h"
#include "Theme.h"

#include <QApplication>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QWindow>

namespace harmonious::ui {

namespace {
class BrandMarkWidget : public QWidget {
public:
    explicit BrandMarkWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(16, 16);
    }
protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto& pal = themePalette();
        paintIcon(p, IconId::NowPlaying, QRectF(0, 0, 16, 16), pal.textPrimary, 1.5);
    }
};
} // namespace

TitleBarWidget::TitleBarWidget(QWidget* parent)
    : QWidget(parent) {
    setFixedHeight(34);
    setAttribute(Qt::WA_StyledBackground, false);

    auto* lay = new QHBoxLayout(this);
    lay->setContentsMargins(14, 0, 0, 0);
    lay->setSpacing(8);

    lay->addWidget(new BrandMarkWidget());

    titleLabel_ = new QLabel("Harmonious");
    QFont tf = makeUiFont(12, QFont::DemiBold);
    tf.setLetterSpacing(QFont::AbsoluteSpacing, 0.2);
    titleLabel_->setFont(tf);
    lay->addWidget(titleLabel_);

    lay->addStretch(1);

    contextLabel_ = new QLabel();
    contextLabel_->setObjectName("subtle");
    contextLabel_->setAlignment(Qt::AlignCenter);
    contextLabel_->setMaximumWidth(420);
    lay->addWidget(contextLabel_);

    lay->addStretch(1);

    miniBtn_ = new IconButton(IconId::Collapse);
    miniBtn_->setFixedSize(36, 34);
    miniBtn_->setIconSizePx(13);
    miniBtn_->setFocusPolicy(Qt::NoFocus);
    miniBtn_->setToolTip("Compact Mini-Player (Ctrl+M)");
    connect(miniBtn_, &IconButton::clicked, this, &TitleBarWidget::miniPlayerRequested);

    minBtn_ = new IconButton(IconId::WindowMin);
    minBtn_->setFixedSize(40, 34);
    minBtn_->setIconSizePx(13);
    minBtn_->setFocusPolicy(Qt::NoFocus);
    minBtn_->setToolTip("Minimize");
    connect(minBtn_, &IconButton::clicked, this, &TitleBarWidget::minimizeRequested);

    maxBtn_ = new IconButton(IconId::WindowMax);
    maxBtn_->setFixedSize(40, 34);
    maxBtn_->setIconSizePx(12);
    maxBtn_->setFocusPolicy(Qt::NoFocus);
    maxBtn_->setToolTip("Maximize / Restore");
    connect(maxBtn_, &IconButton::clicked, this, &TitleBarWidget::maximizeToggleRequested);

    closeBtn_ = new IconButton(IconId::Close);
    closeBtn_->setFixedSize(42, 34);
    closeBtn_->setIconSizePx(13);
    closeBtn_->setFocusPolicy(Qt::NoFocus);
    closeBtn_->setToolTip("Close");
    connect(closeBtn_, &IconButton::clicked, this, &TitleBarWidget::closeRequested);

    lay->addWidget(miniBtn_);
    lay->addWidget(minBtn_);
    lay->addWidget(maxBtn_);
    lay->addWidget(closeBtn_);
}

void TitleBarWidget::setContextTitle(const QString& text) {
    if (!contextLabel_) return;
    const QFontMetrics fm(contextLabel_->font());
    contextLabel_->setText(fm.elidedText(text, Qt::ElideRight, 400));
}

void TitleBarWidget::updateMaximizeIcon(bool maximized) {
    if (maxBtn_) {
        maxBtn_->setIconId(maximized ? IconId::WindowRestore : IconId::WindowMax);
    }
}

void TitleBarWidget::paintEvent(QPaintEvent*) {
    QPainter p(this);
    const auto& pal = themePalette();
    p.fillRect(rect(), pal.bgSidebar);
    p.setPen(QPen(pal.hairline, 1.0));
    p.drawLine(QPointF(0.0, height() - 0.5), QPointF(width(), height() - 0.5));
}

void TitleBarWidget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::LeftButton) {
        dragCandidate_ = true;
        dragStarted_ = false;
        dragPressGlobal_ = event->globalPosition().toPoint();
        event->accept();
        return;
    }
    QWidget::mousePressEvent(event);
}

void TitleBarWidget::mouseMoveEvent(QMouseEvent* event) {
    // Defer startSystemMove() until drag distance exceeds threshold so double-click maximize always fires on Wayland/X11.
    if (dragCandidate_ && !dragStarted_ && (event->buttons() & Qt::LeftButton)) {
        const QPoint delta = event->globalPosition().toPoint() - dragPressGlobal_;
        if (delta.manhattanLength() >= QApplication::startDragDistance()) {
            dragStarted_ = true;
            if (auto* w = window()) {
                if (auto* wh = w->windowHandle()) {
                    wh->startSystemMove();
                }
            }
            event->accept();
            return;
        }
    }
    QWidget::mouseMoveEvent(event);
}

void TitleBarWidget::mouseReleaseEvent(QMouseEvent* event) {
    dragCandidate_ = false;
    dragStarted_ = false;
    QWidget::mouseReleaseEvent(event);
}

void TitleBarWidget::mouseDoubleClickEvent(QMouseEvent* event) {
    dragCandidate_ = false;
    dragStarted_ = false;
    if (event->button() == Qt::LeftButton) {
        emit maximizeToggleRequested();
        event->accept();
        return;
    }
    QWidget::mouseDoubleClickEvent(event);
}

} // namespace harmonious::ui
