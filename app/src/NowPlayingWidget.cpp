#include "NowPlayingWidget.h"
#include "IconButton.h"
#include "IconEngine.h"
#include "LyricsWidget.h"
#include "Motion.h"
#include "Theme.h"

#include <QFontMetrics>
#include <QFrame>
#include <QHBoxLayout>
#include <QPainter>
#include <QPainterPath>
#include <QTextLayout>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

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
        return std::clamp(std::min(static_cast<double>(width()) - 8.0,
                                   static_cast<double>(height()) - 20.0),
                          220.0, 440.0);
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
    }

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

        // 2. Hero Title (28px Bold, up to 2 clean wrapped lines, elided past 2 lines)
        const QString titleText = empty ? QStringLiteral("Nothing Playing")
                                        : QString::fromStdString(track_.displayTitle());
        QFont titleFont = makeUiFont(28, QFont::Bold);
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
        const QFont titleFont = makeUiFont(28, QFont::Bold);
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
    hLay->setContentsMargins(28, 0, 28, 0);
    auto* pageTitle = new QLabel("Now Playing");
    pageTitle->setObjectName("viewTitle");
    hLay->addWidget(pageTitle);
    hLay->addStretch();

    statusLabel_ = new QLabel();
    statusLabel_->setObjectName("subtle");
    hLay->addWidget(statusLabel_);
    hLay->addSpacing(8);

    lyricsToggleBtn_ = new IconButton(IconId::Lyrics, "Lyrics", IconButton::Style::Tonal);
    lyricsToggleBtn_->setCheckable(true);
    lyricsToggleBtn_->setChecked(true);
    lyricsToggleBtn_->setFixedHeight(28);
    lyricsToggleBtn_->setIconSizePx(14);
    connect(lyricsToggleBtn_, &IconButton::toggled, this, &NowPlayingWidget::setLyricsExpanded);
    hLay->addWidget(lyricsToggleBtn_);
    root->addWidget(hdr);

    auto* topDiv = new QFrame();
    topDiv->setObjectName("hairline");
    topDiv->setFixedHeight(1);
    root->addWidget(topDiv);

    // Horizontal Studio Stage: Large responsive artwork (left) | Hero track header + actions + synced lyrics (right)
    auto* stage = new QHBoxLayout();
    stage->setContentsMargins(28, 24, 28, 24);
    stage->setSpacing(28);

    artWidget_ = new LargeArtworkWidget();
    stage->addWidget(artWidget_, 46);

    auto* rightWrap = new QWidget();
    auto* rightCol = new QVBoxLayout(rightWrap);
    rightCol->setContentsMargins(0, 6, 0, 0);
    rightCol->setSpacing(0);

    rightCol->addStretch(1);

    heroWidget_ = new TrackHeroDisplayWidget();
    rightCol->addWidget(heroWidget_);
    rightCol->addSpacing(14);

    // Single crisp action bar: local library actions | online fetchers
    auto* actRow = new QHBoxLayout();
    actRow->setContentsMargins(0, 0, 0, 0);
    actRow->setSpacing(8);

    favBtn_ = new IconButton(IconId::Heart);
    favBtn_->setCheckedIconId(IconId::HeartFilled);
    favBtn_->setCheckable(true);
    favBtn_->setFixedSize(34, 30);
    favBtn_->setIconSizePx(15);
    favBtn_->setStyleKind(IconButton::Style::Tonal);
    favBtn_->setToolTip("Favorite");
    connect(favBtn_, &IconButton::clicked, this, &NowPlayingWidget::favoriteClicked);

    auto* bmBtn = new IconButton(IconId::Bookmark);
    bmBtn->setFixedSize(34, 30);
    bmBtn->setIconSizePx(15);
    bmBtn->setStyleKind(IconButton::Style::Tonal);
    bmBtn->setToolTip("Add bookmark");
    connect(bmBtn, &IconButton::clicked, this, &NowPlayingWidget::bookmarkClicked);

    auto* tagBtn = new IconButton(IconId::Tag, "Tags", IconButton::Style::Tonal);
    tagBtn->setFixedHeight(30);
    tagBtn->setIconSizePx(14);
    connect(tagBtn, &IconButton::clicked, this, &NowPlayingWidget::editTagsClicked);

    actRow->addWidget(favBtn_);
    actRow->addWidget(bmBtn);
    actRow->addWidget(tagBtn);

    auto* sepV = new QFrame();
    sepV->setObjectName("hairline");
    sepV->setFixedSize(1, 18);
    actRow->addSpacing(4);
    actRow->addWidget(sepV);
    actRow->addSpacing(4);

    auto* fLyrBtn = new IconButton(IconId::Globe, "Lyrics", IconButton::Style::Ghost);
    fLyrBtn->setFixedHeight(28);
    fLyrBtn->setIconSizePx(13);
    fLyrBtn->setToolTip("Fetch synced lyrics from LRCLIB");
    connect(fLyrBtn, &IconButton::clicked, this, &NowPlayingWidget::fetchLyricsRequested);

    auto* fArtBtn = new IconButton(IconId::ImageIcon, "Artwork", IconButton::Style::Ghost);
    fArtBtn->setFixedHeight(28);
    fArtBtn->setIconSizePx(13);
    fArtBtn->setToolTip("Fetch high-res cover art");
    connect(fArtBtn, &IconButton::clicked, this, &NowPlayingWidget::fetchArtworkRequested);

    auto* fMetaBtn = new IconButton(IconId::Download, "Metadata", IconButton::Style::Ghost);
    fMetaBtn->setFixedHeight(28);
    fMetaBtn->setIconSizePx(13);
    fMetaBtn->setToolTip("Fetch recording tags from MusicBrainz");
    connect(fMetaBtn, &IconButton::clicked, this, &NowPlayingWidget::fetchMetadataRequested);

    actRow->addWidget(fLyrBtn);
    actRow->addWidget(fArtBtn);
    actRow->addWidget(fMetaBtn);
    actRow->addStretch();
    rightCol->addLayout(actRow);

    rightCol->addSpacing(16);
    lyricsDivider_ = new QFrame();
    lyricsDivider_->setObjectName("hairline");
    lyricsDivider_->setFixedHeight(1);
    rightCol->addWidget(lyricsDivider_);

    // Smoothly collapsible synced lyrics pane
    lyricsContainer_ = new QWidget();
    auto* lLay = new QVBoxLayout(lyricsContainer_);
    lLay->setContentsMargins(0, 12, 0, 0);
    lLay->setSpacing(0);
    lyricsWidget_ = new LyricsWidget(false);
    connect(lyricsWidget_, &LyricsWidget::seekRequested, this, &NowPlayingWidget::seekRequested);
    lLay->addWidget(lyricsWidget_, 1);
    rightCol->addWidget(lyricsContainer_, 4);

    rightCol->addStretch(1);
    stage->addWidget(rightWrap, 54);
    root->addLayout(stage, 1);
}

void NowPlayingWidget::setLyricsExpanded(bool expanded) {
    lyricsOpen_ = expanded;
    const double target = expanded ? 1.0 : 0.0;
    lyricsReveal_.setTarget(target);
    if (expanded) {
        lyricsContainer_->show();
        lyricsDivider_->show();
    }
    if (MotionClock::instantMode()) {
        lyricsReveal_.snap(target);
        lyricsContainer_->setMaximumHeight(expanded ? 16777215 : 0);
        lyricsContainer_->setVisible(expanded);
        lyricsDivider_->setVisible(expanded);
        return;
    }
    if (lyricsAnimSub_ != 0) return;
    lyricsAnimSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool alive = lyricsReveal_.step(dt);
        const double t = std::clamp(lyricsReveal_.value(), 0.0, 1.0);
        const int maxH = static_cast<int>(std::round(t * 420.0));
        lyricsContainer_->setMaximumHeight(std::max(0, maxH));
        if (!alive) {
            if (lyricsOpen_) {
                lyricsContainer_->setMaximumHeight(16777215);
            } else {
                lyricsContainer_->hide();
                lyricsDivider_->hide();
            }
            lyricsAnimSub_ = 0;
        }
        return alive;
    });
}

void NowPlayingWidget::setTrack(const TrackRecord& track, const QPixmap& cover) {
    currentTrack_ = track;
    heroWidget_->setTrack(track);
    heroWidget_->setPlaybackMeta(bitPerfect_, outFmt_, hwVolume_);
    artWidget_->setPixmap(cover, true);
    setFavorite(track.favorite);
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
