#pragma once

#include "Motion.h"

#include <QLineEdit>
#include <QString>
#include <QWidget>

namespace harmonious::ui {

// Borderless precision studio numeric scrubber (drag H/V, Shift=fine, wheel, double-click reset, click to type).
class NumericScrubberWidget : public QWidget {
    Q_OBJECT
public:
    explicit NumericScrubberWidget(const QString& label,
                                   double minVal,
                                   double maxVal,
                                   double defaultVal,
                                   const QString& unit = "",
                                   int decimals = 2,
                                   bool logarithmic = false,
                                   QWidget* parent = nullptr);

    double value() const { return value_; }
    void setValue(double v, bool emitSignal = false);
    void setFormattedOverride(bool autoKhz) { autoKhz_ = autoKhz; update(); }

signals:
    void valueChanged(double value);

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;

private:
    double valueToNorm(double v) const;
    double normToValue(double n) const;
    QString formatValue(double v) const;
    void openInlineEditor();
    void commitInlineEditor();
    void animate();

    QString label_;
    double min_;
    double max_;
    double default_;
    double value_;
    double displayValue_;
    QString unit_;
    int decimals_;
    bool log_ = false;
    bool autoKhz_ = false;

    bool dragging_ = false;
    bool moved_ = false;
    QPointF dragStart_;
    double dragStartNorm_ = 0.0;

    SpringValue hover_{0.0, SpringParams::Snappy()};
    SpringValue sweep_{0.0, SpringParams::TactileKnob()};
    uint64_t animSub_ = 0;

    QLineEdit* inlineEdit_ = nullptr;
};

} // namespace harmonious::ui
