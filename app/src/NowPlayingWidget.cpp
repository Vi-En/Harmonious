#include "NowPlayingWidget.h"
#include "IconButton.h"
#include "IconEngine.h"
#include "LyricsWidget.h"
#include "Motion.h"
#include "SegmentedSwitchWidget.h"
#include "Theme.h"
#include "harmonious/remix/BpmKeyAnalyzer.h"

#include <QClipboard>
#include <QDesktopServices>
#include <QFileInfo>
#include <QFontMetrics>
#include <QFrame>
#include <QGuiApplication>
#include <QHBoxLayout>
#include <QMenu>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScrollArea>
#include <QTextLayout>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <functional>

namespace harmonious::ui {

// High-visibility responsive matte album art with cached DPR scaling, subtle directional contact shadow,
// track cross-dissolve, play/pause settle spring, and quiet hover lift (zero neon glow / blur blobs).
class LargeArtworkWidget : public QWidget {
public:
    explicit LargeArtworkWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setMinimumSize(260, 260);
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
        setAttribute(Qt::WA_Hover, true);
    }

    void setPixmap(const QPixmap& pm, bool animate = true) {
        const qint64 nextKey = pm.isNull() ? 0 : pm.cacheKey();
        if (hasPixmap_ && nextKey == curKey_ && pm.size() == curPixmap_.size()) return;

        if (animate && !MotionClock::instantMode() && (hasPixmap_ || !pm.isNull())) {
            prevPixmap_ = curPixmap_;
            cachedPrev_ = cachedCur_;
            fadeSpring_.snap(0.0);
            fadeSpring_.setTarget(1.0);
            transScale_.snap(0.965);
            transScale_.setTarget(1.0);
            curPixmap_ = pm;
            curKey_ = nextKey;
            hasPixmap_ = true;
            rebuildCurCache();
            ensureAnim();
        } else {
            prevPixmap_ = QPixmap();
            cachedPrev_ = QPixmap();
            curPixmap_ = pm;
            curKey_ = nextKey;
            hasPixmap_ = true;
            fadeSpring_.snap(1.0);
            transScale_.snap(1.0);
            rebuildCurCache();
            update();
        }
    }

    void setPlaying(bool playing) {
        const double target = playing ? 1.0 : 0.955;
        if (std::abs(playScale_.target() - target) < 0.0005) return;
        playScale_.setTarget(target);
        if (MotionClock::instantMode()) {
            playScale_.snap(target);
            update();
            return;
        }
        ensureAnim();
    }

protected:
    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        const double newSide = computeSide();
        if (std::abs(newSide - cachedSide_) > 0.5) {
            cachedPrev_ = QPixmap();
            rebuildCurCache();
        }
    }

    void enterEvent(QEnterEvent* e) override {
        hoverScale_.setTarget(0.012);
        ensureAnim();
        QWidget::enterEvent(e);
    }

    void leaveEvent(QEvent* e) override {
        hoverScale_.setTarget(0.0);
        ensureAnim();
        QWidget::leaveEvent(e);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::SmoothPixmapTransform, true);

        const auto& pal = themePalette();
        const double baseSide = computeSide();
        if (std::abs(baseSide - cachedSide_) > 0.5 || std::abs(devicePixelRatioF() - cachedDpr_) > 0.01) {
            rebuildCurCache();
        }

        const double scale = std::clamp(playScale_.value() * transScale_.value() + hoverScale_.value(), 0.88, 1.04);
        const double side = baseSide * scale;
        const double x0 = (width() - side) * 0.5;
        const double y0 = (height() - side) * 0.5;
        const QRectF r(x0, y0, side, side);

        // Honest subtle directional contact shadow (pure matte depth, zero neon bloom)
        const bool isLight = (currentTheme() == ThemeMode::BraunCeramic);
        const QColor shColor = isLight ? QColor(20, 22, 26, 18) : QColor(0, 0, 0, 82);
        const QColor shSoft = isLight ? QColor(20, 22, 26, 8) : QColor(0, 0, 0, 38);
        p.setPen(Qt::NoPen);
        p.setBrush(shSoft);
        p.drawRoundedRect(r.translated(0.0, 9.0).adjusted(-1.0, 0.0, 1.0, 0.0), 11.5, 11.5);
        p.setBrush(shColor);
        p.drawRoundedRect(r.translated(0.0, 4.0), 10.5, 10.5);

        QPainterPath clip;
        clip.addRoundedRect(r, 10.0, 10.0);
        p.save();
        p.setClipPath(clip);

        const double fade = std::clamp(fadeSpring_.value(), 0.0, 1.0);
        if (fade < 0.999) {
            p.setOpacity(1.0);
            drawCachedOrPlaceholder(p, cachedPrev_, r, pal);
        }
        p.setOpacity(fade);
        drawCachedOrPlaceholder(p, cachedCur_, r, pal);
        p.restore();

        // Crisp 1px anodized bezel
        p.setPen(QPen(pal.hairlineStrong, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 10.0, 10.0);
    }

private:
    double computeSide() const {
        return std::clamp(std::min(static_cast<double>(width()) - 12.0,
                                   static_cast<double>(height()) - 12.0),
                          200.0, 380.0);
    }

    static QPixmap scaleSquare(const QPixmap& src, double side, double dpr) {
        if (src.isNull() || side <= 2.0) return {};
        const int phys = std::max(1, static_cast<int>(std::ceil(side * dpr)));
        const QPixmap scaled = src.scaled(QSize(phys, phys), Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        const int sx = std::max(0, (scaled.width() - phys) / 2);
        const int sy = std::max(0, (scaled.height() - phys) / 2);
        QPixmap out = scaled.copy(sx, sy, phys, phys);
        out.setDevicePixelRatio(dpr);
        return out;
    }

    void rebuildCurCache() {
        cachedSide_ = computeSide();
        cachedDpr_ = devicePixelRatioF();
        cachedCur_ = scaleSquare(curPixmap_, cachedSide_, cachedDpr_);
        if (!prevPixmap_.isNull()) {
            cachedPrev_ = scaleSquare(prevPixmap_, cachedSide_, cachedDpr_);
        }
    }

    static void drawCachedOrPlaceholder(QPainter& p, const QPixmap& cached,
                                        const QRectF& r, const ThemePalette& pal) {
        if (!cached.isNull()) {
            p.drawPixmap(r, cached, QRectF(0, 0, cached.width(), cached.height()));
            return;
        }
        p.fillRect(r, pal.bgSurface);
        // Clean architectural concentric vinyl/disc mark
        const QPointF c = r.center();
        const double outerR = r.width() * 0.24;
        p.setPen(QPen(pal.hairlineStrong, 1.4));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, outerR, outerR);
        p.setPen(QPen(pal.textMuted, 1.2));
        p.drawEllipse(c, outerR * 0.56, outerR * 0.56);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.textMuted);
        p.drawEllipse(c, outerR * 0.14, outerR * 0.14);
    }

    void ensureAnim() {
        if (MotionClock::instantMode()) {
            fadeSpring_.snap(fadeSpring_.target());
            transScale_.snap(transScale_.target());
            playScale_.snap(playScale_.target());
            hoverScale_.snap(hoverScale_.target());
            if (fadeSpring_.value() >= 0.999) {
                prevPixmap_ = QPixmap();
                cachedPrev_ = QPixmap();
            }
            update();
            return;
        }
        if (animSub_ != 0) return;
        animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
            bool alive = false;
            alive = fadeSpring_.step(dt) || alive;
            alive = transScale_.step(dt) || alive;
            alive = playScale_.step(dt) || alive;
            alive = hoverScale_.step(dt) || alive;
            if (!alive && fadeSpring_.value() >= 0.999) {
                prevPixmap_ = QPixmap();
                cachedPrev_ = QPixmap();
            }
            update();
            if (!alive) animSub_ = 0;
            return alive;
        });
    }

    QPixmap curPixmap_;
    QPixmap prevPixmap_;
    QPixmap cachedCur_;
    QPixmap cachedPrev_;
    qint64 curKey_ = 0;
    double cachedSide_ = 0.0;
    double cachedDpr_ = 0.0;
    bool hasPixmap_ = false;

    SpringValue fadeSpring_{1.0, SpringParams::Fluid()};
    SpringValue transScale_{1.0, SpringParams::Fluid()};
    SpringValue playScale_{0.955, SpringParams::Fluid()};
    SpringValue hoverScale_{0.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
};

// Custom QPainter editorial track header — 100% immune to QWidget { font-size: 13px; } QSS overrides!
class TrackHeroDisplayWidget : public QWidget {
public:
    explicit TrackHeroDisplayWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
        setFixedHeight(168);
        setCursor(Qt::PointingHandCursor);
        setToolTip("Click signal format bar to inspect live 64-bit Signal Path");
    }

    std::function<void()> onSpecClicked;

    void setTrack(const TrackRecord& track) {
        const std::string key = track.effectiveKey() + "|" + track.title;
        const bool isNew = (!key.empty() && key != lastKey_);
        track_ = track;
        lastKey_ = key;
        if (isNew && !MotionClock::instantMode()) {
            slideY_.snap(12.0);
            slideY_.setTarget(0.0);
            alpha_.snap(0.0);
            alpha_.setTarget(1.0);
            ensureAnim();
        } else {
            slideY_.snap(0.0);
            alpha_.snap(1.0);
            updateGeometry();
            update();
        }
        recalcHeight();
    }

    void setPlaybackMeta(bool bitPerfect, const StreamFormat& outFmt, bool hwVolume) {
        if (bitPerfect_ == bitPerfect && hwVolume_ == hwVolume
            && outFmt_.sampleRate == outFmt.sampleRate && outFmt_.bitsPerSample == outFmt.bitsPerSample
            && outFmt_.sampleFormat == outFmt.sampleFormat) {
            return;
        }
        bitPerfect_ = bitPerfect;
        outFmt_ = outFmt;
        hwVolume_ = hwVolume;
        update();
    }

    void setPlayingState(PlaybackState state) {
        if (state_ == state) return;
        state_ = state;
        update();
    }

    QSize sizeHint() const override { return QSize(420, height()); }

protected:
    void resizeEvent(QResizeEvent* e) override {
        QWidget::resizeEvent(e);
        recalcHeight();
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onSpecClicked && !track_.path.empty()) {
            onSpecClicked();
            return;
        }
        QWidget::mousePressEvent(e);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setRenderHint(QPainter::TextAntialiasing, true);

        const auto& pal = themePalette();
        const double w = static_cast<double>(width());
        const bool empty = (track_.path.empty() && track_.title.empty());

        p.save();
        p.setOpacity(std::clamp(alpha_.value(), 0.0, 1.0));
        p.translate(0.0, slideY_.value());

        double y = 2.0;

        // 1. Kicker (10.5px uppercase mono, letter-spaced — ZERO pulsing dot)
        QFont kickerFont = makeMonoFont(10, true);
        kickerFont.setLetterSpacing(QFont::AbsoluteSpacing, 1.2);
        p.setFont(kickerFont);
        QString stateTxt = empty ? QStringLiteral("READY")
            : (state_ == PlaybackState::Playing) ? QStringLiteral("NOW PLAYING")
            : (state_ == PlaybackState::Paused)  ? QStringLiteral("PAUSED")
                                                 : QStringLiteral("STOPPED");
        p.setPen((!empty && state_ == PlaybackState::Playing) ? pal.accent : pal.textMuted);
        p.drawText(QRectF(0.0, y, w, 16.0), Qt::AlignLeft | Qt::AlignVCenter, stateTxt);
        if (!empty && outFmt_.sampleRate > 0 && bitPerfect_) {
            const double adv = QFontMetricsF(kickerFont).horizontalAdvance(stateTxt);
            p.setPen(pal.textMuted);
            p.drawText(QRectF(adv + 10.0, y, w - adv - 10.0, 16.0),
                       Qt::AlignLeft | Qt::AlignVCenter, QStringLiteral("·  BIT-PERFECT DIRECT"));
        }
        y += 22.0;

    // 2. Hero Title (24px Bold, up to 2 clean wrapped lines)
        const QString titleText = empty ? QStringLiteral("Nothing Playing")
                                        : QString::fromStdString(track_.displayTitle());
        QFont titleFont = makeUiFont(24, QFont::Bold);
        titleFont.setLetterSpacing(QFont::AbsoluteSpacing, -0.4);
        p.setFont(titleFont);
        p.setPen(empty ? pal.textMuted : pal.textPrimary);
        const QStringList lines = wrapUpToTwoLines(titleText, titleFont, std::max(120.0, w));
        const QFontMetricsF tfm(titleFont);
        const double lineH = tfm.lineSpacing();
        for (const QString& ln : lines) {
            p.drawText(QRectF(0.0, y, w, lineH), Qt::AlignLeft | Qt::AlignVCenter, ln);
            y += lineH;
        }
        y += 6.0;

        // 3. Artist (17px Medium, high-contrast)
        const QString artistText = empty
            ? QStringLiteral("Select a track from Library or drop audio files")
            : QString::fromStdString(track_.displayArtist());
        QFont artistFont = makeUiFont(17, QFont::Medium);
        p.setFont(artistFont);
        p.setPen(empty ? pal.textSecondary : lerpColor(pal.textPrimary, pal.textSecondary, 0.28));
        const QFontMetricsF afm(artistFont);
        p.drawText(QRectF(0.0, y, w, afm.height()),
                   Qt::AlignLeft | Qt::AlignVCenter,
                   afm.elidedText(artistText, Qt::ElideRight, std::max(100.0, w)));
        y += afm.height() + 4.0;

        // 4. Album · Year (13.5px Normal, secondary)
        if (!empty) {
            QString alb = QString::fromStdString(track_.displayAlbum());
            if (track_.year > 0) alb += QString("  ·  %1").arg(track_.year);
            QFont albFont = makeUiFont(13, QFont::Normal);
            p.setFont(albFont);
            p.setPen(pal.textSecondary);
            const QFontMetricsF bfm(albFont);
            p.drawText(QRectF(0.0, y, w, bfm.height()),
                       Qt::AlignLeft | Qt::AlignVCenter,
                       bfm.elidedText(alb, Qt::ElideRight, std::max(100.0, w)));
            y += bfm.height() + 14.0;

            // 5. Matte Hardware Signal Spec Strip (32px, 1px hairline cells, tabular mono)
            struct Cell { QString text; QColor fg; };
            QVector<Cell> cells;
            QString codec = QString::fromStdString(track_.codec).toUpper();
            if (codec.isEmpty()) codec = QStringLiteral("PCM");
            cells.push_back({codec, pal.textPrimary});

            QString rateFmt;
            if (track_.bitDepth > 0 && track_.sampleRate > 0) {
                rateFmt = QString("%1-BIT / %2").arg(track_.bitDepth)
                              .arg(QString::fromStdString(formatRateKhz(track_.sampleRate)));
            } else if (track_.sampleRate > 0) {
                rateFmt = QString::fromStdString(formatRateKhz(track_.sampleRate));
            }
            if (!rateFmt.isEmpty()) cells.push_back({rateFmt, pal.textSecondary});

            if (track_.dynamicRangeDb > 0.1) {
                cells.push_back({QString("DR%1").arg(static_cast<int>(std::round(track_.dynamicRangeDb))),
                                 track_.dynamicRangeDb >= 11.0 ? pal.accentBitPerfect : pal.textSecondary});
            }
            if (outFmt_.sampleRate > 0) {
                cells.push_back({bitPerfect_ ? QStringLiteral("BIT-PERFECT") : QStringLiteral("64-BIT DSP"),
                                 bitPerfect_ ? pal.accentBitPerfect : pal.textSecondary});
            }
            if (hwVolume_) {
                cells.push_back({QStringLiteral("HW VOL"), pal.textPrimary});
            }

            QFont cellFont = makeMonoFont(10, true);
            cellFont.setLetterSpacing(QFont::AbsoluteSpacing, 0.4);
            const QFontMetricsF cfm(cellFont);
            const double barH = 30.0;
            double totalW = 0.0;
            QVector<double> widths;
            widths.reserve(cells.size());
            for (const auto& c : cells) {
                const double cw = std::ceil(cfm.horizontalAdvance(c.text)) + 20.0;
                widths.push_back(cw);
                totalW += cw;
            }
            const double drawW = std::min(totalW, w);
            const QRectF barRect(0.0, y, drawW, barH);
            p.setPen(QPen(pal.hairlineStrong, 1.0));
            p.setBrush(pal.bgSurface);
            p.drawRoundedRect(barRect.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);

            p.setFont(cellFont);
            double cx = 0.0;
            for (int i = 0; i < cells.size(); ++i) {
                if (cx + widths[i] > drawW + 0.5) break;
                if (i > 0) {
                    p.setPen(QPen(pal.hairline, 1.0));
                    p.drawLine(QPointF(cx, y + 6.0), QPointF(cx, y + barH - 6.0));
                }
                p.setPen(cells[i].fg);
                p.drawText(QRectF(cx, y, widths[i], barH), Qt::AlignCenter, cells[i].text);
                cx += widths[i];
            }
        }
        p.restore();
    }

private:
    static QStringList wrapUpToTwoLines(const QString& text, const QFont& font, double maxW) {
        QStringList out;
        if (text.isEmpty()) return out;
        QTextLayout layout(text, font);
        layout.beginLayout();
        for (int i = 0; i < 2; ++i) {
            QTextLine line = layout.createLine();
            if (!line.isValid()) break;
            line.setLineWidth(maxW);
            QString s = text.mid(line.textStart(), line.textLength()).trimmed();
            if (i == 1 && (line.textStart() + line.textLength() < text.length())) {
                s = QFontMetricsF(font).elidedText(text.mid(line.textStart()).trimmed(), Qt::ElideRight, maxW);
            }
            out.push_back(s);
        }
        layout.endLayout();
        return out;
    }

    void recalcHeight() {
        const bool empty = (track_.path.empty() && track_.title.empty());
        const QString titleText = empty ? QStringLiteral("Nothing Playing")
                                        : QString::fromStdString(track_.displayTitle());
        const QFont titleFont = makeUiFont(24, QFont::Bold);
        const QStringList lines = wrapUpToTwoLines(titleText, titleFont, std::max(160.0, static_cast<double>(width())));
        const int nLines = std::max(1, static_cast<int>(lines.size()));
        const double titleH = nLines * QFontMetricsF(titleFont).lineSpacing();
        const int desired = static_cast<int>(std::ceil(22.0 + titleH + 6.0 + 24.0 + (empty ? 12.0 : (22.0 + 14.0 + 32.0 + 4.0))));
        if (height() != desired) setFixedHeight(std::max(110, desired));
    }

    void ensureAnim() {
        if (animSub_ != 0) return;
        animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
            const bool a = slideY_.step(dt);
            const bool b = alpha_.step(dt);
            update();
            if (!a && !b) animSub_ = 0;
            return a || b;
        });
    }

    TrackRecord track_;
    std::string lastKey_;
    PlaybackState state_ = PlaybackState::Stopped;
    bool bitPerfect_ = false;
    StreamFormat outFmt_{};
    bool hwVolume_ = false;

    SpringValue slideY_{0.0, SpringParams::Fluid()};
    SpringValue alpha_{1.0, SpringParams::Fluid()};
    uint64_t animSub_ = 0;
};

NowPlayingWidget::NowPlayingWidget(QWidget* parent)
    : QWidget(parent) {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Unified 52px header
    auto* hdr = new QWidget();
    hdr->setFixedHeight(52);
    auto* hLay = new QHBoxLayout(hdr);
    hLay->setContentsMargins(24, 0, 24, 0);
    hLay->setSpacing(10);
    auto* pageTitle = new QLabel("Now Playing");
    pageTitle->setObjectName("viewTitle");
    hLay->addWidget(pageTitle);
    hLay->addStretch();

    statusLabel_ = new QLabel();
    statusLabel_->setObjectName("subtle");
    hLay->addWidget(statusLabel_);

    rightSwitch_ = new SegmentedSwitchWidget({"Lyrics", "Details"});
    rightSwitch_->setCompact(true);
    connect(rightSwitch_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        if (rightStack_) rightStack_->setCurrentIndex(idx);
    });
    hLay->addWidget(rightSwitch_);

    auto* expBtn = new IconButton(IconId::Expand);
    expBtn->setFixedSize(28, 28);
    expBtn->setIconSizePx(14);
    expBtn->setToolTip("Focus Lyrics Overlay (Ctrl+L)");
    expBtn->setAccessibleName("Focus Lyrics");
    connect(expBtn, &IconButton::clicked, this, &NowPlayingWidget::expandLyricsRequested);
    hLay->addWidget(expBtn);
    root->addWidget(hdr);

    auto* topDiv = new QFrame();
    topDiv->setObjectName("hairline");
    topDiv->setFixedHeight(1);
    root->addWidget(topDiv);

    // Grounded two-column Studio Stage:
    // Left (45%): Large Album Art + Track Identity + Signal Path Spec + Productive Action Strip
    // Right (55%): Full-height matte #rackModule card hosting Lyrics | Details & Up Next
    auto* stage = new QHBoxLayout();
    stage->setContentsMargins(24, 20, 24, 20);
    stage->setSpacing(24);

    // Left editorial column
    auto* leftCol = new QVBoxLayout();
    leftCol->setContentsMargins(0, 0, 0, 0);
    leftCol->setSpacing(14);

    artWidget_ = new LargeArtworkWidget();
    artWidget_->setMinimumSize(210, 210);
    leftCol->addWidget(artWidget_, 1);

    heroWidget_ = new TrackHeroDisplayWidget();
    heroWidget_->onSpecClicked = [this]() { emit signalPathRequested(); };
    leftCol->addWidget(heroWidget_);

    // Compact productive action bar
    auto* actRow = new QHBoxLayout();
    actRow->setContentsMargins(0, 0, 0, 0);
    actRow->setSpacing(6);

    favBtn_ = new IconButton(IconId::Heart);
    favBtn_->setCheckedIconId(IconId::HeartFilled);
    favBtn_->setCheckable(true);
    favBtn_->setFixedSize(32, 30);
    favBtn_->setIconSizePx(15);
    favBtn_->setStyleKind(IconButton::Style::Tonal);
    favBtn_->setToolTip("Favorite");
    favBtn_->setAccessibleName("Favorite Track");
    connect(favBtn_, &IconButton::clicked, this, &NowPlayingWidget::favoriteClicked);

    auto* bmBtn = new IconButton(IconId::Bookmark);
    bmBtn->setFixedSize(32, 30);
    bmBtn->setIconSizePx(15);
    bmBtn->setStyleKind(IconButton::Style::Tonal);
    bmBtn->setToolTip("Add bookmark at current timestamp");
    bmBtn->setAccessibleName("Bookmark Timestamp");
    connect(bmBtn, &IconButton::clicked, this, &NowPlayingWidget::bookmarkClicked);

    auto* tagBtn = new IconButton(IconId::Tag, "Tags", IconButton::Style::Tonal);
    tagBtn->setFixedHeight(30);
    tagBtn->setIconSizePx(13);
    connect(tagBtn, &IconButton::clicked, this, &NowPlayingWidget::editTagsClicked);

    auto* mashBtn = new QPushButton("Mashup ▾");
    mashBtn->setFixedHeight(30);
    mashBtn->setToolTip("Send this track straight into Quick Mashup (Vocals or Instrumental)");
    connect(mashBtn, &QPushButton::clicked, this, [this, mashBtn]() {
        if (currentTrack_.path.empty()) return;
        QMenu m(this);
        QAction* voc = m.addAction("Load as Vocals (Deck A)");
        QAction* inst = m.addAction("Load as Instrumental (Deck B)");
        QAction* chosen = m.exec(mashBtn->mapToGlobal(QPoint(0, mashBtn->height() + 2)));
        if (chosen == voc) emit openInMashupRequested(currentTrack_, true);
        else if (chosen == inst) emit openInMashupRequested(currentTrack_, false);
    });

    auto* fetchBtn = new QPushButton("Fetch ▾");
    fetchBtn->setFixedHeight(30);
    fetchBtn->setToolTip("Fetch lyrics, artwork, or metadata online");
    connect(fetchBtn, &QPushButton::clicked, this, [this, fetchBtn]() {
        if (currentTrack_.path.empty()) return;
        QMenu m(this);
        QAction* lyr = m.addAction("Lyrics (LRCLIB)");
        QAction* art = m.addAction("Artwork (Cover Art / iTunes)");
        QAction* meta = m.addAction("Metadata (MusicBrainz)");
        QAction* chosen = m.exec(fetchBtn->mapToGlobal(QPoint(0, fetchBtn->height() + 2)));
        if (chosen == lyr) emit fetchLyricsRequested();
        else if (chosen == art) emit fetchArtworkRequested();
        else if (chosen == meta) emit fetchMetadataRequested();
    });

    actRow->addWidget(favBtn_);
    actRow->addWidget(bmBtn);
    actRow->addWidget(tagBtn);
    actRow->addWidget(mashBtn);
    actRow->addWidget(fetchBtn);
    actRow->addStretch();
    leftCol->addLayout(actRow);
    stage->addLayout(leftCol, 45);

    // Right studio panel (#rackModule card with Lyrics | Details)
    auto* rightCard = new QFrame();
    rightCard->setObjectName("rackModule");
    auto* rcLay = new QVBoxLayout(rightCard);
    rcLay->setContentsMargins(18, 16, 18, 16);
    rcLay->setSpacing(0);

    rightStack_ = new QStackedWidget();

    // Page 0: Full-height Lyrics
    auto* lyrPage = new QWidget();
    auto* lpLay = new QVBoxLayout(lyrPage);
    lpLay->setContentsMargins(0, 0, 0, 0);
    lpLay->setSpacing(10);
    lyricsWidget_ = new LyricsWidget(false);
    connect(lyricsWidget_, &LyricsWidget::seekRequested, this, &NowPlayingWidget::seekRequested);
    lpLay->addWidget(lyricsWidget_, 1);

    emptyLyricsBar_ = new QWidget();
    auto* elbLay = new QHBoxLayout(emptyLyricsBar_);
    elbLay->setContentsMargins(0, 0, 0, 0);
    auto* fLyrInline = new QPushButton("Fetch Synced Lyrics Online");
    fLyrInline->setFixedHeight(28);
    connect(fLyrInline, &QPushButton::clicked, this, &NowPlayingWidget::fetchLyricsRequested);
    elbLay->addWidget(fLyrInline);
    elbLay->addStretch();
    emptyLyricsBar_->hide();
    lpLay->addWidget(emptyLyricsBar_);
    rightStack_->addWidget(lyrPage);

    // Page 1: Details & Up Next
    auto* detScroll = new QScrollArea();
    detScroll->setWidgetResizable(true);
    detScroll->setFrameShape(QFrame::NoFrame);
    SmoothScrollFilter::attach(detScroll);
    auto* detPage = new QWidget();
    auto* dpLay = new QVBoxLayout(detPage);
    dpLay->setContentsMargins(0, 0, 0, 0);
    dpLay->setSpacing(14);

    auto addDetSection = [&](const QString& hdrText, QLabel** outBody) {
        auto* col = new QVBoxLayout();
        col->setSpacing(4);
        auto* h = new QLabel(hdrText);
        h->setObjectName("sectionLabel");
        auto* body = new QLabel("—");
        body->setObjectName("mono");
        body->setWordWrap(true);
        body->setTextInteractionFlags(Qt::TextSelectableByMouse);
        col->addWidget(h);
        col->addWidget(body);
        dpLay->addLayout(col);
        *outBody = body;
    };

    addDetSection("STREAM & FORMAT", &specFormatLabel_);
    auto* d1 = new QFrame(); d1->setObjectName("hairline"); d1->setFixedHeight(1); dpLay->addWidget(d1);
    addDetSection("LOUDNESS & DYNAMIC RANGE", &specLoudnessLabel_);
    auto* d2 = new QFrame(); d2->setObjectName("hairline"); d2->setFixedHeight(1); dpLay->addWidget(d2);
    addDetSection("TEMPO & HARMONIC KEY", &specAnalysisLabel_);
    auto* d3 = new QFrame(); d3->setObjectName("hairline"); d3->setFixedHeight(1); dpLay->addWidget(d3);

    addDetSection("FILE LOCATION", &specPathLabel_);
    auto* fileBtnRow = new QHBoxLayout();
    fileBtnRow->setSpacing(8);
    auto* openDirBtn = new QPushButton("Open Folder");
    openDirBtn->setFixedHeight(26);
    connect(openDirBtn, &QPushButton::clicked, this, [this]() {
        if (currentTrack_.path.empty()) return;
        const QString dir = QFileInfo(QString::fromStdString(currentTrack_.path)).absolutePath();
        QDesktopServices::openUrl(QUrl::fromLocalFile(dir));
    });
    auto* copyBtn = new QPushButton("Copy Path");
    copyBtn->setFixedHeight(26);
    connect(copyBtn, &QPushButton::clicked, this, [this]() {
        if (currentTrack_.path.empty()) return;
        if (auto* cb = QGuiApplication::clipboard()) {
            cb->setText(QString::fromStdString(currentTrack_.path));
            setFetchStatus("Copied path");
        }
    });
    fileBtnRow->addWidget(openDirBtn);
    fileBtnRow->addWidget(copyBtn);
    fileBtnRow->addStretch();
    dpLay->addLayout(fileBtnRow);

    auto* d4 = new QFrame(); d4->setObjectName("hairline"); d4->setFixedHeight(1); dpLay->addWidget(d4);
    auto* unHdr = new QLabel("UP NEXT");
    unHdr->setObjectName("sectionLabel");
    dpLay->addWidget(unHdr);
    upNextList_ = new QListWidget();
    upNextList_->setMinimumHeight(110);
    upNextList_->setMaximumHeight(180);
    SmoothScrollFilter::attach(upNextList_);
    connect(upNextList_, &QListWidget::itemClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        bool ok = false;
        const int idx = item->data(Qt::UserRole).toInt(&ok);
        if (ok && idx >= 0) emit jumpToQueueIndexRequested(idx);
    });
    dpLay->addWidget(upNextList_);
    dpLay->addStretch();

    detScroll->setWidget(detPage);
    rightStack_->addWidget(detScroll);
    rcLay->addWidget(rightStack_, 1);
    stage->addWidget(rightCard, 55);

    root->addLayout(stage, 1);
}

void NowPlayingWidget::setRightPanelMode(int mode) {
    const int idx = std::clamp(mode, 0, 1);
    if (rightSwitch_) rightSwitch_->setCurrentIndex(idx, false);
    if (rightStack_) rightStack_->setCurrentIndex(idx);
}

void NowPlayingWidget::setTrack(const TrackRecord& track, const QPixmap& cover) {
    currentTrack_ = track;
    trackBpm_ = 0.0;
    trackKey_ = -1;
    heroWidget_->setTrack(track);
    heroWidget_->setPlaybackMeta(bitPerfect_, outFmt_, hwVolume_);
    artWidget_->setPixmap(cover, true);
    setFavorite(track.favorite);
    refreshDetailsPanel();
}

void NowPlayingWidget::setTrackAnalysis(double bpm, int musicalKey) {
    trackBpm_ = bpm;
    trackKey_ = musicalKey;
    refreshDetailsPanel();
}

void NowPlayingWidget::setUpNext(const std::vector<TrackRecord>& queue, int currentIndex) {
    if (!upNextList_) return;
    upNextList_->clear();
    if (queue.empty() || currentIndex < 0) {
        auto* hint = new QListWidgetItem("Queue is empty.");
        hint->setFlags(Qt::NoItemFlags);
        upNextList_->addItem(hint);
        return;
    }
    int added = 0;
    for (int i = currentIndex + 1; i < static_cast<int>(queue.size()) && added < 5; ++i, ++added) {
        const auto& t = queue[i];
        auto* item = new QListWidgetItem(
            QString("%1.  %2  —  %3   (%4)")
                .arg(i + 1)
                .arg(QString::fromStdString(t.displayTitle()),
                     QString::fromStdString(t.displayArtist()),
                     formatTimeSec(t.durationSec)));
        item->setData(Qt::UserRole, i);
        upNextList_->addItem(item);
    }
    if (added == 0) {
        auto* hint = new QListWidgetItem("End of queue.");
        hint->setFlags(Qt::NoItemFlags);
        upNextList_->addItem(hint);
    }
}

void NowPlayingWidget::refreshDetailsPanel() {
    if (!specFormatLabel_) return;
    if (currentTrack_.path.empty() && currentTrack_.title.empty()) {
        specFormatLabel_->setText("—");
        specLoudnessLabel_->setText("—");
        specAnalysisLabel_->setText("—");
        specPathLabel_->setText("—");
        return;
    }
    const double mb = static_cast<double>(currentTrack_.fileSize) / (1024.0 * 1024.0);
    QString fmt = QString("%1  ·  %2-bit / %3  ·  %4 ch")
        .arg(QString::fromStdString(currentTrack_.codec).toUpper())
        .arg(currentTrack_.bitDepth)
        .arg(QString::fromStdString(formatRateKhz(currentTrack_.sampleRate)))
        .arg(currentTrack_.channels > 0 ? currentTrack_.channels : 2);
    if (currentTrack_.bitrateKbps > 0) fmt += QString("  ·  %1 kbps").arg(currentTrack_.bitrateKbps);
    if (mb > 0.01) fmt += QString("  ·  %1 MB").arg(mb, 0, 'f', 2);
    specFormatLabel_->setText(fmt);

    QStringList loud;
    if (std::abs(currentTrack_.integratedLufs) > 0.01) {
        loud << QString("%1 LUFS").arg(currentTrack_.integratedLufs, 0, 'f', 1);
    }
    if (std::abs(currentTrack_.truePeakDbtp) > 0.001) {
        loud << QString("TP %1 dBTP").arg(currentTrack_.truePeakDbtp, 0, 'f', 1);
    }
    if (currentTrack_.dynamicRangeDb > 0.1) {
        loud << QString("DR%1").arg(static_cast<int>(std::round(currentTrack_.dynamicRangeDb)));
    }
    if (currentTrack_.hasRgTrack) {
        loud << QString("RG %1%2 dB").arg(currentTrack_.rgTrackGainDb >= 0 ? "+" : "").arg(currentTrack_.rgTrackGainDb, 0, 'f', 1);
    }
    specLoudnessLabel_->setText(loud.isEmpty() ? "Not analyzed yet (Library → Analyze Loudness)" : loud.join("   ·   "));

    QStringList an;
    if (trackBpm_ > 10.0) an << QString("%1 BPM").arg(trackBpm_, 0, 'f', 1);
    if (trackKey_ >= 0) an << QString::fromStdString(BpmKeyAnalyzer::keyName(trackKey_));
    specAnalysisLabel_->setText(an.isEmpty() ? "Not analyzed yet (Remix → Scan Library BPM / Key)" : an.join("   ·   "));

    specPathLabel_->setText(currentTrack_.path.empty() ? "—" : QString::fromStdString(currentTrack_.path));
}

void NowPlayingWidget::setArtwork(const QPixmap& cover) {
    artWidget_->setPixmap(cover, true);
}

void NowPlayingWidget::setPlaybackMeta(bool bitPerfect, const StreamFormat& outFmt, bool hwVolume) {
    bitPerfect_ = bitPerfect;
    outFmt_ = outFmt;
    hwVolume_ = hwVolume;
    heroWidget_->setPlaybackMeta(bitPerfect, outFmt, hwVolume);
}

void NowPlayingWidget::setPlayingState(PlaybackState state) {
    if (playState_ == state) return;
    playState_ = state;
    artWidget_->setPlaying(state == PlaybackState::Playing);
    heroWidget_->setPlayingState(state);
}

void NowPlayingWidget::setLyrics(const LyricsDocument& doc, const QString& trackTitle) {
    if (lyricsWidget_) lyricsWidget_->setLyrics(doc, trackTitle);
    if (emptyLyricsBar_) emptyLyricsBar_->setVisible(doc.lines.empty() && !currentTrack_.path.empty());
}

void NowPlayingWidget::updateLyricPosition(double posSec) {
    if (lyricsWidget_) lyricsWidget_->updatePosition(posSec);
}

void NowPlayingWidget::setFavorite(bool fav) {
    if (favBtn_) {
        favBtn_->setActiveColor(themePalette().accent);
        favBtn_->setChecked(fav);
    }
}

void NowPlayingWidget::setFetchStatus(const QString& status) {
    if (statusLabel_) statusLabel_->setText(status);
}

void NowPlayingWidget::refreshTheme() {
    if (lyricsWidget_) lyricsWidget_->applyThemeRefresh();
    if (favBtn_) favBtn_->setActiveColor(themePalette().accent);
    if (heroWidget_) heroWidget_->update();
    if (artWidget_) artWidget_->update();
    update();
}

} // namespace harmonious::ui
