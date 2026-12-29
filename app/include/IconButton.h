#pragma once

#include "IconEngine.h"
#include "Motion.h"

#include <QAbstractButton>
#include <QColor>
#include <QString>

namespace harmonious::ui {

class IconButton : public QAbstractButton {
    Q_OBJECT
public:
    enum class Style {
        Ghost,       // Transparent idle, soft tonal fill on hover
        Tonal,       // Subtle elevated surface button
        FocalCircle, // Matte Braun vermilion circular primary transport button
        SidebarNav   // Full-width left-rail nav row with icon + label
    };

    explicit IconButton(IconId icon, QWidget* parent = nullptr);
    explicit IconButton(IconId icon, const QString& text, Style style = Style::Tonal, QWidget* parent = nullptr);

    void setIconId(IconId id);
    void setCheckedIconId(IconId id);
    void setStyleKind(Style style);
    void setIconSizePx(int px);
    void setActiveColor(const QColor& c);
    void setCustomText(const QString& text);
    void setDotColor(const QColor& c, bool show = true);

    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;

protected:
    void paintEvent(QPaintEvent* event) override;
    void enterEvent(QEnterEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void changeEvent(QEvent* event) override;
    void nextCheckState() override;

private:
    void animate();

    IconId icon_;
    IconId checkedIcon_;
    bool hasCheckedIcon_ = false;
    Style style_ = Style::Ghost;
    int iconPx_ = 16;
    QColor activeColor_;
    bool useActiveColor_ = false;
    QColor dotColor_;
    bool showDot_ = false;

    SpringValue hover_{0.0, SpringParams::Snappy()};
    SpringValue press_{0.0, {560.0, 34.0, 0.001}};
    SpringValue check_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
};

} // namespace harmonious::ui
