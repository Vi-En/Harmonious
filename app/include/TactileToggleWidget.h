#pragma once

#include "Motion.h"

#include <QColor>
#include <QString>
#include <QWidget>

namespace harmonious::ui {

// Machined pill toggle switch with 60fps spring thumb slide & mid-travel elastic stretch.
class TactileToggleWidget : public QWidget {
    Q_OBJECT
public:
    explicit TactileToggleWidget(const QString& label, QWidget* parent = nullptr);

    bool isChecked() const { return checked_; }
    void setChecked(bool on, bool emitSignal = false);
    void setAccentColor(const QColor& c);

signals:
    void toggled(bool checked);

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    void animate();

    QString label_;
    bool checked_ = false;
    QColor accent_;
    bool useCustomAccent_ = false;

    SpringValue thumb_{0.0, SpringParams::Snappy()};
    SpringValue hover_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
};

} // namespace harmonious::ui
