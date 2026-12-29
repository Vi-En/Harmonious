#include "TransportBarWidget.h"
#include "IconButton.h"
#include "IconEngine.h"
#include "Theme.h"
#include "WaveformSeekbarWidget.h"

#include <QAbstractButton>
#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

// Theme-aware rounded cover artwork well with crisp vector placeholder (never hardcoded dark!).
class ArtThumbWidget : public QWidget {
public:
    explicit ArtThumbWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(48, 48);
        setCursor(Qt::PointingHandCursor);
        setToolTip("Open Focus Lyrics (Ctrl+L)");
    }

    void setPixmap(const QPixmap& pm) {
        pixmap_ = pm;
        cachedDpr_ = 0.0;
        cachedScaled_ = QPixmap();
        update();
    }

    std::function<void()> onClicked;

protected:
    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);
        const auto& pal = themePalette();
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);
        QPainterPath clip;
        clip.addRoundedRect(r, 6.0, 6.0);
        p.save();
        p.setClipPath(clip);
        if (!pixmap_.isNull()) {
            const double dpr = devicePixelRatioF();
            if (cachedScaled_.isNull() || std::abs(cachedDpr_ - dpr) > 0.01) {
                const int phys = std::max(1, static_cast<int>(std::ceil(48.0 * dpr)));
                const QPixmap sc = pixmap_.scaled(QSize(phys, phys),
                                                  Qt::KeepAspectRatioByExpanding,
                                                  Qt::SmoothTransformation);
                const int sx = std::max(0, (sc.width() - phys) / 2);
                const int sy = std::max(0, (sc.height() - phys) / 2);
                cachedScaled_ = sc.copy(sx, sy, phys, phys);
                cachedScaled_.setDevicePixelRatio(dpr);
                cachedDpr_ = dpr;
            }
            p.drawPixmap(QRectF(rect()), cachedScaled_, QRectF(0, 0, cachedScaled_.width(), cachedScaled_.height()));
        } else {
            p.fillRect(rect(), pal.bgSurface);
            paintIcon(p, IconId::AudioDisc, r.adjusted(13, 13, -13, -13), pal.textMuted, 1.4);
        }
        p.restore();
        p.setPen(QPen(pal.hairline, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawPath(clip);
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onClicked) onClicked();
    }

private:
    QPixmap pixmap_;
    QPixmap cachedScaled_;
    double cachedDpr_ = 0.0;
};

// State-cached custom-painted Signal Path indicator (ZERO per-frame setStyleSheet calls!).
class SignalBadgeWidget : public QWidget {
public:
    explicit SignalBadgeWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(18);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setToolTip("Inspect live Signal Path");
    }

    void setState(PlaybackState st, bool bitPerfect, const StreamFormat& outFmt) {
        const bool isIdle = (st == PlaybackState::Stopped);
        const QString newText = isIdle
            ? QStringLiteral("Idle")
            : QString("%1 · %2")
                  .arg(sampleFormatShortName(outFmt.sampleFormat))
                  .arg(QString::fromStdString(formatRateKhz(outFmt.sampleRate)));
        const int newMode = isIdle ? 0 : (bitPerfect ? 1 : 2);
        if (mode_ == newMode && text_ == newText) return;
        mode_ = newMode;
        text_ = newText;
        updateGeometry();
        update();
    }

    QSize sizeHint() const override {
        QFontMetrics fm(makeMonoFont(10, mode_ == 1));
        const QString prefix = (mode_ == 1) ? QStringLiteral("Bit-Perfect · ") : QString();
        return QSize(16 + fm.horizontalAdvance(prefix + text_) + 10, 18);
    }

    QSize minimumSizeHint() const override {
        return sizeHint();
    }

    std::function<void()> onClicked;

protected:
    void enterEvent(QEnterEvent*) override { hovered_ = true; update(); }
    void leaveEvent(QEvent*) override { hovered_ = false; update(); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onClicked) onClicked();
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto& pal = themePalette();

        const QColor dot = (mode_ == 1) ? pal.accentBitPerfect
                         : (mode_ == 2) ? pal.accent
                                        : pal.textMuted;

        if (hovered_) {
            p.setPen(Qt::NoPen);
            p.setBrush(pal.bgHover);
            p.drawRoundedRect(QRectF(rect()).adjusted(0, 0, -1, -1), 4.0, 4.0);
        }

        p.setPen(Qt::NoPen);
        p.setBrush(dot);
        p.drawEllipse(QPointF(6.0, height() * 0.5), 2.8, 2.8);

        p.setFont(makeMonoFont(10, mode_ == 1));
        p.setPen(mode_ == 1 ? pal.textPrimary : (hovered_ ? pal.textPrimary : pal.textSecondary));
        const QString prefix = (mode_ == 1) ? QStringLiteral("Bit-Perfect · ") : QString();
        p.drawText(QRectF(14, 0, width() - 14, height()), Qt::AlignVCenter | Qt::AlignLeft, prefix + text_);
    }

private:
    int mode_ = 0; // 0=idle, 1=bit-perfect, 2=dsp
    QString text_ = QStringLiteral("Idle");
    bool hovered_ = false;
};

// Minimalist A-B loop pill button with zero QSS churn.
class AbPillWidget : public QWidget {
public:
    explicit AbPillWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedSize(36, 22);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        setToolTip("A-B Loop (Set A → Set B → Clear)");
    }

    void setStage(int stage) {
        if (stage_ == stage) return;
        stage_ = stage;
        update();
    }

    std::function<void()> onClicked;

protected:
    void enterEvent(QEnterEvent*) override { hovered_ = true; update(); }
    void leaveEvent(QEvent*) override { hovered_ = false; update(); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onClicked) onClicked();
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto& pal = themePalette();
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

        QColor bg = Qt::transparent;
        QColor bd = pal.hairline;
        QColor fg = hovered_ ? pal.textPrimary : pal.textMuted;
        if (stage_ == 1) {
            bd = pal.accent;
            fg = pal.accent;
        } else if (stage_ == 2) {
            bg = pal.accent;
            bg.setAlphaF(0.16);
            bd = pal.accent;
            fg = pal.accent;
        } else if (hovered_) {
            bg = pal.bgHover;
            bd = pal.hairlineStrong;
        }
        p.setPen(QPen(bd, 1.0));
        p.setBrush(bg);
        p.drawRoundedRect(r, 5.0, 5.0);

        p.setFont(makeMonoFont(9, true));
        p.setPen(fg);
        p.drawText(r, Qt::AlignCenter, stage_ == 1 ? QStringLiteral("A–?") : QStringLiteral("A–B"));
    }

private:
    int stage_ = 0;
    bool hovered_ = false;
};

TransportBarWidget::TransportBarWidget(QWidget* parent)
    : QWidget(parent) {
    setFixedHeight(84);

    auto* outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);

    auto* bar = new QFrame();
    bar->setObjectName("transportPane");
    auto* root = new QHBoxLayout(bar);
    root->setContentsMargins(20, 10, 20, 10);
    root->setSpacing(18);

    // === LEFT: Artwork + Elided Track Meta + Signal Path Indicator ===
    auto* leftWrap = new QWidget();
    leftWrap->setFixedWidth(292);
    auto* leftRow = new QHBoxLayout(leftWrap);
    leftRow->setContentsMargins(0, 0, 0, 0);
    leftRow->setSpacing(12);

    coverThumb_ = new ArtThumbWidget();
    coverThumb_->onClicked = [this]() { emit coverClicked(); };
    leftRow->addWidget(coverThumb_);

    auto* metaCol = new QVBoxLayout();
    metaCol->setContentsMargins(0, 2, 0, 2);
    metaCol->setSpacing(2);
    titleLabel_ = new QLabel("Nothing playing");
    titleLabel_->setFont(makeUiFont(13, QFont::DemiBold));
    titleLabel_->setMaximumWidth(230);
    artistLabel_ = new QLabel("Drop audio files to begin");
    artistLabel_->setObjectName("muted");
    artistLabel_->setFont(makeUiFont(11, QFont::Normal));
    artistLabel_->setMaximumWidth(230);
    signalBadge_ = new SignalBadgeWidget();
    signalBadge_->onClicked = [this]() { emit signalPathClicked(); };

    metaCol->addWidget(titleLabel_);
    metaCol->addWidget(artistLabel_);
    metaCol->addWidget(signalBadge_, 0, Qt::AlignLeft);
    leftRow->addLayout(metaCol, 1);
    root->addWidget(leftWrap);

    // === CENTER: Symmetric 5-Control Vector Transport + Cached Waveform ===
    auto* centerCol = new QVBoxLayout();
    centerCol->setContentsMargins(0, 0, 0, 0);
    centerCol->setSpacing(4);

    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(6);
    btnRow->addStretch();

    shuffleBtn_ = new IconButton(IconId::Shuffle);
    shuffleBtn_->setCheckable(true);
    shuffleBtn_->setFixedSize(28, 28);
    shuffleBtn_->setIconSizePx(15);
    shuffleBtn_->setToolTip("Shuffle");
    connect(shuffleBtn_, &IconButton::toggled, this, &TransportBarWidget::shuffleToggled);

    prevBtn_ = new IconButton(IconId::Prev);
    prevBtn_->setFixedSize(30, 30);
    prevBtn_->setIconSizePx(16);
    prevBtn_->setToolTip("Previous (Ctrl+Left)");
    connect(prevBtn_, &IconButton::clicked, this, &TransportBarWidget::prevClicked);

    playBtn_ = new IconButton(IconId::Play, QString(), IconButton::Style::FocalCircle);
    playBtn_->setCheckedIconId(IconId::Pause);
    playBtn_->setCheckable(true);
    playBtn_->setFixedSize(38, 38);
    playBtn_->setIconSizePx(17);
    playBtn_->setToolTip("Play / Pause (Space)");
    connect(playBtn_, &IconButton::clicked, this, &TransportBarWidget::playPauseClicked);

    nextBtn_ = new IconButton(IconId::Next);
    nextBtn_->setFixedSize(30, 30);
    nextBtn_->setIconSizePx(16);
    nextBtn_->setToolTip("Next (Ctrl+Right)");
    connect(nextBtn_, &IconButton::clicked, this, &TransportBarWidget::nextClicked);

    repeatBtn_ = new IconButton(IconId::Repeat);
    repeatBtn_->setFixedSize(28, 28);
    repeatBtn_->setIconSizePx(15);
    repeatBtn_->setCheckable(true);
    repeatBtn_->setToolTip("Repeat (Off / All / One)");
    connect(repeatBtn_, &IconButton::clicked, this, &TransportBarWidget::repeatClicked);

    auto* ab = new AbPillWidget();
    ab->onClicked = [this]() { emit abLoopClicked(); };
    abPill_ = ab;

    btnRow->addWidget(shuffleBtn_);
    btnRow->addWidget(prevBtn_);
    btnRow->addSpacing(4);
    btnRow->addWidget(playBtn_);
    btnRow->addSpacing(4);
    btnRow->addWidget(nextBtn_);
    btnRow->addWidget(repeatBtn_);
    btnRow->addSpacing(6);
    btnRow->addWidget(abPill_);
    btnRow->addStretch();
    centerCol->addLayout(btnRow);

    auto* seekRow = new QHBoxLayout();
    seekRow->setSpacing(10);
    posLabel_ = new QLabel("00:00");
    posLabel_->setObjectName("muted");
    posLabel_->setFont(makeMonoFont(10, false));
    posLabel_->setFixedWidth(40);
    posLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    waveformBar_ = new WaveformSeekbarWidget();
    connect(waveformBar_, &WaveformSeekbarWidget::seekRequested,
            this, &TransportBarWidget::seekRequested);

    durLabel_ = new QLabel("00:00");
    durLabel_->setObjectName("muted");
    durLabel_->setFont(makeMonoFont(10, false));
    durLabel_->setFixedWidth(40);

    seekRow->addWidget(posLabel_);
    seekRow->addWidget(waveformBar_, 1);
    seekRow->addWidget(durLabel_);
    centerCol->addLayout(seekRow);
    root->addLayout(centerCol, 1);

    // === RIGHT: Volume + Inspector Drawer Toggle ===
    auto* rightWrap = new QWidget();
    rightWrap->setFixedWidth(234);
    auto* rightRow = new QHBoxLayout(rightWrap);
    rightRow->setContentsMargins(0, 0, 0, 0);
    rightRow->setSpacing(10);
    rightRow->addStretch();

    muteBtn_ = new IconButton(IconId::Volume);
    muteBtn_->setCheckable(true);
    muteBtn_->setFixedSize(28, 28);
    muteBtn_->setIconSizePx(16);
    muteBtn_->setToolTip("Mute");
    connect(muteBtn_, &IconButton::toggled, this, &TransportBarWidget::muteToggled);

    volSlider_ = new QSlider(Qt::Horizontal);
    volSlider_->setRange(-600, 0);
    volSlider_->setValue(0);
    volSlider_->setFixedWidth(92);
    connect(volSlider_, &QSlider::valueChanged, this, [this](int v) {
        const double db = static_cast<double>(v) / 10.0;
        lastVolDb_ = db;
        volLabel_->setText(v <= -600 ? "Mute" : QString::number(db, 'f', 1) + " dB");
        if (!lastMuted_) {
            muteBtn_->setIconId(v <= -600 ? IconId::VolumeMute : (db < -20.0 ? IconId::VolumeLow : IconId::Volume));
        }
        if (!updatingVol_) emit volumeDbChanged(db);
    });

    volLabel_ = new QLabel("0.0 dB");
    volLabel_->setObjectName("muted");
    volLabel_->setFont(makeMonoFont(10, false));
    volLabel_->setFixedWidth(48);
    volLabel_->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    drawerBtn_ = new IconButton(IconId::SidebarRight);
    drawerBtn_->setCheckable(true);
    drawerBtn_->setChecked(true);
    drawerBtn_->setFixedSize(30, 30);
    drawerBtn_->setIconSizePx(16);
    drawerBtn_->setToolTip("Toggle Studio Inspector (Ctrl+I)");
    connect(drawerBtn_, &IconButton::clicked, this, &TransportBarWidget::queueToggleClicked);

    rightRow->addWidget(muteBtn_);
    rightRow->addWidget(volSlider_);
    rightRow->addWidget(volLabel_);
    rightRow->addSpacing(4);
    rightRow->addWidget(drawerBtn_);
    root->addWidget(rightWrap);

    outer->addWidget(bar);
}

void TransportBarWidget::setTrackInfo(const TrackRecord& track, const QPixmap& cover) {
    const QFontMetrics tFm(titleLabel_->font());
    const QFontMetrics aFm(artistLabel_->font());
    titleLabel_->setText(tFm.elidedText(QString::fromStdString(track.displayTitle()), Qt::ElideRight, 224));
    artistLabel_->setText(aFm.elidedText(QString::fromStdString(track.displayArtist()), Qt::ElideRight, 224));
    coverThumb_->setPixmap(cover);
}

void TransportBarWidget::setWaveform(const std::vector<uint8_t>& peaks, const std::vector<uint8_t>& rms) {
    if (waveformBar_) waveformBar_->setWaveform(peaks, rms);
}

void TransportBarWidget::clearWaveform() {
    if (waveformBar_) waveformBar_->clearWaveform();
}

void TransportBarWidget::setPlaybackState(PlaybackState st, double posSec, double durSec,
                                          bool bitPerfect, const StreamFormat& outFmt) {
    durationSec_ = durSec;
    if (lastState_ != st) {
        lastState_ = st;
        playBtn_->setChecked(st == PlaybackState::Playing);
    }
    const QString posStr = formatTimeSec(posSec);
    if (posLabel_->text() != posStr) posLabel_->setText(posStr);
    const QString durStr = formatTimeSec(durSec);
    if (durLabel_->text() != durStr) durLabel_->setText(durStr);

    if (waveformBar_) {
        waveformBar_->setBitPerfectStyle(bitPerfect);
        waveformBar_->setPosition(st == PlaybackState::Stopped ? 0.0 : posSec, durSec);
    }
    if (signalBadge_) {
        signalBadge_->setState(st, bitPerfect, outFmt);
    }
}

void TransportBarWidget::setVolumeDb(double db, bool muted) {
    updatingVol_ = true;
    lastVolDb_ = db;
    lastMuted_ = muted;
    volSlider_->setValue(static_cast<int>(std::round(std::clamp(db, -60.0, 0.0) * 10.0)));
    muteBtn_->setChecked(muted);
    muteBtn_->setIconId(muted ? IconId::VolumeMute : (db < -20.0 ? IconId::VolumeLow : IconId::Volume));
    updatingVol_ = false;
}

void TransportBarWidget::setShuffle(bool on) {
    shuffleBtn_->setChecked(on);
    shuffleBtn_->setActiveColor(themePalette().accent);
}

void TransportBarWidget::setRepeatMode(int mode) {
    lastRepeatMode_ = mode;
    if (mode == 0) {
        repeatBtn_->setIconId(IconId::Repeat);
        repeatBtn_->setChecked(false);
    } else if (mode == 1) {
        repeatBtn_->setIconId(IconId::Repeat);
        repeatBtn_->setActiveColor(themePalette().accent);
        repeatBtn_->setChecked(true);
    } else {
        repeatBtn_->setIconId(IconId::RepeatOne);
        repeatBtn_->setActiveColor(themePalette().accent);
        repeatBtn_->setChecked(true);
    }
}

void TransportBarWidget::setAbLoopState(int stage, double aSec, double bSec) {
    if (waveformBar_) waveformBar_->setAbLoop(stage == 2, aSec, bSec);
    if (auto* ab = static_cast<AbPillWidget*>(abPill_)) {
        ab->setStage(stage);
    }
}

void TransportBarWidget::setBookmarkTimes(const std::vector<double>& timesSec) {
    if (waveformBar_) waveformBar_->setBookmarkTimes(timesSec);
}

void TransportBarWidget::setDrawerOpen(bool open) {
    if (drawerBtn_) drawerBtn_->setChecked(open);
}

} // namespace harmonious::ui
