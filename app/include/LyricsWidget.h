#pragma once

#include "Motion.h"
#include "harmonious/library/LyricsParser.h"

#include <QElapsedTimer>
#include <QLabel>
#include <QListWidget>
#include <QWidget>

namespace harmonious::ui {

class LyricLineDelegate;

class LyricsWidget : public QWidget {
    Q_OBJECT
public:
    explicit LyricsWidget(bool focusMode = false, QWidget* parent = nullptr);

    void setLyrics(const LyricsDocument& doc, const QString& trackTitle = "");
    void clearLyrics();
    void updatePosition(double posSec);
    void applyThemeRefresh();

signals:
    void seekRequested(double seconds);

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void smoothScrollToRow(int row);

    LyricsDocument doc_;
    int lastActive_ = -1;
    bool focusMode_ = false;
    QLabel* headerLabel_ = nullptr;
    QListWidget* listWidget_ = nullptr;
    LyricLineDelegate* delegate_ = nullptr;

    SpringValue scrollSpring_{0.0, SpringParams::Fluid()};
    uint64_t scrollSub_ = 0;
    QElapsedTimer manualScrollClock_;
    bool manualScrollSeen_ = false;
};

} // namespace harmonious::ui
