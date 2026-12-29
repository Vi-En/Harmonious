#include "DspStudioWidget.h"
#include "AnimatedStackWidget.h"
#include "EqCurveWidget.h"
#include "IconButton.h"
#include "Motion.h"
#include "NumericScrubberWidget.h"
#include "RotaryKnobWidget.h"
#include "SegmentedSwitchWidget.h"
#include "SettingsStore.h"
#include "TactileToggleWidget.h"
#include "Theme.h"

#include "harmonious/dsp/AutoEqParser.h"
#include "harmonious/dsp/Crossfeed64.h"

#include <QFileDialog>
#include <QFontMetrics>
#include <QFrame>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QInputDialog>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace harmonious::ui {

// Unified Interactive Signal-Chain Bar: single row replacing BOTH duplicate headings & dual nav bars!
class SignalChainBarWidget : public QWidget {
public:
    explicit SignalChainBarWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setFixedHeight(52);
        setMouseTracking(true);
        setCursor(Qt::PointingHandCursor);
        labels_ = {"EQ", "FIR", "Spatial", "Dynamics", "Rate/DSD"};
        enabled_.fill(false);
        recomputeRects();
    }

    void setActiveIndex(int idx) {
        const int clamped = std::clamp(idx, 0, 4);
        if (activeIdx_ == clamped) return;
        activeIdx_ = clamped;
        animateUnderline();
    }

    void setStageEnabled(int idx, bool on) {
        if (idx < 0 || idx >= 5) return;
        if (enabled_[idx] != on) {
            enabled_[idx] = on;
            update();
        }
    }

        QSize sizeHint() const override { return QSize(380, 52); }

    std::function<void(int)> onStageSelected;
    std::function<void(int)> onStageLedClicked;

protected:
    void resizeEvent(QResizeEvent*) override {
        recomputeRects();
        snapUnderline();
    }

    void mouseMoveEvent(QMouseEvent* e) override {
        int h = -1;
        for (int i = 0; i < 5; ++i) {
            if (rects_[i].contains(e->position())) { h = i; break; }
        }
        if (h != hoverIdx_) {
            hoverIdx_ = h;
            update();
        }
    }

    void leaveEvent(QEvent*) override {
        if (hoverIdx_ != -1) { hoverIdx_ = -1; update(); }
    }

    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() != Qt::LeftButton) return;
        for (int i = 0; i < 5; ++i) {
            if (rects_[i].contains(e->position())) {
                if (onStageSelected) onStageSelected(i);
                return;
            }
        }
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);

        const auto& pal = themePalette();
        if (!init_) {
            recomputeRects();
            snapUnderline();
        }

        // Clean dot-free stage strip: highlight active text + subtle underline indicator only
        for (int i = 0; i < 5; ++i) {
            const bool active = (i == activeIdx_);
            const bool hovered = (i == hoverIdx_);
            const QRectF& r = rects_[i];

            QFont f = makeUiFont(12, active ? QFont::DemiBold : (enabled_[i] ? QFont::Medium : QFont::Normal));
            p.setFont(f);
            QColor fg = active ? pal.textPrimary
                      : hovered ? pal.textPrimary
                      : enabled_[i] ? pal.textPrimary
                                    : pal.textSecondary;
            p.setPen(fg);
            p.drawText(r, Qt::AlignCenter, labels_[i]);
        }

        // Spring-gliding 2px bottom indicator bar
        p.setPen(Qt::NoPen);
        p.setBrush(pal.accent);
        p.drawRoundedRect(QRectF(underX_.value(), height() - 2.0, std::max(12.0, underW_.value()), 2.0), 1.0, 1.0);
    }

private:
    void recomputeRects() {
        QFontMetrics fm(makeUiFont(12, QFont::DemiBold));
        const double avail = std::max(260.0, static_cast<double>(width()) - 4.0);
        double textSum = 0.0;
        for (int i = 0; i < 5; ++i) textSum += fm.horizontalAdvance(labels_[i]) + 14.0;
        const double gap = std::clamp((avail - textSum) / 4.0, 6.0, 22.0);
        double x = 2.0;
        for (int i = 0; i < 5; ++i) {
            const double w = fm.horizontalAdvance(labels_[i]) + 14.0;
            rects_[i] = QRectF(x, 0.0, w, height());
            x += w + gap;
        }
    }

    void snapUnderline() {
        const QRectF& r = rects_[activeIdx_];
        underX_.snap(r.left() + 4.0);
        underW_.snap(r.width() - 8.0);
        init_ = true;
    }

    void animateUnderline() {
        const QRectF& r = rects_[activeIdx_];
        underX_.setTarget(r.left() + 4.0);
        underW_.setTarget(r.width() - 8.0);
        if (MotionClock::instantMode()) {
            snapUnderline();
            update();
            return;
        }
        if (animSub_ != 0) return;
        animSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
            const bool a = underX_.step(dt);
            const bool b = underW_.step(dt);
            update();
            const bool keep = a || b;
            if (!keep) animSub_ = 0;
            return keep;
        });
    }

    QStringList labels_;
    std::array<QRectF, 5> rects_{};
    std::array<bool, 5> enabled_{};
    int activeIdx_ = 0;
    int hoverIdx_ = -1;
    bool init_ = false;
    SpringValue underX_{0.0, SpringParams::Snappy()};
    SpringValue underW_{30.0, SpringParams::Snappy()};
    uint64_t animSub_ = 0;
};

namespace {

QFrame* makeModule(const QString& title, QVBoxLayout** outLay) {
    auto* f = new QFrame();
    f->setObjectName("rackModule");
    auto* l = new QVBoxLayout(f);
    l->setContentsMargins(18, 16, 18, 16);
    l->setSpacing(12);
    auto* lbl = new QLabel(title.toUpper());
    lbl->setObjectName("moduleTitle");
    l->addWidget(lbl);
    *outLay = l;
    return f;
}

QScrollArea* wrapInScroll(QWidget* content) {
    auto* sa = new QScrollArea();
    sa->setWidgetResizable(true);
    sa->setFrameShape(QFrame::NoFrame);
    sa->setWidget(content);
    SmoothScrollFilter::attach(sa);
    return sa;
}

QString chipHzLabel(double f) {
    if (f >= 1000.0) return QString::number(f / 1000.0, 'f', f >= 10000.0 ? 1 : 1) + "k";
    return QString::number(static_cast<int>(std::round(f)));
}

// Compact tactile chip for the 60-band EQ rail.
class BandChipWidget : public QWidget {
public:
    BandChipWidget(int idx, double freqHz, bool enabled, bool selected, QWidget* parent = nullptr)
        : QWidget(parent), idx_(idx), freqHz_(freqHz), enabled_(enabled), selected_(selected) {
        setFixedHeight(28);
        setCursor(Qt::PointingHandCursor);
        setAttribute(Qt::WA_Hover, true);
        label_ = QString("%1 · %2").arg(idx + 1).arg(chipHzLabel(freqHz));
        QFontMetrics fm(makeMonoFont(10, true));
        setFixedWidth(std::max(60, 22 + fm.horizontalAdvance(label_) + 10));
    }

    std::function<void(int)> onClicked;

protected:
    void enterEvent(QEnterEvent*) override { hover_ = true; update(); }
    void leaveEvent(QEvent*) override { hover_ = false; update(); }
    void mousePressEvent(QMouseEvent* e) override {
        if (e->button() == Qt::LeftButton && onClicked) onClicked(idx_);
    }

    void paintEvent(QPaintEvent*) override {
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        const auto& pal = themePalette();
        const QRectF r = QRectF(rect()).adjusted(0.5, 0.5, -0.5, -0.5);

        QColor bg = selected_ ? pal.bgElevated : (hover_ ? pal.bgHover : pal.bgSurface);
        QColor bd = selected_ ? pal.accent : (hover_ ? pal.hairlineStrong : pal.hairline);
        p.setPen(QPen(bd, 1.0));
        p.setBrush(bg);
        p.drawRoundedRect(r, 6.0, 6.0);

        p.setPen(Qt::NoPen);
        QColor dot = enabled_ ? (selected_ ? pal.accent : pal.textSecondary) : pal.textMuted;
        if (!enabled_) dot.setAlphaF(0.4);
        p.setBrush(dot);
        p.drawEllipse(QPointF(11.0, height() * 0.5), 2.5, 2.5);

        p.setFont(makeMonoFont(10, selected_));
        p.setPen(selected_ ? pal.textPrimary : (enabled_ ? pal.textSecondary : pal.textMuted));
        p.drawText(QRectF(19.0, 0.0, width() - 23.0, height()), Qt::AlignVCenter | Qt::AlignLeft, label_);
    }

private:
    int idx_ = 0;
    double freqHz_ = 1000.0;
    bool enabled_ = true;
    bool selected_ = false;
    bool hover_ = false;
    QString label_;
};

} // namespace

DspStudioWidget::DspStudioWidget(LibraryDatabase* db, QWidget* parent)
    : QWidget(parent), db_(db) {
    buildUi();
    refreshPresetCombo();
    syncControlsFromConfig();
}

void DspStudioWidget::setActivePage(int pageIndex) {
    if (!pageStack_ || pageIndex < 0 || pageIndex >= pageStack_->count()) return;
    pageStack_->setCurrentIndexAnimated(pageIndex);
    if (chainBar_) chainBar_->setActiveIndex(pageIndex);
}

void DspStudioWidget::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // === SINGLE UNIFIED 52px HEADER (Bit-Perfect LED | Interactive Signal-Chain Bar | Presets) ===
    auto* hdr = new QWidget();
    hdr->setFixedHeight(52);
    auto* hLay = new QHBoxLayout(hdr);
    hLay->setContentsMargins(20, 0, 16, 0);
    hLay->setSpacing(10);

    bitPerfectBtn_ = new IconButton(IconId::Check, "Bit-Perfect", IconButton::Style::Tonal);
    bitPerfectBtn_->setCheckable(true);
    bitPerfectBtn_->setFixedHeight(28);
    bitPerfectBtn_->setIconSizePx(13);
    bitPerfectBtn_->setActiveColor(themePalette().accentBitPerfect);
    bitPerfectBtn_->setToolTip("Bypass all 64-bit DSP stages (Ctrl+B)");
    connect(bitPerfectBtn_, &IconButton::toggled, this, [this](bool on) {
        if (updating_) return;
        config_.bitPerfectMode = on;
        updateSignalChainState();
        emitChanged();
    });
    hLay->addWidget(bitPerfectBtn_);

    auto* vsep = new QFrame();
    vsep->setObjectName("hairline");
    vsep->setFixedSize(1, 20);
    hLay->addWidget(vsep);

    chainBar_ = new SignalChainBarWidget();
    chainBar_->onStageSelected = [this](int idx) { setActivePage(idx); };
    chainBar_->onStageLedClicked = [this](int idx) { toggleStageByLed(idx); };
    hLay->addWidget(chainBar_, 1);

    presetCombo_ = new QComboBox();
    presetCombo_->setMinimumWidth(142);
    presetCombo_->setMaximumWidth(172);
    presetCombo_->setFixedHeight(28);
    connect(presetCombo_, qOverload<int>(&QComboBox::activated), this, &DspStudioWidget::applyPresetAtIndex);
    hLay->addWidget(presetCombo_);

    auto* saveBtn = new IconButton(IconId::Save);
    saveBtn->setStyleKind(IconButton::Style::Ghost);
    saveBtn->setFixedSize(28, 28);
    saveBtn->setIconSizePx(15);
    saveBtn->setToolTip("Save DSP preset");
    connect(saveBtn, &IconButton::clicked, this, [this]() {
        if (!db_) return;
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Save DSP Preset", "Preset name:", QLineEdit::Normal, "", &ok);
        if (!ok || name.trimmed().isEmpty()) return;
        db_->saveDspPreset(name.trimmed().toStdString(), SettingsStore::dspToJsonString(config_).toStdString());
        refreshPresetCombo();
    });
    hLay->addWidget(saveBtn);

    auto* delBtn = new IconButton(IconId::Trash);
    delBtn->setStyleKind(IconButton::Style::Ghost);
    delBtn->setFixedSize(28, 28);
    delBtn->setIconSizePx(15);
    delBtn->setToolTip("Delete selected user preset");
    connect(delBtn, &IconButton::clicked, this, [this]() {
        if (!db_ || presetCombo_->currentData().toString() != "user") return;
        db_->deleteDspPreset(presetCombo_->currentText().toStdString());
        refreshPresetCombo();
    });
    hLay->addWidget(delBtn);
    root->addWidget(hdr);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    root->addWidget(div);

    // === MAIN ANIMATED RACK PAGES ===
    pageStack_ = new AnimatedStackWidget();

    // === PAGE 0: EQ & FRC (FabFilter-style Band Inspector + 60-Band Chip Rail) ===
    {
        auto* page = new QWidget();
        auto* lay = new QVBoxLayout(page);
        lay->setContentsMargins(24, 18, 24, 18);
        lay->setSpacing(14);

        auto* bar = new QHBoxLayout();
        bar->setSpacing(12);
        eqEnableTog_ = new TactileToggleWidget("Equalizer");
        connect(eqEnableTog_, &TactileToggleWidget::toggled, this, [this](bool on) {
            if (updating_) return;
            config_.eq.enabled = on;
            eqCurve_->setEqConfig(config_.eq, sampleRate_);
            updateSignalChainState();
            emitChanged();
        });
        bar->addWidget(eqEnableTog_);

        eqModeSeg_ = new SegmentedSwitchWidget({"Parametric 60", "Graphic 10"});
        eqModeSeg_->setCompact(true);
        connect(eqModeSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
            if (updating_) return;
            config_.eq.graphicMode = (idx == 1);
            eqBodyStack_->setCurrentIndexAnimated(idx);
            updateSignalChainState();
            emitChanged();
        });
        bar->addWidget(eqModeSeg_);
        bar->addStretch();

        eqUndoBtn_ = new IconButton(IconId::Undo);
        eqUndoBtn_->setFixedSize(28, 28);
        eqUndoBtn_->setIconSizePx(14);
        eqUndoBtn_->setStyleKind(IconButton::Style::Ghost);
        eqUndoBtn_->setEnabled(false);
        eqUndoBtn_->setToolTip("Undo EQ change (Ctrl+Z)");
        connect(eqUndoBtn_, &IconButton::clicked, this, &DspStudioWidget::undoEq);
        bar->addWidget(eqUndoBtn_);

        eqRedoBtn_ = new IconButton(IconId::Redo);
        eqRedoBtn_->setFixedSize(28, 28);
        eqRedoBtn_->setIconSizePx(14);
        eqRedoBtn_->setStyleKind(IconButton::Style::Ghost);
        eqRedoBtn_->setEnabled(false);
        eqRedoBtn_->setToolTip("Redo EQ change (Ctrl+Shift+Z)");
        connect(eqRedoBtn_, &IconButton::clicked, this, &DspStudioWidget::redoEq);
        bar->addWidget(eqRedoBtn_);

        auto* resetEqBtn = new IconButton(IconId::Reset, "Reset", IconButton::Style::Ghost);
        resetEqBtn->setFixedHeight(28);
        resetEqBtn->setIconSizePx(13);
        resetEqBtn->setToolTip("Reset EQ flat");
        connect(resetEqBtn, &IconButton::clicked, this, &DspStudioWidget::resetEq);
        bar->addWidget(resetEqBtn);

        auto* impBtn = new IconButton(IconId::Import, "Import AutoEQ", IconButton::Style::Tonal);
        impBtn->setFixedHeight(28);
        impBtn->setIconSizePx(14);
        connect(impBtn, &IconButton::clicked, this, [this]() {
            const QString path = QFileDialog::getOpenFileName(this, "Import AutoEQ / EqualizerAPO", "", "Text (*.txt);;All (*)");
            if (path.isEmpty()) return;
            ParametricEqConfig imp;
            std::string err;
            if (AutoEqParser::parseFile(path.toStdString(), imp, &err)) {
                pushEqUndo(config_.eq);
                config_.eq = imp;
                selectedBand_ = config_.eq.bands.empty() ? -1 : 0;
                syncControlsFromConfig();
                emitChanged();
            } else {
                QMessageBox::warning(this, "Import Failed", QString::fromStdString(err));
            }
        });
        auto* expBtn = new IconButton(IconId::Export, "Export APO", IconButton::Style::Tonal);
        expBtn->setFixedHeight(28);
        expBtn->setIconSizePx(14);
        connect(expBtn, &IconButton::clicked, this, [this]() {
            const QString path = QFileDialog::getSaveFileName(this, "Export EqualizerAPO", "harmonious-eq.txt", "Text (*.txt)");
            if (path.isEmpty()) return;
            std::string err;
            if (!AutoEqParser::exportFile(path.toStdString(), config_.eq, "Harmonious", &err)) {
                QMessageBox::warning(this, "Export Failed", QString::fromStdString(err));
            }
        });
        bar->addWidget(impBtn);
        bar->addWidget(expBtn);
        lay->addLayout(bar);

        eqBodyStack_ = new AnimatedStackWidget();

        // PEQ Body
        auto* peqPane = new QWidget();
        auto* peqLay = new QVBoxLayout(peqPane);
        peqLay->setContentsMargins(0, 0, 0, 0);
        peqLay->setSpacing(12);

        auto* graphRow = new QHBoxLayout();
        graphRow->setSpacing(14);
        eqCurve_ = new EqCurveWidget();
        eqCurve_->setMinimumHeight(270);
        connect(eqCurve_, &EqCurveWidget::eqChanged, this, [this](const ParametricEqConfig& cfg) {
            config_.eq = cfg;
            updating_ = true;
            eqEnableTog_->setChecked(cfg.enabled);
            updating_ = false;
            syncBandInspector();
            rebuildBandChipRail();
            updateSignalChainState();
            emitChanged();
        });
        connect(eqCurve_, &EqCurveWidget::bandSelected, this, [this](int idx) {
            selectedBand_ = idx;
            syncBandInspector();
            rebuildBandChipRail();
        });
        graphRow->addWidget(eqCurve_, 1);

        auto* sideRail = new QVBoxLayout();
        sideRail->addStretch();
        eqPreampKnob_ = new RotaryKnobWidget("Preamp", -18.0, 12.0, 0.0, "dB", 1);
        connect(eqPreampKnob_, &RotaryKnobWidget::valueChanged, this, [this](double v) {
            if (updating_) return;
            config_.eq.preampDb = v;
            eqCurve_->setEqConfig(config_.eq, sampleRate_);
            emitChanged();
        });
        sideRail->addWidget(eqPreampKnob_, 0, Qt::AlignCenter);
        sideRail->addStretch();
        graphRow->addLayout(sideRail);
        peqLay->addLayout(graphRow, 1);

        // FabFilter-style Selected Band Inspector Strip
        auto* insp = new QFrame();
        insp->setObjectName("bandInspector");
        insp->setFixedHeight(58);
        auto* iLay = new QHBoxLayout(insp);
        iLay->setContentsMargins(14, 6, 12, 6);
        iLay->setSpacing(12);

        bandTitleLbl_ = new QLabel("BAND 1");
        bandTitleLbl_->setObjectName("mono");
        bandTitleLbl_->setFixedWidth(56);
        iLay->addWidget(bandTitleLbl_);

        bandOnTog_ = new TactileToggleWidget("");
        connect(bandOnTog_, &TactileToggleWidget::toggled, this, [this](bool on) {
            if (updating_ || selectedBand_ < 0 || selectedBand_ >= static_cast<int>(config_.eq.bands.size())) return;
            config_.eq.bands[selectedBand_].enabled = on;
            eqCurve_->setEqConfig(config_.eq, sampleRate_);
            rebuildBandChipRail();
            emitChanged();
        });
        iLay->addWidget(bandOnTog_);

        bandChSeg_ = new SegmentedSwitchWidget({"St", "L", "R", "M", "S"});
        bandChSeg_->setCompact(true);
        connect(bandChSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int c) {
            if (updating_ || selectedBand_ < 0 || selectedBand_ >= static_cast<int>(config_.eq.bands.size())) return;
            config_.eq.bands[selectedBand_].channel = static_cast<EqChannel>(c);
            emitChanged();
        });
        iLay->addWidget(bandChSeg_);

        bandTypeCombo_ = new QComboBox();
        bandTypeCombo_->setFixedWidth(124);
        bandTypeCombo_->setFixedHeight(28);
        for (int t = 0; t < 8; ++t) bandTypeCombo_->addItem(filterTypeName(static_cast<FilterType>(t)));
        connect(bandTypeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int t) {
            if (updating_ || selectedBand_ < 0 || selectedBand_ >= static_cast<int>(config_.eq.bands.size())) return;
            config_.eq.bands[selectedBand_].type = static_cast<FilterType>(t);
            eqCurve_->setEqConfig(config_.eq, sampleRate_);
            emitChanged();
        });
        iLay->addWidget(bandTypeCombo_);

        auto* sep = new QFrame();
        sep->setObjectName("hairline");
        sep->setFixedSize(1, 28);
        iLay->addWidget(sep);

        bandFreqScrub_ = new NumericScrubberWidget("Freq", 10.0, 24000.0, 1000.0, "Hz", 1, true);
        bandFreqScrub_->setFormattedOverride(true);
        bandFreqScrub_->setMinimumWidth(98);
        connect(bandFreqScrub_, &NumericScrubberWidget::valueChanged, this, [this](double v) {
            if (updating_ || selectedBand_ < 0 || selectedBand_ >= static_cast<int>(config_.eq.bands.size())) return;
            config_.eq.bands[selectedBand_].freqHz = v;
            eqCurve_->setEqConfig(config_.eq, sampleRate_);
            rebuildBandChipRail();
            emitChanged();
        });
        iLay->addWidget(bandFreqScrub_);

        bandGainScrub_ = new NumericScrubberWidget("Gain", -24.0, 24.0, 0.0, "dB", 2, false);
        bandGainScrub_->setMinimumWidth(94);
        connect(bandGainScrub_, &NumericScrubberWidget::valueChanged, this, [this](double v) {
            if (updating_ || selectedBand_ < 0 || selectedBand_ >= static_cast<int>(config_.eq.bands.size())) return;
            config_.eq.bands[selectedBand_].gainDb = v;
            eqCurve_->setEqConfig(config_.eq, sampleRate_);
            emitChanged();
        });
        iLay->addWidget(bandGainScrub_);

        bandQScrub_ = new NumericScrubberWidget("Q", 0.05, 25.0, 1.0, "", 2, true);
        bandQScrub_->setMinimumWidth(78);
        connect(bandQScrub_, &NumericScrubberWidget::valueChanged, this, [this](double v) {
            if (updating_ || selectedBand_ < 0 || selectedBand_ >= static_cast<int>(config_.eq.bands.size())) return;
            config_.eq.bands[selectedBand_].q = v;
            eqCurve_->setEqConfig(config_.eq, sampleRate_);
            emitChanged();
        });
        iLay->addWidget(bandQScrub_);

        iLay->addStretch();

        bandDelBtn_ = new IconButton(IconId::Trash);
        bandDelBtn_->setFixedSize(30, 30);
        bandDelBtn_->setIconSizePx(15);
        bandDelBtn_->setToolTip("Delete selected band");
        connect(bandDelBtn_, &IconButton::clicked, this, [this]() {
            if (selectedBand_ < 0 || selectedBand_ >= static_cast<int>(config_.eq.bands.size())) return;
            pushEqUndo(config_.eq);
            config_.eq.bands.erase(config_.eq.bands.begin() + selectedBand_);
            selectedBand_ = std::min(selectedBand_, static_cast<int>(config_.eq.bands.size()) - 1);
            syncControlsFromConfig();
            emitChanged();
        });
        iLay->addWidget(bandDelBtn_);
        peqLay->addWidget(insp);

        // Horizontal Band Chip Rail (handles up to 60 AutoEQ bands effortlessly!)
        chipScroll_ = new QScrollArea();
        chipScroll_->setWidgetResizable(true);
        chipScroll_->setFrameShape(QFrame::NoFrame);
        chipScroll_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        chipScroll_->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
        chipScroll_->setFixedHeight(36);
        SmoothScrollFilter::attach(chipScroll_, Qt::Horizontal);

        chipHost_ = new QWidget();
        chipLay_ = new QHBoxLayout(chipHost_);
        chipLay_->setContentsMargins(0, 2, 0, 2);
        chipLay_->setSpacing(6);
        chipScroll_->setWidget(chipHost_);
        peqLay->addWidget(chipScroll_);

        eqBodyStack_->addWidget(peqPane);

        // GEQ 10-band fader bank
        auto* geqPane = new QFrame();
        geqPane->setObjectName("rackModule");
        auto* geqRow = new QHBoxLayout(geqPane);
        geqRow->setContentsMargins(24, 24, 24, 24);
        geqRow->setSpacing(12);
        const char* freqLabels[kGraphicEqBands] = {"31", "62", "125", "250", "500", "1k", "2k", "4k", "8k", "16k"};
        for (size_t i = 0; i < kGraphicEqBands; ++i) {
            auto* col = new QVBoxLayout();
            col->setAlignment(Qt::AlignHCenter);
            col->setSpacing(10);
            auto* valLbl = new QLabel("0.0");
            valLbl->setFont(makeMonoFont(11, true));
            valLbl->setAlignment(Qt::AlignCenter);
            auto* sl = new QSlider(Qt::Vertical);
            sl->setRange(-150, 150);
            sl->setValue(0);
            sl->setMinimumHeight(200);
            connect(sl, &QSlider::valueChanged, this, [this, i, valLbl](int v) {
                const double db = static_cast<double>(v) / 10.0;
                valLbl->setText(QString("%1%2").arg(db > 0 ? "+" : "").arg(db, 0, 'f', 1));
                if (updating_) return;
                config_.eq.graphicGainsDb[i] = db;
                config_.eq.enabled = true;
                updating_ = true;
                eqEnableTog_->setChecked(true);
                updating_ = false;
                updateSignalChainState();
                emitChanged();
            });
            auto* fLbl = new QLabel(freqLabels[i]);
            fLbl->setObjectName("sectionLabel");
            fLbl->setAlignment(Qt::AlignCenter);
            col->addWidget(valLbl);
            col->addWidget(sl, 1, Qt::AlignHCenter);
            col->addWidget(fLbl);
            geqRow->addLayout(col, 1);
            geqSliders_[i] = sl;
            geqLabels_[i] = valLbl;
        }
        eqBodyStack_->addWidget(geqPane);
        lay->addWidget(eqBodyStack_, 1);
        pageStack_->addWidget(page);
    }

    // === PAGE 1: FIR Convolution ===
    {
        auto* page = new QWidget();
        auto* outer = new QVBoxLayout(page);
        outer->setContentsMargins(24, 20, 24, 20);
        QVBoxLayout* cLay = nullptr;
        auto* card = makeModule("64-Bit Partitioned FIR Convolver", &cLay);

        convEnableTog_ = new TactileToggleWidget("Enable Convolution");
        cLay->addWidget(convEnableTog_);
        convPathLabel_ = new QLabel("No impulse response loaded");
        convPathLabel_->setObjectName("mono");
        convPathLabel_->setWordWrap(true);
        cLay->addWidget(convPathLabel_);

        auto* btnRow = new QHBoxLayout();
        btnRow->setSpacing(8);
        auto* loadBtn = new IconButton(IconId::Import, "Load Impulse Response", IconButton::Style::Tonal);
        connect(loadBtn, &IconButton::clicked, this, [this]() {
            const QString p = QFileDialog::getOpenFileName(this, "Select Impulse Response", "", "Audio IR (*.wav *.flac *.aiff *.aif *.wv);;All (*)");
            if (p.isEmpty()) return;
            config_.convolver.irPath = p.toStdString();
            config_.convolver.enabled = true;
            syncControlsFromConfig();
            emitChanged();
        });
        auto* clrBtn = new QPushButton("Clear");
        connect(clrBtn, &QPushButton::clicked, this, [this]() {
            config_.convolver.irPath.clear();
            config_.convolver.enabled = false;
            syncControlsFromConfig();
            emitChanged();
        });
        btnRow->addWidget(loadBtn);
        btnRow->addWidget(clrBtn);
        btnRow->addStretch();
        cLay->addLayout(btnRow);

        auto* kRow = new QHBoxLayout();
        kRow->setSpacing(12);
        convWetKnob_ = new RotaryKnobWidget("Wet Mix", 0.0, 100.0, 100.0, "%", 0);
        convPreampKnob_ = new RotaryKnobWidget("IR Preamp", -24.0, 12.0, 0.0, "dB", 1);
        convNormTog_ = new TactileToggleWidget("Auto-Normalize IR Peak");
        kRow->addWidget(convWetKnob_);
        kRow->addWidget(convPreampKnob_);
        kRow->addSpacing(8);
        kRow->addWidget(convNormTog_, 0, Qt::AlignVCenter);
        kRow->addStretch();
        cLay->addLayout(kRow);

        auto* note = new QLabel("Supports 1ch mono, 2ch stereo, and 4ch true-stereo (LL/LR/RL/RR) IR files, resampled automatically to match the active track rate.");
        note->setObjectName("subtle");
        note->setWordWrap(true);
        cLay->addWidget(note);
        cLay->addStretch();

        auto convHook = [this]() {
            if (updating_) return;
            config_.convolver.enabled = convEnableTog_->isChecked();
            config_.convolver.wetPercent = convWetKnob_->value();
            config_.convolver.preampDb = convPreampKnob_->value();
            config_.convolver.normalizeIr = convNormTog_->isChecked();
            updateSignalChainState();
            emitChanged();
        };
        connect(convEnableTog_, &TactileToggleWidget::toggled, this, convHook);
        connect(convWetKnob_, &RotaryKnobWidget::valueChanged, this, convHook);
        connect(convPreampKnob_, &RotaryKnobWidget::valueChanged, this, convHook);
        connect(convNormTog_, &TactileToggleWidget::toggled, this, convHook);

        outer->addWidget(card);
        outer->addStretch();
        pageStack_->addWidget(wrapInScroll(page));
    }

    // === PAGE 2: Spatial & Alignment ===
    {
        auto* page = new QWidget();
        auto* grid = new QGridLayout(page);
        grid->setContentsMargins(24, 20, 24, 20);
        grid->setSpacing(16);

        QVBoxLayout* ambiLay = nullptr;
        auto* ambiCard = makeModule("Ambiophonics R.A.C.E.", &ambiLay);
        ambiEnableTog_ = new TactileToggleWidget("Crosstalk Elimination");
        ambiLay->addWidget(ambiEnableTog_);
        auto* ambiKnobs = new QHBoxLayout();
        ambiKnobs->setSpacing(10);
        ambiAttenKnob_ = new RotaryKnobWidget("Atten", 1.5, 18.0, 3.0, "dB", 1);
        ambiDelayKnob_ = new RotaryKnobWidget("Delay", 30.0, 180.0, 70.0, "µs", 0);
        ambiLpfKnob_ = new RotaryKnobWidget("LPF", 1500.0, 12000.0, 5000.0, "Hz", 0);
        ambiKnobs->addWidget(ambiAttenKnob_);
        ambiKnobs->addWidget(ambiDelayKnob_);
        ambiKnobs->addWidget(ambiLpfKnob_);
        ambiKnobs->addStretch();
        ambiLay->addLayout(ambiKnobs);
        ambiLay->addStretch();
        auto ambiHook = [this]() {
            if (updating_) return;
            config_.ambiophonics.enabled = ambiEnableTog_->isChecked();
            config_.ambiophonics.attenuationDb = ambiAttenKnob_->value();
            config_.ambiophonics.delayUs = ambiDelayKnob_->value();
            config_.ambiophonics.lpfCutoffHz = ambiLpfKnob_->value();
            updateSignalChainState();
            emitChanged();
        };
        connect(ambiEnableTog_, &TactileToggleWidget::toggled, this, ambiHook);
        connect(ambiAttenKnob_, &RotaryKnobWidget::valueChanged, this, ambiHook);
        connect(ambiDelayKnob_, &RotaryKnobWidget::valueChanged, this, ambiHook);
        connect(ambiLpfKnob_, &RotaryKnobWidget::valueChanged, this, ambiHook);
        grid->addWidget(ambiCard, 0, 0);

        QVBoxLayout* cfLay = nullptr;
        auto* cfCard = makeModule("Bauer Crossfeed", &cfLay);
        cfEnableTog_ = new TactileToggleWidget("Headphone Crossfeed");
        cfLay->addWidget(cfEnableTog_);
        cfPresetSeg_ = new SegmentedSwitchWidget({"Bauer", "CMoy", "Meier", "Custom"});
        cfPresetSeg_->setCompact(true);
        cfLay->addWidget(cfPresetSeg_);
        auto* cfKnobs = new QHBoxLayout();
        cfKnobs->setSpacing(10);
        cfCutoffKnob_ = new RotaryKnobWidget("Cutoff", 200.0, 2000.0, 700.0, "Hz", 0);
        cfFeedKnob_ = new RotaryKnobWidget("Feed", 1.0, 15.0, 4.5, "dB", 1);
        cfKnobs->addWidget(cfCutoffKnob_);
        cfKnobs->addWidget(cfFeedKnob_);
        cfKnobs->addStretch();
        cfLay->addLayout(cfKnobs);
        cfLay->addStretch();
        auto cfHook = [this]() {
            if (updating_) return;
            config_.crossfeed.enabled = cfEnableTog_->isChecked();
            config_.crossfeed.preset = static_cast<CrossfeedPreset>(cfPresetSeg_->currentIndex());
            if (config_.crossfeed.preset != CrossfeedPreset::Custom) {
                Crossfeed64::presetParams(config_.crossfeed.preset, config_.crossfeed.cutoffHz, config_.crossfeed.feedDb);
                updating_ = true;
                cfCutoffKnob_->setValue(config_.crossfeed.cutoffHz);
                cfFeedKnob_->setValue(config_.crossfeed.feedDb);
                updating_ = false;
            }
            updateSignalChainState();
            emitChanged();
        };
        connect(cfEnableTog_, &TactileToggleWidget::toggled, this, cfHook);
        connect(cfPresetSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, cfHook);
        auto cfCustomHook = [this]() {
            if (updating_) return;
            updating_ = true;
            cfPresetSeg_->setCurrentIndex(static_cast<int>(CrossfeedPreset::Custom));
            updating_ = false;
            config_.crossfeed.preset = CrossfeedPreset::Custom;
            config_.crossfeed.cutoffHz = cfCutoffKnob_->value();
            config_.crossfeed.feedDb = cfFeedKnob_->value();
            emitChanged();
        };
        connect(cfCutoffKnob_, &RotaryKnobWidget::valueChanged, this, cfCustomHook);
        connect(cfFeedKnob_, &RotaryKnobWidget::valueChanged, this, cfCustomHook);
        grid->addWidget(cfCard, 0, 1);

        QVBoxLayout* delLay = nullptr;
        auto* delCard = makeModule("Time Delay & Routing", &delLay);
        delayEnableTog_ = new TactileToggleWidget("Speaker Delay Alignment");
        delLay->addWidget(delayEnableTog_);
        auto* delKnobs = new QHBoxLayout();
        delKnobs->setSpacing(14);
        delayLKnob_ = new RotaryKnobWidget("Delay L", 0.0, 50.0, 0.0, "ms", 2);
        delayRKnob_ = new RotaryKnobWidget("Delay R", 0.0, 50.0, 0.0, "ms", 2);
        masterPreampKnob_ = new RotaryKnobWidget("Preamp", -24.0, 12.0, 0.0, "dB", 1);
        balanceKnob_ = new RotaryKnobWidget("Balance", -100.0, 100.0, 0.0, "%", 0);
        delKnobs->addWidget(delayLKnob_);
        delKnobs->addWidget(delayRKnob_);
        delKnobs->addWidget(masterPreampKnob_);
        delKnobs->addWidget(balanceKnob_);
        delKnobs->addStretch();
        delLay->addLayout(delKnobs);

        delayDistLabel_ = new QLabel("Acoustic Offset   L 0.0 cm   /   R 0.0 cm   (343 m/s)");
        delayDistLabel_->setObjectName("mono");
        delLay->addWidget(delayDistLabel_);

        auto* rtRow = new QHBoxLayout();
        rtRow->setSpacing(18);
        monoTog_ = new TactileToggleWidget("Mono Mix");
        swapTog_ = new TactileToggleWidget("Swap L/R");
        invLTog_ = new TactileToggleWidget("Invert Ø L");
        invRTog_ = new TactileToggleWidget("Invert Ø R");
        rtRow->addWidget(monoTog_);
        rtRow->addWidget(swapTog_);
        rtRow->addWidget(invLTog_);
        rtRow->addWidget(invRTog_);
        rtRow->addStretch();
        delLay->addLayout(rtRow);
        delLay->addStretch();

        auto delHook = [this]() {
            delayDistLabel_->setText(QString("Acoustic Offset   L %1 cm   /   R %2 cm   (343 m/s)")
                                         .arg(delayLKnob_->value() * 34.3, 0, 'f', 1)
                                         .arg(delayRKnob_->value() * 34.3, 0, 'f', 1));
            if (updating_) return;
            config_.channelDelay.enabled = delayEnableTog_->isChecked();
            config_.channelDelay.leftMs = delayLKnob_->value();
            config_.channelDelay.rightMs = delayRKnob_->value();
            config_.preampDb = masterPreampKnob_->value();
            config_.balance = balanceKnob_->value() / 100.0;
            config_.monoMix = monoTog_->isChecked();
            config_.swapChannels = swapTog_->isChecked();
            config_.invertPhaseL = invLTog_->isChecked();
            config_.invertPhaseR = invRTog_->isChecked();
            updateSignalChainState();
            emitChanged();
        };
        connect(delayEnableTog_, &TactileToggleWidget::toggled, this, delHook);
        connect(delayLKnob_, &RotaryKnobWidget::valueChanged, this, delHook);
        connect(delayRKnob_, &RotaryKnobWidget::valueChanged, this, delHook);
        connect(masterPreampKnob_, &RotaryKnobWidget::valueChanged, this, delHook);
        connect(balanceKnob_, &RotaryKnobWidget::valueChanged, this, delHook);
        connect(monoTog_, &TactileToggleWidget::toggled, this, delHook);
        connect(swapTog_, &TactileToggleWidget::toggled, this, delHook);
        connect(invLTog_, &TactileToggleWidget::toggled, this, delHook);
        connect(invRTog_, &TactileToggleWidget::toggled, this, delHook);
        grid->addWidget(delCard, 1, 0, 1, 2);
        grid->setRowStretch(2, 1);
        pageStack_->addWidget(wrapInScroll(page));
    }

    // === PAGE 3: Dynamics & Loudness ===
    {
        auto* page = new QWidget();
        auto* grid = new QGridLayout(page);
        grid->setContentsMargins(24, 20, 24, 20);
        grid->setSpacing(16);

        QVBoxLayout* alLay = nullptr;
        auto* alCard = makeModule("Adaptive Loudness (ISO 226)", &alLay);
        alEnableTog_ = new TactileToggleWidget("Volume-Linked Contour");
        alLay->addWidget(alEnableTog_);
        alStrengthKnob_ = new RotaryKnobWidget("Strength", 0.0, 100.0, 70.0, "%", 0);
        alLay->addWidget(alStrengthKnob_, 0, Qt::AlignLeft);
        alLay->addStretch();
        auto alHook = [this]() {
            if (updating_) return;
            config_.adaptiveLoudness.enabled = alEnableTog_->isChecked();
            config_.adaptiveLoudness.strength = alStrengthKnob_->value() / 100.0;
            updateSignalChainState();
            emitChanged();
        };
        connect(alEnableTog_, &TactileToggleWidget::toggled, this, alHook);
        connect(alStrengthKnob_, &RotaryKnobWidget::valueChanged, this, alHook);
        grid->addWidget(alCard, 0, 0);

        QVBoxLayout* rgLay = nullptr;
        auto* rgCard = makeModule("ReplayGain / EBU R128", &rgLay);
        rgModeSeg_ = new SegmentedSwitchWidget({"Off", "Track", "Album"});
        rgModeSeg_->setCompact(true);
        rgLay->addWidget(rgModeSeg_);
        auto* rgKnobs = new QHBoxLayout();
        rgKnobs->setSpacing(12);
        rgWithKnob_ = new RotaryKnobWidget("With RG", -15.0, 15.0, 0.0, "dB", 1);
        rgWithoutKnob_ = new RotaryKnobWidget("No RG", -15.0, 15.0, -4.0, "dB", 1);
        rgClipTog_ = new TactileToggleWidget("Clip Protect");
        rgKnobs->addWidget(rgWithKnob_);
        rgKnobs->addWidget(rgWithoutKnob_);
        rgKnobs->addWidget(rgClipTog_, 0, Qt::AlignVCenter);
        rgKnobs->addStretch();
        rgLay->addLayout(rgKnobs);
        rgLay->addStretch();
        auto rgHook = [this]() {
            if (updating_) return;
            config_.replayGain.mode = static_cast<ReplayGainMode>(rgModeSeg_->currentIndex());
            config_.replayGain.preampWithRgDb = rgWithKnob_->value();
            config_.replayGain.preampWithoutRgDb = rgWithoutKnob_->value();
            config_.replayGain.preventClipping = rgClipTog_->isChecked();
            updateSignalChainState();
            emitChanged();
        };
        connect(rgModeSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, rgHook);
        connect(rgWithKnob_, &RotaryKnobWidget::valueChanged, this, rgHook);
        connect(rgWithoutKnob_, &RotaryKnobWidget::valueChanged, this, rgHook);
        connect(rgClipTog_, &TactileToggleWidget::toggled, this, rgHook);
        grid->addWidget(rgCard, 0, 1);

        QVBoxLayout* agcLay = nullptr;
        auto* agcCard = makeModule("Auto Gain Control", &agcLay);
        agcEnableTog_ = new TactileToggleWidget("Enable RMS AGC");
        agcLay->addWidget(agcEnableTog_);
        auto* agcK = new QHBoxLayout();
        agcK->setSpacing(10);
        agcTargetKnob_ = new RotaryKnobWidget("Target", -32.0, -4.0, -14.0, "dB", 1);
        agcBoostKnob_ = new RotaryKnobWidget("Max Boost", 0.0, 20.0, 12.0, "dB", 1);
        agcGateKnob_ = new RotaryKnobWidget("Gate", -80.0, -25.0, -55.0, "dB", 0);
        agcK->addWidget(agcTargetKnob_);
        agcK->addWidget(agcBoostKnob_);
        agcK->addWidget(agcGateKnob_);
        agcK->addStretch();
        agcLay->addLayout(agcK);
        agcLay->addStretch();
        auto agcHook = [this]() {
            if (updating_) return;
            config_.agc.enabled = agcEnableTog_->isChecked();
            config_.agc.targetDb = agcTargetKnob_->value();
            config_.agc.maxBoostDb = agcBoostKnob_->value();
            config_.agc.gateDb = agcGateKnob_->value();
            updateSignalChainState();
            emitChanged();
        };
        connect(agcEnableTog_, &TactileToggleWidget::toggled, this, agcHook);
        connect(agcTargetKnob_, &RotaryKnobWidget::valueChanged, this, agcHook);
        connect(agcBoostKnob_, &RotaryKnobWidget::valueChanged, this, agcHook);
        connect(agcGateKnob_, &RotaryKnobWidget::valueChanged, this, agcHook);
        grid->addWidget(agcCard, 1, 0);

        QVBoxLayout* dynLay = nullptr;
        auto* dynCard = makeModule("Compressor & Lookahead Limiter", &dynLay);
        auto* dtRow = new QHBoxLayout();
        dtRow->setSpacing(16);
        compEnableTog_ = new TactileToggleWidget("Compressor");
        limEnableTog_ = new TactileToggleWidget("Limiter");
        limSoftClipTog_ = new TactileToggleWidget("Soft-Clip");
        dtRow->addWidget(compEnableTog_);
        dtRow->addWidget(limEnableTog_);
        dtRow->addWidget(limSoftClipTog_);
        dtRow->addStretch();
        dynLay->addLayout(dtRow);
        auto* dkRow = new QHBoxLayout();
        dkRow->setSpacing(6);
        compThreshKnob_ = new RotaryKnobWidget("Thresh", -48.0, 0.0, -18.0, "dB", 1);
        compRatioKnob_ = new RotaryKnobWidget("Ratio", 1.0, 12.0, 3.0, ":1", 1);
        compAttackKnob_ = new RotaryKnobWidget("Attack", 1.0, 80.0, 10.0, "ms", 0);
        compReleaseKnob_ = new RotaryKnobWidget("Release", 15.0, 500.0, 120.0, "ms", 0);
        compMakeupKnob_ = new RotaryKnobWidget("Makeup", -6.0, 18.0, 0.0, "dB", 1);
        limCeilKnob_ = new RotaryKnobWidget("Ceiling", -6.0, 0.0, -0.3, "dB", 1);
        limLookKnob_ = new RotaryKnobWidget("Look", 0.5, 10.0, 3.0, "ms", 1);
        for (auto* k : {compThreshKnob_, compRatioKnob_, compAttackKnob_, compReleaseKnob_,
                        compMakeupKnob_, limCeilKnob_, limLookKnob_}) {
            dkRow->addWidget(k);
        }
        dkRow->addStretch();
        dynLay->addLayout(dkRow);
        dynLay->addStretch();
        auto dynHook = [this]() {
            if (updating_) return;
            config_.dynamics.compEnabled = compEnableTog_->isChecked();
            config_.dynamics.thresholdDb = compThreshKnob_->value();
            config_.dynamics.ratio = compRatioKnob_->value();
            config_.dynamics.attackMs = compAttackKnob_->value();
            config_.dynamics.releaseMs = compReleaseKnob_->value();
            config_.dynamics.makeupDb = compMakeupKnob_->value();
            config_.dynamics.limiterEnabled = limEnableTog_->isChecked();
            config_.dynamics.ceilingDb = limCeilKnob_->value();
            config_.dynamics.lookaheadMs = limLookKnob_->value();
            config_.dynamics.softClip = limSoftClipTog_->isChecked();
            updateSignalChainState();
            emitChanged();
        };
        connect(compEnableTog_, &TactileToggleWidget::toggled, this, dynHook);
        connect(limEnableTog_, &TactileToggleWidget::toggled, this, dynHook);
        connect(limSoftClipTog_, &TactileToggleWidget::toggled, this, dynHook);
        for (auto* k : {compThreshKnob_, compRatioKnob_, compAttackKnob_, compReleaseKnob_,
                        compMakeupKnob_, limCeilKnob_, limLookKnob_}) {
            connect(k, &RotaryKnobWidget::valueChanged, this, dynHook);
        }
        grid->addWidget(dynCard, 1, 1);
        grid->setRowStretch(2, 1);
        pageStack_->addWidget(wrapInScroll(page));
    }

    // === PAGE 4: Rate, DSD, Pitch & Dither (FIXED vertical alignment via addStretch() on every module!) ===
    {
        auto* page = new QWidget();
        auto* grid = new QGridLayout(page);
        grid->setContentsMargins(24, 20, 24, 20);
        grid->setSpacing(16);

        QVBoxLayout* rsLay = nullptr;
        auto* rsCard = makeModule("libsoxr 64-Bit Resampler", &rsLay);
        auto* rTop = new QHBoxLayout();
        rTop->setSpacing(8);
        rsModeCombo_ = new QComboBox();
        rsModeCombo_->addItems({"Follow Source", "Fixed Rate", "Oversample 2×", "Oversample 4×", "Max Integer Mult"});
        rsRateCombo_ = new QComboBox();
        for (int r : {44100, 48000, 88200, 96000, 176400, 192000, 352800, 384000}) {
            rsRateCombo_->addItem(QString::number(r) + " Hz", r);
        }
        rTop->addWidget(rsModeCombo_, 1);
        rTop->addWidget(rsRateCombo_, 1);
        rsLay->addLayout(rTop);
        rsQualSeg_ = new SegmentedSwitchWidget({"HQ", "VHQ", "Ultra 32b"});
        rsQualSeg_->setCompact(true);
        rsPhaseSeg_ = new SegmentedSwitchWidget({"Linear", "Intermediate", "Minimum"});
        rsPhaseSeg_->setCompact(true);
        rsLay->addWidget(rsQualSeg_);
        rsLay->addWidget(rsPhaseSeg_);
        rsPassbandKnob_ = new RotaryKnobWidget("Passband", 75.0, 99.0, 95.0, "%", 1);
        rsLay->addWidget(rsPassbandKnob_, 0, Qt::AlignLeft);
        rsLay->addStretch();
        auto rsHook = [this]() {
            if (updating_) return;
            config_.resampler.mode = static_cast<ResamplerMode>(rsModeCombo_->currentIndex());
            config_.resampler.fixedTargetRate = static_cast<uint32_t>(rsRateCombo_->currentData().toInt());
            config_.resampler.quality = static_cast<ResamplerQuality>(rsQualSeg_->currentIndex());
            config_.resampler.phase = static_cast<ResamplerPhase>(rsPhaseSeg_->currentIndex());
            config_.resampler.passbandPercent = rsPassbandKnob_->value();
            updateSignalChainState();
            emitChanged();
        };
        connect(rsModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, rsHook);
        connect(rsRateCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, rsHook);
        connect(rsQualSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, rsHook);
        connect(rsPhaseSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, rsHook);
        connect(rsPassbandKnob_, &RotaryKnobWidget::valueChanged, this, rsHook);
        grid->addWidget(rsCard, 0, 0);

        QVBoxLayout* dsdLay = nullptr;
        auto* dsdCard = makeModule("PCM → DSD / DoP Modulator", &dsdLay);
        dsdModeSeg_ = new SegmentedSwitchWidget({"Off", "DoP64", "DoP128", "DSD64", "DSD128"});
        dsdModeSeg_->setCompact(true);
        dsdLay->addWidget(dsdModeSeg_);
        dsdGainKnob_ = new RotaryKnobWidget("SDM Gain", -12.0, 0.0, -6.0, "dB", 1);
        dsdLay->addWidget(dsdGainKnob_, 0, Qt::AlignLeft);
        auto* dsdNote = new QLabel("2nd-order Sigma-Delta Modulation. DoP wraps DSD in PCM for universal USB DACs; native DSD requires ALSA hardware support.");
        dsdNote->setObjectName("subtle");
        dsdNote->setWordWrap(true);
        dsdLay->addWidget(dsdNote);
        dsdLay->addStretch();
        auto dsdHook = [this]() {
            if (updating_) return;
            config_.dsdOutput.mode = static_cast<DsdOutputMode>(dsdModeSeg_->currentIndex());
            config_.dsdOutput.gainDb = dsdGainKnob_->value();
            updateSignalChainState();
            emitChanged();
        };
        connect(dsdModeSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, dsdHook);
        connect(dsdGainKnob_, &RotaryKnobWidget::valueChanged, this, dsdHook);
        grid->addWidget(dsdCard, 0, 1);

        QVBoxLayout* tpLay = nullptr;
        auto* tpCard = makeModule("Pitch & Tempo (RubberBand)", &tpLay);
        tpEnableTog_ = new TactileToggleWidget("Enable Pitch / Tempo");
        tpLay->addWidget(tpEnableTog_);
        auto* tpRow = new QHBoxLayout();
        tpRow->setSpacing(12);
        tpTempoKnob_ = new RotaryKnobWidget("Tempo", 0.50, 2.00, 1.00, "×", 2);
        tpPitchKnob_ = new RotaryKnobWidget("Pitch", -12.0, 12.0, 0.0, "st", 1);
        tpRow->addWidget(tpTempoKnob_);
        tpRow->addWidget(tpPitchKnob_);
        auto* tpOpts = new QVBoxLayout();
        tpOpts->setSpacing(10);
        tpFormantTog_ = new TactileToggleWidget("Preserve Formants");
        tpR3Tog_ = new TactileToggleWidget("R3 Engine");
        auto* tpReset = new IconButton(IconId::Reset, "Reset", IconButton::Style::Tonal);
        tpReset->setFixedHeight(28);
        connect(tpReset, &IconButton::clicked, this, [this]() {
            config_.timePitch.tempoRatio = 1.0;
            config_.timePitch.pitchSemitones = 0.0;
            syncControlsFromConfig();
            emitChanged();
        });
        tpOpts->addWidget(tpFormantTog_);
        tpOpts->addWidget(tpR3Tog_);
        tpOpts->addWidget(tpReset, 0, Qt::AlignLeft);
        tpOpts->addStretch();
        tpRow->addLayout(tpOpts);
        tpRow->addStretch();
        tpLay->addLayout(tpRow);
        tpLay->addStretch();
        auto tpHook = [this]() {
            if (updating_) return;
            config_.timePitch.enabled = tpEnableTog_->isChecked();
            config_.timePitch.tempoRatio = tpTempoKnob_->value();
            config_.timePitch.pitchSemitones = tpPitchKnob_->value();
            config_.timePitch.preserveFormants = tpFormantTog_->isChecked();
            config_.timePitch.highQualityR3 = tpR3Tog_->isChecked();
            updateSignalChainState();
            emitChanged();
        };
        connect(tpEnableTog_, &TactileToggleWidget::toggled, this, tpHook);
        connect(tpTempoKnob_, &RotaryKnobWidget::valueChanged, this, tpHook);
        connect(tpPitchKnob_, &RotaryKnobWidget::valueChanged, this, tpHook);
        connect(tpFormantTog_, &TactileToggleWidget::toggled, this, tpHook);
        connect(tpR3Tog_, &TactileToggleWidget::toggled, this, tpHook);
        grid->addWidget(tpCard, 1, 0);

        QVBoxLayout* dtLay = nullptr;
        auto* dtCard = makeModule("Dither, Shaping & Filters", &dtLay);
        ditherModeCombo_ = new QComboBox();
        ditherModeCombo_->addItems({"Off (Round)", "RPDF", "TPDF", "High-Pass TPDF",
                                    "Lipshitz Shaping (≤48k)", "Shibata Shaping (≤48k)"});
        dtLay->addWidget(ditherModeCombo_);
        ditherBitsSeg_ = new SegmentedSwitchWidget({"Auto", "16-bit", "24-bit"});
        ditherBitsSeg_->setCompact(true);
        dtLay->addWidget(ditherBitsSeg_);
        auto* fRow = new QHBoxLayout();
        fRow->setSpacing(18);
        auto* subCol = new QVBoxLayout();
        subCol->setSpacing(6);
        subsonicTog_ = new TactileToggleWidget("Subsonic HPF");
        subsonicKnob_ = new RotaryKnobWidget("HPF", 5.0, 120.0, 20.0, "Hz", 0);
        subCol->addWidget(subsonicTog_);
        subCol->addWidget(subsonicKnob_);
        auto* ultCol = new QVBoxLayout();
        ultCol->setSpacing(6);
        ultrasonicTog_ = new TactileToggleWidget("Ultrasonic LPF");
        ultrasonicKnob_ = new RotaryKnobWidget("LPF", 10000.0, 48000.0, 22000.0, "Hz", 0);
        ultCol->addWidget(ultrasonicTog_);
        ultCol->addWidget(ultrasonicKnob_);
        fRow->addLayout(subCol);
        fRow->addLayout(ultCol);
        fRow->addStretch();
        dtLay->addLayout(fRow);
        dtLay->addStretch();
        auto dtHook = [this]() {
            if (updating_) return;
            config_.dither.mode = static_cast<DitherMode>(ditherModeCombo_->currentIndex());
            const int bIdx = ditherBitsSeg_->currentIndex();
            config_.dither.targetBits = (bIdx == 1) ? 16 : (bIdx == 2 ? 24 : 0);
            config_.filters.subsonicEnabled = subsonicTog_->isChecked();
            config_.filters.subsonicHz = subsonicKnob_->value();
            config_.filters.ultrasonicEnabled = ultrasonicTog_->isChecked();
            config_.filters.ultrasonicHz = ultrasonicKnob_->value();
            emitChanged();
        };
        connect(ditherModeCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, dtHook);
        connect(ditherBitsSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, dtHook);
        connect(subsonicTog_, &TactileToggleWidget::toggled, this, dtHook);
        connect(subsonicKnob_, &RotaryKnobWidget::valueChanged, this, dtHook);
        connect(ultrasonicTog_, &TactileToggleWidget::toggled, this, dtHook);
        connect(ultrasonicKnob_, &RotaryKnobWidget::valueChanged, this, dtHook);
        grid->addWidget(dtCard, 1, 1);

        grid->setRowStretch(2, 1);
        pageStack_->addWidget(wrapInScroll(page));
    }

    root->addWidget(pageStack_, 1);
}

void DspStudioWidget::toggleStageByLed(int stageIndex) {
    if (config_.bitPerfectMode) {
        config_.bitPerfectMode = false;
        bitPerfectBtn_->setChecked(false);
    }
    switch (stageIndex) {
    case 0: config_.eq.enabled = !config_.eq.enabled; break;
    case 1:
        if (!config_.convolver.irPath.empty())
            config_.convolver.enabled = !config_.convolver.enabled;
        else
            setActivePage(1);
        break;
    case 2: {
        const bool any = config_.ambiophonics.enabled || config_.crossfeed.enabled || config_.channelDelay.enabled;
        if (any) {
            config_.ambiophonics.enabled = false;
            config_.crossfeed.enabled = false;
            config_.channelDelay.enabled = false;
        } else {
            config_.crossfeed.enabled = true;
        }
        break;
    }
    case 3: {
        const bool any = config_.adaptiveLoudness.enabled || config_.agc.enabled || config_.dynamics.compEnabled
                      || config_.dynamics.limiterEnabled || config_.replayGain.mode != ReplayGainMode::Off;
        if (any) {
            config_.adaptiveLoudness.enabled = false;
            config_.agc.enabled = false;
            config_.dynamics.compEnabled = false;
            config_.dynamics.limiterEnabled = false;
            config_.replayGain.mode = ReplayGainMode::Off;
        } else {
            config_.dynamics.limiterEnabled = true;
        }
        break;
    }
    case 4:
        if (config_.resampler.mode != ResamplerMode::FollowSource)
            config_.resampler.mode = ResamplerMode::FollowSource;
        else
            setActivePage(4);
        break;
    default: break;
    }
    syncControlsFromConfig();
    emitChanged();
}

void DspStudioWidget::applyPresetAtIndex(int idx) {
    if (idx < 0 || idx >= presetCombo_->count()) return;
    const QString name = presetCombo_->itemText(idx);
    const QVariant kind = presetCombo_->itemData(idx);
    if (kind.toString() == "builtin") {
        for (const auto& p : AutoEqParser::builtinPresets()) {
            if (QString::fromStdString(p.name) == name) {
                pushEqUndo(config_.eq);
                config_.eq = p.config;
                config_.eq.graphicMode = false;
                selectedBand_ = config_.eq.bands.empty() ? -1 : 0;
                syncControlsFromConfig();
                emitChanged();
                return;
            }
        }
    } else if (db_) {
        for (const auto& rec : db_->loadDspPresets()) {
            if (QString::fromStdString(rec.name) == name) {
                DspConfig loaded;
                if (SettingsStore::dspFromJsonString(QString::fromStdString(rec.json), loaded)) {
                    pushEqUndo(config_.eq);
                    config_ = loaded;
                    selectedBand_ = config_.eq.bands.empty() ? -1 : 0;
                    syncControlsFromConfig();
                    emitChanged();
                }
                return;
            }
        }
    }
}

void DspStudioWidget::refreshPresets() {
    refreshPresetCombo();
}

void DspStudioWidget::pushEqUndo(const ParametricEqConfig& before) {
    if (!eqUndoStack_.empty() && eqUndoStack_.back() == before) return;
    eqUndoStack_.push_back(before);
    if (eqUndoStack_.size() > 64) eqUndoStack_.erase(eqUndoStack_.begin());
    eqRedoStack_.clear();
    updateUndoRedoButtons();
}

void DspStudioWidget::undoEq() {
    if (eqUndoStack_.empty()) return;
    eqRedoStack_.push_back(config_.eq);
    config_.eq = eqUndoStack_.back();
    eqUndoStack_.pop_back();
    selectedBand_ = config_.eq.bands.empty() ? -1 : std::clamp(selectedBand_, 0, static_cast<int>(config_.eq.bands.size()) - 1);
    syncControlsFromConfig();
    updateUndoRedoButtons();
    emitChanged();
}

void DspStudioWidget::redoEq() {
    if (eqRedoStack_.empty()) return;
    eqUndoStack_.push_back(config_.eq);
    config_.eq = eqRedoStack_.back();
    eqRedoStack_.pop_back();
    selectedBand_ = config_.eq.bands.empty() ? -1 : std::clamp(selectedBand_, 0, static_cast<int>(config_.eq.bands.size()) - 1);
    syncControlsFromConfig();
    updateUndoRedoButtons();
    emitChanged();
}

void DspStudioWidget::resetEq() {
    pushEqUndo(config_.eq);
    config_.eq.preampDb = 0.0;
    config_.eq.graphicGainsDb.fill(0.0);
    config_.eq.bands = {
        {true, FilterType::LowShelf,  80.0,    0.0, 0.707},
        {true, FilterType::Peaking,   250.0,   0.0, 1.0},
        {true, FilterType::Peaking,   1000.0,  0.0, 1.0},
        {true, FilterType::Peaking,   4000.0,  0.0, 1.4},
        {true, FilterType::HighShelf, 10000.0, 0.0, 0.707},
    };
    selectedBand_ = 0;
    syncControlsFromConfig();
    updateUndoRedoButtons();
    emitChanged();
}

void DspStudioWidget::updateUndoRedoButtons() {
    if (eqUndoBtn_) eqUndoBtn_->setEnabled(!eqUndoStack_.empty());
    if (eqRedoBtn_) eqRedoBtn_->setEnabled(!eqRedoStack_.empty());
}

void DspStudioWidget::refreshPresetCombo() {
    presetCombo_->clear();
    for (const auto& p : AutoEqParser::builtinPresets()) {
        presetCombo_->addItem(QString::fromStdString(p.name), "builtin");
    }
    if (db_) {
        for (const auto& rec : db_->loadDspPresets()) {
            presetCombo_->addItem(QString::fromStdString(rec.name), "user");
        }
    }
}

void DspStudioWidget::setDspConfig(const DspConfig& cfg, uint32_t sampleRate) {
    config_ = cfg;
    if (sampleRate > 0) sampleRate_ = sampleRate;
    if (selectedBand_ < 0 && !config_.eq.bands.empty()) selectedBand_ = 0;
    if (selectedBand_ >= static_cast<int>(config_.eq.bands.size()))
        selectedBand_ = static_cast<int>(config_.eq.bands.size()) - 1;
    syncControlsFromConfig();
}

void DspStudioWidget::setSpectrum(const std::array<float, kSpectrumBins>& binsDb) {
    if (eqCurve_) eqCurve_->setSpectrum(binsDb);
}

void DspStudioWidget::setBitPerfectChecked(bool on) {
    updating_ = true;
    config_.bitPerfectMode = on;
    bitPerfectBtn_->setChecked(on);
    updateSignalChainState();
    updating_ = false;
}

void DspStudioWidget::updateSignalChainState() {
    const bool bp = config_.bitPerfectMode;
    chainBar_->setStageEnabled(0, !bp && config_.eq.enabled);
    chainBar_->setStageEnabled(1, !bp && config_.convolver.enabled && !config_.convolver.irPath.empty());
    chainBar_->setStageEnabled(2, !bp && (config_.ambiophonics.enabled || config_.crossfeed.enabled || config_.channelDelay.enabled));
    chainBar_->setStageEnabled(3, !bp && (config_.adaptiveLoudness.enabled || config_.agc.enabled || config_.dynamics.compEnabled
                                          || config_.dynamics.limiterEnabled || config_.replayGain.mode != ReplayGainMode::Off));
    chainBar_->setStageEnabled(4, !bp && (config_.resampler.mode != ResamplerMode::FollowSource
                                          || config_.dsdOutput.mode != DsdOutputMode::Off || config_.timePitch.enabled));
}

void DspStudioWidget::syncBandInspector() {
    const bool prev = updating_;
    updating_ = true;
    const bool valid = (selectedBand_ >= 0 && selectedBand_ < static_cast<int>(config_.eq.bands.size()));
    bandOnTog_->setEnabled(valid);
    bandChSeg_->setEnabled(valid);
    bandTypeCombo_->setEnabled(valid);
    bandFreqScrub_->setEnabled(valid);
    bandGainScrub_->setEnabled(valid);
    bandQScrub_->setEnabled(valid);
    bandDelBtn_->setEnabled(valid);

    if (valid) {
        const auto& b = config_.eq.bands[selectedBand_];
        bandTitleLbl_->setText(QString("BAND %1").arg(selectedBand_ + 1));
        bandOnTog_->setChecked(b.enabled);
        bandChSeg_->setCurrentIndex(static_cast<int>(b.channel));
        bandTypeCombo_->setCurrentIndex(static_cast<int>(b.type));
        bandFreqScrub_->setValue(b.freqHz);
        bandGainScrub_->setValue(b.gainDb);
        bandQScrub_->setValue(b.q);
    } else {
        bandTitleLbl_->setText("NO BAND");
    }
    updating_ = prev;
}

void DspStudioWidget::rebuildBandChipRail() {
    if (!chipLay_) return;
    while (QLayoutItem* it = chipLay_->takeAt(0)) {
        if (auto* w = it->widget()) {
            w->hide();
            w->deleteLater();
        }
        delete it;
    }

    const int n = static_cast<int>(config_.eq.bands.size());
    for (int i = 0; i < n; ++i) {
        const auto& b = config_.eq.bands[i];
        auto* chip = new BandChipWidget(i, b.freqHz, b.enabled, i == selectedBand_);
        chip->onClicked = [this](int idx) {
            selectedBand_ = idx;
            eqCurve_->setSelectedBand(idx);
            syncBandInspector();
            rebuildBandChipRail();
        };
        chipLay_->addWidget(chip);
    }

    if (n < static_cast<int>(kMaxEqBands)) {
        auto* addChip = new IconButton(IconId::Plus, "Band", IconButton::Style::Tonal);
        addChip->setFixedHeight(28);
        addChip->setIconSizePx(13);
        connect(addChip, &IconButton::clicked, this, [this]() {
            if (config_.eq.bands.size() >= kMaxEqBands) return;
            pushEqUndo(config_.eq);
            config_.eq.bands.push_back({true, FilterType::Peaking, 1000.0, 0.0, 1.41, EqChannel::Stereo});
            config_.eq.enabled = true;
            selectedBand_ = static_cast<int>(config_.eq.bands.size()) - 1;
            syncControlsFromConfig();
            emitChanged();
        });
        chipLay_->addWidget(addChip);
    }
    chipLay_->addStretch();
}

void DspStudioWidget::syncControlsFromConfig() {
    updating_ = true;
    bitPerfectBtn_->setChecked(config_.bitPerfectMode);

    eqEnableTog_->setChecked(config_.eq.enabled);
    eqModeSeg_->setCurrentIndex(config_.eq.graphicMode ? 1 : 0);
    eqBodyStack_->setCurrentIndex(config_.eq.graphicMode ? 1 : 0);
    eqPreampKnob_->setValue(config_.eq.preampDb);
    eqCurve_->setEqConfig(config_.eq, sampleRate_);
    eqCurve_->setSelectedBand(selectedBand_);
    for (size_t i = 0; i < kGraphicEqBands; ++i) {
        const double g = config_.eq.graphicGainsDb[i];
        geqSliders_[i]->setValue(static_cast<int>(std::round(g * 10.0)));
        geqLabels_[i]->setText(QString("%1%2").arg(g > 0 ? "+" : "").arg(g, 0, 'f', 1));
    }
    syncBandInspector();
    rebuildBandChipRail();

    convEnableTog_->setChecked(config_.convolver.enabled);
    convPathLabel_->setText(config_.convolver.irPath.empty() ? QString("No impulse response loaded")
                                                             : QString::fromStdString(config_.convolver.irPath));
    convWetKnob_->setValue(config_.convolver.wetPercent);
    convPreampKnob_->setValue(config_.convolver.preampDb);
    convNormTog_->setChecked(config_.convolver.normalizeIr);

    ambiEnableTog_->setChecked(config_.ambiophonics.enabled);
    ambiAttenKnob_->setValue(config_.ambiophonics.attenuationDb);
    ambiDelayKnob_->setValue(config_.ambiophonics.delayUs);
    ambiLpfKnob_->setValue(config_.ambiophonics.lpfCutoffHz);

    cfEnableTog_->setChecked(config_.crossfeed.enabled);
    cfPresetSeg_->setCurrentIndex(static_cast<int>(config_.crossfeed.preset));
    cfCutoffKnob_->setValue(config_.crossfeed.cutoffHz);
    cfFeedKnob_->setValue(config_.crossfeed.feedDb);

    delayEnableTog_->setChecked(config_.channelDelay.enabled);
    delayLKnob_->setValue(config_.channelDelay.leftMs);
    delayRKnob_->setValue(config_.channelDelay.rightMs);
    delayDistLabel_->setText(QString("Acoustic Offset   L %1 cm   /   R %2 cm   (343 m/s)")
                                 .arg(config_.channelDelay.leftMs * 34.3, 0, 'f', 1)
                                 .arg(config_.channelDelay.rightMs * 34.3, 0, 'f', 1));
    masterPreampKnob_->setValue(config_.preampDb);
    balanceKnob_->setValue(config_.balance * 100.0);
    monoTog_->setChecked(config_.monoMix);
    swapTog_->setChecked(config_.swapChannels);
    invLTog_->setChecked(config_.invertPhaseL);
    invRTog_->setChecked(config_.invertPhaseR);

    alEnableTog_->setChecked(config_.adaptiveLoudness.enabled);
    alStrengthKnob_->setValue(config_.adaptiveLoudness.strength * 100.0);

    rgModeSeg_->setCurrentIndex(static_cast<int>(config_.replayGain.mode));
    rgWithKnob_->setValue(config_.replayGain.preampWithRgDb);
    rgWithoutKnob_->setValue(config_.replayGain.preampWithoutRgDb);
    rgClipTog_->setChecked(config_.replayGain.preventClipping);

    agcEnableTog_->setChecked(config_.agc.enabled);
    agcTargetKnob_->setValue(config_.agc.targetDb);
    agcBoostKnob_->setValue(config_.agc.maxBoostDb);
    agcGateKnob_->setValue(config_.agc.gateDb);

    compEnableTog_->setChecked(config_.dynamics.compEnabled);
    compThreshKnob_->setValue(config_.dynamics.thresholdDb);
    compRatioKnob_->setValue(config_.dynamics.ratio);
    compAttackKnob_->setValue(config_.dynamics.attackMs);
    compReleaseKnob_->setValue(config_.dynamics.releaseMs);
    compMakeupKnob_->setValue(config_.dynamics.makeupDb);
    limEnableTog_->setChecked(config_.dynamics.limiterEnabled);
    limCeilKnob_->setValue(config_.dynamics.ceilingDb);
    limLookKnob_->setValue(config_.dynamics.lookaheadMs);
    limSoftClipTog_->setChecked(config_.dynamics.softClip);

    rsModeCombo_->setCurrentIndex(static_cast<int>(config_.resampler.mode));
    for (int i = 0; i < rsRateCombo_->count(); ++i) {
        if (static_cast<uint32_t>(rsRateCombo_->itemData(i).toInt()) == config_.resampler.fixedTargetRate) {
            rsRateCombo_->setCurrentIndex(i);
            break;
        }
    }
    rsQualSeg_->setCurrentIndex(static_cast<int>(config_.resampler.quality));
    rsPhaseSeg_->setCurrentIndex(static_cast<int>(config_.resampler.phase));
    rsPassbandKnob_->setValue(config_.resampler.passbandPercent);

    dsdModeSeg_->setCurrentIndex(static_cast<int>(config_.dsdOutput.mode));
    dsdGainKnob_->setValue(config_.dsdOutput.gainDb);

    tpEnableTog_->setChecked(config_.timePitch.enabled);
    tpTempoKnob_->setValue(config_.timePitch.tempoRatio);
    tpPitchKnob_->setValue(config_.timePitch.pitchSemitones);
    tpFormantTog_->setChecked(config_.timePitch.preserveFormants);
    tpR3Tog_->setChecked(config_.timePitch.highQualityR3);

    ditherModeCombo_->setCurrentIndex(static_cast<int>(config_.dither.mode));
    ditherBitsSeg_->setCurrentIndex(config_.dither.targetBits == 16 ? 1 : (config_.dither.targetBits == 24 ? 2 : 0));
    subsonicTog_->setChecked(config_.filters.subsonicEnabled);
    subsonicKnob_->setValue(config_.filters.subsonicHz);
    ultrasonicTog_->setChecked(config_.filters.ultrasonicEnabled);
    ultrasonicKnob_->setValue(config_.filters.ultrasonicHz);

    updateSignalChainState();
    updating_ = false;
}

void DspStudioWidget::emitChanged() {
    emit dspConfigChanged(config_);
}

} // namespace harmonious::ui
