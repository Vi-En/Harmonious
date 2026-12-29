#include "RemixStudioWidget.h"
#include "IconButton.h"
#include "IconEngine.h"
#include "ModuleManager.h"
#include "Motion.h"
#include "NumericScrubberWidget.h"
#include "RotaryKnobWidget.h"
#include "SegmentedSwitchWidget.h"
#include "SettingsStore.h"
#include "TactileToggleWidget.h"
#include "Theme.h"
#include "harmonious/remix/AutoMixEngine.h"
#include "harmonious/remix/BpmKeyAnalyzer.h"
#include "harmonious/remix/StemSeparator.h"

#include <QApplication>
#include <QCompleter>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFileDialog>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMessageBox>
#include <QMimeData>
#include <QPainter>
#include <QPainterPath>
#include <QPointer>
#include <QScrollArea>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>
#include <thread>

namespace harmonious::ui {

RemixStudioWidget::RemixStudioWidget(LibraryDatabase* db, ModuleManager* modules, QWidget* parent)
    : QWidget(parent), db_(db), modules_(modules), engine_(std::make_shared<RemixEngine>()) {
    buildUi();
    meterTimer_ = new QTimer(this);
    meterTimer_->setInterval(50);
    connect(meterTimer_, &QTimer::timeout, this, [this]() {
        if (!playing_) { meterTimer_->stop(); return; }
        for (int i = 0; i < kRemixLanes; ++i) {
            if (!laneUi_[i].meterBar) continue;
            const float db = engine_->lanePeakDb(i);
            const int pct = std::clamp(static_cast<int>(std::llround((db + 60.0f) * (100.0f / 60.0f))), 0, 100);
            laneUi_[i].meterBar->setValue(pct);
        }
        if (qmVocMeter_) {
            const float db = engine_->lanePeakDb(0);
            qmVocMeter_->setValue(std::clamp(static_cast<int>(std::llround((db + 60.0f) * (100.0f / 60.0f))), 0, 100));
        }
        if (qmInstMeter_) {
            const float db = std::max({engine_->lanePeakDb(1), engine_->lanePeakDb(2), engine_->lanePeakDb(3)});
            qmInstMeter_->setValue(std::clamp(static_cast<int>(std::llround((db + 60.0f) * (100.0f / 60.0f))), 0, 100));
        }
    });
    if (modules_) {
        connect(modules_, &ModuleManager::modulesChanged, this, &RemixStudioWidget::refreshModuleStatus);
    }
    refreshModuleStatus();
    refreshLibraryTracks();
    refreshPresets();
}

RemixStudioWidget::~RemixStudioWidget() {
    alive_->store(false);
    ++artGen_;
    cancelWork_->store(true);
}

namespace {
QPixmap makeRoundedCover(const QPixmap& src, int logicalPx, double dpr, const ThemePalette& pal) {
    const int phys = std::max(1, static_cast<int>(std::ceil(logicalPx * dpr)));
    QPixmap out(phys, phys);
    out.fill(Qt::transparent);
    out.setDevicePixelRatio(dpr);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing, true);
    p.setRenderHint(QPainter::SmoothPixmapTransform, true);
    const QRectF r(0.0, 0.0, logicalPx, logicalPx);
    QPainterPath clip;
    clip.addRoundedRect(r, 6.0, 6.0);
    p.setClipPath(clip);
    if (!src.isNull()) {
        const QPixmap sc = src.scaled(phys, phys, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        const int sx = std::max(0, (sc.width() - phys) / 2);
        const int sy = std::max(0, (sc.height() - phys) / 2);
        p.drawPixmap(r, sc, QRectF(sx, sy, phys, phys));
    } else {
        p.fillRect(r, pal.bgSurface);
        const QPointF c = r.center();
        const double rad = logicalPx * 0.28;
        p.setPen(QPen(pal.hairlineStrong, 1.1));
        p.setBrush(Qt::NoBrush);
        p.drawEllipse(c, rad, rad);
        p.setPen(Qt::NoPen);
        p.setBrush(pal.textMuted);
        p.drawEllipse(c, rad * 0.26, rad * 0.26);
    }
    p.setClipping(false);
    p.setPen(QPen(pal.hairlineStrong, 1.0));
    p.setBrush(Qt::NoBrush);
    p.drawRoundedRect(r.adjusted(0.5, 0.5, -0.5, -0.5), 6.0, 6.0);
    return out;
}
} // namespace

QString RemixStudioWidget::remixConfigToJson(const RemixConfig& cfg) {
    QJsonObject o;
    o["masterBpm"] = cfg.masterBpm;
    o["masterKey"] = cfg.masterKey;
    o["autoSync"] = cfg.autoSync;
    QJsonArray lanes;
    for (int i = 0; i < kRemixLanes; ++i) {
        const auto& l = cfg.lanes[i];
        QJsonObject lo;
        lo["trackKey"] = QString::fromStdString(l.trackKey);
        lo["trackTitle"] = QString::fromStdString(l.trackTitle);
        lo["stemPath"] = QString::fromStdString(l.stemPath);
        lo["sourceBpm"] = l.sourceBpm;
        lo["sourceFirstBeatSec"] = l.sourceFirstBeatSec;
        lo["sourceKey"] = l.sourceKey;
        lo["gainDb"] = l.gainDb;
        lo["pan"] = l.pan;
        lo["muted"] = l.muted;
        lo["solo"] = l.solo;
        lo["offsetMs"] = l.offsetMs;
        lo["manualPitchSemitones"] = l.manualPitchSemitones;
        lo["manualTempoRatio"] = l.manualTempoRatio;
        lanes.append(lo);
    }
    o["lanes"] = lanes;
    return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
}

bool RemixStudioWidget::remixConfigFromJson(const QString& json, RemixConfig& out) {
    QJsonParseError pe{};
    const auto doc = QJsonDocument::fromJson(json.toUtf8(), &pe);
    if (pe.error != QJsonParseError::NoError || !doc.isObject()) return false;
    const auto o = doc.object();
    RemixConfig cfg;
    cfg.masterBpm = o["masterBpm"].toDouble(120.0);
    cfg.masterKey = o["masterKey"].toInt(-1);
    cfg.autoSync = o["autoSync"].toBool(true);
    const auto arr = o["lanes"].toArray();
    for (int i = 0; i < kRemixLanes && i < arr.size(); ++i) {
        const auto lo = arr[i].toObject();
        auto& l = cfg.lanes[i];
        l.trackKey = lo["trackKey"].toString().toStdString();
        l.trackTitle = lo["trackTitle"].toString().toStdString();
        l.stemPath = lo["stemPath"].toString().toStdString();
        l.sourceBpm = lo["sourceBpm"].toDouble(120.0);
        l.sourceFirstBeatSec = lo["sourceFirstBeatSec"].toDouble(0.0);
        l.sourceKey = lo["sourceKey"].toInt(-1);
        l.gainDb = lo["gainDb"].toDouble(0.0);
        l.pan = lo["pan"].toDouble(0.0);
        l.muted = lo["muted"].toBool(false);
        l.solo = lo["solo"].toBool(false);
        l.offsetMs = lo["offsetMs"].toDouble(0.0);
        l.manualPitchSemitones = lo["manualPitchSemitones"].toDouble(0.0);
        l.manualTempoRatio = lo["manualTempoRatio"].toDouble(1.0);
    }
    out = std::move(cfg);
    return true;
}

void RemixStudioWidget::buildUi() {
    auto* root = new QVBoxLayout(this);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    // Unified 52px header
    auto* hdr = new QWidget();
    hdr->setFixedHeight(52);
    auto* hLay = new QHBoxLayout(hdr);
    hLay->setContentsMargins(24, 0, 24, 0);
    hLay->setSpacing(10);

    auto* title = new QLabel("Remix Studio");
    title->setObjectName("viewTitle");
    hLay->addWidget(title);

    modeSwitch_ = new SegmentedSwitchWidget({"Quick Mashup", "4-Stem Studio"});
    modeSwitch_->setCompact(true);
    connect(modeSwitch_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        if (modeStack_) modeStack_->setCurrentIndex(idx);
        if (idx == 0) {
            syncQuickMashupUi();
            refreshMashupMatches();
        }
    });
    hLay->addWidget(modeSwitch_);
    hLay->addStretch();

    presetCombo_ = new QComboBox();
    presetCombo_->setMinimumWidth(160);
    presetCombo_->setMaximumWidth(220);
    presetCombo_->setPlaceholderText("Saved remixes...");
    connect(presetCombo_, qOverload<int>(&QComboBox::activated), this, &RemixStudioWidget::applySelectedPreset);
    hLay->addWidget(presetCombo_);

    auto* saveBtn = new IconButton(IconId::Save);
    saveBtn->setFixedSize(28, 28);
    saveBtn->setIconSizePx(14);
    saveBtn->setStyleKind(IconButton::Style::Ghost);
    saveBtn->setToolTip("Save Remix Preset");
    connect(saveBtn, &IconButton::clicked, this, &RemixStudioWidget::savePresetDialog);
    hLay->addWidget(saveBtn);

    auto* delBtn = new IconButton(IconId::Trash);
    delBtn->setFixedSize(28, 28);
    delBtn->setIconSizePx(14);
    delBtn->setStyleKind(IconButton::Style::Ghost);
    delBtn->setToolTip("Delete Selected Preset");
    connect(delBtn, &IconButton::clicked, this, &RemixStudioWidget::deleteCurrentPreset);
    hLay->addWidget(delBtn);

    auto* expFlac = new IconButton(IconId::Export, "Export FLAC", IconButton::Style::Tonal);
    expFlac->setFixedHeight(28);
    expFlac->setIconSizePx(13);
    connect(expFlac, &IconButton::clicked, this, [this]() { exportRemix(true); });
    hLay->addWidget(expFlac);

    auto* expWav = new QPushButton("WAV");
    expWav->setFixedHeight(28);
    expWav->setToolTip("Export remix as 24-bit WAV");
    connect(expWav, &QPushButton::clicked, this, [this]() { exportRemix(false); });
    hLay->addWidget(expWav);
    root->addWidget(hdr);

    auto* topDiv = new QFrame();
    topDiv->setObjectName("hairline");
    topDiv->setFixedHeight(1);
    root->addWidget(topDiv);

    // Optional ONNX module notice banner (shared across Quick Mashup & 4-Stem Studio)
    auto* bannerWrap = new QWidget();
    auto* bwLay = new QVBoxLayout(bannerWrap);
    bwLay->setContentsMargins(24, 12, 24, 0);
    bwLay->setSpacing(0);
    moduleBanner_ = new QFrame();
    moduleBanner_->setObjectName("rackModule");
    auto* mbLay = new QHBoxLayout(moduleBanner_);
    mbLay->setContentsMargins(16, 10, 16, 10);
    mbLay->setSpacing(12);
    moduleBannerLabel_ = new QLabel(
        "4-stem separation uses the optional Remix Studio ONNX module (~145 MB, MIT). "
        "You can still mix cached stems or any local audio files non-destructively.");
    moduleBannerLabel_->setObjectName("muted");
    moduleBannerLabel_->setWordWrap(true);
    mbLay->addWidget(moduleBannerLabel_, 1);
    auto* modSettingsBtn = new QPushButton("Open Modules");
    connect(modSettingsBtn, &QPushButton::clicked, this, &RemixStudioWidget::openModulesSettingsRequested);
    auto* modLocalBtn = new IconButton(IconId::Download, "Install .tar.gz", IconButton::Style::Tonal);
    modLocalBtn->setFixedHeight(28);
    connect(modLocalBtn, &IconButton::clicked, this, [this]() {
        if (!modules_) return;
        const QString f = QFileDialog::getOpenFileName(this, "Install Remix Studio Module", "", "Module Archive (*.tar.gz *.tgz)");
        if (f.isEmpty()) return;
        QString err;
        if (!modules_->installFromTarball("remix", f, {}, &err)) {
            statusLabel_->setText(err);
        } else {
            refreshModuleStatus();
            statusLabel_->setText("Remix Studio module installed.");
        }
    });
    mbLay->addWidget(modSettingsBtn);
    mbLay->addWidget(modLocalBtn);
    bwLay->addWidget(moduleBanner_);
    root->addWidget(bannerWrap);

    modeStack_ = new QStackedWidget();
    modeStack_->addWidget(buildQuickMashupPage());

    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    SmoothScrollFilter::attach(scroll);

    auto* body = new QWidget();
    auto* bLay = new QVBoxLayout(body);
    bLay->setContentsMargins(24, 14, 24, 24);
    bLay->setSpacing(14);

    // Master Sync control strip (Row 1: Playback/BPM/Key/Auto-Sync, Row 2: GPU/Quality/Batch Separation)
    auto* masterCard = new QFrame();
    masterCard->setObjectName("rackModule");
    auto* mOuter = new QVBoxLayout(masterCard);
    mOuter->setContentsMargins(18, 12, 18, 12);
    mOuter->setSpacing(10);
    auto* mLay = new QHBoxLayout();
    mLay->setContentsMargins(0, 0, 0, 0);
    mLay->setSpacing(14);

    playBtn_ = new IconButton(IconId::Play, "Play Remix", IconButton::Style::Tonal);
    playBtn_->setFixedHeight(32);
    playBtn_->setIconSizePx(14);
    connect(playBtn_, &IconButton::clicked, this, &RemixStudioWidget::togglePlayback);
    mLay->addWidget(playBtn_);

    masterBpmScrub_ = new NumericScrubberWidget("MASTER BPM", 60.0, 180.0, 120.0, "BPM", 1, false);
    masterBpmScrub_->setFixedWidth(116);
    connect(masterBpmScrub_, &NumericScrubberWidget::valueChanged, this, [this](double v) {
        if (updating_) return;
        config_.masterBpm = v;
        pushLiveParams();
    });
    mLay->addWidget(masterBpmScrub_);

    auto* keyCol = new QVBoxLayout();
    keyCol->setSpacing(2);
    auto* keyHdr = new QLabel("MASTER KEY");
    keyHdr->setObjectName("sectionLabel");
    masterKeyCombo_ = new QComboBox();
    masterKeyCombo_->setMinimumWidth(188);
    masterKeyCombo_->addItem("Original (No Lock)", -1);
    for (int k = 0; k < 24; ++k) {
        masterKeyCombo_->addItem(QString::fromStdString(BpmKeyAnalyzer::keyName(k)), k);
    }
    connect(masterKeyCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (updating_) return;
        config_.masterKey = masterKeyCombo_->currentData().toInt();
        pushLiveParams();
    });
    keyCol->addWidget(keyHdr);
    keyCol->addWidget(masterKeyCombo_);
    mLay->addLayout(keyCol);

    autoSyncTog_ = new TactileToggleWidget("Auto-Sync");
    autoSyncTog_->setChecked(false);
    connect(autoSyncTog_, &TactileToggleWidget::toggled, this, [this](bool on) {
        if (updating_) return;
        config_.autoSync = on;
        if (qmSyncToggle_) qmSyncToggle_->setChecked(on);
        pushLiveParams();
    });
    mLay->addWidget(autoSyncTog_);

    auto* analyzeBtn = new QPushButton("Analyze BPM / Key");
    analyzeBtn->setFixedHeight(30);
    connect(analyzeBtn, &QPushButton::clicked, this, &RemixStudioWidget::analyzeAllLanes);
    mLay->addWidget(analyzeBtn);

    mLay->addStretch();
    mOuter->addLayout(mLay);

    auto* mDiv = new QFrame();
    mDiv->setObjectName("hairline");
    mDiv->setFixedHeight(1);
    mOuter->addWidget(mDiv);

    auto* sepRow = new QHBoxLayout();
    sepRow->setContentsMargins(0, 0, 0, 0);
    sepRow->setSpacing(12);

    gpuTog_ = new TactileToggleWidget("Discrete GPU");
    const GpuInfo gpu = StemSeparator::detectDiscreteGpu();
    gpuTog_->setToolTip(gpu.available
        ? QString::fromStdString(gpu.name) + " (falls back to CPU if module lacks GPU EP)"
        : "No discrete GPU detected — will use CPU");
    connect(gpuTog_, &TactileToggleWidget::toggled, this, [this](bool on) {
        if (updating_) return;
        useDiscreteGpu_ = on;
        emit discreteGpuChanged(on);
    });
    sepRow->addWidget(gpuTog_);

    auto* qLbl = new QLabel("QUALITY");
    qLbl->setObjectName("sectionLabel");
    sepRow->addWidget(qLbl);

    qualityCombo_ = new QComboBox();
    qualityCombo_->setMinimumWidth(148);
    qualityCombo_->addItem("Standard (1×)", 0);
    qualityCombo_->addItem("HQ Shifts (2×)", 1);
    qualityCombo_->addItem("Ultra Shifts (3×)", 2);
    connect(qualityCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int) {
        if (updating_) return;
        remixShifts_ = std::clamp(qualityCombo_->currentData().toInt(), 0, 2);
        emit remixShiftsChanged(remixShifts_);
    });
    sepRow->addWidget(qualityCombo_);

    sepRow->addStretch();

    fillAllBtn_ = new QPushButton("Fill 4 Lanes");
    fillAllBtn_->setFixedHeight(28);
    fillAllBtn_->setToolTip("Assign the first selected track across Vocals, Drums, Bass, and Other");
    connect(fillAllBtn_, &QPushButton::clicked, this, &RemixStudioWidget::fillAllLanesFromSelected);
    sepRow->addWidget(fillAllBtn_);

    sepAllBtn_ = new QPushButton("Separate All");
    sepAllBtn_->setFixedHeight(28);
    sepAllBtn_->setToolTip("Separate every unique track assigned in the 4 lanes");
    connect(sepAllBtn_, &QPushButton::clicked, this, &RemixStudioWidget::separateAllLanes);
    sepRow->addWidget(sepAllBtn_);

    cancelBtn_ = new QPushButton("Cancel");
    cancelBtn_->setFixedHeight(28);
    cancelBtn_->hide();
    connect(cancelBtn_, &QPushButton::clicked, this, [this]() {
        cancelWork_->store(true);
        statusLabel_->setText("Cancelling...");
    });
    sepRow->addWidget(cancelBtn_);

    mOuter->addLayout(sepRow);
    bLay->addWidget(masterCard);

    // 4 clean horizontal stem lanes (Vocals, Drums, Bass, Other)
    for (int i = 0; i < kRemixLanes; ++i) {
        auto* card = new QFrame();
        card->setObjectName("rackModule");
        auto* cLay = new QVBoxLayout(card);
        cLay->setContentsMargins(18, 12, 18, 12);
        cLay->setSpacing(8);

        auto& ui = laneUi_[i];
        ui.card = card;
        card->setAcceptDrops(true);
        card->setProperty("remixLaneIndex", i);
        card->installEventFilter(this);

        // Row 1: Lane label | Track selector | Separate | BPM·Key badge
        auto* r1 = new QHBoxLayout();
        r1->setSpacing(10);
        auto* nameLbl = new QLabel(RemixEngine::laneName(i));
        nameLbl->setObjectName("moduleTitle");
        nameLbl->setFixedWidth(68);
        r1->addWidget(nameLbl);

        ui.trackCombo = new QComboBox();
        ui.trackCombo->setEditable(true);
        ui.trackCombo->setInsertPolicy(QComboBox::NoInsert);
        ui.trackCombo->setMinimumWidth(220);
        if (auto* comp = new QCompleter(ui.trackCombo->model(), ui.trackCombo)) {
            comp->setFilterMode(Qt::MatchContains);
            comp->setCaseSensitivity(Qt::CaseInsensitive);
            comp->setCompletionMode(QCompleter::PopupCompletion);
            ui.trackCombo->setCompleter(comp);
        }
        connect(ui.trackCombo, qOverload<int>(&QComboBox::activated), this, [this, i](int idx) {
            if (updating_) return;
            const QString key = laneUi_[i].trackCombo->itemData(idx).toString();
            loadTrackIntoLane(i, key);
        });
        r1->addWidget(ui.trackCombo, 1);

        ui.sepBtn = new QPushButton("Separate");
        ui.sepBtn->setFixedHeight(28);
        ui.sepBtn->setToolTip("Separate this track into 4 lossless cached FLAC stems (original untouched)");
        connect(ui.sepBtn, &QPushButton::clicked, this, [this, i]() { separateLane(i); });
        r1->addWidget(ui.sepBtn);

        ui.metaLabel = new QLabel("—");
        ui.metaLabel->setObjectName("mono");
        ui.metaLabel->setMinimumWidth(148);
        ui.metaLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
        r1->addWidget(ui.metaLabel);
        cLay->addLayout(r1);

        // Row 2: M / S | Gain | Pan | Offset | Pitch
        auto* r2 = new QHBoxLayout();
        r2->setSpacing(12);

        ui.muteBtn = new QPushButton("M");
        ui.muteBtn->setObjectName("stripBtn");
        ui.muteBtn->setCheckable(true);
        ui.muteBtn->setFixedSize(34, 28);
        ui.muteBtn->setToolTip("Mute lane");
        connect(ui.muteBtn, &QPushButton::toggled, this, [this, i](bool on) {
            if (updating_) return;
            config_.lanes[i].muted = on;
            pushLiveParams();
        });
        ui.soloBtn = new QPushButton("S");
        ui.soloBtn->setObjectName("stripBtn");
        ui.soloBtn->setCheckable(true);
        ui.soloBtn->setFixedSize(34, 28);
        ui.soloBtn->setToolTip("Solo lane");
        connect(ui.soloBtn, &QPushButton::toggled, this, [this, i](bool on) {
            if (updating_) return;
            config_.lanes[i].solo = on;
            pushLiveParams();
        });
        r2->addWidget(ui.muteBtn);
        r2->addWidget(ui.soloBtn);

        auto* gLbl = new QLabel("GAIN");
        gLbl->setObjectName("sectionLabel");
        r2->addWidget(gLbl);
        ui.gainSlider = new QSlider(Qt::Horizontal);
        ui.gainSlider->setRange(-360, 120);
        ui.gainSlider->setValue(0);
        ui.gainSlider->setMinimumWidth(120);
        ui.gainLabel = new QLabel("0.0 dB");
        ui.gainLabel->setObjectName("mono");
        ui.gainLabel->setFixedWidth(56);
        connect(ui.gainSlider, &QSlider::valueChanged, this, [this, i](int v) {
            const double db = static_cast<double>(v) / 10.0;
            laneUi_[i].gainLabel->setText(QString("%1 dB").arg(db, 0, 'f', 1));
            if (updating_) return;
            config_.lanes[i].gainDb = db;
            pushLiveParams();
        });
        r2->addWidget(ui.gainSlider, 1);
        r2->addWidget(ui.gainLabel);

        ui.panKnob = new RotaryKnobWidget("Pan", -1.0, 1.0, 0.0, "", 2);
        connect(ui.panKnob, &RotaryKnobWidget::valueChanged, this, [this, i](double v) {
            if (updating_) return;
            config_.lanes[i].pan = v;
            pushLiveParams();
        });
        r2->addWidget(ui.panKnob);

        ui.offsetScrub = new NumericScrubberWidget("OFFSET", -2000.0, 2000.0, 0.0, "ms", 0, false);
        ui.offsetScrub->setFixedWidth(92);
        connect(ui.offsetScrub, &NumericScrubberWidget::valueChanged, this, [this, i](double v) {
            if (updating_) return;
            config_.lanes[i].offsetMs = v;
            pushLiveParams();
        });
        r2->addWidget(ui.offsetScrub);

        ui.pitchScrub = new NumericScrubberWidget("PITCH", -12.0, 12.0, 0.0, "st", 1, false);
        ui.pitchScrub->setFixedWidth(84);
        connect(ui.pitchScrub, &NumericScrubberWidget::valueChanged, this, [this, i](double v) {
            if (updating_) return;
            config_.lanes[i].manualPitchSemitones = v;
            pushLiveParams();
        });
        r2->addWidget(ui.pitchScrub);
        cLay->addLayout(r2);

        ui.meterBar = new QProgressBar();
        ui.meterBar->setRange(0, 100);
        ui.meterBar->setValue(0);
        ui.meterBar->setTextVisible(false);
        ui.meterBar->setFixedHeight(3);
        cLay->addWidget(ui.meterBar);

        ui.progBar = new QProgressBar();
        ui.progBar->setRange(0, 100);
        ui.progBar->setValue(0);
        ui.progBar->setTextVisible(false);
        ui.progBar->setFixedHeight(3);
        ui.progBar->hide();
        cLay->addWidget(ui.progBar);

        bLay->addWidget(card);
    }

    statusLabel_ = new QLabel("Pick a vocal song and an instrumental song to mash up. Original library files are never modified.");
    statusLabel_->setObjectName("subtle");

    scroll->setWidget(body);
    modeStack_->addWidget(scroll);
    root->addWidget(modeStack_, 1);

    auto* footBar = new QWidget();
    auto* fLay = new QHBoxLayout(footBar);
    fLay->setContentsMargins(24, 6, 24, 10);
    fLay->addWidget(statusLabel_, 1);
    root->addWidget(footBar);
}

QWidget* RemixStudioWidget::buildQuickMashupPage() {
    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    SmoothScrollFilter::attach(scroll);

    auto* page = new QWidget();
    auto* lay = new QVBoxLayout(page);
    lay->setContentsMargins(24, 10, 24, 10);
    lay->setSpacing(9);

    // Side-by-side Deck A (Vocals) & Deck B (Instrumental) with dedicated search bars + album art
    auto* decksRow = new QHBoxLayout();
    decksRow->setSpacing(14);

    auto makeSearchBar = [](const QString& placeholder, const QString& accName) {
        auto* le = new QLineEdit();
        le->setPlaceholderText(placeholder);
        le->setAccessibleName(accName);
        le->setClearButtonEnabled(true);
        le->setFixedHeight(30);
        le->addAction(makeVectorIcon(IconId::Search, themePalette().textMuted, 13), QLineEdit::LeadingPosition);
        return le;
    };

    auto buildDeckCard = [&](int deckIdx) {
        const bool isVoc = (deckIdx == 0);
        auto* card = new QFrame();
        card->setObjectName("rackModule");
        card->setAcceptDrops(true);
        card->setProperty("remixMashupDeck", deckIdx);
        card->installEventFilter(this);

        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(16, 12, 16, 12);
        cl->setSpacing(8);

        // Header row: label | stem badge | clear
        auto* top = new QHBoxLayout();
        auto* lbl = new QLabel(isVoc ? "DECK A  ·  VOCALS" : "DECK B  ·  INSTRUMENTAL");
        lbl->setObjectName("sectionLabel");
        auto* stLbl = new QLabel("—");
        stLbl->setObjectName("mono");
        auto* clrBtn = new IconButton(IconId::Close);
        clrBtn->setFixedSize(22, 22);
        clrBtn->setIconSizePx(11);
        clrBtn->setToolTip(isVoc ? "Clear vocal deck" : "Clear instrumental deck");
        clrBtn->setAccessibleName(isVoc ? "Clear Vocal Track" : "Clear Instrumental Track");
        connect(clrBtn, &IconButton::clicked, this, [this, isVoc]() {
            loadQuickMashupTrack(QString(), isVoc);
        });
        top->addWidget(lbl);
        top->addStretch();
        top->addWidget(stLbl);
        top->addWidget(clrBtn);
        cl->addLayout(top);

        // Selected track hero row: 64x64 rounded cover + title/artist + BPM/Key
        auto* hero = new QHBoxLayout();
        hero->setSpacing(12);
        auto* artLbl = new QLabel();
        artLbl->setFixedSize(64, 64);
        artLbl->setPixmap(makeRoundedCover(QPixmap(), 64, devicePixelRatioF(), themePalette()));
        hero->addWidget(artLbl);

        auto* metaCol = new QVBoxLayout();
        metaCol->setSpacing(2);
        auto* titleLbl = new QLabel(isVoc ? "No vocal track selected" : "No instrumental track selected");
        titleLbl->setFont(makeUiFont(13, QFont::DemiBold));
        auto* subLbl = new QLabel("Search below or drag from Library");
        subLbl->setObjectName("mono");
        subLbl->setWordWrap(true);
        metaCol->addStretch();
        metaCol->addWidget(titleLbl);
        metaCol->addWidget(subLbl);
        metaCol->addStretch();
        hero->addLayout(metaCol, 1);
        cl->addLayout(hero);

        // Dedicated search bar for this deck
        auto* search = makeSearchBar(
            isVoc ? "Search vocals track (title, artist, album)..." : "Search instrumental track (title, artist, album)...",
            isVoc ? "Vocals Track Search" : "Instrumental Track Search");
        connect(search, &QLineEdit::textChanged, this, [this, deckIdx]() {
            populateQuickMashupList(deckIdx);
        });
        cl->addWidget(search);

        // Visual track picker list with 34x34 album artwork thumbnails
        auto* list = new QListWidget();
        list->setIconSize(QSize(34, 34));
        list->setMinimumHeight(92);
        list->setMaximumHeight(112);
        list->setAccessibleName(isVoc ? "Vocals Track Results" : "Instrumental Track Results");
        list->setStyleSheet("QListWidget { border: 1px solid rgba(142,150,164,0.18); border-radius: 6px; padding: 2px; }");
        SmoothScrollFilter::attach(list);
        connect(list, &QListWidget::itemClicked, this, [this, isVoc](QListWidgetItem* item) {
            if (!item) return;
            const QString key = item->data(Qt::UserRole).toString();
            if (!key.isEmpty()) loadQuickMashupTrack(key, isVoc);
        });
        cl->addWidget(list);

        // Backing element toggles on Deck B (matching spacer on Deck A for crisp alignment)
        auto* elemRow = new QHBoxLayout();
        elemRow->setSpacing(6);
        if (isVoc) {
            auto* sp = new QLabel("Isolated Lead Vocal  ·  Individual Speed");
            sp->setObjectName("subtle");
            sp->setFixedHeight(24);
            elemRow->addWidget(sp);
            elemRow->addStretch();
        } else {
            auto makeElemBtn = [this](const QString& txt, int lane) {
                auto* b = new QPushButton(txt);
                b->setCheckable(true);
                b->setChecked(true);
                b->setFixedHeight(24);
                b->setAccessibleName(txt + " Stem Toggle");
                b->setStyleSheet(
                    "QPushButton { padding: 0px 10px; border-radius: 5px; font-size: 11px; "
                    "border: 1px solid rgba(142,150,164,0.35); background: transparent; color: rgba(142,150,164,0.9); }"
                    "QPushButton:checked { border: 1px solid rgba(232,80,26,0.70); background: rgba(232,80,26,0.14); color: #E8501A; font-weight: 600; }");
                connect(b, &QPushButton::toggled, this, [this, lane](bool on) {
                    if (updating_) return;
                    config_.lanes[lane].muted = !on;
                    pushLiveParams();
                });
                return b;
            };
            qmDrumsBtn_ = makeElemBtn("Drums", 1);
            qmBassBtn_  = makeElemBtn("Bass",  2);
            qmOtherBtn_ = makeElemBtn("Other", 3);
            elemRow->addWidget(qmDrumsBtn_);
            elemRow->addWidget(qmBassBtn_);
            elemRow->addWidget(qmOtherBtn_);
            elemRow->addStretch();
        }
        cl->addLayout(elemRow);

        // Individual per-deck Speed (default 1.00x), Pitch (default 0.0 st), and 1x Reset
        auto* spRow = new QHBoxLayout();
        spRow->setSpacing(10);
        auto* speedScrub = new NumericScrubberWidget("SPEED", 0.50, 1.50, 1.00, "×", 2, false);
        speedScrub->setFixedWidth(96);
        auto* pitchScrub = new NumericScrubberWidget("PITCH", -12.0, 12.0, 0.0, "st", 1, true);
        pitchScrub->setFixedWidth(92);
        auto* rstBtn = new QPushButton("1× Reset");
        rstBtn->setFixedHeight(24);
        rstBtn->setToolTip("Reset this deck to its original natural speed (1.00×) and pitch (0.0 st)");
        connect(speedScrub, &NumericScrubberWidget::valueChanged, this, [this, isVoc](double v) {
            if (updating_) return;
            if (isVoc) config_.lanes[0].manualTempoRatio = v;
            else for (int l = 1; l < kRemixLanes; ++l) config_.lanes[l].manualTempoRatio = v;
            pushLiveParams();
        });
        connect(pitchScrub, &NumericScrubberWidget::valueChanged, this, [this, isVoc](double v) {
            if (updating_) return;
            if (isVoc) config_.lanes[0].manualPitchSemitones = v;
            else for (int l = 1; l < kRemixLanes; ++l) config_.lanes[l].manualPitchSemitones = v;
            pushLiveParams();
        });
        connect(rstBtn, &QPushButton::clicked, this, [this, isVoc, speedScrub, pitchScrub]() {
            if (isVoc) {
                config_.lanes[0].manualTempoRatio = 1.0;
                config_.lanes[0].manualPitchSemitones = 0.0;
            } else {
                for (int l = 1; l < kRemixLanes; ++l) {
                    config_.lanes[l].manualTempoRatio = 1.0;
                    config_.lanes[l].manualPitchSemitones = 0.0;
                }
            }
            updating_ = true;
            speedScrub->setValue(1.0);
            pitchScrub->setValue(0.0);
            updating_ = false;
            pushLiveParams();
        });
        spRow->addWidget(speedScrub);
        spRow->addWidget(pitchScrub);
        spRow->addStretch();
        spRow->addWidget(rstBtn);
        cl->addLayout(spRow);

        // Level slider + meter bar
        auto* gRow = new QHBoxLayout();
        auto* gLbl = new QLabel(isVoc ? "LEVEL" : "LEVEL");
        gLbl->setObjectName("sectionLabel");
        gLbl->setFixedWidth(44);
        auto* gSlider = new QSlider(Qt::Horizontal);
        gSlider->setRange(-240, 60);
        gSlider->setValue(0);
        gSlider->setAccessibleName(isVoc ? "Vocals Level" : "Instrumental Level");
        connect(gSlider, &QSlider::valueChanged, this, [this, isVoc](int v) {
            if (isVoc) qmVocGainDb_ = static_cast<double>(v) / 10.0;
            else qmInstGainDb_ = static_cast<double>(v) / 10.0;
            if (!updating_) applyMashupGains();
        });
        gRow->addWidget(gLbl);
        gRow->addWidget(gSlider, 1);
        cl->addLayout(gRow);

        auto* meter = new QProgressBar();
        meter->setRange(0, 100);
        meter->setValue(0);
        meter->setTextVisible(false);
        meter->setFixedHeight(4);
        cl->addWidget(meter);

        if (isVoc) {
            qmVocArt_ = artLbl; qmVocTitle_ = titleLbl; qmVocStatus_ = stLbl;
            qmVocMeta_ = subLbl; qmVocSearch_ = search; qmVocList_ = list;
            qmVocGain_ = gSlider; qmVocSpeed_ = speedScrub; qmVocPitch_ = pitchScrub;
            qmVocMeter_ = meter;
        } else {
            qmInstArt_ = artLbl; qmInstTitle_ = titleLbl; qmInstStatus_ = stLbl;
            qmInstMeta_ = subLbl; qmInstSearch_ = search; qmInstList_ = list;
            qmInstGain_ = gSlider; qmInstSpeed_ = speedScrub; qmInstPitch_ = pitchScrub;
            qmInstMeter_ = meter;
        }
        return card;
    };

    decksRow->addWidget(buildDeckCard(0), 1);
    decksRow->addWidget(buildDeckCard(1), 1);
    lay->addLayout(decksRow);

    // Blend & Transport Console
    auto* console = new QFrame();
    console->setObjectName("rackModule");
    auto* conLay = new QVBoxLayout(console);
    conLay->setContentsMargins(16, 10, 16, 10);
    conLay->setSpacing(8);

    auto* actRow = new QHBoxLayout();
    actRow->setSpacing(8);

    qmMixBtn_ = new QPushButton("Mix && Play");
    qmMixBtn_->setFixedHeight(32);
    qmMixBtn_->setMinimumWidth(104);
    qmMixBtn_->setAccessibleName("Mix and Play Mashup");
    qmMixBtn_->setStyleSheet(
        "QPushButton { background: #E8501A; color: #FFFFFF; border: none; border-radius: 6px; "
        "font-weight: 600; padding: 0px 16px; }"
        "QPushButton:hover { background: #F2622E; }"
        "QPushButton:disabled { background: rgba(232,80,26,0.45); color: rgba(255,255,255,0.7); }");
    connect(qmMixBtn_, &QPushButton::clicked, this, &RemixStudioWidget::mixAndPlayQuickMashup);
    actRow->addWidget(qmMixBtn_);

    qmCancelBtn_ = new QPushButton("Cancel");
    qmCancelBtn_->setFixedHeight(32);
    qmCancelBtn_->hide();
    connect(qmCancelBtn_, &QPushButton::clicked, this, [this]() {
        cancelWork_->store(true);
        statusLabel_->setText("Cancelling stem separation...");
    });
    actRow->addWidget(qmCancelBtn_);

    auto* swapBtn = new QPushButton("Swap A ↔ B");
    swapBtn->setFixedHeight(32);
    swapBtn->setToolTip("Swap Vocals and Instrumental tracks");
    connect(swapBtn, &QPushButton::clicked, this, &RemixStudioWidget::swapMashupDecks);
    actRow->addWidget(swapBtn);

    qmSyncToggle_ = new TactileToggleWidget("Sync Tempo");
    qmSyncToggle_->setChecked(false);
    qmSyncToggle_->setToolTip("OFF by default: each song stays at its own natural BPM/speed unless enabled");
    connect(qmSyncToggle_, &TactileToggleWidget::toggled, this, [this](bool on) {
        if (updating_) return;
        config_.autoSync = on;
        if (autoSyncTog_) autoSyncTog_->setChecked(on);
        if (qmBpmScrub_) qmBpmScrub_->setEnabled(on);
        if (qmKeyMatchCombo_) qmKeyMatchCombo_->setEnabled(on);
        pushLiveParams();
    });
    actRow->addWidget(qmSyncToggle_);

    qmBpmScrub_ = new NumericScrubberWidget("MASTER BPM", 60.0, 180.0, 120.0, "BPM", 1, false);
    qmBpmScrub_->setFixedWidth(102);
    qmBpmScrub_->setEnabled(false);
    connect(qmBpmScrub_, &NumericScrubberWidget::valueChanged, this, [this](double v) {
        if (updating_) return;
        config_.masterBpm = v;
        if (masterBpmScrub_) masterBpmScrub_->setValue(v);
        pushLiveParams();
    });
    actRow->addWidget(qmBpmScrub_);

    qmKeyMatchCombo_ = new QComboBox();
    qmKeyMatchCombo_->setMinimumWidth(176);
    qmKeyMatchCombo_->setEnabled(false);
    qmKeyMatchCombo_->addItem("Match Instrumental", 0);
    qmKeyMatchCombo_->addItem("Match Vocals", 1);
    qmKeyMatchCombo_->addItem("Original (No Lock)", 2);
    qmKeyMatchCombo_->setCurrentIndex(2);
    connect(qmKeyMatchCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, [this](int idx) {
        if (updating_) return;
        qmKeyMatchMode_ = idx;
        syncQuickMashupUi();
        pushLiveParams();
    });
    actRow->addWidget(qmKeyMatchCombo_);
    actRow->addStretch();

    qmGpuHint_ = new QLabel();
    qmGpuHint_->setObjectName("mono");
    actRow->addWidget(qmGpuHint_);
    conLay->addLayout(actRow);

    auto* blendRow = new QHBoxLayout();
    blendRow->setSpacing(12);
    auto* vSide = new QLabel("VOCALS");
    vSide->setObjectName("sectionLabel");
    qmBlendSlider_ = new QSlider(Qt::Horizontal);
    qmBlendSlider_->setRange(-100, 100);
    qmBlendSlider_->setValue(0);
    qmBlendSlider_->setAccessibleName("Vocals to Instrumental Crossfader");
    connect(qmBlendSlider_, &QSlider::valueChanged, this, [this](int v) {
        qmBlend_ = static_cast<double>(v) / 100.0;
        if (!updating_) applyMashupGains();
    });
    auto* iSide = new QLabel("INSTRUMENTAL");
    iSide->setObjectName("sectionLabel");
    blendRow->addWidget(vSide);
    blendRow->addWidget(qmBlendSlider_, 1);
    blendRow->addWidget(iSide);
    conLay->addLayout(blendRow);

    qmProgBar_ = new QProgressBar();
    qmProgBar_->setRange(0, 100);
    qmProgBar_->setValue(0);
    qmProgBar_->setTextVisible(false);
    qmProgBar_->setFixedHeight(3);
    qmProgBar_->hide();
    conLay->addWidget(qmProgBar_);
    lay->addWidget(console);

    // Compact Compatible Library Matches Strip
    auto* matchCard = new QFrame();
    matchCard->setObjectName("rackModule");
    auto* mLay = new QVBoxLayout(matchCard);
    mLay->setContentsMargins(16, 10, 16, 10);
    mLay->setSpacing(6);

    auto* mHdr = new QHBoxLayout();
    auto* mTitle = new QLabel("COMPATIBLE IN LIBRARY");
    mTitle->setObjectName("sectionLabel");
    mHdr->addWidget(mTitle);
    mHdr->addStretch();
    qmScanLibBtn_ = new QPushButton("Scan Library BPM / Key");
    qmScanLibBtn_->setFixedHeight(26);
    connect(qmScanLibBtn_, &QPushButton::clicked, this, &RemixStudioWidget::scanLibraryBpmKey);
    mHdr->addWidget(qmScanLibBtn_);
    mLay->addLayout(mHdr);

    qmMatchesList_ = new QListWidget();
    qmMatchesList_->setMinimumHeight(60);
    qmMatchesList_->setMaximumHeight(92);
    SmoothScrollFilter::attach(qmMatchesList_);
    connect(qmMatchesList_, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (!item) return;
        const QString key = item->data(Qt::UserRole).toString();
        if (key.isEmpty()) return;
        loadQuickMashupTrack(key, qmVocKey_.isEmpty());
    });
    mLay->addWidget(qmMatchesList_);
    lay->addWidget(matchCard);
    lay->addStretch();

    updateGpuHint();
    scroll->setWidget(page);
    return scroll;
}

void RemixStudioWidget::setStemCacheLimitGb(int gb) {
    cacheLimitGb_ = std::clamp(gb, 1, 32);
}

void RemixStudioWidget::setUseDiscreteGpu(bool on) {
    useDiscreteGpu_ = on;
    updating_ = true;
    if (gpuTog_) gpuTog_->setChecked(on);
    updating_ = false;
}

void RemixStudioWidget::setRemixShifts(int shifts) {
    remixShifts_ = std::clamp(shifts, 0, 2);
    updating_ = true;
    if (qualityCombo_) {
        for (int i = 0; i < qualityCombo_->count(); ++i) {
            if (qualityCombo_->itemData(i).toInt() == remixShifts_) {
                qualityCombo_->setCurrentIndex(i);
                break;
            }
        }
    }
    updating_ = false;
}

void RemixStudioWidget::refreshModuleStatus() {
    const bool ready = modules_ && modules_->isInstalled("remix")
        && StemSeparator::moduleAvailable(modules_->moduleDir("remix").toStdString());
    if (moduleBanner_) moduleBanner_->setVisible(!ready);
    updateGpuHint();
}

void RemixStudioWidget::updateGpuHint() {
    if (!qmGpuHint_) return;
    const GpuInfo gpu = StemSeparator::detectDiscreteGpu();
    if (!gpu.available) {
        qmGpuHint_->setText("CPU");
        qmGpuHint_->setToolTip("No discrete GPU detected");
        return;
    }
    const std::string modDir = modules_ ? modules_->moduleDir("remix").toStdString() : std::string();
    const bool hasCuda = StemSeparator::moduleHasCudaEp(modDir);
    if (hasCuda) {
        qmGpuHint_->setText("CUDA Ready");
        qmGpuHint_->setToolTip(QString::fromStdString(gpu.name) + " with CUDA Execution Provider");
    } else if (!modDir.empty() && StemSeparator::moduleAvailable(modDir)) {
        qmGpuHint_->setText("CPU-only Module");
        qmGpuHint_->setToolTip("Installed Remix module lacks CUDA EP. Run: ./packaging/build-module-remix.sh --fetch --cuda --bundle-cuda-runtime");
    } else {
        qmGpuHint_->setText("Module Not Installed");
    }
}

void RemixStudioWidget::refreshLibraryTracks() {
    if (!db_) return;
    tracks_ = db_->allTracks();
    updating_ = true;
    for (int i = 0; i < kRemixLanes; ++i) {
        auto* cb = laneUi_[i].trackCombo;
        const QString curKey = QString::fromStdString(config_.lanes[i].trackKey);
        cb->clear();
        cb->addItem("— None —", QString());
        int sel = 0;
        for (size_t t = 0; t < tracks_.size(); ++t) {
            const auto& tr = tracks_[t];
            const QString key = QString::fromStdString(tr.effectiveKey());
            cb->addItem(QString::fromStdString(tr.displayTitle() + " — " + tr.displayArtist()), key);
            if (!curKey.isEmpty() && key == curKey) sel = static_cast<int>(t) + 1;
        }
        cb->setCurrentIndex(sel);
    }
    updating_ = false;
    populateQuickMashupList(0);
    populateQuickMashupList(1);
    syncQuickMashupUi();
    refreshMashupMatches();
}

void RemixStudioWidget::refreshPresets() {
    if (!db_) return;
    presets_ = db_->loadRemixPresets();
    presetCombo_->clear();
    for (const auto& p : presets_) {
        presetCombo_->addItem(QString::fromStdString(p.name));
    }
}

void RemixStudioWidget::syncUiFromConfig() {
    updating_ = true;
    masterBpmScrub_->setValue(config_.masterBpm);
    int keyIdx = 0;
    for (int i = 0; i < masterKeyCombo_->count(); ++i) {
        if (masterKeyCombo_->itemData(i).toInt() == config_.masterKey) { keyIdx = i; break; }
    }
    masterKeyCombo_->setCurrentIndex(keyIdx);
    autoSyncTog_->setChecked(config_.autoSync);

    for (int i = 0; i < kRemixLanes; ++i) {
        const auto& l = config_.lanes[i];
        auto& ui = laneUi_[i];
        ui.muteBtn->setChecked(l.muted);
        ui.soloBtn->setChecked(l.solo);
        ui.gainSlider->setValue(static_cast<int>(std::llround(l.gainDb * 10.0)));
        ui.gainLabel->setText(QString("%1 dB").arg(l.gainDb, 0, 'f', 1));
        ui.panKnob->setValue(l.pan);
        ui.offsetScrub->setValue(l.offsetMs);
        ui.pitchScrub->setValue(l.manualPitchSemitones);

        QStringList meta;
        if (l.sourceBpm > 10.0) meta << QString("%1 BPM").arg(l.sourceBpm, 0, 'f', 0);
        if (l.sourceKey >= 0) meta << QString::fromStdString(BpmKeyAnalyzer::keyShortName(l.sourceKey));
        if (!l.stemPath.empty()) {
            const bool isCachedStem = QString::fromStdString(l.stemPath).contains("/stems/");
            meta << (isCachedStem ? "STEM" : "RAW");
        }
        ui.metaLabel->setText(meta.isEmpty() ? QString("—") : meta.join(" · "));

        // Match track combo
        int sel = 0;
        for (int idx = 1; idx < ui.trackCombo->count(); ++idx) {
            if (ui.trackCombo->itemData(idx).toString().toStdString() == l.trackKey) {
                sel = idx;
                break;
            }
        }
        ui.trackCombo->setCurrentIndex(sel);
    }
    updating_ = false;
}

void RemixStudioWidget::pushLiveParams() {
    engine_->updateParameters(config_);
}

void RemixStudioWidget::loadTrackIntoLane(int lane, const QString& segmentKey) {
    if (lane < 0 || lane >= kRemixLanes) return;
    if (segmentKey.isEmpty()) {
        config_.lanes[lane] = StemLaneConfig{};
        syncUiFromConfig();
        return;
    }
    TrackRecord tr;
    if (!db_ || !db_->trackBySegmentKey(segmentKey.toStdString(), tr)) return;

    auto& lc = config_.lanes[lane];
    lc.trackKey = tr.effectiveKey();
    lc.trackTitle = tr.displayTitle();

    // Reuse cached separated stem immediately if available, else fall back to original read-only track.
    const std::string cacheRoot = SettingsStore::stemCacheDir().toStdString();
    const StemSet cached = StemSeparator::cachedStemsForTrack(tr.path, cacheRoot);
    lc.stemPath = cached.complete() ? cached.pathForLane(lane) : tr.path;

    TrackAnalysisRecord an;
    if (db_->loadTrackAnalysis(lc.trackKey, an)) {
        lc.sourceBpm = an.bpm;
        lc.sourceFirstBeatSec = an.firstBeatSec;
        lc.sourceKey = an.musicalKey;
    }
    syncUiFromConfig();
    statusLabel_->setText(cached.complete()
        ? QString("Loaded cached %1 stem for %2.").arg(RemixEngine::laneName(lane), QString::fromStdString(tr.displayTitle()))
        : QString("Loaded full track on %1 — click Separate to isolate stem.").arg(RemixEngine::laneName(lane)));
}

void RemixStudioWidget::separateLane(int lane) {
    if (lane < 0 || lane >= kRemixLanes) return;
    const std::string key = config_.lanes[lane].trackKey;
    if (key.empty() || !db_) {
        statusLabel_->setText("Select a track in this lane first.");
        return;
    }
    TrackRecord tr;
    if (!db_->trackBySegmentKey(key, tr)) return;

    const std::string modDir = modules_ ? modules_->moduleDir("remix").toStdString() : std::string();
    const std::string cacheRoot = SettingsStore::stemCacheDir().toStdString();
    const int64_t maxBytes = static_cast<int64_t>(cacheLimitGb_) * 1024LL * 1024LL * 1024LL;

    if (!StemSeparator::moduleAvailable(modDir)) {
        statusLabel_->setText("Install the optional Remix Studio ONNX module in Settings → Modules to separate stems.");
        return;
    }

    if (busySeparating_) {
        statusLabel_->setText("Separation already running — click Cancel to abort.");
        return;
    }
    busySeparating_ = true;
    laneUi_[lane].sepBtn->setEnabled(false);
    if (sepAllBtn_) sepAllBtn_->setEnabled(false);
    if (cancelBtn_) cancelBtn_->show();
    laneUi_[lane].progBar->setValue(2);
    laneUi_[lane].progBar->show();
    auto cancelTok = std::make_shared<std::atomic<bool>>(false);
    cancelWork_ = cancelTok;
    QPointer<RemixStudioWidget> self(this);
    auto alive = alive_;
    const std::string path = tr.path;
    SeparationOptions sopts;
    sopts.useDiscreteGpu = useDiscreteGpu_;
    sopts.shifts = remixShifts_;
    sopts.overlap = 0.25;
    sopts.transitionPower = 1.0;

    std::thread([self, alive, cancelTok, lane, key, path, modDir, cacheRoot, maxBytes, sopts]() {
        StemSet out;
        std::string err;
        const bool ok = StemSeparator::separateTrack(
            path, modDir, cacheRoot, maxBytes, sopts, out,
            [self, alive, lane](double p01, const std::string& stage) {
                if (!alive->load()) return;
                QMetaObject::invokeMethod(qApp, [self, alive, lane, p01, stage]() {
                    if (!alive->load() || !self) return;
                    self->laneUi_[lane].progBar->setValue(std::clamp(static_cast<int>(p01 * 100.0), 0, 100));
                    self->statusLabel_->setText(QString::fromStdString(stage));
                }, Qt::QueuedConnection);
            },
            *cancelTok, &err);
        const std::string prov = StemSeparator::activeExecutionProvider();

        QMetaObject::invokeMethod(qApp, [self, alive, lane, key, ok, out, err, prov]() {
            if (!alive->load() || !self) return;
            self->busySeparating_ = false;
            self->laneUi_[lane].sepBtn->setEnabled(true);
            if (self->sepAllBtn_) self->sepAllBtn_->setEnabled(true);
            if (self->cancelBtn_) self->cancelBtn_->hide();
            self->laneUi_[lane].progBar->hide();
            if (!ok) {
                self->statusLabel_->setText(QString("Separation failed: %1").arg(QString::fromStdString(err)));
                return;
            }
            for (int i = 0; i < kRemixLanes; ++i) {
                if (self->config_.lanes[i].trackKey == key) {
                    self->config_.lanes[i].stemPath = out.pathForLane(i);
                }
            }
            self->syncUiFromConfig();
            self->statusLabel_->setText(QString("[%1] 4 lossless FLAC stems cached. Original library file untouched.")
                .arg(QString::fromStdString(prov)));
        }, Qt::QueuedConnection);
    }).detach();
}

void RemixStudioWidget::fillAllLanesFromSelected() {
    QString srcKey;
    for (int i = 0; i < kRemixLanes; ++i) {
        if (!config_.lanes[i].trackKey.empty()) {
            srcKey = QString::fromStdString(config_.lanes[i].trackKey);
            break;
        }
    }
    if (srcKey.isEmpty()) {
        statusLabel_->setText("Select a track in Vocals (or any lane) first.");
        return;
    }
    for (int i = 0; i < kRemixLanes; ++i) {
        loadTrackIntoLane(i, srcKey);
    }
    statusLabel_->setText("Assigned track across all 4 lanes — click Separate All to split its stems.");
}

void RemixStudioWidget::separateAllLanes() {
    if (busySeparating_ || !db_) return;
    std::vector<std::pair<std::string, std::string>> jobs; // (trackKey, path)
    for (int i = 0; i < kRemixLanes; ++i) {
        const std::string& k = config_.lanes[i].trackKey;
        if (k.empty()) continue;
        bool seen = false;
        for (const auto& j : jobs) if (j.first == k) { seen = true; break; }
        if (seen) continue;
        TrackRecord tr;
        if (db_->trackBySegmentKey(k, tr)) jobs.emplace_back(k, tr.path);
    }
    if (jobs.empty()) {
        statusLabel_->setText("Assign at least one track before running Separate All.");
        return;
    }

    const std::string modDir = modules_ ? modules_->moduleDir("remix").toStdString() : std::string();
    if (!StemSeparator::moduleAvailable(modDir)) {
        statusLabel_->setText("Install the optional Remix Studio ONNX module in Settings → Modules to separate stems.");
        return;
    }

    const std::string cacheRoot = SettingsStore::stemCacheDir().toStdString();
    const int64_t maxBytes = static_cast<int64_t>(cacheLimitGb_) * 1024LL * 1024LL * 1024LL;
    SeparationOptions sopts;
    sopts.useDiscreteGpu = useDiscreteGpu_;
    sopts.shifts = remixShifts_;
    sopts.overlap = 0.25;
    sopts.transitionPower = 1.0;

    busySeparating_ = true;
    auto cancelTok = std::make_shared<std::atomic<bool>>(false);
    cancelWork_ = cancelTok;
    if (sepAllBtn_) sepAllBtn_->setEnabled(false);
    for (int i = 0; i < kRemixLanes; ++i) laneUi_[i].sepBtn->setEnabled(false);
    if (cancelBtn_) cancelBtn_->show();

    QPointer<RemixStudioWidget> self(this);
    auto alive = alive_;

    std::thread([self, alive, cancelTok, jobs, modDir, cacheRoot, maxBytes, sopts]() {
        bool allOk = true;
        std::string lastErr;
        for (size_t ji = 0; ji < jobs.size(); ++ji) {
            if (cancelTok->load()) { allOk = false; lastErr = "Cancelled."; break; }
            const auto& [key, path] = jobs[ji];
            StemSet out;
            std::string err;
            const bool ok = StemSeparator::separateTrack(
                path, modDir, cacheRoot, maxBytes, sopts, out,
                [self, alive, ji, total = jobs.size()](double p01, const std::string& stage) {
                    if (!alive->load()) return;
                    QMetaObject::invokeMethod(qApp, [self, alive, ji, total, p01, stage]() {
                        if (!alive->load() || !self) return;
                        self->statusLabel_->setText(QString("Track %1/%2 · %3")
                            .arg(ji + 1).arg(total).arg(QString::fromStdString(stage)));
                    }, Qt::QueuedConnection);
                },
                *cancelTok, &err);
            if (!ok) {
                allOk = false;
                lastErr = err;
                break;
            }
            QMetaObject::invokeMethod(qApp, [self, alive, key, out]() {
                if (!alive->load() || !self) return;
                for (int i = 0; i < kRemixLanes; ++i) {
                    if (self->config_.lanes[i].trackKey == key) {
                        self->config_.lanes[i].stemPath = out.pathForLane(i);
                    }
                }
                self->syncUiFromConfig();
            }, Qt::QueuedConnection);
        }
        const std::string prov = StemSeparator::activeExecutionProvider();
        QMetaObject::invokeMethod(qApp, [self, alive, allOk, lastErr, count = jobs.size(), prov]() {
            if (!alive->load() || !self) return;
            self->busySeparating_ = false;
            if (self->sepAllBtn_) self->sepAllBtn_->setEnabled(true);
            for (int i = 0; i < kRemixLanes; ++i) self->laneUi_[i].sepBtn->setEnabled(true);
            if (self->cancelBtn_) self->cancelBtn_->hide();
            if (allOk) {
                self->statusLabel_->setText(QString("[%1] Separated %2 unique track(s) to lossless FLAC cache.")
                    .arg(QString::fromStdString(prov)).arg(count));
            } else {
                self->statusLabel_->setText(QString("Batch separation stopped: %1").arg(QString::fromStdString(lastErr)));
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void RemixStudioWidget::analyzeAllLanes() {
    if (!db_) return;
    // Read all TrackRecords safely on the UI thread before spawning worker thread (zero cross-thread db_ access!).
    struct Job { int lane; std::string key; std::string path; double startSec; double endSec; };
    std::vector<Job> jobs;
    for (int i = 0; i < kRemixLanes; ++i) {
        const std::string& key = config_.lanes[i].trackKey;
        if (key.empty()) continue;
        TrackRecord tr;
        if (db_->trackBySegmentKey(key, tr)) {
            jobs.push_back({i, key, tr.path, tr.startSec, tr.endSec});
        }
    }
    if (jobs.empty()) {
        statusLabel_->setText("Assign at least one track before analyzing BPM & key.");
        return;
    }

    QPointer<RemixStudioWidget> self(this);
    auto alive = alive_;
    statusLabel_->setText("Analyzing BPM, beat-1 downbeat & musical key...");

    std::thread([self, alive, jobs]() {
        for (const auto& j : jobs) {
            if (!alive->load()) break;
            const TrackAnalysis an = BpmKeyAnalyzer::analyzeFile(j.path, j.startSec, j.endSec);
            if (!an.valid()) continue;
            QMetaObject::invokeMethod(qApp, [self, alive, j, an]() {
                if (!alive->load() || !self) return;
                if (self->db_) {
                    self->db_->saveTrackAnalysis({j.key, an.bpm, an.musicalKey, an.confidence, an.firstBeatSec});
                }
                if (self->config_.lanes[j.lane].trackKey == j.key) {
                    self->config_.lanes[j.lane].sourceBpm = an.bpm;
                    self->config_.lanes[j.lane].sourceFirstBeatSec = an.firstBeatSec;
                    self->config_.lanes[j.lane].sourceKey = an.musicalKey;
                }
                self->syncUiFromConfig();
            }, Qt::QueuedConnection);
        }
        QMetaObject::invokeMethod(qApp, [self, alive]() {
            if (!alive->load() || !self) return;
            self->pushLiveParams();
            self->statusLabel_->setText("BPM, beat-1 phase & key analysis complete.");
        }, Qt::QueuedConnection);
    }).detach();
}

void RemixStudioWidget::setPlayingState(bool playing) {
    playing_ = playing;
    if (playBtn_) {
        playBtn_->setIconId(playing ? IconId::Pause : IconId::Play);
        playBtn_->setCustomText(playing ? "Stop Remix" : "Play Remix");
    }
    if (playing) {
        if (meterTimer_ && !meterTimer_->isActive()) meterTimer_->start();
        if (qmMixBtn_) qmMixBtn_->setText("Stop Mix");
    } else {
        if (meterTimer_) meterTimer_->stop();
        if (qmMixBtn_) qmMixBtn_->setText("Mix && Play");
        for (int i = 0; i < kRemixLanes; ++i) {
            if (laneUi_[i].meterBar) laneUi_[i].meterBar->setValue(0);
        }
        if (qmVocMeter_) qmVocMeter_->setValue(0);
        if (qmInstMeter_) qmInstMeter_->setValue(0);
    }
}

void RemixStudioWidget::setModeIndex(int mode) {
    const int idx = std::clamp(mode, 0, 1);
    if (modeSwitch_) modeSwitch_->setCurrentIndex(idx, false);
    if (modeStack_) modeStack_->setCurrentIndex(idx);
    if (idx == 0) {
        syncQuickMashupUi();
        refreshMashupMatches();
    }
}

void RemixStudioWidget::loadQuickMashupTrack(const QString& segmentKey, bool asVocals) {
    if (asVocals) {
        qmVocKey_ = segmentKey;
        loadTrackIntoLane(0, segmentKey);
    } else {
        qmInstKey_ = segmentKey;
        for (int lane = 1; lane < kRemixLanes; ++lane) {
            loadTrackIntoLane(lane, segmentKey);
        }
    }
    syncQuickMashupUi();
    refreshMashupMatches();
}

void RemixStudioWidget::populateQuickMashupList(int deck) {
    QListWidget* list = (deck == 0) ? qmVocList_ : qmInstList_;
    QLineEdit* search = (deck == 0) ? qmVocSearch_ : qmInstSearch_;
    if (!list) return;
    const QString q = search ? search->text().trimmed() : QString();
    const QString curKey = (deck == 0) ? qmVocKey_ : qmInstKey_;
    const std::string cacheRoot = SettingsStore::stemCacheDir().toStdString();
    const double dpr = devicePixelRatioF();
    const auto& pal = themePalette();
    const QPixmap placeholder = makeRoundedCover(QPixmap(), 34, dpr, pal);

    list->clear();
    int shown = 0;
    for (const auto& tr : tracks_) {
        const QString title = QString::fromStdString(tr.displayTitle());
        const QString artist = QString::fromStdString(tr.displayArtist());
        const QString album = QString::fromStdString(tr.displayAlbum());
        if (!q.isEmpty()
            && !title.contains(q, Qt::CaseInsensitive)
            && !artist.contains(q, Qt::CaseInsensitive)
            && !album.contains(q, Qt::CaseInsensitive)) {
            continue;
        }
        const QString key = QString::fromStdString(tr.effectiveKey());
        const QString path = QString::fromStdString(tr.path);
        const bool cachedStem = StemSeparator::cachedStemsForTrack(tr.path, cacheRoot).complete();
        QString label = title + "\n" + artist + "  ·  " + formatTimeSec(tr.durationSec);
        if (cachedStem) label += "  ·  STEM";
        const QPixmap pm = artCache_.contains(path) ? makeRoundedCover(artCache_.value(path), 34, dpr, pal) : placeholder;
        auto* item = new QListWidgetItem(QIcon(pm), label);
        item->setData(Qt::UserRole, key);
        item->setData(Qt::UserRole + 1, path);
        list->addItem(item);
        if (!curKey.isEmpty() && key == curKey) list->setCurrentItem(item);
        if (!artCache_.contains(path) && shown < 24) requestDeckArtworkAsync(path);
        if (++shown >= 80) break;
    }
    if (list->count() == 0) {
        auto* empty = new QListWidgetItem(q.isEmpty() ? "Add music folders in Library first." : "No matching tracks.");
        empty->setFlags(Qt::NoItemFlags);
        list->addItem(empty);
    }
}

void RemixStudioWidget::requestDeckArtworkAsync(const QString& path) {
    if (path.isEmpty() || artCache_.contains(path)) return;
    artCache_.insert(path, QPixmap()); // mark in-flight
    const uint64_t gen = artGen_.load();
    QPointer<RemixStudioWidget> self(this);
    auto alive = alive_;
    std::thread([self, alive, gen, path]() {
        const auto art = MetadataReader::extractArtwork(path.toStdString());
        if (art.empty() || !alive->load()) return;
        QImage img;
        if (!img.loadFromData(art.bytes.data(), static_cast<int>(art.bytes.size()))) return;
        const QImage scaled = img.scaled(128, 128, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation);
        QMetaObject::invokeMethod(qApp, [self, alive, gen, path, scaled]() {
            if (!alive->load() || !self || gen != self->artGen_.load()) return;
            const QPixmap pm = QPixmap::fromImage(scaled);
            self->artCache_.insert(path, pm);
            const double dpr = self->devicePixelRatioF();
            const auto& pal = themePalette();
            const QIcon icon34(makeRoundedCover(pm, 34, dpr, pal));
            for (QListWidget* lw : {self->qmVocList_, self->qmInstList_}) {
                if (!lw) continue;
                for (int i = 0; i < lw->count(); ++i) {
                    if (auto* it = lw->item(i); it && it->data(Qt::UserRole + 1).toString() == path) {
                        it->setIcon(icon34);
                    }
                }
            }
            if (self->db_) {
                TrackRecord tr;
                if (!self->qmVocKey_.isEmpty() && self->db_->trackBySegmentKey(self->qmVocKey_.toStdString(), tr)
                    && QString::fromStdString(tr.path) == path && self->qmVocArt_) {
                    self->qmVocArt_->setPixmap(makeRoundedCover(pm, 64, dpr, pal));
                }
                if (!self->qmInstKey_.isEmpty() && self->db_->trackBySegmentKey(self->qmInstKey_.toStdString(), tr)
                    && QString::fromStdString(tr.path) == path && self->qmInstArt_) {
                    self->qmInstArt_->setPixmap(makeRoundedCover(pm, 64, dpr, pal));
                }
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void RemixStudioWidget::updateDeckHeroArt(int deck, const QString& path) {
    QLabel* artLbl = (deck == 0) ? qmVocArt_ : qmInstArt_;
    if (!artLbl) return;
    const double dpr = devicePixelRatioF();
    const auto& pal = themePalette();
    if (!path.isEmpty() && artCache_.contains(path) && !artCache_.value(path).isNull()) {
        artLbl->setPixmap(makeRoundedCover(artCache_.value(path), 64, dpr, pal));
    } else {
        artLbl->setPixmap(makeRoundedCover(QPixmap(), 64, dpr, pal));
        if (!path.isEmpty()) requestDeckArtworkAsync(path);
    }
}

void RemixStudioWidget::syncQuickMashupUi() {
    updating_ = true;
    auto describeDeck = [this](int deck, const StemLaneConfig& l, QLabel* titleLbl, QLabel* stLbl, QLabel* metaLbl,
                               NumericScrubberWidget* speedS, NumericScrubberWidget* pitchS) {
        if (!stLbl || !metaLbl || !titleLbl) return;
        if (l.trackKey.empty()) {
            titleLbl->setText(deck == 0 ? "No vocal track selected" : "No instrumental track selected");
            stLbl->setText("—");
            metaLbl->setText("Search below or drag from Library");
            updateDeckHeroArt(deck, QString());
            if (speedS) speedS->setValue(l.manualTempoRatio);
            if (pitchS) pitchS->setValue(l.manualPitchSemitones);
            return;
        }
        TrackRecord tr;
        const bool ok = db_ && db_->trackBySegmentKey(l.trackKey, tr);
        titleLbl->setText(ok ? QString::fromStdString(tr.displayTitle()) : QString::fromStdString(l.trackTitle));
        const bool isStem = QString::fromStdString(l.stemPath).contains("/stems/");
        stLbl->setText(isStem ? "STEM CACHED" : "FULL TRACK");
        QStringList m;
        if (ok) m << QString::fromStdString(tr.displayArtist());
        if (l.sourceBpm > 10.0) m << QString("%1 BPM").arg(l.sourceBpm, 0, 'f', 1);
        if (l.sourceKey >= 0) m << QString::fromStdString(BpmKeyAnalyzer::keyShortName(l.sourceKey));
        metaLbl->setText(m.isEmpty() ? "Natural speed (1.00×)" : m.join("  ·  "));
        if (ok) updateDeckHeroArt(deck, QString::fromStdString(tr.path));
        if (speedS) speedS->setValue(l.manualTempoRatio);
        if (pitchS) pitchS->setValue(l.manualPitchSemitones);
    };
    describeDeck(0, config_.lanes[0], qmVocTitle_, qmVocStatus_, qmVocMeta_, qmVocSpeed_, qmVocPitch_);
    describeDeck(1, config_.lanes[1], qmInstTitle_, qmInstStatus_, qmInstMeta_, qmInstSpeed_, qmInstPitch_);

    if (qmDrumsBtn_) qmDrumsBtn_->setChecked(!config_.lanes[1].muted);
    if (qmBassBtn_)  qmBassBtn_->setChecked(!config_.lanes[2].muted);
    if (qmOtherBtn_) qmOtherBtn_->setChecked(!config_.lanes[3].muted);
    if (qmSyncToggle_) qmSyncToggle_->setChecked(config_.autoSync);
    if (qmBpmScrub_) { qmBpmScrub_->setValue(config_.masterBpm); qmBpmScrub_->setEnabled(config_.autoSync); }
    if (qmKeyMatchCombo_) { qmKeyMatchCombo_->setCurrentIndex(qmKeyMatchMode_); qmKeyMatchCombo_->setEnabled(config_.autoSync); }

    if (config_.autoSync) {
        if (qmKeyMatchMode_ == 0 && config_.lanes[1].sourceKey >= 0) config_.masterKey = config_.lanes[1].sourceKey;
        else if (qmKeyMatchMode_ == 1 && config_.lanes[0].sourceKey >= 0) config_.masterKey = config_.lanes[0].sourceKey;
        else config_.masterKey = -1;
    } else {
        config_.masterKey = -1;
    }
    updating_ = false;
    updateGpuHint();
}

void RemixStudioWidget::applyMashupGains() {
    // Equal-power blend trim (-1 = vocals only, 0 = unity, +1 = instrumental only)
    constexpr double kHalfPi = 1.5707963267948966;
    const double t = (std::clamp(qmBlend_, -1.0, 1.0) + 1.0) * 0.5;
    const double bVocLin = std::max(1e-4, std::cos(t * kHalfPi) * 1.41421356);
    const double bInstLin = std::max(1e-4, std::sin(t * kHalfPi) * 1.41421356);
    const double vocTrimDb = (t >= 0.995) ? -60.0 : std::clamp(20.0 * std::log10(bVocLin), -60.0, 3.0);
    const double instTrimDb = (t <= 0.005) ? -60.0 : std::clamp(20.0 * std::log10(bInstLin), -60.0, 3.0);
    config_.lanes[0].gainDb = std::clamp(qmVocGainDb_ + vocTrimDb, -60.0, 12.0);
    for (int lane = 1; lane < kRemixLanes; ++lane) {
        config_.lanes[lane].gainDb = std::clamp(qmInstGainDb_ + instTrimDb, -60.0, 12.0);
    }
    pushLiveParams();
}

void RemixStudioWidget::refreshMashupMatches() {
    if (!qmMatchesList_ || !db_) return;
    qmMatchesList_->clear();
    const QString refKey = !qmVocKey_.isEmpty() ? qmVocKey_ : qmInstKey_;
    if (refKey.isEmpty()) {
        auto* hint = new QListWidgetItem("Pick a Vocal or Instrumental track to see BPM & Key compatible songs.");
        hint->setFlags(Qt::NoItemFlags);
        qmMatchesList_->addItem(hint);
        return;
    }
    TrackAnalysisRecord refAn{};
    const bool hasRef = db_->loadTrackAnalysis(refKey.toStdString(), refAn);

    struct MatchRow { TrackRecord tr; TrackAnalysisRecord an; HarmonicMatch hm; };
    std::vector<MatchRow> rows;
    for (const auto& tr : tracks_) {
        const std::string k = tr.effectiveKey();
        if (k == refKey.toStdString()) continue;
        TrackAnalysisRecord an{};
        if (!db_->loadTrackAnalysis(k, an)) continue;
        const auto hm = hasRef
            ? AutoMixTransition::scoreCompatibility(refAn.bpm, refAn.musicalKey, an.bpm, an.musicalKey)
            : HarmonicMatch{50.0, 1.0, 0, 0, "Analyzed"};
        rows.push_back({tr, an, hm});
    }
    std::sort(rows.begin(), rows.end(), [](const MatchRow& a, const MatchRow& b) {
        return a.hm.score > b.hm.score;
    });
    if (rows.empty()) {
        auto* hint = new QListWidgetItem("No analyzed tracks yet — click \"Scan Library BPM / Key\" above.");
        hint->setFlags(Qt::NoItemFlags);
        qmMatchesList_->addItem(hint);
        return;
    }
    const size_t limit = std::min<size_t>(8, rows.size());
    for (size_t i = 0; i < limit; ++i) {
        const auto& r = rows[i];
        const QString line = QString("%1%   %2   ·   %3 BPM  %4   ·   %5 — %6")
            .arg(static_cast<int>(std::llround(r.hm.score)), 3)
            .arg(QString::fromStdString(r.hm.reason))
            .arg(r.an.bpm, 0, 'f', 1)
            .arg(QString::fromStdString(BpmKeyAnalyzer::keyShortName(r.an.musicalKey)))
            .arg(QString::fromStdString(r.tr.displayTitle()))
            .arg(QString::fromStdString(r.tr.displayArtist()));
        auto* item = new QListWidgetItem(line);
        item->setData(Qt::UserRole, QString::fromStdString(r.tr.effectiveKey()));
        qmMatchesList_->addItem(item);
    }
}

void RemixStudioWidget::scanLibraryBpmKey() {
    if (!db_ || qmScanningLib_) return;
    qmScanningLib_ = true;
    if (qmScanLibBtn_) qmScanLibBtn_->setEnabled(false);
    struct Job { std::string key, path; double startSec, endSec; };
    std::vector<Job> jobs;
    for (const auto& tr : tracks_) {
        TrackAnalysisRecord existing{};
        if (!db_->loadTrackAnalysis(tr.effectiveKey(), existing)) {
            jobs.push_back({tr.effectiveKey(), tr.path, tr.startSec, tr.endSec});
            if (jobs.size() >= 60) break; // keep background scan snappy
        }
    }
    if (jobs.empty()) {
        qmScanningLib_ = false;
        if (qmScanLibBtn_) qmScanLibBtn_->setEnabled(true);
        statusLabel_->setText("All visible library tracks already analyzed.");
        refreshMashupMatches();
        return;
    }
    statusLabel_->setText(QString("Analyzing BPM / Key for %1 track(s)...").arg(jobs.size()));
    QPointer<RemixStudioWidget> self(this);
    auto alive = alive_;
    std::thread([self, alive, jobs = std::move(jobs)]() {
        for (size_t i = 0; i < jobs.size(); ++i) {
            if (!alive->load()) return;
            const auto& j = jobs[i];
            const auto an = BpmKeyAnalyzer::analyzeFile(j.path, j.startSec, j.endSec);
            if (an.valid()) {
                TrackAnalysisRecord rec{j.key, an.bpm, an.musicalKey, an.confidence, an.firstBeatSec};
                QMetaObject::invokeMethod(qApp, [self, alive, rec]() {
                    if (!alive->load() || !self || !self->db_) return;
                    self->db_->saveTrackAnalysis(rec);
                }, Qt::QueuedConnection);
            }
        }
        QMetaObject::invokeMethod(qApp, [self, alive]() {
            if (!alive->load() || !self) return;
            self->qmScanningLib_ = false;
            if (self->qmScanLibBtn_) self->qmScanLibBtn_->setEnabled(true);
            self->statusLabel_->setText("Library BPM / Key scan complete.");
            self->refreshMashupMatches();
        }, Qt::QueuedConnection);
    }).detach();
}

void RemixStudioWidget::swapMashupDecks() {
    std::swap(qmVocKey_, qmInstKey_);
    if (!qmVocKey_.isEmpty()) loadTrackIntoLane(0, qmVocKey_);
    else config_.lanes[0] = StemLaneConfig{};
    for (int lane = 1; lane < kRemixLanes; ++lane) {
        if (!qmInstKey_.isEmpty()) loadTrackIntoLane(lane, qmInstKey_);
        else config_.lanes[lane] = StemLaneConfig{};
    }
    syncQuickMashupUi();
    refreshMashupMatches();
    statusLabel_->setText("Swapped Vocals ↔ Instrumental decks.");
}

void RemixStudioWidget::mixAndPlayQuickMashup() {
    if (playing_) {
        setPlayingState(false);
        emit stopRemixRequested();
        return;
    }
    if (qmVocKey_.isEmpty() && qmInstKey_.isEmpty()) {
        statusLabel_->setText("Select a Vocal track and/or an Instrumental track first.");
        return;
    }
    if (busySeparating_) {
        statusLabel_->setText("Stem separation already in progress...");
        return;
    }

    TrackRecord trVoc{}, trInst{};
    const bool hasVoc = !qmVocKey_.isEmpty() && db_ && db_->trackBySegmentKey(qmVocKey_.toStdString(), trVoc);
    const bool hasInst = !qmInstKey_.isEmpty() && db_ && db_->trackBySegmentKey(qmInstKey_.toStdString(), trInst);

    const std::string modDir = modules_ ? modules_->moduleDir("remix").toStdString() : std::string();
    const std::string cacheRoot = SettingsStore::stemCacheDir().toStdString();
    const int64_t maxBytes = static_cast<int64_t>(cacheLimitGb_) * 1024LL * 1024LL * 1024LL;
    const bool modOk = StemSeparator::moduleAvailable(modDir);

    busySeparating_ = true;
    if (qmMixBtn_) qmMixBtn_->setEnabled(false);
    if (qmCancelBtn_) qmCancelBtn_->show();
    if (qmProgBar_) { qmProgBar_->setValue(5); qmProgBar_->show(); }
    auto cancelTok = std::make_shared<std::atomic<bool>>(false);
    cancelWork_ = cancelTok;

    SeparationOptions sopts;
    sopts.useDiscreteGpu = useDiscreteGpu_;
    sopts.shifts = remixShifts_;
    sopts.overlap = 0.25;
    sopts.transitionPower = 1.0;

    QPointer<RemixStudioWidget> self(this);
    auto alive = alive_;
    std::thread([self, alive, cancelTok, hasVoc, trVoc, hasInst, trInst, modOk, modDir, cacheRoot, maxBytes, sopts]() {
        StemSet vocStems, instStems;
        TrackAnalysis vocAn{}, instAn{};
        auto postStatus = [&](int pct, const QString& msg) {
            if (!alive->load()) return;
            QMetaObject::invokeMethod(qApp, [self, alive, pct, msg]() {
                if (!alive->load() || !self) return;
                if (self->qmProgBar_) self->qmProgBar_->setValue(pct);
                self->statusLabel_->setText(msg);
            }, Qt::QueuedConnection);
        };

        if (hasVoc) {
            postStatus(10, "Analyzing vocal track...");
            vocAn = BpmKeyAnalyzer::analyzeFile(trVoc.path, trVoc.startSec, trVoc.endSec);
            vocStems = StemSeparator::cachedStemsForTrack(trVoc.path, cacheRoot);
            if (!vocStems.complete() && modOk && !cancelTok->load()) {
                std::string err;
                StemSeparator::separateTrack(trVoc.path, modDir, cacheRoot, maxBytes, sopts, vocStems,
                    [&](double p01, const std::string& st) {
                        postStatus(15 + static_cast<int>(p01 * 35.0), "Vocals: " + QString::fromStdString(st));
                    }, *cancelTok, &err);
            }
        }
        if (hasInst && !cancelTok->load()) {
            postStatus(52, "Analyzing instrumental track...");
            instAn = BpmKeyAnalyzer::analyzeFile(trInst.path, trInst.startSec, trInst.endSec);
            instStems = StemSeparator::cachedStemsForTrack(trInst.path, cacheRoot);
            if (!instStems.complete() && modOk && !cancelTok->load()) {
                std::string err;
                StemSeparator::separateTrack(trInst.path, modDir, cacheRoot, maxBytes, sopts, instStems,
                    [&](double p01, const std::string& st) {
                        postStatus(55 + static_cast<int>(p01 * 40.0), "Instrumental: " + QString::fromStdString(st));
                    }, *cancelTok, &err);
            }
        }

        QMetaObject::invokeMethod(qApp, [self, alive, cancelTok, hasVoc, trVoc, vocAn, vocStems,
                                         hasInst, trInst, instAn, instStems]() {
            if (!alive->load() || !self) return;
            self->busySeparating_ = false;
            if (self->qmMixBtn_) self->qmMixBtn_->setEnabled(true);
            if (self->qmCancelBtn_) self->qmCancelBtn_->hide();
            if (self->qmProgBar_) self->qmProgBar_->hide();
            if (cancelTok->load()) return;

            if (hasVoc && self->db_ && vocAn.valid()) {
                self->db_->saveTrackAnalysis({trVoc.effectiveKey(), vocAn.bpm, vocAn.musicalKey, vocAn.confidence, vocAn.firstBeatSec});
            }
            if (hasInst && self->db_ && instAn.valid()) {
                self->db_->saveTrackAnalysis({trInst.effectiveKey(), instAn.bpm, instAn.musicalKey, instAn.confidence, instAn.firstBeatSec});
            }

            if (hasVoc) {
                auto& l = self->config_.lanes[0];
                l.trackKey = trVoc.effectiveKey();
                l.trackTitle = trVoc.displayTitle();
                l.stemPath = vocStems.complete() ? vocStems.vocalsPath : trVoc.path;
                l.sourceBpm = vocAn.bpm > 10.0 ? vocAn.bpm : 120.0;
                l.sourceFirstBeatSec = vocAn.firstBeatSec;
                l.sourceKey = vocAn.musicalKey;
                l.muted = false;
            }
            if (hasInst) {
                for (int lane = 1; lane < kRemixLanes; ++lane) {
                    auto& l = self->config_.lanes[lane];
                    l.trackKey = trInst.effectiveKey();
                    l.trackTitle = trInst.displayTitle();
                    l.stemPath = instStems.complete() ? instStems.pathForLane(lane) : trInst.path;
                    l.sourceBpm = instAn.bpm > 10.0 ? instAn.bpm : 120.0;
                    l.sourceFirstBeatSec = instAn.firstBeatSec;
                    l.sourceKey = instAn.musicalKey;
                }
            }
            // NEVER alter individual track BPM/tempo/pitch automatically — honor user's Sync Tempo & per-deck Speed!

            self->syncQuickMashupUi();
            self->syncUiFromConfig();
            self->applyMashupGains();
            self->refreshMashupMatches();

            std::string err;
            self->engine_->configure(self->config_, &err);
            if (self->engine_->durationSeconds() <= 0.01) {
                self->statusLabel_->setText(err.empty() ? "Nothing to play." : QString::fromStdString(err));
                return;
            }
            self->setPlayingState(true);
            const QString gpuNote = QString::fromStdString(StemSeparator::lastGpuFallbackReason());
            if (vocStems.complete() && instStems.complete()) {
                QString msg = self->config_.autoSync
                    ? QString("Playing synced stem mashup (%1 BPM).").arg(self->config_.masterBpm, 0, 'f', 1)
                    : QString("Playing stem mashup at individual natural speeds.");
                if (!gpuNote.isEmpty()) msg += "  ·  " + gpuNote;
                self->statusLabel_->setText(msg);
            } else {
                self->statusLabel_->setText("Playing mashup (install Remix module for isolated stems).");
            }
            emit self->playRemixRequested(self->engine_);
        }, Qt::QueuedConnection);
    }).detach();
}

bool RemixStudioWidget::eventFilter(QObject* obj, QEvent* event) {
    bool okDeck = false;
    const int deck = obj ? obj->property("remixMashupDeck").toInt(&okDeck) : -1;
    if (okDeck && (deck == 0 || deck == 1)) {
        if (event->type() == QEvent::DragEnter) {
            auto* de = static_cast<QDragEnterEvent*>(event);
            if (de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                de->acceptProposedAction();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto* de = static_cast<QDropEvent*>(event);
            if (de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                const QString key = QString::fromUtf8(de->mimeData()->data("application/x-harmonious-track-key"));
                if (!key.isEmpty()) {
                    loadQuickMashupTrack(key, deck == 0);
                    de->acceptProposedAction();
                    return true;
                }
            }
        }
    }
    bool ok = false;
    const int lane = obj ? obj->property("remixLaneIndex").toInt(&ok) : -1;
    if (ok && lane >= 0 && lane < kRemixLanes) {
        if (event->type() == QEvent::DragEnter) {
            auto* de = static_cast<QDragEnterEvent*>(event);
            if (de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                de->acceptProposedAction();
                return true;
            }
        } else if (event->type() == QEvent::Drop) {
            auto* de = static_cast<QDropEvent*>(event);
            if (de->mimeData()->hasFormat("application/x-harmonious-track-key")) {
                const QString key = QString::fromUtf8(de->mimeData()->data("application/x-harmonious-track-key"));
                if (!key.isEmpty()) {
                    loadTrackIntoLane(lane, key);
                    de->acceptProposedAction();
                    return true;
                }
            }
        }
    }
    return QWidget::eventFilter(obj, event);
}

void RemixStudioWidget::togglePlayback() {
    if (playing_) {
        setPlayingState(false);
        emit stopRemixRequested();
        return;
    }

    std::string err;
    engine_->configure(config_, &err);
    if (engine_->durationSeconds() <= 0.01) {
        statusLabel_->setText(err.empty() ? QString("Assign at least one track/stem to play.") : QString::fromStdString(err));
        return;
    }
    setPlayingState(true);
    emit playRemixRequested(engine_);
}

void RemixStudioWidget::savePresetDialog() {
    if (!db_) return;
    bool ok = false;
    const QString name = QInputDialog::getText(this, "Save Remix Preset", "Preset name:", QLineEdit::Normal, "", &ok);
    if (!ok || name.trimmed().isEmpty()) return;
    db_->saveRemixPreset(name.trimmed().toStdString(), remixConfigToJson(config_).toStdString());
    refreshPresets();
    statusLabel_->setText(QString("Saved remix preset: %1").arg(name.trimmed()));
}

void RemixStudioWidget::deleteCurrentPreset() {
    if (!db_) return;
    const int idx = presetCombo_->currentIndex();
    if (idx < 0 || idx >= static_cast<int>(presets_.size())) return;
    db_->deleteRemixPreset(presets_[idx].name);
    refreshPresets();
}

void RemixStudioWidget::applySelectedPreset(int idx) {
    if (idx < 0 || idx >= static_cast<int>(presets_.size())) return;
    RemixConfig loaded;
    if (remixConfigFromJson(QString::fromStdString(presets_[idx].json), loaded)) {
        config_ = std::move(loaded);
        syncUiFromConfig();
        pushLiveParams();
        statusLabel_->setText(QString("Loaded preset: %1").arg(QString::fromStdString(presets_[idx].name)));
    }
}

void RemixStudioWidget::exportRemix(bool asFlac) {
    const QString filter = asFlac ? "FLAC Lossless (*.flac)" : "WAV 24-bit (*.wav)";
    const QString defName = asFlac ? "harmonious_remix.flac" : "harmonious_remix.wav";
    const QString outPath = QFileDialog::getSaveFileName(this, "Export Remix", defName, filter);
    if (outPath.isEmpty()) return;

    statusLabel_->setText(QString("Exporting %1...").arg(asFlac ? "FLAC" : "WAV"));
    auto cancelTok = std::make_shared<std::atomic<bool>>(false);
    cancelWork_ = cancelTok;
    auto eng = std::make_shared<RemixEngine>();
    RemixConfig snap = config_;
    QPointer<RemixStudioWidget> self(this);
    auto alive = alive_;

    std::thread([self, alive, cancelTok, eng, snap, outPath, asFlac]() {
        std::string err;
        eng->configure(snap, &err);
        const bool ok = eng->exportMixToFile(outPath.toStdString(), asFlac, nullptr, *cancelTok, &err);
        QMetaObject::invokeMethod(qApp, [self, alive, ok, outPath, err]() {
            if (!alive->load() || !self) return;
            self->statusLabel_->setText(ok
                ? QString("Exported non-destructive remix → %1").arg(QFileInfo(outPath).fileName())
                : QString("Export failed: %1").arg(QString::fromStdString(err)));
        }, Qt::QueuedConnection);
    }).detach();
}

} // namespace harmonious::ui
