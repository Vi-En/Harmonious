#pragma once

#include "Motion.h"

#include <QPixmap>
#include <QStackedWidget>

namespace harmonious::ui {

// QStackedWidget with fluid 60fps crossfade + subtle 8px directional slide overlay.
class AnimatedStackWidget : public QStackedWidget {
    Q_OBJECT
public:
    explicit AnimatedStackWidget(QWidget* parent = nullptr);

    void setCurrentIndexAnimated(int idx);
    void setCurrentWidgetAnimated(QWidget* w);

protected:
    void resizeEvent(QResizeEvent* event) override;

private:
    class OverlayWidget;
    void finishAnimation();

    OverlayWidget* overlay_ = nullptr;
    SpringValue progress_{1.0, SpringParams::Fluid()};
    QPixmap fromPix_;
    QPixmap toPix_;
    int dir_ = 1;
    int pendingIndex_ = -1;
    uint64_t animSub_ = 0;
};

} // namespace harmonious::ui
