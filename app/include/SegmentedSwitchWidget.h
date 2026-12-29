#pragma once

#include "Motion.h"

#include <QStringList>
#include <QWidget>

#include <vector>

namespace harmonious::ui {

// Braun × Apple Studio segmented switch with a single spring-gliding neutral capsule.
class SegmentedSwitchWidget : public QWidget {
    Q_OBJECT
public:
    explicit SegmentedSwitchWidget(const QStringList& options, QWidget* parent = nullptr);

    int currentIndex() const { return currentIndex_; }
    void setCurrentIndex(int idx, bool emitSignal = false);
    void setCompact(bool compact);
    void setOptions(const QStringList& options);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

signals:
    void currentIndexChanged(int index);

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;

private:
    void recomputeRects();
    void snapPillToCurrent();
    void animateToCurrent();
    int hitTest(const QPointF& pos) const;

    QStringList options_;
    std::vector<QRectF> segRects_;
    int currentIndex_ = 0;
    int hoverIndex_ = -1;
    bool compact_ = false;
    bool initialized_ = false;

    SpringValue pillX_{0.0, SpringParams::Snappy()};
    SpringValue pillW_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
};

} // namespace harmonious::ui
