#pragma once

#include <QLabel>
#include <QWidget>

namespace harmonious::ui {

class IconButton;

// Custom 34px frameless window titlebar ("container bar") with native Wayland/X11 drag & snap.
class TitleBarWidget : public QWidget {
    Q_OBJECT
public:
    explicit TitleBarWidget(QWidget* parent = nullptr);

    void setContextTitle(const QString& text);
    void updateMaximizeIcon(bool maximized);

signals:
    void miniPlayerRequested();
    void minimizeRequested();
    void maximizeToggleRequested();
    void closeRequested();

protected:
    void paintEvent(QPaintEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;

private:
    QLabel* titleLabel_ = nullptr;
    QLabel* contextLabel_ = nullptr;
    IconButton* miniBtn_ = nullptr;
    IconButton* minBtn_ = nullptr;
    IconButton* maxBtn_ = nullptr;
    IconButton* closeBtn_ = nullptr;
    bool dragCandidate_ = false;
    bool dragStarted_ = false;
    QPoint dragPressGlobal_;
};

} // namespace harmonious::ui
