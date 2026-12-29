#pragma once

#include "Motion.h"

#include <QColor>
#include <QLineEdit>
#include <QString>
#include <QWidget>

namespace harmonious::ui {

// Braun Atelier / TE calibrated rotary potentiometer with magnetic zero detent & spring reset.
class RotaryKnobWidget : public QWidget {
    Q_OBJECT
public:
    explicit RotaryKnobWidget(const QString& label,
                              double minVal,
                              double maxVal,
                              double defaultVal,
                              const QString& unit = "",
                              int decimals = 1,
                              QWidget* parent = nullptr);

    double value() const { return value_; }
    void setValue(double v, bool emitSignal = false);
    void setAccentColor(const QColor& c);
    void setUnit(const QString& unit);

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

private:
    QRectF readoutRect() const;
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
    QColor accent_;
    bool useCustomAccent_ = false;
    bool dragging_ = false;
    double dragStartY_ = 0.0;
    double dragStartVal_ = 0.0;

    SpringValue hover_{0.0, SpringParams::Snappy()};
    SpringValue sweep_{0.0, SpringParams::TactileKnob()};
    uint64_t animSub_ = 0;
    QLineEdit* inlineEdit_ = nullptr;
};

} // namespace harmonious::ui
