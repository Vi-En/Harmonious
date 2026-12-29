#include "AnimatedStackWidget.h"
#include "Theme.h"

#include <QPainter>
#include <QResizeEvent>

namespace harmonious::ui {

class AnimatedStackWidget::OverlayWidget : public QWidget {
public:
    explicit OverlayWidget(AnimatedStackWidget* host) : QWidget(host), host_(host) {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setAttribute(Qt::WA_NoSystemBackground, true);
        hide();
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (!host_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const double t = std::clamp(host_->progress_.value(), 0.0, 1.0);
        const double shift = 9.0 * static_cast<double>(host_->dir_);

        // Clear with root canvas color so crossfade stays seamless
        p.fillRect(rect(), themePalette().bgRoot);

        if (!host_->fromPix_.isNull() && t < 0.999) {
            p.setOpacity(1.0 - t);
            p.drawPixmap(QPointF(-shift * t, 0.0), host_->fromPix_);
        }
        if (!host_->toPix_.isNull()) {
            p.setOpacity(t);
            p.drawPixmap(QPointF(shift * (1.0 - t), 0.0), host_->toPix_);
        }
    }

private:
    AnimatedStackWidget* host_ = nullptr;
};

AnimatedStackWidget::AnimatedStackWidget(QWidget* parent)
    : QStackedWidget(parent) {
    overlay_ = new OverlayWidget(this);
}

void AnimatedStackWidget::resizeEvent(QResizeEvent* event) {
    QStackedWidget::resizeEvent(event);
    if (overlay_) overlay_->setGeometry(rect());
}

void AnimatedStackWidget::setCurrentWidgetAnimated(QWidget* w) {
    const int idx = indexOf(w);
    if (idx >= 0) setCurrentIndexAnimated(idx);
}

void AnimatedStackWidget::setCurrentIndexAnimated(int idx) {
    if (idx < 0 || idx >= count()) return;
    const int cur = currentIndex();
    if (idx == cur) return;

    if (MotionClock::instantMode() || !isVisible() || width() <= 16 || height() <= 16) {
        finishAnimation();
        setCurrentIndex(idx);
        return;
    }

    // Grab departing frame before switch
    fromPix_ = QPixmap();
    if (auto* cw = currentWidget()) {
        fromPix_ = cw->grab();
    }

    dir_ = (idx > cur) ? 1 : -1;
    pendingIndex_ = idx;
    setCurrentIndex(idx);

    if (auto* nw = currentWidget()) {
        nw->resize(size());
        toPix_ = nw->grab();
    }

    overlay_->setGeometry(rect());
    overlay_->raise();
    overlay_->show();

    progress_.snap(0.0);
    progress_.setTarget(1.0);

    if (animSub_ != 0) MotionClock::instance().unsubscribe(animSub_);
    animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool alive = progress_.step(dt);
        if (overlay_) overlay_->update();
        if (!alive) finishAnimation();
        return alive;
    });
}

void AnimatedStackWidget::finishAnimation() {
    if (animSub_ != 0) {
        MotionClock::instance().unsubscribe(animSub_);
        animSub_ = 0;
    }
    if (overlay_) overlay_->hide();
    fromPix_ = QPixmap();
    toPix_ = QPixmap();
    pendingIndex_ = -1;
}

} // namespace harmonious::ui
