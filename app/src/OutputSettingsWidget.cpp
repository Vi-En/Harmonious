#include "OutputSettingsWidget.h"
#include "IconButton.h"
#include "ModuleManager.h"
#include "Motion.h"
#include "RotaryKnobWidget.h"
#include "SegmentedSwitchWidget.h"
#include "SettingsStore.h"
#include "TactileToggleWidget.h"
#include "Theme.h"
#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/remix/StemSeparator.h"

#include <QFileDialog>
#include <QFormLayout>
#include <QFrame>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QPointer>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QVBoxLayout>

#include <cmath>
#include <thread>

namespace harmonious::ui {

namespace {
QFrame* makeSectionModule(const QString& title, QVBoxLayout** outLay) {
    auto* f = new QFrame();
    f->setObjectName("rackModule");
    auto* l = new QVBoxLayout(f);
    l->setContentsMargins(20, 16, 20, 16);
    l->setSpacing(12);
    auto* t = new QLabel(title.toUpper());
    t->setObjectName("moduleTitle");
    l->addWidget(t);
    *outLay = l;
    return f;
}
} // namespace

OutputSettingsWidget::OutputSettingsWidget(LibraryDatabase* db, ModuleManager* modules, QWidget* parent)
    : QWidget(parent), db_(db), modules_(modules) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // Unified 52px header
    auto* hdr = new QWidget();
    hdr->setFixedHeight(52);
    auto* hLay = new QHBoxLayout(hdr);
    hLay->setContentsMargins(24, 0, 24, 0);
    auto* title = new QLabel("Settings");
    title->setObjectName("viewTitle");
    hLay->addWidget(title);
    hLay->addStretch();
    themeSeg_ = new SegmentedSwitchWidget({"Obsidian Dark", "Braun Ceramic"});
    themeSeg_->setCompact(true);
    connect(themeSeg_, &SegmentedSwitchWidget::currentIndexChanged, this, [this](int idx) {
        if (!updating_) emit themeModeChanged(idx);
    });
    hLay->addWidget(themeSeg_);
    outer->addWidget(hdr);

    auto* div = new QFrame();
    div->setObjectName("hairline");
    div->setFixedHeight(1);
    outer->addWidget(div);

    auto* scroll = new QScrollArea();
    scroll->setWidgetResizable(true);
    scroll->setFrameShape(QFrame::NoFrame);
    SmoothScrollFilter::attach(scroll);

    auto* body = new QWidget();
    auto* root = new QVBoxLayout(body);
    root->setContentsMargins(24, 20, 24, 24);
    root->setSpacing(16);

    // Dedicated USB DAC card (highlights Fosi Audio DS1 & other UAC2 DACs)
    dacCard_ = new QFrame();
    dacCard_->setObjectName("rackModule");
    auto* dLay = new QHBoxLayout(dacCard_);
    dLay->setContentsMargins(20, 14, 20, 14);
    dLay->setSpacing(14);
    auto* dTextCol = new QVBoxLayout();
    dTextCol->setSpacing(2);
    dacCardTitle_ = new QLabel("USB DAC");
    dacCardTitle_->setFont(makeUiFont(13, QFont::DemiBold));
    dacCardDetail_ = new QLabel("No recognized USB DAC detected.");
    dacCardDetail_->setObjectName("mono");
    dacCardDetail_->setWordWrap(true);
    dTextCol->addWidget(dacCardTitle_);
    dTextCol->addWidget(dacCardDetail_);
    dLay->addLayout(dTextCol, 1);

    auto* useDacBtn = new IconButton(IconId::UsbDac, "Use Exclusive Direct", IconButton::Style::Tonal);
    useDacBtn->setFixedHeight(30);
    connect(useDacBtn, &IconButton::clicked, this, [this]() {
        if (detectedExclusiveDacId_.isEmpty()) return;
        desiredDevice_ = detectedExclusiveDacId_;
        backendCombo_->setCurrentText("ALSA");
        populateDevicesForBackend("ALSA");
        emit outputConfigChanged("ALSA", detectedExclusiveDacId_, static_cast<uint32_t>(bufferSlider_->value()));
    });
    dLay->addWidget(useDacBtn);
    dacCard_->hide();
    root->addWidget(dacCard_);

    // Output backend module
    QVBoxLayout* outLay = nullptr;
    auto* outCard = makeSectionModule("Audio Output & Hardware Device", &outLay);

    auto* topRow = new QHBoxLayout();
    topRow->setSpacing(10);
    topRow->addWidget(new QLabel("Backend"));
    backendCombo_ = new QComboBox();
    backendCombo_->addItems({"PipeWire", "ALSA", "Null"});
    backendCombo_->setFixedWidth(130);
    connect(backendCombo_, &QComboBox::currentTextChanged, this, [this](const QString& backend) {
        if (updating_) return;
        populateDevicesForBackend(backend);
        const QString devId = deviceList_->currentItem()
            ? deviceList_->currentItem()->data(Qt::UserRole).toString()
            : QStringLiteral("default");
        emit outputConfigChanged(backend, devId, static_cast<uint32_t>(bufferSlider_->value()));
    });
    topRow->addWidget(backendCombo_);

    auto* refreshBtn = new IconButton(IconId::Reset, "Refresh", IconButton::Style::Tonal);
    refreshBtn->setFixedHeight(28);
    connect(refreshBtn, &IconButton::clicked, this, &OutputSettingsWidget::refreshDevices);
    topRow->addWidget(refreshBtn);
    topRow->addStretch();
    outLay->addLayout(topRow);

    deviceList_ = new QListWidget();
    deviceList_->setMinimumHeight(44);
    deviceList_->setMaximumHeight(96);
    SmoothScrollFilter::attach(deviceList_);
    connect(deviceList_, &QListWidget::currentRowChanged, this, [this](int row) {
        if (updating_ || row < 0) return;
        auto* item = deviceList_->item(row);
        const QString devId = item->data(Qt::UserRole).toString();
        desiredDevice_ = devId;
        devCapsLabel_->setText(item->data(Qt::UserRole + 1).toString());
        refreshPresetBindingsUi();
        emit outputConfigChanged(backendCombo_->currentText(), devId, static_cast<uint32_t>(bufferSlider_->value()));
    });
    outLay->addWidget(deviceList_);

    devCapsLabel_ = new QLabel("Select an output device to inspect supported rates and formats.");
    devCapsLabel_->setObjectName("mono");
    devCapsLabel_->setWordWrap(true);
    outLay->addWidget(devCapsLabel_);

    auto* bindRow = new QHBoxLayout();
    bindRow->setSpacing(12);
    auto* bindTxt = new QLabel("Auto-Switch DSP");
    bindTxt->setFixedWidth(128);
    devPresetCombo_ = new QComboBox();
    devPresetCombo_->setToolTip("Automatically load this saved DSP/EQ preset whenever this output device becomes active.");
    connect(devPresetCombo_, &QComboBox::currentTextChanged, this, [this](const QString& txt) {
        if (updating_) return;
        const QString devId = deviceList_->currentItem()
            ? deviceList_->currentItem()->data(Qt::UserRole).toString()
            : desiredDevice_;
        if (devId.isEmpty()) return;
        const QString preset = devPresetCombo_->currentData().toString();
        if (preset.isEmpty()) devicePresetMap_.remove(devId);
        else devicePresetMap_.insert(devId, preset);
        emit devicePresetBindingChanged(devId, preset);
        (void)txt;
    });
    bindRow->addWidget(bindTxt);
    bindRow->addWidget(devPresetCombo_, 1);
    outLay->addLayout(bindRow);

    auto* bufRow = new QHBoxLayout();
    bufRow->setSpacing(12);
    auto* bufTxt = new QLabel("Buffer Latency");
    bufTxt->setFixedWidth(128);
    bufRow->addWidget(bufTxt);
    bufferSlider_ = new QSlider(Qt::Horizontal);
    bufferSlider_->setRange(20, 500);
    bufferSlider_->setValue(100);
    bufferLabel_ = new QLabel("100 ms");
    bufferLabel_->setObjectName("mono");
    bufferLabel_->setFixedWidth(64);
    connect(bufferSlider_, &QSlider::valueChanged, this, [this](int v) {
        bufferLabel_->setText(QString::number(v) + " ms");
        if (updating_) return;
        const QString devId = deviceList_->currentItem()
            ? deviceList_->currentItem()->data(Qt::UserRole).toString()
            : desiredDevice_;
        emit outputConfigChanged(backendCombo_->currentText(), devId, static_cast<uint32_t>(v));
    });
    bufRow->addWidget(bufferSlider_, 1);
    bufRow->addWidget(bufferLabel_);
    outLay->addLayout(bufRow);

    auto* xfadeRow = new QHBoxLayout();
    xfadeRow->setSpacing(12);
    auto* xfTxt = new QLabel("Gapless / Crossfade");
    xfTxt->setFixedWidth(128);
    xfadeRow->addWidget(xfTxt);
    xfadeSlider_ = new QSlider(Qt::Horizontal);
    xfadeSlider_->setRange(0, 100);
    xfadeLabel_ = new QLabel("Gapless");
    xfadeLabel_->setObjectName("mono");
    xfadeLabel_->setFixedWidth(64);
    connect(xfadeSlider_, &QSlider::valueChanged, this, [this](int v) {
        const double sec = static_cast<double>(v) / 10.0;
        xfadeLabel_->setText(v == 0 ? QString("Gapless") : QString("%1 s").arg(sec, 0, 'f', 1));
        if (!updating_) emit crossfadeChanged(sec);
    });
    xfadeRow->addWidget(xfadeSlider_, 1);
    xfadeRow->addWidget(xfadeLabel_);
    outLay->addLayout(xfadeRow);

    auto* amRow = new QHBoxLayout();
    amRow->setSpacing(10);
    autoMixTog_ = new TactileToggleWidget("Playlist Auto-Mix");
    autoMixTog_->setToolTip("Automatically blend outgoing and incoming songs on beat/key (bypassed in Bit-Perfect mode)");
    autoMixStyleCombo_ = new QComboBox();
    autoMixStyleCombo_->addItem("Vocal → Inst", 0);
    autoMixStyleCombo_->addItem("Bass Swap", 1);
    autoMixStyleCombo_->addItem("Smooth Blend", 2);
    autoMixStyleCombo_->addItem("Beat Fade", 3);
    autoMixDurCombo_ = new QComboBox();
    autoMixDurCombo_->addItem("8 s", 8.0);
    autoMixDurCombo_->addItem("10 s", 10.0);
    autoMixDurCombo_->addItem("12 s", 12.0);
    autoMixDurCombo_->addItem("16 s", 16.0);
    autoMixDurCombo_->setCurrentIndex(1);
    autoMixStemsTog_ = new TactileToggleWidget("Use Stems");
    autoMixStemsTog_->setChecked(true);
    autoMixStemsTog_->setToolTip("Separate transition tails/heads with HTDemucs when Remix module is installed");
    auto emitAm = [this]() {
        if (updating_) return;
        emit autoMixSettingsChanged(autoMixTog_->isChecked(),
                                    autoMixStyleCombo_->currentData().toInt(),
                                    autoMixDurCombo_->currentData().toDouble(),
                                    autoMixStemsTog_->isChecked());
    };
    connect(autoMixTog_, &TactileToggleWidget::toggled, this, emitAm);
    connect(autoMixStyleCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, emitAm);
    connect(autoMixDurCombo_, qOverload<int>(&QComboBox::currentIndexChanged), this, emitAm);
    connect(autoMixStemsTog_, &TactileToggleWidget::toggled, this, emitAm);
    amRow->addWidget(autoMixTog_);
    amRow->addWidget(autoMixStyleCombo_);
    amRow->addWidget(autoMixDurCombo_);
    amRow->addWidget(autoMixStemsTog_);
    amRow->addStretch();
    outLay->addLayout(amRow);

    closeToTrayTog_ = new TactileToggleWidget("Close to system tray (keep playing in background)");
    connect(closeToTrayTog_, &TactileToggleWidget::toggled, this, [this](bool on) {
        if (!updating_) emit closeToTrayChanged(on);
    });
    outLay->addWidget(closeToTrayTog_);
    root->addWidget(outCard);

    // Middle row: Silence Skip + Folders
    auto* midRow = new QHBoxLayout();
    midRow->setSpacing(16);

    QVBoxLayout* silLay = nullptr;
    auto* silCard = makeSectionModule("Skip Digital Silence", &silLay);
    skipSilTog_ = new TactileToggleWidget("Enable Silence Skip");
    silLay->addWidget(skipSilTog_);
    auto* skRow = new QHBoxLayout();
    skRow->setSpacing(12);
    skipThreshKnob_ = new RotaryKnobWidget("Thresh", -80.0, -30.0, -55.0, "dB", 0);
    skipDurKnob_ = new RotaryKnobWidget("Min Time", 100.0, 2000.0, 400.0, "ms", 0);
    skRow->addWidget(skipThreshKnob_);
    skRow->addWidget(skipDurKnob_);
    skRow->addStretch();
    silLay->addLayout(skRow);
    silLay->addStretch();
    auto skHook = [this]() {
        if (updating_) return;
        SkipSilenceConfig cfg;
        cfg.enabled = skipSilTog_->isChecked();
        cfg.thresholdDb = skipThreshKnob_->value();
        cfg.minDurationMs = skipDurKnob_->value();
        emit skipSilenceChanged(cfg);
    };
    connect(skipSilTog_, &TactileToggleWidget::toggled, this, skHook);
    connect(skipThreshKnob_, &RotaryKnobWidget::valueChanged, this, skHook);
    connect(skipDurKnob_, &RotaryKnobWidget::valueChanged, this, skHook);
    midRow->addWidget(silCard);

    QVBoxLayout* libLay = nullptr;
    auto* libCard = makeSectionModule("Local Music Folders & Analysis", &libLay);
    folderList_ = new QListWidget();
    folderList_->setMaximumHeight(96);
    SmoothScrollFilter::attach(folderList_);
    libLay->addWidget(folderList_);

    auto* btnRow = new QHBoxLayout();
    btnRow->setSpacing(8);
    auto* addBtn = new IconButton(IconId::FolderPlus, "Add", IconButton::Style::Tonal);
    addBtn->setFixedHeight(28);
    connect(addBtn, &IconButton::clicked, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(this, "Select Local Music Folder");
        if (!dir.isEmpty()) emit addFolderRequested(dir);
    });
    auto* remBtn = new QPushButton("Remove");
    connect(remBtn, &QPushButton::clicked, this, [this]() {
        if (!db_ || !folderList_->currentItem()) return;
        db_->removeWatchedFolder(folderList_->currentItem()->text().toStdString());
        refreshFolders();
    });
    auto* trScanBtn = new QPushButton("Scan Track R128");
    connect(trScanBtn, &QPushButton::clicked, this, &OutputSettingsWidget::scanLoudnessRequested);
    auto* albScanBtn = new QPushButton("Scan Album R128");
    connect(albScanBtn, &QPushButton::clicked, this, &OutputSettingsWidget::scanAlbumLoudnessRequested);
    auto* rescanBtn = new QPushButton("Rescan");
    connect(rescanBtn, &QPushButton::clicked, this, &OutputSettingsWidget::rescanLibraryRequested);
    btnRow->addWidget(addBtn);
    btnRow->addWidget(remBtn);
    btnRow->addStretch();
    btnRow->addWidget(trScanBtn);
    btnRow->addWidget(albScanBtn);
    btnRow->addWidget(rescanBtn);
    libLay->addLayout(btnRow);

    scanStatusLabel_ = new QLabel("Local SQLite index ready.");
    scanStatusLabel_->setObjectName("subtle");
    libLay->addWidget(scanStatusLabel_);
    libLay->addStretch();
    midRow->addWidget(libCard, 1);
    root->addLayout(midRow);

    // Optional Modules & Stem Cache (GitHub Releases with SHA-256 verification)
    QVBoxLayout* modLay = nullptr;
    auto* modCard = makeSectionModule("Optional Modules & Stem Cache", &modLay);

    auto* repoRow = new QHBoxLayout();
    repoRow->setSpacing(8);
    auto* repoLbl = new QLabel("GitHub Repo");
    repoLbl->setFixedWidth(96);
    auto* repoEdit = new QLineEdit();
    repoEdit->setPlaceholderText("owner/repo (e.g. yourname/harmonious)");
    repoEditWidget_ = repoEdit;
    connect(repoEdit, &QLineEdit::editingFinished, this, [this, repoEdit]() {
        if (!updating_) emit modulesRepoChanged(repoEdit->text().trimmed());
    });
    auto* checkBtn = new IconButton(IconId::Globe, "Check Releases", IconButton::Style::Tonal);
    checkBtn->setFixedHeight(28);
    connect(checkBtn, &IconButton::clicked, this, [this, repoEdit]() {
        if (!modules_) return;
        emit modulesRepoChanged(repoEdit->text().trimmed());
        modulesStatusLabel_->setText("Checking GitHub Releases...");
        modules_->fetchManifest(repoEdit->text().trimmed());
    });
    repoRow->addWidget(repoLbl);
    repoRow->addWidget(repoEdit, 1);
    repoRow->addWidget(checkBtn);
    modLay->addLayout(repoRow);

    modulesContainer_ = new QWidget();
    new QVBoxLayout(modulesContainer_);
    modulesContainer_->layout()->setContentsMargins(0, 4, 0, 4);
    modulesContainer_->layout()->setSpacing(8);
    modLay->addWidget(modulesContainer_);

    modulesStatusLabel_ = new QLabel("Optional modules install into ~/.local/share/harmonious/modules/ with SHA-256 checks.");
    modulesStatusLabel_->setObjectName("subtle");
    modulesStatusLabel_->setWordWrap(true);
    modLay->addWidget(modulesStatusLabel_);

    modProgressRow_ = new QWidget();
    auto* mpLay = new QHBoxLayout(modProgressRow_);
    mpLay->setContentsMargins(0, 2, 0, 2);
    mpLay->setSpacing(10);
    modProgressBar_ = new QProgressBar();
    modProgressBar_->setRange(0, 100);
    modProgressBar_->setValue(0);
    modProgressBar_->setFixedHeight(6);
    modProgressBar_->setTextVisible(false);
    modProgressLabel_ = new QLabel("0.0 MB");
    modProgressLabel_->setObjectName("mono");
    modProgressLabel_->setMinimumWidth(160);
    auto* cancelDlBtn = new QPushButton("Cancel");
    cancelDlBtn->setFixedHeight(26);
    connect(cancelDlBtn, &QPushButton::clicked, this, [this]() {
        if (modules_ && !activeModDownloadId_.isEmpty()) {
            modules_->cancelInstall(activeModDownloadId_);
        }
    });
    mpLay->addWidget(modProgressBar_, 1);
    mpLay->addWidget(modProgressLabel_);
    mpLay->addWidget(cancelDlBtn);
    modProgressRow_->hide();
    modLay->addWidget(modProgressRow_);

    auto* scDiv = new QFrame();
    scDiv->setObjectName("hairline");
    scDiv->setFixedHeight(1);
    modLay->addWidget(scDiv);

    // Hardware acceleration row (discrete GPU toggle for ONNX stem separation)
    auto* gpuRow = new QHBoxLayout();
    gpuRow->setSpacing(12);
    gpuToggle_ = new TactileToggleWidget("Discrete GPU (CUDA / ROCm)");
    connect(gpuToggle_, &TactileToggleWidget::toggled, this, [this](bool on) {
        if (!updating_) emit discreteGpuChanged(on);
    });
    const GpuInfo gpuInfo = StemSeparator::detectDiscreteGpu();
    gpuStatusLabel_ = new QLabel(gpuInfo.available
        ? QString::fromStdString(gpuInfo.name)
        : QStringLiteral("No discrete GPU detected — CPU mode"));
    gpuStatusLabel_->setObjectName("mono");
    gpuRow->addWidget(gpuToggle_);
    gpuRow->addStretch();
    gpuRow->addWidget(gpuStatusLabel_);
    modLay->addLayout(gpuRow);

    auto* scRow = new QHBoxLayout();
    scRow->setSpacing(10);
    stemCacheLabel_ = new QLabel("Stem Cache: 0 MB");
    stemCacheLabel_->setObjectName("mono");
    auto* limLbl = new QLabel("Limit");
    auto* limSpin = new QSpinBox();
    limSpin->setRange(1, 32);
    limSpin->setValue(4);
    limSpin->setSuffix(" GB");
    stemLimitSpinWidget_ = limSpin;
    connect(limSpin, qOverload<int>(&QSpinBox::valueChanged), this, [this](int gb) {
        if (!updating_) emit stemCacheLimitChanged(gb);
    });
    auto* clearStemBtn = new QPushButton("Clear Stem Cache");
    connect(clearStemBtn, &QPushButton::clicked, this, [this]() {
        StemSeparator::clearCache(SettingsStore::stemCacheDir().toStdString());
        refreshStemCacheUi();
    });
    scRow->addWidget(stemCacheLabel_, 1);
    scRow->addWidget(limLbl);
    scRow->addWidget(limSpin);
    scRow->addWidget(clearStemBtn);
    modLay->addLayout(scRow);
    root->addWidget(modCard);

    if (modules_) {
        connect(modules_, &ModuleManager::modulesChanged, this, &OutputSettingsWidget::refreshModulesUi);
        connect(modules_, &ModuleManager::manifestUpdated, this, [this](const QString& msg) {
            modulesStatusLabel_->setText(msg);
            refreshModulesUi();
        });
        connect(modules_, &ModuleManager::manifestFailed, this, [this](const QString& reason) {
            modulesStatusLabel_->setText("Release check failed: " + reason);
        });
        connect(modules_, &ModuleManager::installProgress, this, [this](const QString& id, qint64 recv, qint64 tot) {
            if (activeModDownloadId_ != id) {
                activeModDownloadId_ = id;
                modDownloadClock_.restart();
            }
            if (modProgressRow_) modProgressRow_->show();
            const double recMb = static_cast<double>(recv) / (1024.0 * 1024.0);
            const double totMb = static_cast<double>(tot) / (1024.0 * 1024.0);
            const double sec = std::max(0.1, static_cast<double>(modDownloadClock_.elapsed()) * 0.001);
            const double mbps = recMb / sec;
            if (tot > 0) {
                modProgressBar_->setRange(0, 100);
                modProgressBar_->setValue(std::clamp(static_cast<int>((recv * 100) / tot), 0, 100));
                modProgressLabel_->setText(QString("%1 / %2 MB · %3 MB/s")
                    .arg(recMb, 0, 'f', 1).arg(totMb, 0, 'f', 1).arg(mbps, 0, 'f', 1));
            } else {
                modProgressBar_->setRange(0, 0);
                modProgressLabel_->setText(QString("%1 MB · %2 MB/s").arg(recMb, 0, 'f', 1).arg(mbps, 0, 'f', 1));
            }
        });
        connect(modules_, &ModuleManager::installFinished, this, [this](const QString&, bool ok, const QString& msg) {
            activeModDownloadId_.clear();
            if (modProgressRow_) modProgressRow_->hide();
            modulesStatusLabel_->setText(ok ? msg : ("Install failed: " + msg));
            refreshModulesUi();
        });
    }

    // Keyboard shortcuts
    QVBoxLayout* keyLay = nullptr;
    auto* keyCard = makeSectionModule("Keyboard Shortcuts", &keyLay);
    auto* kf = new QFormLayout();
    kf->setSpacing(6);
    kf->addRow("Space / Shift+Space", new QLabel("Play / Pause  ·  Stop"));
    kf->addRow("Ctrl+Left / Ctrl+Right", new QLabel("Previous / Next Track"));
    kf->addRow("Ctrl+F", new QLabel("Search Library"));
    kf->addRow("F5 / Ctrl+R", new QLabel("Refresh Library"));
    kf->addRow("Ctrl+E", new QLabel("Open DSP Rack"));
    kf->addRow("Ctrl+Z / Ctrl+Shift+Z", new QLabel("Undo / Redo EQ"));
    kf->addRow("Ctrl+B", new QLabel("Toggle Bit-Perfect Bypass"));
    kf->addRow("Ctrl+I", new QLabel("Toggle Studio Inspector"));
    kf->addRow("Ctrl+L", new QLabel("Toggle Focus Lyrics"));
    kf->addRow("Ctrl+M", new QLabel("Toggle Compact Mini-Player"));
    kf->addRow("Ctrl+1 .. Ctrl+9", new QLabel("Switch Views (Player → Settings)"));
    keyLay->addLayout(kf);
    root->addWidget(keyCard);
    root->addStretch();

    scroll->setWidget(body);
    outer->addWidget(scroll, 1);

    refreshFolders();
    refreshModulesUi();
    refreshStemCacheUi();
}

void OutputSettingsWidget::setModulesRepo(const QString& repo) {
    updating_ = true;
    if (auto* e = qobject_cast<QLineEdit*>(repoEditWidget_)) e->setText(repo);
    updating_ = false;
}

void OutputSettingsWidget::setStemCacheLimitGb(int gb) {
    updating_ = true;
    if (auto* s = qobject_cast<QSpinBox*>(stemLimitSpinWidget_)) s->setValue(std::clamp(gb, 1, 32));
    updating_ = false;
}

void OutputSettingsWidget::setUseDiscreteGpu(bool on) {
    updating_ = true;
    if (gpuToggle_) gpuToggle_->setChecked(on);
    updating_ = false;
}

void OutputSettingsWidget::setCloseToTray(bool on) {
    updating_ = true;
    if (closeToTrayTog_) closeToTrayTog_->setChecked(on);
    updating_ = false;
}

void OutputSettingsWidget::refreshStemCacheUi() {
    if (!stemCacheLabel_) return;
    const int64_t bytes = StemSeparator::cacheSizeBytes(SettingsStore::stemCacheDir().toStdString());
    const double mb = static_cast<double>(bytes) / (1024.0 * 1024.0);
    stemCacheLabel_->setText(mb >= 1024.0
        ? QString("Stem Cache: %1 GB").arg(mb / 1024.0, 0, 'f', 2)
        : QString("Stem Cache: %1 MB").arg(mb, 0, 'f', 1));
}

void OutputSettingsWidget::refreshModulesUi() {
    if (!modules_ || !modulesContainer_) return;
    auto* lay = qobject_cast<QVBoxLayout*>(modulesContainer_->layout());
    if (!lay) return;
    while (QLayoutItem* it = lay->takeAt(0)) {
        if (QWidget* w = it->widget()) { w->hide(); w->deleteLater(); }
        delete it;
    }

    for (const auto& d : modules_->catalog()) {
        auto* rowFrame = new QFrame();
        rowFrame->setObjectName("bandInspector");
        auto* rl = new QHBoxLayout(rowFrame);
        rl->setContentsMargins(14, 10, 14, 10);
        rl->setSpacing(10);

        const bool installed = modules_->isInstalled(d.id);
        const QString ver = installed ? modules_->installedVersion(d.id) : d.version;

        auto* infoCol = new QVBoxLayout();
        infoCol->setSpacing(2);
        auto* top = new QLabel(QString("%1   ·   %2   ·   %3")
            .arg(d.name, d.license, installed ? QString("Installed v%1").arg(ver) : QString("Not Installed")));
        top->setFont(makeUiFont(12, QFont::DemiBold));
        auto* desc = new QLabel(d.description);
        desc->setObjectName("subtle");
        desc->setWordWrap(true);
        infoCol->addWidget(top);
        infoCol->addWidget(desc);
        rl->addLayout(infoCol, 1);

        const QString modId = d.id;
        auto* dlBtn = new IconButton(IconId::Download, installed ? "Update" : "Install", IconButton::Style::Tonal);
        dlBtn->setFixedHeight(28);
        dlBtn->setEnabled(!d.downloadUrl.isEmpty());
        dlBtn->setToolTip(d.downloadUrl.isEmpty() ? "Check Releases first or install a local .tar.gz" : d.downloadUrl);
        connect(dlBtn, &IconButton::clicked, this, [this, modId]() {
            if (!modules_) return;
            modulesStatusLabel_->setText(QString("Downloading %1 module...").arg(modId));
            modules_->installFromRemote(modId);
        });
        rl->addWidget(dlBtn);

        auto* localBtn = new QPushButton("Install .tar.gz");
        localBtn->setFixedHeight(28);
        connect(localBtn, &QPushButton::clicked, this, [this, modId]() {
            if (!modules_) return;
            const QString f = QFileDialog::getOpenFileName(this, QString("Install %1 Module").arg(modId), "", "Module Archive (*.tar.gz *.tgz)");
            if (f.isEmpty()) return;
            QString err;
            if (!modules_->installFromTarball(modId, f, {}, &err)) {
                modulesStatusLabel_->setText("Install failed: " + err);
            } else {
                modulesStatusLabel_->setText(QString("Installed %1 module from local archive.").arg(modId));
                refreshModulesUi();
            }
        });
        rl->addWidget(localBtn);

        if (installed) {
            auto* remBtn = new QPushButton("Remove");
            remBtn->setFixedHeight(28);
            connect(remBtn, &QPushButton::clicked, this, [this, modId]() {
                if (!modules_) return;
                QString err;
                if (!modules_->removeModule(modId, &err)) {
                    modulesStatusLabel_->setText(err);
                } else {
                    modulesStatusLabel_->setText(QString("Removed %1 module.").arg(modId));
                    refreshModulesUi();
                }
            });
            rl->addWidget(remBtn);
        }

        lay->addWidget(rowFrame);
    }

    if (gpuStatusLabel_) {
        const GpuInfo gpu = StemSeparator::detectDiscreteGpu();
        if (!gpu.available) {
            gpuStatusLabel_->setText(QStringLiteral("No discrete GPU detected — CPU mode"));
        } else {
            const std::string modDir = modules_ ? modules_->moduleDir("remix").toStdString() : std::string();
            const bool installed = modules_ && modules_->isInstalled("remix");
            const bool hasCudaEp = installed && StemSeparator::moduleHasCudaEp(modDir);
            if (!installed) {
                gpuStatusLabel_->setText(QString::fromStdString(gpu.name) + " · Remix module not installed");
            } else if (hasCudaEp) {
                gpuStatusLabel_->setText(QString::fromStdString(gpu.name) + " · CUDA EP ready");
            } else {
                gpuStatusLabel_->setText(QString::fromStdString(gpu.name) + " · CPU-only module installed");
                gpuStatusLabel_->setToolTip("Rebuild locally with: ./packaging/build-module-remix.sh --fetch --cuda --bundle-cuda-runtime");
            }
        }
    }
}

void OutputSettingsWidget::setOutputSelection(const QString& backend, const QString& deviceId, uint32_t bufferMs) {
    updating_ = true;
    backendCombo_->setCurrentText(backend);
    desiredDevice_ = deviceId;
    bufferSlider_->setValue(static_cast<int>(bufferMs));
    bufferLabel_->setText(QString::number(bufferMs) + " ms");
    populateDevicesForBackend(backend);
    updating_ = false;
}

void OutputSettingsWidget::setCrossfadeSec(double sec) {
    updating_ = true;
    const int v = std::clamp(static_cast<int>(std::round(sec * 10.0)), 0, 100);
    xfadeSlider_->setValue(v);
    xfadeLabel_->setText(v == 0 ? QString("Gapless") : QString("%1 s").arg(static_cast<double>(v) / 10.0, 0, 'f', 1));
    updating_ = false;
}

void OutputSettingsWidget::setSkipSilence(const SkipSilenceConfig& cfg) {
    updating_ = true;
    skipSilTog_->setChecked(cfg.enabled);
    skipThreshKnob_->setValue(cfg.thresholdDb);
    skipDurKnob_->setValue(cfg.minDurationMs);
    updating_ = false;
}

void OutputSettingsWidget::setThemeMode(int mode) {
    updating_ = true;
    themeSeg_->setCurrentIndex(mode == 1 ? 1 : 0);
    updating_ = false;
}

void OutputSettingsWidget::setDevicePresetBindings(const QMap<QString, QString>& bindings) {
    devicePresetMap_ = bindings;
    refreshPresetBindingsUi();
}

void OutputSettingsWidget::refreshPresetBindingsUi() {
    if (!devPresetCombo_) return;
    const bool prevUpd = updating_;
    updating_ = true;
    devPresetCombo_->clear();
    devPresetCombo_->addItem("(Keep current DSP state)", QString());
    if (db_) {
        for (const auto& preset : db_->loadDspPresets()) {
            const QString qn = QString::fromStdString(preset.name);
            devPresetCombo_->addItem(qn, qn);
        }
    }
    const QString devId = deviceList_->currentItem()
        ? deviceList_->currentItem()->data(Qt::UserRole).toString()
        : desiredDevice_;
    const QString bound = devicePresetMap_.value(devId);
    const int idx = devPresetCombo_->findData(bound);
    devPresetCombo_->setCurrentIndex(idx >= 0 ? idx : 0);
    updating_ = prevUpd;
}

void OutputSettingsWidget::refreshDevices() {
    if (refreshingDevices_) return;
    refreshingDevices_ = true;
    QPointer<OutputSettingsWidget> self(this);
    std::thread([self]() {
        auto devs = PlaybackEngine::enumerateAllDevices();
        QMetaObject::invokeMethod(self, [self, devs = std::move(devs)]() mutable {
            if (!self) return;
            self->refreshingDevices_ = false;
            self->allDevices_ = std::move(devs);
            self->updating_ = true;
            self->populateDevicesForBackend(self->backendCombo_->currentText());
            self->updating_ = false;

            // Update dedicated USB DAC hardware status card (prioritizes known audiophile DACs like Fosi DS1)
            const AudioDeviceInfo* bestDac = nullptr;
            for (const auto& d : self->allDevices_) {
                if (d.backend == "ALSA" && d.isExclusiveHardware && !d.usbVidPid.empty()) {
                    bestDac = &d;
                    if (d.usbVidPid == "2fc6:f823") break;
                }
            }
            if (bestDac) {
                self->detectedExclusiveDacId_ = QString::fromStdString(bestDac->id);
                const QString title = QString::fromStdString(bestDac->dacModel.empty() ? bestDac->name : bestDac->dacModel);
                QStringList caps;
                if (!bestDac->dacChip.empty()) caps << QString::fromStdString(bestDac->dacChip);
                if (!bestDac->usbVidPid.empty()) caps << QString::fromStdString(bestDac->usbVidPid);
                if (!bestDac->dacTransport.empty()) caps << QString::fromStdString(bestDac->dacTransport);
                if (bestDac->supportsNativeDsd) caps << QStringLiteral("Native DSD");
                if (bestDac->hasHardwareVolume) caps << QStringLiteral("HW Volume (%1)").arg(QString::fromStdString(bestDac->mixerControlName));
                caps << QString::fromStdString(bestDac->id);
                self->dacCardTitle_->setText(title + "  Connected");
                self->dacCardDetail_->setText(caps.join("  ·  "));
                self->dacCard_->show();
            } else {
                self->detectedExclusiveDacId_.clear();
                self->dacCard_->hide();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void OutputSettingsWidget::populateDevicesForBackend(const QString& backend) {
    deviceList_->clear();
    int selectIdx = 0, idx = 0;
    for (const auto& d : allDevices_) {
        if (QString::fromStdString(d.backend) != backend) continue;
        auto* item = new QListWidgetItem(QString::fromStdString(d.name) + "  ·  " + QString::fromStdString(d.id));
        item->setData(Qt::UserRole, QString::fromStdString(d.id));
        QStringList rates, fmts;
        for (uint32_t r : d.supportedRates) rates << QString::fromStdString(formatRateKhz(r));
        for (SampleFormat f : d.supportedFormats) fmts << sampleFormatShortName(f);
        item->setData(Qt::UserRole + 1, QString("%1  ·  Rates: %2  ·  Formats: %3")
            .arg(d.isExclusiveHardware ? "Exclusive Hardware" : "Shared / Graph")
            .arg(rates.isEmpty() ? "N/A" : rates.join(", "))
            .arg(fmts.isEmpty() ? "N/A" : fmts.join(", ")));
        deviceList_->addItem(item);
        if (QString::fromStdString(d.id) == desiredDevice_) selectIdx = idx;
        ++idx;
    }
    if (deviceList_->count() > 0) {
        deviceList_->setCurrentRow(selectIdx);
        devCapsLabel_->setText(deviceList_->item(selectIdx)->data(Qt::UserRole + 1).toString());
    }
    refreshPresetBindingsUi();
}

void OutputSettingsWidget::refreshFolders() {
    folderList_->clear();
    if (!db_) return;
    for (const auto& f : db_->watchedFolders()) folderList_->addItem(QString::fromStdString(f));
}

void OutputSettingsWidget::setScanStatus(const QString& status) {
    scanStatusLabel_->setText(status);
}

void OutputSettingsWidget::setAutoMixSettings(bool enabled, int style, double durationSec, bool useStems) {
    updating_ = true;
    if (autoMixTog_) autoMixTog_->setChecked(enabled);
    if (autoMixStyleCombo_) {
        const int idx = autoMixStyleCombo_->findData(std::clamp(style, 0, 3));
        if (idx >= 0) autoMixStyleCombo_->setCurrentIndex(idx);
    }
    if (autoMixDurCombo_) {
        int best = 1;
        double bestDiff = 999.0;
        for (int i = 0; i < autoMixDurCombo_->count(); ++i) {
            const double d = std::abs(autoMixDurCombo_->itemData(i).toDouble() - durationSec);
            if (d < bestDiff) { bestDiff = d; best = i; }
        }
        autoMixDurCombo_->setCurrentIndex(best);
    }
    if (autoMixStemsTog_) autoMixStemsTog_->setChecked(useStems);
    updating_ = false;
}

} // namespace harmonious::ui
