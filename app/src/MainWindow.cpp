#include "MainWindow.h"
#include "AnimatedStackWidget.h"
#include "DspStudioWidget.h"
#include "IconButton.h"
#include "LibraryWidget.h"
#include "LyricsWidget.h"
#include "ModuleManager.h"
#include "MprisService.h"
#include "NowPlayingWidget.h"
#include "OutputSettingsWidget.h"
#include "QueuePanelWidget.h"
#include "RemixStudioWidget.h"
#include "SignalPathDialog.h"
#include "SoulseekWidget.h"
#include "SoundCalibrationWidget.h"
#include "TagEditorDialog.h"
#include "Theme.h"
#include "TitleBarWidget.h"
#include "TransportBarWidget.h"

#include "harmonious/decode/LoudnessScanner.h"
#include "harmonious/decode/WaveformGenerator.h"
#include "harmonious/library/CueSheetParser.h"
#include "harmonious/library/LyricsParser.h"
#include "harmonious/remix/AutoMixEngine.h"
#include "harmonious/remix/BpmKeyAnalyzer.h"
#include "harmonious/remix/StemSeparator.h"

#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDBusConnection>
#include <QDBusMessage>
#include <QDialog>
#include <QDir>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPixmap>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QScrollArea>
#include <QScrollBar>
#include <QShortcut>
#include <QSslSocket>
#include <QStandardPaths>
#include <QTableWidget>
#include <QThread>
#include <QUrl>
#include <QVBoxLayout>
#include <QWindow>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <random>
#include <thread>
#include <vector>

namespace harmonious::ui {

// Subtle 2x18px vermilion active rail bar sliding smoothly between sidebar nav rows.
class SidebarIndicatorWidget : public QWidget {
public:
    explicit SidebarIndicatorWidget(QWidget* parent = nullptr) : QWidget(parent) {
        setAttribute(Qt::WA_TransparentForMouseEvents, true);
        setFixedWidth(3);
    }

    void moveToCenterY(double cy) {
        y_.setTarget(cy - 9.0);
        if (!init_ || MotionClock::instantMode()) {
            y_.snap(cy - 9.0);
            init_ = true;
            update();
            return;
        }
        if (sub_ != 0) return;
        sub_ = MotionClock::instance().subscribe(this, [this](double dt) {
            const bool alive = y_.step(dt);
            update();
            if (!alive) sub_ = 0;
            return alive;
        });
    }

protected:
    void paintEvent(QPaintEvent*) override {
        if (!init_) return;
        QPainter p(this);
        p.setRenderHint(QPainter::Antialiasing, true);
        p.setPen(Qt::NoPen);
        p.setBrush(themePalette().accent);
        p.drawRoundedRect(QRectF(0.0, y_.value(), 2.5, 18.0), 1.25, 1.25);
    }

private:
    SpringValue y_{64.0, SpringParams::Snappy()};
    uint64_t sub_ = 0;
    bool init_ = false;
};

namespace {
const char* navContextTitle(int idx) {
    switch (idx) {
    case 0: return "Player";
    case 1: return "Library";
    case 2: return "Playlists";
    case 3: return "Favorites";
    case 4: return "Soulseek";
    case 5: return "DSP Rack";
    case 6: return "Remix Studio";
    case 7: return "Calibration";
    case 8: return "Settings";
    default: return "";
    }
}
} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent) {
    setWindowTitle("Harmonious");
    setWindowFlags(Qt::Window | Qt::FramelessWindowHint | Qt::WindowSystemMenuHint
                   | Qt::WindowMinMaxButtonsHint);
    setAcceptDrops(true);
    setMouseTracking(true);
    resize(1380, 860);
    setMinimumSize(760, 540);

    settings_ = SettingsStore::load();
    lastActiveDeviceId_ = settings_.outputDevice;
    applyTheme(settings_.themeMode);
    if (!settings_.windowGeometry.isEmpty()) {
        restoreGeometry(settings_.windowGeometry);
    }

    db_.open(SettingsStore::defaultDatabasePath().toStdString());

    engine_.setDspConfig(settings_.dsp);
    engine_.setOutputBackend(settings_.outputBackend.toStdString(),
                             settings_.outputDevice.toStdString(),
                             settings_.bufferMs);

    buildUi();
    buildMiniPlayerUi();
    setupTrayIcon();
    setupShortcuts();
    connectEngineCallbacks();
    wireOnlineMetadata();
    restoreSession();

    // Native 8-edge frameless resize & hover cursors across Wayland & X11
    qApp->installEventFilter(this);

    // Debounced USB DAC hot-plug watcher (/dev/snd)
    dacDebounceTimer_ = new QTimer(this);
    dacDebounceTimer_->setSingleShot(true);
    dacDebounceTimer_->setInterval(500);
    connect(dacDebounceTimer_, &QTimer::timeout, this, [this]() {
        if (settingsWidget_) settingsWidget_->refreshDevices();
    });
    if (QDir("/dev/snd").exists()) {
        dacWatcher_ = new QFileSystemWatcher({"/dev/snd"}, this);
        connect(dacWatcher_, &QFileSystemWatcher::directoryChanged, this, [this]() {
            dacDebounceTimer_->start();
        });
    }

    // Debounced auto-refresh watcher on indexed music folders (1500 ms)
    libraryWatchDebounce_ = new QTimer(this);
    libraryWatchDebounce_->setSingleShot(true);
    libraryWatchDebounce_->setInterval(1500);
    connect(libraryWatchDebounce_, &QTimer::timeout, this, [this]() {
        if (!scanning_) refreshLibraryAsync(true);
    });
    libraryWatcher_ = new QFileSystemWatcher(this);
    connect(libraryWatcher_, &QFileSystemWatcher::directoryChanged, this, [this]() {
        libraryWatchDebounce_->start();
    });
    syncLibraryWatcher();

    mpris_ = new MprisService(this);
    mpris_->registerOnBus();
    connect(mpris_, &MprisService::playRequested, this, [this]() { playPauseOrResume(); });
    connect(mpris_, &MprisService::pauseRequested, this, [this]() { engine_.pause(); });
    connect(mpris_, &MprisService::playPauseRequested, this, [this]() { playPauseOrResume(); });
    connect(mpris_, &MprisService::stopRequested, this, [this]() { engine_.stop(); });
    connect(mpris_, &MprisService::nextRequested, this, [this]() { playQueueIndex(computeNextIndex()); });
    connect(mpris_, &MprisService::prevRequested, this, [this]() { playQueueIndex(computePrevIndex()); });
    connect(mpris_, &MprisService::seekRequested, this, [this](double off) {
        emitSeekWithMpris(std::max(0.0, engine_.stateSnapshot().positionSec + off));
    });
    connect(mpris_, &MprisService::setPositionRequested, this, [this](double pos) {
        emitSeekWithMpris(pos);
    });
    connect(mpris_, &MprisService::volumeSetRequested, this, [this](double volLin) {
        const double v = std::clamp(volLin, 0.0, 1.0);
        const bool muted = (v <= 0.0001);
        const double db = muted ? -60.0 : std::clamp(20.0 * std::log10(v), -60.0, 0.0);
        settings_.dsp.volumeDb = db;
        settings_.dsp.mute = muted;
        if (engine_.isHardwareVolumeActive()) engine_.setHardwareVolume(db, muted);
        else engine_.setDspConfig(settings_.dsp);
        transportBar_->setVolumeDb(db, muted);
    });
    connect(mpris_, &MprisService::loopStatusSetRequested, this, [this](int mode) {
        settings_.repeatMode = std::clamp(mode, 0, 2);
        transportBar_->setRepeatMode(settings_.repeatMode);
    });
    connect(mpris_, &MprisService::shuffleSetRequested, this, [this](bool on) {
        settings_.shuffle = on;
        transportBar_->setShuffle(on);
    });
    connect(mpris_, &MprisService::raiseRequested, this, [this]() {
        if (isHidden() || isMinimized()) showNormal();
        raise();
        activateWindow();
    });
    connect(mpris_, &MprisService::quitRequested, this, [this]() {
        forceQuit_ = true;
        close();
    });

    // Display-paced telemetry loop that sleeps completely when idle or minimized (0 idle wakeups/sec)
    sleepClock_.start();
    uiTimer_ = new QTimer(this);
    uiTimer_->setTimerType(Qt::PreciseTimer);
    uiTimer_->setInterval(MotionClock::instance().targetIntervalMs());
    connect(uiTimer_, &QTimer::timeout, this, [this]() {
        if (isMinimized() || !isVisible()) {
            uiTimer_->stop();
            return;
        }
        const auto snap = engine_.stateSnapshot();
        const double dur = snap.durationSec > 0.0 ? snap.durationSec : currentTrack_.durationSec;
        const bool isActive = (snap.state == PlaybackState::Playing);

        transportBar_->setPlaybackState(snap.state, snap.positionSec, dur,
                                        snap.bitPerfectActive, snap.outputFormat);
        if (miniMode_ && miniWidget_) {
            if (miniPlayBtn_) miniPlayBtn_->setIconId(isActive ? IconId::Pause : IconId::Play);
            if (miniSeekSlider_ && !miniSeeking_ && dur > 0.1) {
                miniSeekSlider_->setValue(std::clamp(static_cast<int>(std::llround((snap.positionSec / dur) * 1000.0)), 0, 1000));
            }
        }
        if (isActive) {
            idleTicks_ = 0;
            const auto meter = engine_.meterSnapshot();
            if (mainStack_->currentWidget() == nowPlayingWidget_) {
                nowPlayingWidget_->setPlayingState(snap.state);
                nowPlayingWidget_->setPlaybackMeta(snap.bitPerfectActive, snap.outputFormat,
                                                   engine_.isHardwareVolumeActive());
                nowPlayingWidget_->updateLyricPosition(snap.positionSec);
            }
            if (queuePanel_->isVisible() && queuePanel_->width() > 4) {
                queuePanel_->setMeterSnapshot(meter);
                queuePanel_->updateLyricPosition(snap.positionSec);
                if (snap.autoMixActive) {
                    const int nextIdx = computeNextIndex();
                    const QString nTitle = (nextIdx >= 0 && nextIdx < static_cast<int>(queue_.size()))
                        ? QString::fromStdString(queue_[nextIdx].displayTitle()) : QString("next track");
                    queuePanel_->setAutoMixStatus(
                        QString("Mixing into %1 (%2%)").arg(nTitle).arg(static_cast<int>(snap.autoMixProgress * 100.0)),
                        true);
                }
            }
            if (focusLyricsOverlay_->isVisible() && focusLyricsWidget_) {
                focusLyricsWidget_->updatePosition(snap.positionSec);
            }
            if (mainStack_->currentWidget() == dspWidget_) {
                dspWidget_->setSpectrum(meter.spectrumDb);
            }
        } else {
            if (idleTicks_ == 0) {
                queuePanel_->decayMetersToSilence();
                if (mainStack_->currentWidget() == nowPlayingWidget_) {
                    nowPlayingWidget_->setPlayingState(snap.state);
                }
            }
            ++idleTicks_;
            // Stop telemetry timer once playback is idle and sleep timer isn't counting down
            if (idleTicks_ >= 4 && sleepRemainSec_ <= 0 && MotionClock::instance().activeSubscriberCount() == 0) {
                uiTimer_->stop();
            }
        }
        if (sleepClock_.elapsed() >= 1000) {
            sleepClock_.restart();
            tickSleepTimer();
            if (mpris_) {
                const double volLin = settings_.dsp.mute
                    ? 0.0
                    : std::clamp(std::pow(10.0, settings_.dsp.volumeDb / 20.0), 0.0, 1.0);
                mpris_->updatePlaybackState(snap.state, currentTrack_, snap.positionSec,
                                            mprisArtUrl_, settings_.repeatMode, settings_.shuffle, volLin);
            }
        }
    });
    uiTimer_->start();

    const int startNav = (settings_.lastViewIndex >= 0 && settings_.lastViewIndex <= 8)
                             ? settings_.lastViewIndex : 1;
    setActiveNav(startNav);

    // Quiet incremental library sync shortly after launch when watched folders exist
    startupSyncTimer_ = new QTimer(this);
    startupSyncTimer_->setSingleShot(true);
    startupSyncTimer_->setInterval(1200);
    connect(startupSyncTimer_, &QTimer::timeout, this, [this]() {
        if (!db_.watchedFolders().empty()) refreshLibraryAsync(true);
    });
    startupSyncTimer_->start();
}

MainWindow::~MainWindow() {
    if (soulseekWidget_) soulseekWidget_->shutdownBridge();
    StemSeparator::releaseSessionCache();
    engine_.stop();
    saveSettings();
}

void MainWindow::applyTheme(int mode) {
    settings_.themeMode = (mode == 1) ? 1 : 0;
    const auto tm = (settings_.themeMode == 1) ? ThemeMode::BraunCeramic : ThemeMode::ObsidianStudio;
    qApp->setStyleSheet(buildStylesheet(tm));
    if (themeBtn_) {
        themeBtn_->setIconId(settings_.themeMode == 1 ? IconId::Moon : IconId::Sun);
        themeBtn_->setToolTip(settings_.themeMode == 1 ? "Switch to Obsidian Dark" : "Switch to Braun Ceramic");
    }
    if (settingsWidget_) settingsWidget_->setThemeMode(settings_.themeMode);
    if (libraryWidget_) libraryWidget_->refreshTheme();
    if (nowPlayingWidget_) nowPlayingWidget_->refreshTheme();
    if (queuePanel_) queuePanel_->refreshTheme();
    if (focusLyricsWidget_) focusLyricsWidget_->applyThemeRefresh();
    if (titleBar_) titleBar_->update();
    update();
}

void MainWindow::buildUi() {
    auto* central = new QWidget();
    auto* outer = new QVBoxLayout(central);
    outer->setContentsMargins(0, 0, 0, 0);
    outer->setSpacing(0);

    // === CUSTOM 34px FRAMELESS TITLEBAR (Replaces yellow Wayland W decoration) ===
    titleBar_ = new TitleBarWidget(central);
    titleBar_->updateMaximizeIcon(isMaximized());
    connect(titleBar_, &TitleBarWidget::miniPlayerRequested, this, &MainWindow::toggleMiniPlayer);
    connect(titleBar_, &TitleBarWidget::minimizeRequested, this, &QWidget::showMinimized);
    connect(titleBar_, &TitleBarWidget::maximizeToggleRequested, this, [this]() {
        if (isMaximized()) showNormal();
        else showMaximized();
    });
    connect(titleBar_, &TitleBarWidget::closeRequested, this, &QWidget::close);
    outer->addWidget(titleBar_);

    // Full-bleed edge-to-edge architectural body
    fullBodyWidget_ = new QWidget();
    auto* body = new QHBoxLayout(fullBodyWidget_);
    body->setContentsMargins(0, 0, 0, 0);
    body->setSpacing(0);

    // === LEFT ARCHITECTURAL RAIL (212px) ===
    auto* sidebarFrame = new QFrame();
    sidebarFrame->setObjectName("sidebarPane");
    sidebarFrame->setFixedWidth(212);
    sidebar_ = sidebarFrame;

    auto* navLay = new QVBoxLayout(sidebarFrame);
    navLay->setContentsMargins(14, 6, 14, 10);
    navLay->setSpacing(4);

    auto addSection = [&](const QString& txt) {
        auto* h = new QLabel(txt);
        h->setObjectName("sectionLabel");
        h->setContentsMargins(12, 10, 0, 4);
        navLay->addWidget(h);
    };

    struct NavDef { IconId icon; const char* label; };
    const NavDef defs[9] = {
        {IconId::NowPlaying,  "Player"},
        {IconId::Library,     "Library"},
        {IconId::Playlist,    "Playlists"},
        {IconId::Heart,       "Favorites"},
        {IconId::Download,    "Soulseek"},
        {IconId::Sliders,     "DSP Rack"},
        {IconId::Remix,       "Remix"},
        {IconId::Calibration, "Calibration"},
        {IconId::Settings,    "Settings"}
    };

    addSection("LISTEN");
    for (int i = 0; i < 9; ++i) {
        if (i == 4) {
            navLay->addSpacing(10);
            addSection("DISCOVER");
        } else if (i == 5) {
            navLay->addSpacing(10);
            addSection("STUDIO");
        }
        auto* btn = new IconButton(defs[i].icon, defs[i].label, IconButton::Style::SidebarNav);
        btn->setCheckable(true);
        btn->setIconSizePx(16);
        navBtns_[i] = btn;
        navLay->addWidget(btn);
        connect(btn, &IconButton::clicked, this, [this, i]() { setActiveNav(i); });
    }

    navLay->addStretch();

    // Sliding vertical vermilion rail edge indicator (child of sidebar, overlaid at x=6)
    navIndicator_ = new SidebarIndicatorWidget(sidebarFrame);
    navIndicator_->move(6, 0);
    navIndicator_->resize(3, sidebarFrame->height());
    navIndicator_->raise();

    // Quiet utility footer (Sleep Timer clock icon + Theme icon)
    auto* footDiv = new QFrame();
    footDiv->setObjectName("hairline");
    footDiv->setFixedHeight(1);
    navLay->addWidget(footDiv);
    navLay->addSpacing(4);

    auto* footRow = new QHBoxLayout();
    footRow->setContentsMargins(4, 2, 4, 0);
    footRow->setSpacing(6);

    sleepBtn_ = new IconButton(IconId::Clock);
    sleepBtn_->setFixedSize(30, 30);
    sleepBtn_->setIconSizePx(15);
    sleepBtn_->setToolTip("Sleep Timer");
    connect(sleepBtn_, &IconButton::clicked, this, &MainWindow::openSleepTimerMenu);
    footRow->addWidget(sleepBtn_);

    footRow->addStretch();

    themeBtn_ = new IconButton(settings_.themeMode == 1 ? IconId::Moon : IconId::Sun);
    themeBtn_->setFixedSize(30, 30);
    themeBtn_->setIconSizePx(15);
    themeBtn_->setToolTip(settings_.themeMode == 1 ? "Switch to Obsidian Dark" : "Switch to Braun Ceramic");
    connect(themeBtn_, &IconButton::clicked, this, [this]() {
        applyTheme(settings_.themeMode == 0 ? 1 : 0);
    });
    footRow->addWidget(themeBtn_);
    navLay->addLayout(footRow);

    body->addWidget(sidebarFrame);

    auto* leftDiv = new QFrame();
    leftDiv->setObjectName("hairline");
    leftDiv->setFixedWidth(1);
    body->addWidget(leftDiv);

    // === CENTER WORKSPACE ===
    centerWrap_ = new QWidget();
    centerWrap_->setObjectName("canvasPane");
    auto* centerLay = new QVBoxLayout(centerWrap_);
    centerLay->setContentsMargins(0, 0, 0, 0);
    centerLay->setSpacing(0);

    modules_ = new ModuleManager(this);
    mainStack_ = new AnimatedStackWidget();
    nowPlayingWidget_ = new NowPlayingWidget();
    libraryWidget_ = new LibraryWidget(&db_);
    soulseekWidget_ = new SoulseekWidget(modules_);
    dspWidget_ = new DspStudioWidget(&db_);
    dspWidget_->setDspConfig(settings_.dsp, 48000);
    remixWidget_ = new RemixStudioWidget(&db_, modules_);
    remixWidget_->setStemCacheLimitGb(settings_.stemCacheLimitGb);
    remixWidget_->setUseDiscreteGpu(settings_.useDiscreteGpu);
    remixWidget_->setRemixShifts(settings_.remixShifts);
    calibrationWidget_ = new SoundCalibrationWidget(&db_);
    calibrationWidget_->setBaselineConfig(settings_.dsp);
    settingsWidget_ = new OutputSettingsWidget(&db_, modules_);
    settingsWidget_->setOutputSelection(settings_.outputBackend, settings_.outputDevice, settings_.bufferMs);
    settingsWidget_->setCrossfadeSec(settings_.dsp.crossfadeSec);
    settingsWidget_->setSkipSilence(settings_.dsp.skipSilence);
    settingsWidget_->setThemeMode(settings_.themeMode);
    settingsWidget_->setModulesRepo(settings_.modulesRepo);
    settingsWidget_->setStemCacheLimitGb(settings_.stemCacheLimitGb);
    settingsWidget_->setUseDiscreteGpu(settings_.useDiscreteGpu);
    settingsWidget_->setCloseToTray(settings_.closeToTray);
    settingsWidget_->setAutoMixSettings(settings_.autoMixEnabled, settings_.autoMixStyle,
                                        settings_.autoMixDurationSec, settings_.autoMixUseStems);
    settingsWidget_->setDevicePresetBindings(settings_.devicePresetMap);

    onlineService_ = new OnlineMetadataService(this);

    mainStack_->addWidget(nowPlayingWidget_);
    mainStack_->addWidget(libraryWidget_);
    mainStack_->addWidget(soulseekWidget_);
    mainStack_->addWidget(dspWidget_);
    mainStack_->addWidget(remixWidget_);
    mainStack_->addWidget(calibrationWidget_);
    mainStack_->addWidget(settingsWidget_);
    centerLay->addWidget(mainStack_, 1);

    // Expandable Focus Lyrics Overlay covering the center canvas
    focusLyricsOverlay_ = new QWidget(centerWrap_);
    focusLyricsOverlay_->setObjectName("canvasPane");
    auto* flLay = new QVBoxLayout(focusLyricsOverlay_);
    flLay->setContentsMargins(24, 14, 24, 20);
    flLay->setSpacing(8);
    auto* flHdr = new QHBoxLayout();
    auto* flTitle = new QLabel("Lyrics");
    flTitle->setObjectName("viewTitle");
    flHdr->addWidget(flTitle);
    flHdr->addStretch();
    auto* flClose = new IconButton(IconId::Collapse);
    flClose->setFixedSize(30, 30);
    flClose->setIconSizePx(15);
    flClose->setToolTip("Close Focus Lyrics (Esc / Ctrl+L)");
    connect(flClose, &IconButton::clicked, this, &MainWindow::toggleFocusLyrics);
    flHdr->addWidget(flClose);
    flLay->addLayout(flHdr);
    focusLyricsWidget_ = new LyricsWidget(true);
    connect(focusLyricsWidget_, &LyricsWidget::seekRequested, this, [this](double sec) { emitSeekWithMpris(sec); });
    flLay->addWidget(focusLyricsWidget_, 1);
    focusLyricsOverlay_->hide();

    body->addWidget(centerWrap_, 1);

    rightDivider_ = new QFrame();
    rightDivider_->setObjectName("hairline");
    rightDivider_->setFixedWidth(1);
    body->addWidget(rightDivider_);

    // === RIGHT COLLAPSIBLE STUDIO DRAWER (304px <-> 0px spring slide) ===
    queuePanel_ = new QueuePanelWidget();
    queuePanel_->setFixedWidth(304);
    queuePanel_->setAutoMixState(settings_.autoMixEnabled, settings_.autoMixStyle, settings_.autoMixDurationSec);
    body->addWidget(queuePanel_);
    outer->addWidget(fullBodyWidget_, 1);

    botDivWidget_ = new QFrame();
    botDivWidget_->setObjectName("hairline");
    botDivWidget_->setFixedHeight(1);
    outer->addWidget(botDivWidget_);

    // === BOTTOM MASTER TRANSPORT BAR (84px) ===
    transportBar_ = new TransportBarWidget();
    transportBar_->setVolumeDb(settings_.dsp.volumeDb, settings_.dsp.mute);
    transportBar_->setShuffle(settings_.shuffle);
    transportBar_->setRepeatMode(settings_.repeatMode);
    outer->addWidget(transportBar_);
    setCentralWidget(central);

    // Helper for quiet transient feedback in the custom titlebar
    auto showNotice = [this](const QString& msg) {
        if (!titleBar_) return;
        titleBar_->setContextTitle(msg);
        QTimer::singleShot(3500, this, [this, msg]() {
            if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
        });
    };

    // === Wire NowPlayingWidget (Main Player) ===
    connect(nowPlayingWidget_, &NowPlayingWidget::seekRequested, this, [this](double sec) { emitSeekWithMpris(sec); });
    connect(nowPlayingWidget_, &NowPlayingWidget::favoriteClicked, this, [this]() {
        if (currentTrack_.id <= 0) return;
        currentTrack_.favorite = !currentTrack_.favorite;
        db_.setFavorite(currentTrack_.id, currentTrack_.favorite);
        nowPlayingWidget_->setFavorite(currentTrack_.favorite);
        updateNowPlayingUi(currentTrack_);
        libraryWidget_->refreshAll();
    });
    connect(nowPlayingWidget_, &NowPlayingWidget::bookmarkClicked, this, [this]() {
        if (currentTrack_.path.empty()) return;
        const double pos = engine_.stateSnapshot().positionSec;
        bool ok = false;
        const QString note = QInputDialog::getText(this, "Add Bookmark",
            QString("Note at %1:").arg(formatTimeSec(pos)), QLineEdit::Normal, "", &ok);
        if (!ok) return;
        db_.addBookmark(currentTrack_.effectiveKey(), currentTrack_.displayTitle(), pos, note.toStdString());
        refreshBookmarkMarkers();
        libraryWidget_->refreshAll();
    });
    connect(nowPlayingWidget_, &NowPlayingWidget::editTagsClicked, this, [this]() {
        if (!currentTrack_.path.empty()) openTagEditor(currentTrack_);
    });
    connect(nowPlayingWidget_, &NowPlayingWidget::fetchLyricsRequested, this, [this]() {
        if (!currentTrack_.path.empty()) onlineService_->fetchLyrics(currentTrack_);
    });
    connect(nowPlayingWidget_, &NowPlayingWidget::fetchArtworkRequested, this, [this]() {
        if (!currentTrack_.path.empty()) onlineService_->fetchArtwork(currentTrack_);
    });
    connect(nowPlayingWidget_, &NowPlayingWidget::fetchMetadataRequested, this, [this]() {
        if (!currentTrack_.path.empty()) onlineService_->fetchMetadataCandidates(currentTrack_);
    });
    connect(nowPlayingWidget_, &NowPlayingWidget::signalPathRequested, this, [this]() {
        if (signalPathDlg_) {
            signalPathDlg_->updateSnapshot(engine_.signalPathSnapshot());
            signalPathDlg_->raise();
            signalPathDlg_->activateWindow();
            return;
        }
        auto* dlg = new SignalPathDialog(
            engine_.signalPathSnapshot(),
            [this]() { return engine_.signalPathSnapshot(); },
            this);
        dlg->setAttribute(Qt::WA_DeleteOnClose, true);
        signalPathDlg_ = dlg;
        dlg->show();
    });
    connect(nowPlayingWidget_, &NowPlayingWidget::openInMashupRequested, this,
            [this](const TrackRecord& tr, bool asVocals) {
                setActiveNav(6);
                remixWidget_->setModeIndex(0);
                remixWidget_->loadQuickMashupTrack(QString::fromStdString(tr.effectiveKey()), asVocals);
            });
    connect(nowPlayingWidget_, &NowPlayingWidget::expandLyricsRequested, this, &MainWindow::toggleFocusLyrics);
    connect(nowPlayingWidget_, &NowPlayingWidget::jumpToQueueIndexRequested, this, [this](int idx) {
        playQueueIndex(idx);
    });

    // === Wire LibraryWidget ===
    connect(libraryWidget_, &LibraryWidget::playTracksRequested, this,
            [this](const std::vector<TrackRecord>& tracks, int idx) {
                queue_ = tracks;
                playQueueIndex(idx);
            });
    connect(libraryWidget_, &LibraryWidget::playNextRequested, this, [this, showNotice](const TrackRecord& tr) {
        if (queue_.empty() || currentQueueIndex_ < 0) queue_.push_back(tr);
        else queue_.insert(queue_.begin() + currentQueueIndex_ + 1, tr);
        queuePanel_->setQueue(queue_, currentQueueIndex_);
        nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
        showNotice("Queued next: " + QString::fromStdString(tr.displayTitle()));
    });
    connect(libraryWidget_, &LibraryWidget::enqueueTracksRequested, this,
            [this](const std::vector<TrackRecord>& tracks) {
                queue_.insert(queue_.end(), tracks.begin(), tracks.end());
                queuePanel_->setQueue(queue_, currentQueueIndex_);
                nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
            });
    connect(libraryWidget_, &LibraryWidget::openInMashupRequested, this,
            [this](const TrackRecord& tr, bool asVocals) {
                setActiveNav(6);
                remixWidget_->setModeIndex(0);
                remixWidget_->loadQuickMashupTrack(QString::fromStdString(tr.effectiveKey()), asVocals);
            });
    connect(libraryWidget_, &LibraryWidget::editTagsRequested, this, &MainWindow::openTagEditor);
    connect(libraryWidget_, &LibraryWidget::editTagsBatchRequested, this,
            [this, showNotice](const std::vector<TrackRecord>& tracks) {
                std::vector<TrackRecord> updated;
                if (TagEditorDialog::execBatch(tracks, updated, this)) {
                    for (const auto& u : updated) {
                        db_.updateTrackMetadata(u);
                        if (currentTrack_.effectiveKey() == u.effectiveKey()) {
                            currentTrack_ = u;
                            updateNowPlayingUi(u);
                        }
                    }
                    libraryWidget_->refreshAll();
                    showNotice(QString("Updated tags on %1 track(s)").arg(updated.size()));
                }
            });
    connect(libraryWidget_, &LibraryWidget::scanTrackLoudnessRequested, this, &MainWindow::scanSingleTrackLoudness);
    connect(libraryWidget_, &LibraryWidget::deleteTracksRequested, this, &MainWindow::deleteTracksFromLibraryAndDisk);
    connect(libraryWidget_, &LibraryWidget::fetchLyricsRequested, this, [this](const TrackRecord& tr) {
        onlineService_->fetchLyrics(tr);
    });
    connect(libraryWidget_, &LibraryWidget::fetchArtworkRequested, this, [this](const TrackRecord& tr) {
        onlineService_->fetchArtwork(tr);
    });
    connect(libraryWidget_, &LibraryWidget::fetchMetadataRequested, this, [this](const TrackRecord& tr) {
        onlineService_->fetchMetadataCandidates(tr);
    });
    connect(libraryWidget_, &LibraryWidget::bookmarkActivated, this, [this](const std::string& key, double posSec) {
        TrackRecord rec;
        if (db_.trackBySegmentKey(key, rec)) {
            queue_ = {rec};
            playQueueIndex(0, posSec);
        }
    });
    connect(libraryWidget_, &LibraryWidget::addFolderRequested, this, [this]() {
        const QString dir = QFileDialog::getExistingDirectory(this, "Add Local Music Folder");
        if (!dir.isEmpty()) startFolderScan(dir);
    });
    connect(libraryWidget_, &LibraryWidget::refreshLibraryRequested, this, [this]() {
        refreshLibraryAsync(false);
    });

    // === Wire SoulseekWidget ===
    connect(soulseekWidget_, &SoulseekWidget::fileDownloaded, this, [this, showNotice](const QString& localPath) {
        TrackRecord rec;
        if (MetadataReader::readFile(localPath.toStdString(), rec)) {
            db_.upsertTrack(rec);
            libraryWidget_->refreshAll();
            calibrationWidget_->refreshLibraryTracks();
            showNotice("Imported: " + QString::fromStdString(rec.displayTitle()));
        }
    });
    connect(soulseekWidget_, &SoulseekWidget::downloadFolderChanged, this, [this](const QString& dir) {
        db_.addWatchedFolder(dir.toStdString());
        settingsWidget_->refreshFolders();
    });
    connect(soulseekWidget_, &SoulseekWidget::openModulesSettingsRequested, this, [this]() {
        setActiveNav(8);
    });

    // === Wire RemixStudioWidget (Non-destructive 4-stem studio) ===
    connect(remixWidget_, &RemixStudioWidget::openModulesSettingsRequested, this, [this]() {
        setActiveNav(8);
    });
    connect(remixWidget_, &RemixStudioWidget::playRemixRequested, this, [this](std::shared_ptr<RemixEngine> eng) {
        if (!eng) return;
        activeRemixPlaying_ = true;
        const StreamFormat fmt{eng->sampleRate(), 2, 24, SampleFormat::Float64, "REMIX", 0, false};
        engine_.playCustomSource(
            "remix://session", fmt, eng->durationSeconds(),
            [eng](double* dst, size_t maxFrames) { return eng->readMixedFrames(dst, maxFrames); },
            [eng](double sec) { eng->seekSeconds(sec); });
        ensureUiTimerRunning();
    });
    connect(remixWidget_, &RemixStudioWidget::stopRemixRequested, this, [this]() {
        activeRemixPlaying_ = false;
        engine_.stop();
    });
    connect(settingsWidget_, &OutputSettingsWidget::modulesRepoChanged, this, [this](const QString& repo) {
        settings_.modulesRepo = repo;
    });
    connect(settingsWidget_, &OutputSettingsWidget::stemCacheLimitChanged, this, [this](int gb) {
        settings_.stemCacheLimitGb = gb;
        if (remixWidget_) remixWidget_->setStemCacheLimitGb(gb);
    });
    connect(settingsWidget_, &OutputSettingsWidget::discreteGpuChanged, this, [this](bool on) {
        settings_.useDiscreteGpu = on;
        if (remixWidget_) remixWidget_->setUseDiscreteGpu(on);
    });
    connect(settingsWidget_, &OutputSettingsWidget::closeToTrayChanged, this, [this](bool on) {
        settings_.closeToTray = on;
        if (trayIcon_) trayIcon_->setVisible(on);
    });
    connect(settingsWidget_, &OutputSettingsWidget::autoMixSettingsChanged, this,
            [this](bool en, int style, double dur, bool useStems) {
                settings_.autoMixEnabled = en;
                settings_.autoMixStyle = std::clamp(style, 0, 3);
                settings_.autoMixDurationSec = std::clamp(dur, 6.0, 16.0);
                settings_.autoMixUseStems = useStems;
                syncAutoMixUi();
                prepareNextAutoMix();
            });
    connect(remixWidget_, &RemixStudioWidget::discreteGpuChanged, this, [this](bool on) {
        settings_.useDiscreteGpu = on;
        if (settingsWidget_) settingsWidget_->setUseDiscreteGpu(on);
    });
    connect(remixWidget_, &RemixStudioWidget::remixShiftsChanged, this, [this](int shifts) {
        settings_.remixShifts = shifts;
    });
    connect(modules_, &ModuleManager::modulesChanged, this, [this]() {
        if (!modules_->isInstalled("remix")) StemSeparator::releaseSessionCache();
    });

    // === Wire SoundCalibrationWidget (SoundID-style EQ calibration) ===
    connect(calibrationWidget_, &SoundCalibrationWidget::previewDspRequested, this, [this](const DspConfig& cfg) {
        engine_.setDspConfig(cfg);
    });
    connect(calibrationWidget_, &SoundCalibrationWidget::previewAudioRequested, this, [this](const QString& localPath) {
        TrackRecord rec;
        const bool ok = MetadataReader::readFile(localPath.toStdString(), rec);
        engine_.playFile(localPath.toStdString(), {}, 0.0, 0.0);
        if (ok && rec.durationSec > 1.0) {
            engine_.setAbLoop(0.05, rec.durationSec - 0.05);
        }
    });
    connect(calibrationWidget_, &SoundCalibrationWidget::restoreDspRequested, this, [this]() {
        engine_.clearAbLoop();
        engine_.setDspConfig(settings_.dsp);
    });
    connect(calibrationWidget_, &SoundCalibrationWidget::profileSavedAndApplied, this,
            [this, showNotice](const QString& name, const DspConfig& cfg) {
                engine_.clearAbLoop();
                settings_.dsp = cfg;
                engine_.setDspConfig(cfg);
                dspWidget_->setDspConfig(cfg, currentTrack_.sampleRate > 0 ? currentTrack_.sampleRate : 48000);
                dspWidget_->refreshPresets();
                showNotice("Applied calibration: " + name);
            });

    // === Wire QueuePanelWidget ===
    connect(queuePanel_, &QueuePanelWidget::seekRequested, this, [this](double sec) { emitSeekWithMpris(sec); });
    connect(queuePanel_, &QueuePanelWidget::autoMixConfigChanged, this, [this](bool en, int style, double dur) {
        settings_.autoMixEnabled = en;
        settings_.autoMixStyle = std::clamp(style, 0, 3);
        settings_.autoMixDurationSec = std::clamp(dur, 6.0, 16.0);
        syncAutoMixUi();
        prepareNextAutoMix();
    });
    connect(queuePanel_, &QueuePanelWidget::tracksDroppedToQueue, this, [this, showNotice](const QStringList& keys) {
        int added = 0;
        for (const QString& k : keys) {
            TrackRecord rec;
            if (db_.trackBySegmentKey(k.toStdString(), rec)) {
                queue_.push_back(std::move(rec));
                ++added;
            }
        }
        if (added > 0) {
            queuePanel_->setQueue(queue_, currentQueueIndex_);
            nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
            showNotice(QString("Added %1 track(s) to queue").arg(added));
        }
    });
    connect(queuePanel_, &QueuePanelWidget::expandLyricsRequested, this, &MainWindow::toggleFocusLyrics);
    connect(queuePanel_, &QueuePanelWidget::favoriteClicked, this, [this]() {
        if (currentTrack_.id <= 0) return;
        currentTrack_.favorite = !currentTrack_.favorite;
        db_.setFavorite(currentTrack_.id, currentTrack_.favorite);
        updateNowPlayingUi(currentTrack_);
        libraryWidget_->refreshAll();
    });
    connect(queuePanel_, &QueuePanelWidget::bookmarkClicked, this, [this]() {
        if (currentTrack_.path.empty()) return;
        const double pos = engine_.stateSnapshot().positionSec;
        bool ok = false;
        const QString note = QInputDialog::getText(this, "Add Bookmark",
            QString("Note at %1:").arg(formatTimeSec(pos)), QLineEdit::Normal, "", &ok);
        if (!ok) return;
        db_.addBookmark(currentTrack_.effectiveKey(), currentTrack_.displayTitle(), pos, note.toStdString());
        refreshBookmarkMarkers();
        libraryWidget_->refreshAll();
    });
    connect(queuePanel_, &QueuePanelWidget::editTagsClicked, this, [this]() {
        if (!currentTrack_.path.empty()) openTagEditor(currentTrack_);
    });

    // === Wire DspStudioWidget ===
    connect(dspWidget_, &DspStudioWidget::dspConfigChanged, this, [this](const DspConfig& cfg) {
        settings_.dsp = cfg;
        engine_.setDspConfig(cfg);
        calibrationWidget_->setBaselineConfig(cfg);
        transportBar_->setVolumeDb(cfg.volumeDb, cfg.mute);
    });

    // === Wire OutputSettingsWidget ===
    connect(settingsWidget_, &OutputSettingsWidget::outputConfigChanged, this,
            [this](const QString& backend, const QString& devId, uint32_t bufMs) {
                settings_.outputBackend = backend;
                settings_.outputDevice = devId;
                settings_.bufferMs = bufMs;
                engine_.setOutputBackend(backend.toStdString(), devId.toStdString(), bufMs);
                if (devId != lastActiveDeviceId_) {
                    lastActiveDeviceId_ = devId;
                    applyPerDevicePreset(devId);
                }
            });
    connect(settingsWidget_, &OutputSettingsWidget::devicePresetBindingChanged, this,
            [this](const QString& devId, const QString& presetName) {
                if (presetName.isEmpty()) settings_.devicePresetMap.remove(devId);
                else settings_.devicePresetMap.insert(devId, presetName);
            });
    connect(settingsWidget_, &OutputSettingsWidget::crossfadeChanged, this, [this](double sec) {
        settings_.dsp.crossfadeSec = sec;
        engine_.setDspConfig(settings_.dsp);
    });
    connect(settingsWidget_, &OutputSettingsWidget::skipSilenceChanged, this, [this](const SkipSilenceConfig& cfg) {
        settings_.dsp.skipSilence = cfg;
        engine_.setDspConfig(settings_.dsp);
    });
    connect(settingsWidget_, &OutputSettingsWidget::themeModeChanged, this, &MainWindow::applyTheme);
    connect(settingsWidget_, &OutputSettingsWidget::addFolderRequested, this, [this](const QString& dir) { startFolderScan(dir); });
    connect(settingsWidget_, &OutputSettingsWidget::rescanLibraryRequested, this, [this]() { refreshLibraryAsync(false); });
    connect(settingsWidget_, &OutputSettingsWidget::scanLoudnessRequested, this, [this]() { startLoudnessScan(); });
    connect(settingsWidget_, &OutputSettingsWidget::scanAlbumLoudnessRequested, this, [this]() { startAlbumLoudnessScan(); });

    connect(queuePanel_, &QueuePanelWidget::queueItemActivated, this, [this](int idx) { playQueueIndex(idx); });
    connect(queuePanel_, &QueuePanelWidget::moveItemUp, this, [this](int idx) {
        if (idx > 0 && idx < static_cast<int>(queue_.size())) {
            std::swap(queue_[idx], queue_[idx - 1]);
            if (currentQueueIndex_ == idx) currentQueueIndex_ = idx - 1;
            else if (currentQueueIndex_ == idx - 1) currentQueueIndex_ = idx;
            queuePanel_->setQueue(queue_, currentQueueIndex_);
            nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
        }
    });
    connect(queuePanel_, &QueuePanelWidget::moveItemDown, this, [this](int idx) {
        if (idx >= 0 && idx + 1 < static_cast<int>(queue_.size())) {
            std::swap(queue_[idx], queue_[idx + 1]);
            if (currentQueueIndex_ == idx) currentQueueIndex_ = idx + 1;
            else if (currentQueueIndex_ == idx + 1) currentQueueIndex_ = idx;
            queuePanel_->setQueue(queue_, currentQueueIndex_);
            nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
        }
    });
    connect(queuePanel_, &QueuePanelWidget::removeItem, this, [this](int idx) {
        if (idx >= 0 && idx < static_cast<int>(queue_.size())) {
            queue_.erase(queue_.begin() + idx);
            if (currentQueueIndex_ == idx) currentQueueIndex_ = -1;
            else if (currentQueueIndex_ > idx) --currentQueueIndex_;
            queuePanel_->setQueue(queue_, currentQueueIndex_);
            nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
        }
    });
    connect(queuePanel_, &QueuePanelWidget::clearQueueRequested, this, [this]() {
        queue_.clear();
        currentQueueIndex_ = -1;
        queuePanel_->setQueue(queue_, -1);
        nowPlayingWidget_->setUpNext(queue_, -1);
    });
    connect(queuePanel_, &QueuePanelWidget::saveAsPlaylistRequested, this, [this]() {
        if (queue_.empty()) return;
        bool ok = false;
        const QString name = QInputDialog::getText(this, "Save Queue as Playlist", "Name:", QLineEdit::Normal, "", &ok);
        if (!ok || name.trimmed().isEmpty()) return;
        const int64_t plId = db_.createPlaylist(name.trimmed().toStdString());
        for (const auto& t : queue_) if (t.id > 0) db_.addToPlaylist(plId, t.id);
        libraryWidget_->refreshAll();
    });
    connect(queuePanel_, &QueuePanelWidget::clipResetRequested, this, [this]() { engine_.resetClipIndicators(); });

    // === Wire TransportBarWidget (with Bit-Perfect Hardware USB DAC Volume routing) ===
    connect(transportBar_, &TransportBarWidget::playPauseClicked, this, &MainWindow::playPauseOrResume);
    connect(transportBar_, &TransportBarWidget::prevClicked, this, [this]() { playQueueIndex(computePrevIndex()); });
    connect(transportBar_, &TransportBarWidget::nextClicked, this, [this]() { playQueueIndex(computeNextIndex()); });
    connect(transportBar_, &TransportBarWidget::shuffleToggled, this, [this](bool on) { settings_.shuffle = on; });
    connect(transportBar_, &TransportBarWidget::repeatClicked, this, [this]() {
        settings_.repeatMode = (settings_.repeatMode + 1) % 3;
        transportBar_->setRepeatMode(settings_.repeatMode);
    });
    connect(transportBar_, &TransportBarWidget::abLoopClicked, this, &MainWindow::cycleAbLoop);
    connect(transportBar_, &TransportBarWidget::seekRequested, this, [this](double sec) { emitSeekWithMpris(sec); });
    connect(transportBar_, &TransportBarWidget::volumeDbChanged, this, [this](double db) {
        settings_.dsp.volumeDb = db;
        if (engine_.isHardwareVolumeActive()) {
            engine_.setHardwareVolume(db, settings_.dsp.mute);
        } else {
            engine_.setDspConfig(settings_.dsp);
        }
    });
    connect(transportBar_, &TransportBarWidget::muteToggled, this, [this](bool muted) {
        settings_.dsp.mute = muted;
        if (engine_.isHardwareVolumeActive()) {
            engine_.setHardwareVolume(settings_.dsp.volumeDb, muted);
        } else {
            engine_.setDspConfig(settings_.dsp);
        }
        transportBar_->setVolumeDb(settings_.dsp.volumeDb, muted);
    });
    connect(transportBar_, &TransportBarWidget::signalPathClicked, this, [this]() {
        if (signalPathDlg_) {
            signalPathDlg_->updateSnapshot(engine_.signalPathSnapshot());
            signalPathDlg_->raise();
            signalPathDlg_->activateWindow();
            return;
        }
        auto* dlg = new SignalPathDialog(
            engine_.signalPathSnapshot(),
            [this]() { return engine_.signalPathSnapshot(); },
            this);
        dlg->setAttribute(Qt::WA_DeleteOnClose, true);
        signalPathDlg_ = dlg;
        dlg->show();
    });
    connect(transportBar_, &TransportBarWidget::queueToggleClicked, this, &MainWindow::toggleDrawer);
    connect(transportBar_, &TransportBarWidget::coverClicked, this, [this]() {
        if (activeNav_ == 0) toggleFocusLyrics();
        else setActiveNav(0);
    });
}

void MainWindow::wireOnlineMetadata() {
    connect(onlineService_, &OnlineMetadataService::statusMessage, this, [this](const QString& msg) {
        nowPlayingWidget_->setFetchStatus(msg);
        if (titleBar_) titleBar_->setContextTitle(msg);
    });

    connect(onlineService_, &OnlineMetadataService::fetchFailed, this,
            [this](const TrackRecord&, const QString& kind, const QString& reason) {
                const QString msg = QString("%1 fetch failed: %2").arg(kind, reason);
                nowPlayingWidget_->setFetchStatus(msg);
                if (titleBar_) {
                    titleBar_->setContextTitle(msg);
                    QTimer::singleShot(4000, this, [this]() {
                        if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
                    });
                }
            });

    connect(onlineService_, &OnlineMetadataService::lyricsFetched, this,
            [this](const TrackRecord& track, const QString& text, bool synced, const QString& source) {
                const QFileInfo fi(QString::fromStdString(track.path));
                const QString sidecar = fi.dir().filePath(fi.completeBaseName() + (synced ? ".lrc" : ".txt"));
                QSaveFile sf(sidecar);
                if (sf.open(QIODevice::WriteOnly | QIODevice::Text)) {
                    sf.write(text.toUtf8());
                    sf.commit();
                    nowPlayingWidget_->setFetchStatus(QString("Saved %1 lyrics (%2) → %3")
                        .arg(synced ? "synced" : "plain", source, QFileInfo(sidecar).fileName()));
                    if (track.effectiveKey() == currentTrack_.effectiveKey()) {
                        const auto doc = LyricsParser::loadForTrack(track.path);
                        const QString tTitle = QString::fromStdString(track.displayTitle());
                        nowPlayingWidget_->setLyrics(doc, tTitle);
                        queuePanel_->setLyrics(doc, tTitle);
                        if (focusLyricsWidget_) focusLyricsWidget_->setLyrics(doc, tTitle);
                    }
                } else {
                    nowPlayingWidget_->setFetchStatus("Could not write lyrics file: " + sf.errorString());
                }
                if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
            });

    connect(onlineService_, &OnlineMetadataService::artworkFetched, this,
            [this](const TrackRecord& track, const QByteArray& imageBytes, const QString& mimeType, const QString& source) {
                QPixmap pm;
                if (!pm.loadFromData(imageBytes)) {
                    nowPlayingWidget_->setFetchStatus("Downloaded artwork could not be decoded.");
                    return;
                }
                QDialog dlg(this);
                dlg.setWindowTitle("Save Online Artwork");
                dlg.setMinimumWidth(360);
                auto* lay = new QVBoxLayout(&dlg);
                lay->setContentsMargins(20, 18, 20, 18);
                lay->setSpacing(12);
                auto* info = new QLabel(QString("%1 — %2\nSource: %3  ·  %4 × %5 px")
                    .arg(QString::fromStdString(track.displayTitle()),
                         QString::fromStdString(track.displayArtist()),
                         source).arg(pm.width()).arg(pm.height()));
                info->setWordWrap(true);
                info->setObjectName("subtle");
                lay->addWidget(info);

                auto* imgLbl = new QLabel();
                imgLbl->setAlignment(Qt::AlignCenter);
                imgLbl->setPixmap(pm.scaled(260, 260, Qt::KeepAspectRatio, Qt::SmoothTransformation));
                lay->addWidget(imgLbl, 1);

                auto* btnRow = new QHBoxLayout();
                btnRow->addStretch();
                auto* cancelBtn = new QPushButton("Cancel");
                auto* saveBtn = new QPushButton("Embed Artwork");
                saveBtn->setObjectName("primaryBtn");
                saveBtn->setDefault(true);
                connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
                connect(saveBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
                btnRow->addWidget(cancelBtn);
                btnRow->addWidget(saveBtn);
                lay->addLayout(btnRow);

                if (dlg.exec() == QDialog::Accepted) {
                    std::vector<uint8_t> bytes(imageBytes.begin(), imageBytes.end());
                    std::string err;
                    if (MetadataReader::writeArtwork(track.path, bytes, mimeType.toStdString(), &err)) {
                        libraryWidget_->invalidateAlbumArtCache(track.path);
                        libraryWidget_->refreshAll();
                        if (track.effectiveKey() == currentTrack_.effectiveKey()) {
                            nowPlayingWidget_->setArtwork(pm);
                            queuePanel_->setNowPlaying(currentTrack_, pm);
                            transportBar_->setTrackInfo(currentTrack_, pm);
                        }
                        nowPlayingWidget_->setFetchStatus("Embedded artwork from " + source);
                    } else {
                        nowPlayingWidget_->setFetchStatus("Failed to embed artwork: " + QString::fromStdString(err));
                    }
                }
                if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
            });

    connect(onlineService_, &OnlineMetadataService::metadataCandidatesFetched, this,
            [this](const TrackRecord& track, const std::vector<MetadataCandidate>& candidates) {
                if (candidates.empty()) {
                    nowPlayingWidget_->setFetchStatus("No online metadata matches found.");
                    return;
                }
                QDialog dlg(this);
                dlg.setWindowTitle("Apply Online Metadata");
                dlg.setMinimumWidth(560);
                auto* lay = new QVBoxLayout(&dlg);
                lay->setContentsMargins(20, 18, 20, 18);
                lay->setSpacing(12);

                auto* combo = new QComboBox();
                for (const auto& c : candidates) {
                    combo->addItem(QString("%1 — %2 (%3, %4) [%5%]")
                        .arg(c.title, c.artist, c.album,
                             c.year > 0 ? QString::number(c.year) : "—")
                        .arg(c.score));
                }
                lay->addWidget(combo);

                auto* table = new QTableWidget(7, 3);
                table->setHorizontalHeaderLabels({"Field", "Current", "Online"});
                table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
                table->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
                table->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
                table->verticalHeader()->hide();
                table->setEditTriggers(QAbstractItemView::NoEditTriggers);
                lay->addWidget(table, 1);

                auto populate = [table, &track, &candidates](int idx) {
                    if (idx < 0 || idx >= static_cast<int>(candidates.size())) return;
                    const auto& c = candidates[idx];
                    const struct { const char* k; QString cur; QString nw; } rows[7] = {
                        {"Title", QString::fromStdString(track.title), c.title},
                        {"Artist", QString::fromStdString(track.artist), c.artist},
                        {"Album Artist", QString::fromStdString(track.albumArtist), c.albumArtist},
                        {"Album", QString::fromStdString(track.album), c.album},
                        {"Genre", QString::fromStdString(track.genre), c.genre},
                        {"Year", track.year > 0 ? QString::number(track.year) : "—",
                                 c.year > 0 ? QString::number(c.year) : "—"},
                        {"Track #", track.trackNumber > 0 ? QString::number(track.trackNumber) : "—",
                                    c.trackNumber > 0 ? QString::number(c.trackNumber) : "—"},
                    };
                    for (int r = 0; r < 7; ++r) {
                        table->setItem(r, 0, new QTableWidgetItem(rows[r].k));
                        table->setItem(r, 1, new QTableWidgetItem(rows[r].cur));
                        auto* ni = new QTableWidgetItem(rows[r].nw);
                        if (!rows[r].nw.isEmpty() && rows[r].nw != rows[r].cur) {
                            QFont f = ni->font(); f.setBold(true); ni->setFont(f);
                        }
                        table->setItem(r, 2, ni);
                    }
                };
                populate(0);
                connect(combo, qOverload<int>(&QComboBox::currentIndexChanged), &dlg, populate);

                auto* btnRow = new QHBoxLayout();
                btnRow->addStretch();
                auto* cancelBtn = new QPushButton("Cancel");
                auto* applyBtn = new QPushButton("Apply && Write Tags");
                applyBtn->setObjectName("primaryBtn");
                applyBtn->setDefault(true);
                connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
                connect(applyBtn, &QPushButton::clicked, &dlg, &QDialog::accept);
                btnRow->addWidget(cancelBtn);
                btnRow->addWidget(applyBtn);
                lay->addLayout(btnRow);

                if (dlg.exec() == QDialog::Accepted) {
                    const auto& c = candidates[std::clamp(combo->currentIndex(), 0, static_cast<int>(candidates.size()) - 1)];
                    TrackRecord updated = track;
                    if (!c.title.isEmpty()) updated.title = c.title.toStdString();
                    if (!c.artist.isEmpty()) updated.artist = c.artist.toStdString();
                    if (!c.albumArtist.isEmpty()) updated.albumArtist = c.albumArtist.toStdString();
                    if (!c.album.isEmpty()) updated.album = c.album.toStdString();
                    if (!c.genre.isEmpty()) updated.genre = c.genre.toStdString();
                    if (c.year > 0) updated.year = c.year;
                    if (c.trackNumber > 0) updated.trackNumber = c.trackNumber;

                    std::string err;
                    if (!updated.isCueTrack) MetadataReader::writeTags(updated, "", false, &err);
                    db_.updateTrackMetadata(updated);
                    libraryWidget_->refreshAll();
                    if (currentTrack_.effectiveKey() == updated.effectiveKey()) {
                        currentTrack_ = updated;
                        updateNowPlayingUi(updated);
                    }
                    nowPlayingWidget_->setFetchStatus("Metadata updated from " + c.source);
                }
                if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
            });
}

void MainWindow::deleteTracksFromLibraryAndDisk(const std::vector<TrackRecord>& tracks) {
    if (tracks.empty()) return;
    int cueCount = 0;
    for (const auto& t : tracks) if (t.isCueTrack) ++cueCount;
    const bool allCue = (cueCount == static_cast<int>(tracks.size()));

    QDialog dlg(this);
    dlg.setWindowTitle(tracks.size() == 1 ? "Delete Track" : QString("Delete %1 Tracks").arg(tracks.size()));
    dlg.setMinimumWidth(420);
    auto* lay = new QVBoxLayout(&dlg);
    lay->setContentsMargins(20, 18, 20, 18);
    lay->setSpacing(12);

    QString summary = (tracks.size() == 1)
        ? QString("<b>%1</b><br/>%2").arg(QString::fromStdString(tracks[0].displayTitle()),
                                          QString::fromStdString(tracks[0].path))
        : QString("Remove <b>%1</b> selected tracks from Harmonious?").arg(tracks.size());
    if (cueCount > 0) {
        summary += QString("<br/><br/><i>Note: %1 virtual .cue track(s) share an album image file and will only be removed from the library index.</i>")
            .arg(cueCount);
    }
    auto* lbl = new QLabel(summary);
    lbl->setWordWrap(true);
    lay->addWidget(lbl);

    int choice = 0; // 0=cancel, 1=library only, 2=move to trash
    auto* row = new QHBoxLayout();
    row->addStretch();
    auto* cancelBtn = new QPushButton("Cancel");
    auto* libBtn = new QPushButton("Remove from Library");
    auto* trashBtn = new QPushButton("Move to Trash");
    trashBtn->setEnabled(!allCue);
    trashBtn->setObjectName("primaryBtn");
    connect(cancelBtn, &QPushButton::clicked, &dlg, &QDialog::reject);
    connect(libBtn, &QPushButton::clicked, &dlg, [&]() { choice = 1; dlg.accept(); });
    connect(trashBtn, &QPushButton::clicked, &dlg, [&]() { choice = 2; dlg.accept(); });
    row->addWidget(cancelBtn);
    row->addWidget(libBtn);
    row->addWidget(trashBtn);
    lay->addLayout(row);

    if (dlg.exec() != QDialog::Accepted || choice == 0) return;

    bool stoppedCurrent = false;
    for (const auto& t : tracks) {
        const bool isCurrent = (currentTrack_.effectiveKey() == t.effectiveKey())
                            || (choice == 2 && !t.isCueTrack && currentTrack_.path == t.path);
        if (isCurrent && !stoppedCurrent) {
            engine_.stop();
            stoppedCurrent = true;
        }
        if (choice == 2 && !t.isCueTrack) {
            const QString qp = QString::fromStdString(t.path);
            if (QFileInfo::exists(qp)) {
                QFile::moveToTrash(qp);
            }
            db_.deleteTracksByPath(t.path);
            libraryWidget_->invalidateAlbumArtCache(t.path);
        } else {
            db_.deleteTrack(t.effectiveKey());
        }
        queue_.erase(std::remove_if(queue_.begin(), queue_.end(), [&](const TrackRecord& q) {
            return q.effectiveKey() == t.effectiveKey() || (choice == 2 && !t.isCueTrack && q.path == t.path);
        }), queue_.end());
    }

    if (stoppedCurrent) {
        currentTrack_ = TrackRecord{};
        currentQueueIndex_ = -1;
        lastDisplayedKey_.clear();
        nowPlayingWidget_->setTrack(TrackRecord{}, QPixmap());
        transportBar_->setTrackInfo(TrackRecord{}, QPixmap());
        transportBar_->clearWaveform();
        queuePanel_->setNowPlaying(TrackRecord{}, QPixmap());
    } else if (!queue_.empty() && currentQueueIndex_ >= 0) {
        currentQueueIndex_ = -1;
        for (int i = 0; i < static_cast<int>(queue_.size()); ++i) {
            if (queue_[i].effectiveKey() == currentTrack_.effectiveKey()) {
                currentQueueIndex_ = i;
                break;
            }
        }
    }
    queuePanel_->setQueue(queue_, currentQueueIndex_);
    nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
    libraryWidget_->refreshAll();
    calibrationWidget_->refreshLibraryTracks();
}

Qt::Edges MainWindow::resizeEdgesForGlobalPos(const QPoint& globalPos) const {
    if (isMaximized() || isFullScreen() || miniMode_) return Qt::Edges();
    const QRect g = frameGeometry();
    constexpr int edge = 6;
    constexpr int corner = 14;
    const int dl = globalPos.x() - g.left();
    const int dr = g.right() - globalPos.x();
    const int dt = globalPos.y() - g.top();
    const int db = g.bottom() - globalPos.y();
    Qt::Edges edges;
    if (dl <= corner && dt <= corner) return Qt::LeftEdge | Qt::TopEdge;
    if (dr <= corner && dt <= corner) return Qt::RightEdge | Qt::TopEdge;
    if (dl <= corner && db <= corner) return Qt::LeftEdge | Qt::BottomEdge;
    if (dr <= corner && db <= corner) return Qt::RightEdge | Qt::BottomEdge;
    if (dl <= edge) edges |= Qt::LeftEdge;
    if (dr <= edge) edges |= Qt::RightEdge;
    if (dt <= edge) edges |= Qt::TopEdge;
    if (db <= edge) edges |= Qt::BottomEdge;
    return edges;
}

bool MainWindow::eventFilter(QObject* watched, QEvent* event) {
    if (!isMaximized() && !miniMode_) {
        if (event->type() == QEvent::MouseMove) {
            auto* w = qobject_cast<QWidget*>(watched);
            if (w && w->window() == this) {
                auto* me = static_cast<QMouseEvent*>(event);
                const Qt::Edges edges = resizeEdgesForGlobalPos(me->globalPosition().toPoint());
                if (edges == (Qt::LeftEdge | Qt::TopEdge) || edges == (Qt::RightEdge | Qt::BottomEdge))
                    setCursor(Qt::SizeFDiagCursor);
                else if (edges == (Qt::RightEdge | Qt::TopEdge) || edges == (Qt::LeftEdge | Qt::BottomEdge))
                    setCursor(Qt::SizeBDiagCursor);
                else if (edges & (Qt::LeftEdge | Qt::RightEdge))
                    setCursor(Qt::SizeHorCursor);
                else if (edges & (Qt::TopEdge | Qt::BottomEdge))
                    setCursor(Qt::SizeVerCursor);
                else if (cursor().shape() != Qt::ArrowCursor)
                    unsetCursor();
            }
        } else if (event->type() == QEvent::MouseButtonPress) {
            auto* w = qobject_cast<QWidget*>(watched);
            if (w && w->window() == this) {
                auto* me = static_cast<QMouseEvent*>(event);
                if (me->button() == Qt::LeftButton) {
                    const Qt::Edges edges = resizeEdgesForGlobalPos(me->globalPosition().toPoint());
                    if (edges != Qt::Edges() && windowHandle()) {
                        windowHandle()->startSystemResize(edges);
                        return true;
                    }
                }
            }
        }
    }
    return QMainWindow::eventFilter(watched, event);
}

void MainWindow::paintEvent(QPaintEvent* event) {
    QMainWindow::paintEvent(event);
    if (!isMaximized() && !isFullScreen()) {
        QPainter p(this);
        p.setPen(QPen(themePalette().hairlineStrong, 1.0));
        p.setBrush(Qt::NoBrush);
        p.drawRect(rect().adjusted(0, 0, -1, -1));
    }
}

void MainWindow::showEvent(QShowEvent* event) {
    QMainWindow::showEvent(event);
    ensureUiTimerRunning();
}

void MainWindow::hideEvent(QHideEvent* event) {
    if (uiTimer_ && uiTimer_->isActive()) uiTimer_->stop();
    QMainWindow::hideEvent(event);
}

void MainWindow::changeEvent(QEvent* event) {
    QMainWindow::changeEvent(event);
    if (event->type() == QEvent::WindowStateChange) {
        if (titleBar_) titleBar_->updateMaximizeIcon(isMaximized());
        if (isMinimized() && uiTimer_) uiTimer_->stop();
        else if (!isMinimized()) ensureUiTimerRunning();
    }
}

void MainWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (navIndicator_ && sidebar_) navIndicator_->resize(3, sidebar_->height());
    if (focusLyricsOverlay_ && centerWrap_) focusLyricsOverlay_->setGeometry(centerWrap_->rect());
    // Auto-collapse right inspector below 1020 px so half-1080p (960 px) tiling fits cleanly
    if (!miniMode_ && queuePanel_ && rightDivider_) {
        if (width() < 1020 && drawerOpen_ && !autoCollapsedDrawer_) {
            autoCollapsedDrawer_ = true;
            queuePanel_->hide();
            rightDivider_->hide();
        } else if (width() >= 1020 && autoCollapsedDrawer_) {
            autoCollapsedDrawer_ = false;
            if (drawerOpen_) {
                queuePanel_->setFixedWidth(304);
                queuePanel_->show();
                rightDivider_->show();
            }
        }
    }
}

void MainWindow::ensureUiTimerRunning() {
    idleTicks_ = 0;
    if (uiTimer_ && !uiTimer_->isActive() && isVisible() && !isMinimized()) {
        uiTimer_->start();
    }
}

void MainWindow::playPauseOrResume() {
    if (engine_.stateSnapshot().state == PlaybackState::Stopped && !queue_.empty()) {
        playQueueIndex(currentQueueIndex_ >= 0 ? currentQueueIndex_ : 0, settings_.lastPositionSec);
        settings_.lastPositionSec = 0.0;
    } else {
        engine_.togglePlayPause();
    }
    ensureUiTimerRunning();
}

void MainWindow::applyPerDevicePreset(const QString& deviceId) {
    const QString presetName = settings_.devicePresetMap.value(deviceId);
    if (presetName.isEmpty()) return;
    for (const auto& pr : db_.loadDspPresets()) {
        if (QString::fromStdString(pr.name) == presetName) {
            DspConfig cfg;
            if (SettingsStore::dspFromJsonString(QString::fromStdString(pr.json), cfg)) {
                cfg.volumeDb = settings_.dsp.volumeDb;
                cfg.mute = settings_.dsp.mute;
                settings_.dsp = cfg;
                engine_.setDspConfig(cfg);
                if (dspWidget_) dspWidget_->setDspConfig(cfg, currentTrack_.sampleRate > 0 ? currentTrack_.sampleRate : 48000);
                if (titleBar_) {
                    titleBar_->setContextTitle("Auto-switched DSP preset: " + presetName);
                    QTimer::singleShot(3200, this, [this]() {
                        if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
                    });
                }
            }
            break;
        }
    }
}

void MainWindow::buildMiniPlayerUi() {
    miniWidget_ = new QWidget();
    miniWidget_->setObjectName("transportPane");
    auto* lay = new QHBoxLayout(miniWidget_);
    lay->setContentsMargins(12, 10, 12, 10);
    lay->setSpacing(10);

    miniArtLabel_ = new QLabel();
    miniArtLabel_->setFixedSize(56, 56);
    miniArtLabel_->setScaledContents(true);
    lay->addWidget(miniArtLabel_);

    auto* col = new QVBoxLayout();
    col->setSpacing(3);
    miniTitleLabel_ = new QLabel("Nothing playing");
    miniTitleLabel_->setFont(makeUiFont(12, QFont::DemiBold));
    miniArtistLabel_ = new QLabel("Harmonious");
    miniArtistLabel_->setObjectName("subtle");
    miniSeekSlider_ = new QSlider(Qt::Horizontal);
    miniSeekSlider_->setRange(0, 1000);
    connect(miniSeekSlider_, &QSlider::sliderPressed, this, [this]() { miniSeeking_ = true; });
    connect(miniSeekSlider_, &QSlider::sliderReleased, this, [this]() {
        miniSeeking_ = false;
        const double dur = engine_.stateSnapshot().durationSec > 0.0
            ? engine_.stateSnapshot().durationSec : currentTrack_.durationSec;
        if (dur > 0.1) engine_.seek(dur * (miniSeekSlider_->value() / 1000.0));
    });
    col->addWidget(miniTitleLabel_);
    col->addWidget(miniArtistLabel_);
    col->addWidget(miniSeekSlider_);
    lay->addLayout(col, 1);

    auto* prevBtn = new IconButton(IconId::Prev);
    prevBtn->setFixedSize(26, 26);
    connect(prevBtn, &IconButton::clicked, this, [this]() { playQueueIndex(computePrevIndex()); });
    miniPlayBtn_ = new IconButton(IconId::Play);
    miniPlayBtn_->setFixedSize(30, 30);
    connect(miniPlayBtn_, &IconButton::clicked, this, &MainWindow::playPauseOrResume);
    auto* nextBtn = new IconButton(IconId::Next);
    nextBtn->setFixedSize(26, 26);
    connect(nextBtn, &IconButton::clicked, this, [this]() { playQueueIndex(computeNextIndex()); });
    auto* expBtn = new IconButton(IconId::Expand);
    expBtn->setFixedSize(26, 26);
    expBtn->setToolTip("Expand Full Window (Ctrl+M)");
    connect(expBtn, &IconButton::clicked, this, &MainWindow::toggleMiniPlayer);
    lay->addWidget(prevBtn);
    lay->addWidget(miniPlayBtn_);
    lay->addWidget(nextBtn);
    lay->addWidget(expBtn);

    if (auto* outer = qobject_cast<QVBoxLayout*>(centralWidget()->layout())) {
        outer->addWidget(miniWidget_);
    }
    miniWidget_->hide();
}

void MainWindow::toggleMiniPlayer() {
    miniMode_ = !miniMode_;
    if (miniMode_) {
        preMiniGeometry_ = saveGeometry();
        fullBodyWidget_->hide();
        botDivWidget_->hide();
        transportBar_->hide();
        miniWidget_->show();
        setMinimumSize(360, 112);
        resize(380, 116);
        setMaximumHeight(132);
        setWindowFlag(Qt::WindowStaysOnTopHint, true);
        show();
    } else {
        setWindowFlag(Qt::WindowStaysOnTopHint, false);
        setMaximumHeight(QWIDGETSIZE_MAX);
        setMinimumSize(760, 540);
        miniWidget_->hide();
        fullBodyWidget_->show();
        botDivWidget_->show();
        transportBar_->show();
        if (!preMiniGeometry_.isEmpty()) restoreGeometry(preMiniGeometry_);
        show();
    }
}

void MainWindow::setupTrayIcon() {
    if (!QSystemTrayIcon::isSystemTrayAvailable()) return;
    trayIcon_ = new QSystemTrayIcon(qApp->windowIcon(), this);
    trayIcon_->setToolTip("Harmonious");
    auto* menu = new QMenu(this);
    auto* showAct = menu->addAction("Show Harmonious");
    connect(showAct, &QAction::triggered, this, [this]() {
        showNormal(); raise(); activateWindow();
    });
    auto* ppAct = menu->addAction("Play / Pause");
    connect(ppAct, &QAction::triggered, this, &MainWindow::playPauseOrResume);
    auto* nextAct = menu->addAction("Next Track");
    connect(nextAct, &QAction::triggered, this, [this]() { playQueueIndex(computeNextIndex()); });
    menu->addSeparator();
    auto* quitAct = menu->addAction("Quit");
    connect(quitAct, &QAction::triggered, this, [this]() {
        forceQuit_ = true;
        close();
    });
    trayIcon_->setContextMenu(menu);
    connect(trayIcon_, &QSystemTrayIcon::activated, this, [this](QSystemTrayIcon::ActivationReason r) {
        if (r == QSystemTrayIcon::Trigger || r == QSystemTrayIcon::DoubleClick) {
            if (isVisible() && !isMinimized()) hide();
            else { showNormal(); raise(); activateWindow(); }
        }
    });
    if (settings_.closeToTray) trayIcon_->show();
}

void MainWindow::toggleDrawer() {
    drawerOpen_ = !drawerOpen_;
    transportBar_->setDrawerOpen(drawerOpen_);
    const double target = drawerOpen_ ? 304.0 : 0.0;
    drawerWidth_.setTarget(target);
    if (drawerOpen_) {
        queuePanel_->show();
        rightDivider_->show();
    }
    if (MotionClock::instantMode()) {
        drawerWidth_.snap(target);
        const int w = static_cast<int>(target);
        queuePanel_->setFixedWidth(w);
        queuePanel_->setVisible(w > 2);
        rightDivider_->setVisible(w > 2);
        return;
    }
    if (drawerAnimSub_ != 0) return;
    drawerAnimSub_ = MotionClock::instance().subscribe(this, [this](double dt) {
        const bool alive = drawerWidth_.step(dt);
        const int w = std::clamp(static_cast<int>(std::round(drawerWidth_.value())), 0, 320);
        queuePanel_->setFixedWidth(w);
        if (!alive) {
            if (w <= 2) {
                queuePanel_->hide();
                rightDivider_->hide();
            }
            drawerAnimSub_ = 0;
        }
        return alive;
    });
}

void MainWindow::toggleFocusLyrics() {
    if (!focusLyricsOverlay_ || !centerWrap_) return;
    const bool show = !focusLyricsOverlay_->isVisible();
    focusLyricsOverlay_->setGeometry(centerWrap_->rect());
    focusLyricsOverlay_->setVisible(show);
    if (show) focusLyricsOverlay_->raise();
}

void MainWindow::cycleAbLoop() {
    const double pos = engine_.stateSnapshot().positionSec;
    if (abStage_ == 0) {
        abA_ = pos; abB_ = 0.0; abStage_ = 1;
        transportBar_->setAbLoopState(1, abA_, 0.0);
    } else if (abStage_ == 1) {
        if (pos > abA_ + 0.1) {
            abB_ = pos; abStage_ = 2;
            engine_.setAbLoop(abA_, abB_);
            transportBar_->setAbLoopState(2, abA_, abB_);
        } else {
            abStage_ = 0;
            engine_.clearAbLoop();
            transportBar_->setAbLoopState(0, 0, 0);
        }
    } else {
        abStage_ = 0;
        engine_.clearAbLoop();
        transportBar_->setAbLoopState(0, 0, 0);
    }
}

void MainWindow::openSleepTimerMenu() {
    QMenu menu(this);
    auto* offAct = menu.addAction("Off");
    auto* m15 = menu.addAction("15 Minutes");
    auto* m30 = menu.addAction("30 Minutes");
    auto* m45 = menu.addAction("45 Minutes");
    auto* m60 = menu.addAction("60 Minutes");
    auto* eot = menu.addAction("End of Current Track");
    QAction* c = menu.exec(sleepBtn_->mapToGlobal(QPoint(0, -140)));
    if (!c) return;
    sleepEndOfTrack_ = false;
    if (c == offAct) {
        sleepRemainSec_ = 0;
        sleepBtn_->setChecked(false);
        sleepBtn_->setToolTip("Sleep Timer");
    } else if (c == m15) {
        sleepRemainSec_ = 15 * 60; preSleepVolDb_ = settings_.dsp.volumeDb;
    } else if (c == m30) {
        sleepRemainSec_ = 30 * 60; preSleepVolDb_ = settings_.dsp.volumeDb;
    } else if (c == m45) {
        sleepRemainSec_ = 45 * 60; preSleepVolDb_ = settings_.dsp.volumeDb;
    } else if (c == m60) {
        sleepRemainSec_ = 60 * 60; preSleepVolDb_ = settings_.dsp.volumeDb;
    } else if (c == eot) {
        sleepRemainSec_ = 0; sleepEndOfTrack_ = true;
        sleepBtn_->setToolTip("Sleep Timer: End of track");
    }
    if (sleepRemainSec_ > 0 || sleepEndOfTrack_) {
        sleepBtn_->setActiveColor(themePalette().accent);
        sleepBtn_->setChecked(true);
    }
}

void MainWindow::tickSleepTimer() {
    if (sleepRemainSec_ <= 0) return;
    --sleepRemainSec_;
    sleepBtn_->setToolTip(QString("Sleep Timer: %1").arg(formatTimeSec(sleepRemainSec_)));
    if (sleepRemainSec_ <= 10 && sleepRemainSec_ > 0 && !settings_.dsp.bitPerfectMode) {
        DspConfig tmp = settings_.dsp;
        const double t = static_cast<double>(sleepRemainSec_) / 10.0;
        tmp.volumeDb = preSleepVolDb_ - (1.0 - t) * 40.0;
        engine_.setDspConfig(tmp);
    }
    if (sleepRemainSec_ == 0) {
        engine_.pause();
        settings_.dsp.volumeDb = preSleepVolDb_;
        engine_.setDspConfig(settings_.dsp);
        sleepBtn_->setChecked(false);
        sleepBtn_->setToolTip("Sleep Timer");
    }
}

void MainWindow::setupShortcuts() {
    connect(new QShortcut(QKeySequence(Qt::Key_Space), this), &QShortcut::activated,
            this, &MainWindow::playPauseOrResume);
    connect(new QShortcut(QKeySequence("Shift+Space"), this), &QShortcut::activated,
            this, [this]() { engine_.stop(); });
    connect(new QShortcut(QKeySequence("Ctrl+M"), this), &QShortcut::activated,
            this, &MainWindow::toggleMiniPlayer);
    connect(new QShortcut(QKeySequence("Ctrl+Right"), this), &QShortcut::activated,
            this, [this]() { playQueueIndex(computeNextIndex()); });
    connect(new QShortcut(QKeySequence("Ctrl+Left"), this), &QShortcut::activated,
            this, [this]() { playQueueIndex(computePrevIndex()); });
    connect(new QShortcut(QKeySequence::Find, this), &QShortcut::activated, this, [this]() {
        setActiveNav(1);
        libraryWidget_->focusSearch();
    });
    connect(new QShortcut(QKeySequence(Qt::Key_F5), this), &QShortcut::activated,
            this, [this]() { refreshLibraryAsync(false); });
    connect(new QShortcut(QKeySequence("Ctrl+R"), this), &QShortcut::activated,
            this, [this]() { refreshLibraryAsync(false); });
    connect(new QShortcut(QKeySequence("Ctrl+E"), this), &QShortcut::activated,
            this, [this]() { setActiveNav(5); });
    connect(new QShortcut(QKeySequence("Ctrl+Z"), this), &QShortcut::activated, this, [this]() {
        if (mainStack_->currentWidget() == dspWidget_) dspWidget_->undoEq();
    });
    connect(new QShortcut(QKeySequence("Ctrl+Shift+Z"), this), &QShortcut::activated, this, [this]() {
        if (mainStack_->currentWidget() == dspWidget_) dspWidget_->redoEq();
    });
    connect(new QShortcut(QKeySequence("Ctrl+B"), this), &QShortcut::activated, this, [this]() {
        const bool nextBp = !settings_.dsp.bitPerfectMode;
        if (nextBp && !engine_.isHardwareVolumeActive()
            && settings_.outputBackend == "ALSA" && settings_.outputDevice.startsWith("hw:")) {
            const auto btn = QMessageBox::warning(
                this, "Enable Bit-Perfect Mode?",
                "The active direct ALSA DAC has no detected hardware mixer control. "
                "Bit-Perfect bypasses digital volume attenuation and outputs at 0 dBFS.\n\n"
                "Make sure your amplifier or headphone knob is turned down before continuing.",
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            if (btn != QMessageBox::Yes) return;
        }
        settings_.dsp.bitPerfectMode = nextBp;
        engine_.setDspConfig(settings_.dsp);
        dspWidget_->setBitPerfectChecked(settings_.dsp.bitPerfectMode);
    });
    connect(new QShortcut(QKeySequence("Ctrl+I"), this), &QShortcut::activated,
            this, &MainWindow::toggleDrawer);
    connect(new QShortcut(QKeySequence("Ctrl+L"), this), &QShortcut::activated,
            this, &MainWindow::toggleFocusLyrics);
    connect(new QShortcut(QKeySequence(Qt::Key_Escape), this), &QShortcut::activated, this, [this]() {
        if (focusLyricsOverlay_ && focusLyricsOverlay_->isVisible()) toggleFocusLyrics();
    });
    for (int i = 0; i < 9; ++i) {
        connect(new QShortcut(QKeySequence(QString("Ctrl+%1").arg(i + 1)), this), &QShortcut::activated,
                this, [this, i]() { setActiveNav(i); });
    }
}

void MainWindow::connectEngineCallbacks() {
    // Acquire/release org.freedesktop.ReserveDevice1 on session bus so PipeWire/WirePlumber yields USB DACs cleanly.
    engine_.onReserveAlsaCard = [](int cardIndex) -> bool {
        const QString service = QString("org.freedesktop.ReserveDevice1.Audio%1").arg(cardIndex);
        const QString objPath = QString("/org/freedesktop/ReserveDevice1/Audio%1").arg(cardIndex);
        auto bus = QDBusConnection::sessionBus();
        if (!bus.isConnected()) return false;
        if (!bus.registerService(service)) {
            QDBusMessage msg = QDBusMessage::createMethodCall(
                service, objPath, "org.freedesktop.ReserveDevice1", "RequestRelease");
            msg << static_cast<int>(1); // priority
            const QDBusMessage reply = bus.call(msg, QDBus::Block, 600);
            if (reply.type() != QDBusMessage::ReplyMessage) return false;
            return bus.registerService(service);
        }
        return true;
    };
    engine_.onReleaseAlsaCard = [](int cardIndex) {
        const QString service = QString("org.freedesktop.ReserveDevice1.Audio%1").arg(cardIndex);
        QDBusConnection::sessionBus().unregisterService(service);
    };
    engine_.onStateChanged = [this](PlaybackState st) {
        QMetaObject::invokeMethod(this, [this, st]() {
            if (st == PlaybackState::Playing) {
                ensureUiTimerRunning();
            } else if (st == PlaybackState::Stopped && activeRemixPlaying_) {
                activeRemixPlaying_ = false;
                if (remixWidget_) remixWidget_->setPlayingState(false);
            }
        }, Qt::QueuedConnection);
    };
    engine_.onNeedNextTrack = [this]() {
        QMetaObject::invokeMethod(this, [this]() {
            if (sleepEndOfTrack_) return;
            queueNextForGapless();
        }, Qt::QueuedConnection);
    };
    engine_.onTrackStarted = [this](const std::string& path) {
        QMetaObject::invokeMethod(this, [this, path]() {
            const int nextIdx = computeNextIndex();
            if (nextIdx >= 0 && nextIdx < static_cast<int>(queue_.size())
                && queue_[nextIdx].path == path) {
                currentQueueIndex_ = nextIdx;
                currentTrack_ = queue_[nextIdx];
                lastDisplayedKey_ = currentTrack_.effectiveKey();
                updateNowPlayingUi(currentTrack_);
                queuePanel_->setQueue(queue_, currentQueueIndex_);
                nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
                autoMixPreparedForCurrent_ = false;
                prepareNextAutoMix();
            }
        }, Qt::QueuedConnection);
    };
    engine_.onTrackEnded = [this]() {
        QMetaObject::invokeMethod(this, [this]() {
            if (sleepEndOfTrack_) {
                sleepEndOfTrack_ = false;
                sleepBtn_->setChecked(false);
            }
        }, Qt::QueuedConnection);
    };
    engine_.onError = [this](const std::string& err) {
        QMetaObject::invokeMethod(this, [this, err]() {
            const QString msg = QString::fromStdString(err);
            nowPlayingWidget_->setFetchStatus(msg);
            if (titleBar_) {
                titleBar_->setContextTitle(msg);
                QTimer::singleShot(4500, this, [this]() {
                    if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
                });
            }
        }, Qt::QueuedConnection);
    };
}

void MainWindow::setActiveNav(int navIndex) {
    activeNav_ = std::clamp(navIndex, 0, 8);
    settings_.lastViewIndex = activeNav_;
    for (int i = 0; i < 9; ++i) {
        if (navBtns_[i]) navBtns_[i]->setChecked(i == activeNav_);
    }
    if (navIndicator_ && sidebar_) {
        navIndicator_->resize(3, std::max(sidebar_->height(), height()));
    }
    if (navIndicator_ && navBtns_[activeNav_]) {
        const QPoint p = navBtns_[activeNav_]->mapTo(sidebar_, QPoint(0, navBtns_[activeNav_]->height() / 2));
        navIndicator_->moveToCenterY(static_cast<double>(p.y()));
    }
    if (titleBar_) titleBar_->setContextTitle(navContextTitle(activeNav_));
    if (focusLyricsOverlay_ && focusLyricsOverlay_->isVisible()) focusLyricsOverlay_->hide();

    switch (activeNav_) {
    case 0:
        mainStack_->setCurrentWidgetAnimated(nowPlayingWidget_);
        break;
    case 1:
        libraryWidget_->setViewMode(LibraryWidget::AllTracks);
        mainStack_->setCurrentWidgetAnimated(libraryWidget_);
        break;
    case 2:
        libraryWidget_->setViewMode(LibraryWidget::Playlists);
        mainStack_->setCurrentWidgetAnimated(libraryWidget_);
        break;
    case 3:
        libraryWidget_->setViewMode(LibraryWidget::Favorites);
        mainStack_->setCurrentWidgetAnimated(libraryWidget_);
        break;
    case 4:
        soulseekWidget_->refreshModuleAvailability();
        mainStack_->setCurrentWidgetAnimated(soulseekWidget_);
        break;
    case 5:
        mainStack_->setCurrentWidgetAnimated(dspWidget_);
        break;
    case 6:
        remixWidget_->refreshModuleStatus();
        remixWidget_->refreshLibraryTracks();
        remixWidget_->refreshPresets();
        mainStack_->setCurrentWidgetAnimated(remixWidget_);
        break;
    case 7:
        calibrationWidget_->setBaselineConfig(settings_.dsp);
        calibrationWidget_->refreshLibraryTracks();
        mainStack_->setCurrentWidgetAnimated(calibrationWidget_);
        break;
    case 8:
        settingsWidget_->refreshDevices();
        settingsWidget_->refreshModulesUi();
        settingsWidget_->refreshStemCacheUi();
        mainStack_->setCurrentWidgetAnimated(settingsWidget_);
        break;
    }
}

void MainWindow::playQueueIndex(int index, double initialSeekSec) {
    if (index < 0 || index >= static_cast<int>(queue_.size())) return;
    abStage_ = 0;
    engine_.clearAbLoop();
    transportBar_->setAbLoopState(0, 0, 0);

    currentQueueIndex_ = index;
    const auto& tr = queue_[index];
    TrackReplayGainInfo rg;
    rg.hasTrackGain = tr.hasRgTrack; rg.trackGainDb = tr.rgTrackGainDb; rg.trackPeak = tr.rgTrackPeak;
    rg.hasAlbumGain = tr.hasRgAlbum; rg.albumGainDb = tr.rgAlbumGainDb; rg.albumPeak = tr.rgAlbumPeak;

    currentTrack_ = tr;
    lastDisplayedKey_ = tr.effectiveKey();
    updateNowPlayingUi(tr);
    queuePanel_->setQueue(queue_, currentQueueIndex_);
    nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
    if (activeRemixPlaying_) {
        activeRemixPlaying_ = false;
        if (remixWidget_) remixWidget_->setPlayingState(false);
    }
    engine_.playFile(tr.path, rg, tr.startSec, tr.endSec);
    if (initialSeekSec > 0.5 && initialSeekSec < tr.durationSec) engine_.seek(initialSeekSec);
    ensureUiTimerRunning();
    db_.incrementPlayCount(tr.effectiveKey());
    autoMixPreparedForCurrent_ = false;
    prepareNextAutoMix();
}

int MainWindow::computeNextIndex() const {
    if (queue_.empty()) return -1;
    if (settings_.repeatMode == 2 && currentQueueIndex_ >= 0) return currentQueueIndex_;
    if (settings_.shuffle && queue_.size() > 1) {
        static std::mt19937 rng{std::random_device{}()};
        std::uniform_int_distribution<int> dist(0, static_cast<int>(queue_.size()) - 1);
        int idx = dist(rng);
        if (idx == currentQueueIndex_) idx = (idx + 1) % static_cast<int>(queue_.size());
        return idx;
    }
    int next = currentQueueIndex_ + 1;
    if (next >= static_cast<int>(queue_.size())) return settings_.repeatMode == 1 ? 0 : -1;
    return next;
}

int MainWindow::computePrevIndex() const {
    if (queue_.empty()) return -1;
    int prev = currentQueueIndex_ - 1;
    if (prev < 0) prev = settings_.repeatMode == 1 ? static_cast<int>(queue_.size()) - 1 : 0;
    return prev;
}

void MainWindow::queueNextForGapless() {
    if (settings_.autoMixEnabled && !settings_.dsp.bitPerfectMode && autoMixPreparedForCurrent_) {
        return; // AutoMix transition already queued by prepareNextAutoMix()
    }
    const int next = computeNextIndex();
    if (next < 0 || next >= static_cast<int>(queue_.size())) return;
    const auto& tr = queue_[next];
    TrackReplayGainInfo rg;
    rg.hasTrackGain = tr.hasRgTrack; rg.trackGainDb = tr.rgTrackGainDb; rg.trackPeak = tr.rgTrackPeak;
    rg.hasAlbumGain = tr.hasRgAlbum; rg.albumGainDb = tr.rgAlbumGainDb; rg.albumPeak = tr.rgAlbumPeak;
    engine_.queueNextGapless(tr.path, rg, tr.startSec, tr.endSec);
}

void MainWindow::syncAutoMixUi() {
    if (queuePanel_) {
        queuePanel_->setAutoMixState(settings_.autoMixEnabled, settings_.autoMixStyle, settings_.autoMixDurationSec);
    }
    if (settingsWidget_) {
        settingsWidget_->setAutoMixSettings(settings_.autoMixEnabled, settings_.autoMixStyle,
                                            settings_.autoMixDurationSec, settings_.autoMixUseStems);
    }
}

void MainWindow::cancelAutoMixPrep() {
    ++autoMixPrepGen_;
    if (autoMixCancel_) autoMixCancel_->store(true);
    autoMixPreparedForCurrent_ = false;
    preparedAutoMixNextIdx_ = -1;
}

void MainWindow::prepareNextAutoMix() {
    cancelAutoMixPrep();
    if (!queuePanel_) return;
    if (!settings_.autoMixEnabled) {
        queuePanel_->setAutoMixStatus(QString(), false);
        return;
    }
    if (settings_.dsp.bitPerfectMode) {
        queuePanel_->setAutoMixStatus("Bypassed in Bit-Perfect", false);
        return;
    }
    const int nextIdx = computeNextIndex();
    if (currentTrack_.path.empty() || nextIdx < 0 || nextIdx >= static_cast<int>(queue_.size())) {
        queuePanel_->setAutoMixStatus("Waiting for next track", false);
        return;
    }
    const TrackRecord trA = currentTrack_;
    const TrackRecord trB = queue_[nextIdx];
    const uint64_t gen = autoMixPrepGen_.load();
    auto cancelTok = std::make_shared<std::atomic<bool>>(false);
    autoMixCancel_ = cancelTok;

    const int styleInt = settings_.autoMixStyle;
    const double transSec = settings_.autoMixDurationSec;
    const bool keyMatch = settings_.autoMixKeyMatch;
    const bool wantStems = settings_.autoMixUseStems && (styleInt != static_cast<int>(AutoMixStyle::BeatFade));
    const std::string modDir = modules_ ? modules_->moduleDir("remix").toStdString() : std::string();
    const std::string cacheRoot = SettingsStore::stemCacheDir().toStdString();
    const bool modOk = wantStems && StemSeparator::moduleAvailable(modDir);
    const bool useGpu = settings_.useDiscreteGpu;
    const int shifts = settings_.remixShifts;

    TrackAnalysisRecord cachedA{}, cachedB{};
    const bool haveCachedA = db_.loadTrackAnalysis(trA.effectiveKey(), cachedA);
    const bool haveCachedB = db_.loadTrackAnalysis(trB.effectiveKey(), cachedB);

    queuePanel_->setAutoMixStatus(modOk ? "Analyzing & prepping stems..." : "Analyzing beat / key...", false);
    QPointer<MainWindow> self(this);
    std::thread([self, gen, cancelTok, nextIdx, trA, trB, haveCachedA, cachedA, haveCachedB, cachedB,
                 styleInt, transSec, keyMatch, modOk, modDir, cacheRoot, useGpu, shifts]() {
        TrackAnalysis anA{cachedA.bpm, cachedA.firstBeatSec, cachedA.musicalKey, cachedA.confidence};
        TrackAnalysis anB{cachedB.bpm, cachedB.firstBeatSec, cachedB.musicalKey, cachedB.confidence};
        if (!haveCachedA && !cancelTok->load()) {
            anA = BpmKeyAnalyzer::analyzeFile(trA.path, trA.startSec, trA.endSec);
        }
        if (!haveCachedB && !cancelTok->load()) {
            anB = BpmKeyAnalyzer::analyzeFile(trB.path, trB.startSec, trB.endSec);
        }
        if (cancelTok->load()) return;

        const double startA = AutoMixTransition::computeTransitionStartA(trA.durationSec, anA.firstBeatSec, anA.bpm, transSec);
        const double entryB = AutoMixTransition::computeEntryOffsetB(trB.durationSec, anB.firstBeatSec, anB.bpm);

        AutoMixSpec spec;
        spec.enabled = true;
        spec.style = static_cast<AutoMixStyle>(std::clamp(styleInt, 0, 3));
        spec.durationSec = transSec;
        spec.bpmA = anA.bpm;
        spec.bpmB = anB.bpm;
        spec.firstBeatA = anA.firstBeatSec;
        spec.firstBeatB = anB.firstBeatSec;
        spec.keyA = anA.musicalKey;
        spec.keyB = anB.musicalKey;
        spec.keyMatch = keyMatch;
        spec.transitionStartA = startA;
        spec.entryOffsetB = entryB;

        if (modOk && !cancelTok->load()) {
            SeparationOptions sopts;
            sopts.useDiscreteGpu = useGpu;
            sopts.shifts = shifts;
            sopts.overlap = 0.25;
            sopts.transitionPower = 1.0;

            StemSet fullA = StemSeparator::cachedStemsForTrack(trA.path, cacheRoot);
            if (fullA.complete()) {
                spec.stemsA = fullA;
                spec.stemsAAreSegments = false;
            } else {
                const double segStart = std::max(0.0, startA - 2.0);
                const std::string segDir = cacheRoot + "/automix_tmp/" + StemSeparator::trackCacheHash(trA.path) + "_tail";
                std::string err;
                if (StemSeparator::separateSegment(trA.path, segStart, transSec + 4.0, modDir, segDir, sopts, spec.stemsA, *cancelTok, &err)) {
                    spec.stemsAAreSegments = true;
                    spec.segAStartSec = segStart;
                }
            }

            if (!cancelTok->load()) {
                StemSet fullB = StemSeparator::cachedStemsForTrack(trB.path, cacheRoot);
                if (fullB.complete()) {
                    spec.stemsB = fullB;
                    spec.stemsBAreSegments = false;
                } else {
                    const double segStart = std::max(0.0, entryB - 1.0);
                    const std::string segDir = cacheRoot + "/automix_tmp/" + StemSeparator::trackCacheHash(trB.path) + "_head";
                    std::string err;
                    if (StemSeparator::separateSegment(trB.path, segStart, transSec + 4.0, modDir, segDir, sopts, spec.stemsB, *cancelTok, &err)) {
                        spec.stemsBAreSegments = true;
                        spec.segBStartSec = segStart;
                    }
                }
            }
        }
        if (cancelTok->load()) return;

        QMetaObject::invokeMethod(qApp, [self, gen, nextIdx, trA, trB, anA, anB, haveCachedA, haveCachedB, spec]() {
            if (!self || gen != self->autoMixPrepGen_.load()) return;
            if (!haveCachedA && anA.valid()) {
                self->db_.saveTrackAnalysis({trA.effectiveKey(), anA.bpm, anA.musicalKey, anA.confidence, anA.firstBeatSec});
            }
            if (!haveCachedB && anB.valid()) {
                self->db_.saveTrackAnalysis({trB.effectiveKey(), anB.bpm, anB.musicalKey, anB.confidence, anB.firstBeatSec});
            }
            TrackReplayGainInfo rg;
            rg.hasTrackGain = trB.hasRgTrack; rg.trackGainDb = trB.rgTrackGainDb; rg.trackPeak = trB.rgTrackPeak;
            rg.hasAlbumGain = trB.hasRgAlbum; rg.albumGainDb = trB.rgAlbumGainDb; rg.albumPeak = trB.rgAlbumPeak;
            self->engine_.queueNextAutoMix(trB.path, rg, trB.startSec, trB.endSec, spec);
            self->preparedAutoMixNextIdx_ = nextIdx;
            self->autoMixPreparedForCurrent_ = true;

            const bool stemMode = spec.stemsA.complete() && spec.stemsB.complete();
            QString info = QString("Ready: %1").arg(stemMode ? "Stems" : "DSP Swap");
            if (anA.bpm > 10.0 && anB.bpm > 10.0) {
                info += QString(" · %1→%2 BPM").arg(anA.bpm, 0, 'f', 0).arg(anB.bpm, 0, 'f', 0);
            }
            if (anA.musicalKey >= 0 && anB.musicalKey >= 0) {
                info += QString(" · %1→%2")
                    .arg(QString::fromStdString(BpmKeyAnalyzer::keyShortName(anA.musicalKey)),
                         QString::fromStdString(BpmKeyAnalyzer::keyShortName(anB.musicalKey)));
            }
            self->queuePanel_->setAutoMixStatus(info, false);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::refreshBookmarkMarkers() {
    std::vector<double> times;
    const std::string key = currentTrack_.effectiveKey();
    for (const auto& b : db_.bookmarks()) {
        if (b.segmentKey == key) times.push_back(b.positionSec);
    }
    transportBar_->setBookmarkTimes(times);
}

void MainWindow::loadWaveformAsync(const TrackRecord& rec) {
    const uint64_t gen = ++waveformReqGen_;
    const std::string key = rec.effectiveKey();
    std::vector<uint8_t> peaks, rms;
    if (db_.loadWaveform(key, peaks, rms)) {
        transportBar_->setWaveform(peaks, rms);
        return;
    }
    transportBar_->clearWaveform();
    const std::string path = rec.path;
    const double startSec = rec.startSec, endSec = rec.endSec;
    QPointer<MainWindow> self(this);
    std::thread([self, gen, key, path, startSec, endSec]() {
        const auto wf = WaveformGenerator::generate(path, startSec, endSec, 400);
        if (wf.empty()) return;
        QMetaObject::invokeMethod(qApp, [self, gen, key, wf]() {
            if (!self) return;
            self->db_.saveWaveform(key, wf.peaks, wf.rms);
            if (gen == self->waveformReqGen_.load()) self->transportBar_->setWaveform(wf.peaks, wf.rms);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::updateNowPlayingUi(const TrackRecord& rec) {
    // Immediate zero-stutter metadata update on UI thread
    nowPlayingWidget_->setTrack(rec, QPixmap());
    {
        TrackAnalysisRecord an{};
        if (!rec.path.empty() && db_.loadTrackAnalysis(rec.effectiveKey(), an)) {
            nowPlayingWidget_->setTrackAnalysis(an.bpm, an.musicalKey);
        }
    }
    nowPlayingWidget_->setUpNext(queue_, currentQueueIndex_);
    queuePanel_->setNowPlaying(rec, QPixmap());
    transportBar_->setTrackInfo(rec, QPixmap());
    if (miniTitleLabel_) miniTitleLabel_->setText(QString::fromStdString(rec.displayTitle()));
    if (miniArtistLabel_) miniArtistLabel_->setText(QString::fromStdString(rec.displayArtist()));
    if (miniArtLabel_) miniArtLabel_->clear();
    dspWidget_->setDspConfig(settings_.dsp, rec.sampleRate > 0 ? rec.sampleRate : 48000);
    refreshBookmarkMarkers();
    loadWaveformAsync(rec);

    // Async disk artwork + lyrics decode off the 60fps UI thread
    const uint64_t gen = ++metaReqGen_;
    const std::string path = rec.path;
    const QString tTitle = QString::fromStdString(rec.displayTitle());
    QPointer<MainWindow> self(this);
    std::thread([self, gen, path, rec, tTitle]() {
        ArtworkData art;
        LyricsDocument lyrics;
        if (!path.empty()) {
            art = MetadataReader::extractArtwork(path);
            lyrics = LyricsParser::loadForTrack(path);
        }
        QMetaObject::invokeMethod(qApp, [self, gen, rec, tTitle, art, lyrics]() {
            if (!self || gen != self->metaReqGen_.load()) return;
            QPixmap pm;
            if (!art.empty()) pm.loadFromData(art.bytes.data(), static_cast<uint>(art.bytes.size()));
            if (!art.empty()) {
                const QString cacheDir = QStandardPaths::writableLocation(QStandardPaths::CacheLocation);
                QDir().mkpath(cacheDir);
                const QString ext = (art.mimeType.find("png") != std::string::npos) ? ".png" : ".jpg";
                const QString outPath = cacheDir + "/mpris_cover" + ext;
                QFile f(outPath);
                if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
                    f.write(reinterpret_cast<const char*>(art.bytes.data()), static_cast<qint64>(art.bytes.size()));
                    f.close();
                    self->mprisArtUrl_ = QUrl::fromLocalFile(outPath).toString();
                }
            } else {
                self->mprisArtUrl_.clear();
            }
            self->nowPlayingWidget_->setArtwork(pm);
            self->queuePanel_->setNowPlaying(rec, pm);
            self->transportBar_->setTrackInfo(rec, pm);
            if (self->miniArtLabel_ && !pm.isNull()) {
                self->miniArtLabel_->setPixmap(pm.scaled(56, 56, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
            }
            self->nowPlayingWidget_->setLyrics(lyrics, tTitle);
            self->queuePanel_->setLyrics(lyrics, tTitle);
            if (self->focusLyricsWidget_) self->focusLyricsWidget_->setLyrics(lyrics, tTitle);
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::openAndPlayFiles(const QStringList& paths) {
    std::vector<TrackRecord> loaded;
    for (const QString& p : paths) {
        if (p.contains("://")) continue;
        const std::string sp = p.toStdString();
        if (QFileInfo(p).suffix().toLower() == "cue") {
            auto cueTracks = CueSheetParser::parseFile(sp);
            for (auto& ct : cueTracks) {
                db_.upsertTrack(ct);
                db_.trackBySegmentKey(ct.effectiveKey(), ct);
                loaded.push_back(std::move(ct));
            }
            continue;
        }
        TrackRecord rec;
        if (MetadataReader::readFile(sp, rec)) {
            db_.upsertTrack(rec);
            db_.trackBySegmentKey(rec.effectiveKey(), rec);
            loaded.push_back(std::move(rec));
        }
    }
    if (!loaded.empty()) {
        queue_ = std::move(loaded);
        libraryWidget_->refreshAll();
        playQueueIndex(0);
    }
}

void MainWindow::startFolderScan(const QString& folder) {
    if (scanning_) return;
    if (!folder.isEmpty()) {
        db_.addWatchedFolder(folder.toStdString());
        settingsWidget_->refreshFolders();
        syncLibraryWatcher();
    }
    scanning_ = true;
    libraryWidget_->setRefreshing(true);
    settingsWidget_->setScanStatus("Indexing local audio collection...");
    const std::string target = folder.toStdString();
    QPointer<MainWindow> self(this);
    std::thread([self, target]() {
        if (!self) return;
        const int count = target.empty() ? self->db_.scanAllFolders() : self->db_.scanFolder(target);
        QMetaObject::invokeMethod(qApp, [self, count]() {
            if (!self) return;
            self->scanning_ = false;
            self->libraryWidget_->setRefreshing(false);
            self->settingsWidget_->setScanStatus(QString("Indexed %1 track(s).").arg(count));
            self->libraryWidget_->refreshAll();
            self->calibrationWidget_->refreshLibraryTracks();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::refreshLibraryAsync(bool quiet) {
    if (scanning_) return;
    scanning_ = true;
    libraryWidget_->setRefreshing(true);
    settingsWidget_->setScanStatus("Refreshing library...");
    QPointer<MainWindow> self(this);
    std::thread([self, quiet]() {
        if (!self) return;
        const LibraryRefreshStats st = self->db_.refreshLibrary();
        QMetaObject::invokeMethod(qApp, [self, st, quiet]() {
            if (!self) return;
            self->scanning_ = false;
            self->libraryWidget_->setRefreshing(false);
            if (st.updated > 0 || st.removed > 0) {
                self->libraryWidget_->invalidateAlbumArtCache();
            }
            self->libraryWidget_->refreshAll();
            self->calibrationWidget_->refreshLibraryTracks();

            QString msg;
            if (st.added == 0 && st.updated == 0 && st.removed == 0) {
                msg = QString("Library up to date (%1 tracks)").arg(st.totalTracks);
            } else {
                QStringList parts;
                if (st.added > 0) parts << QString("+%1 added").arg(st.added);
                if (st.updated > 0) parts << QString("%1 updated").arg(st.updated);
                if (st.removed > 0) parts << QString("%1 removed").arg(st.removed);
                msg = QString("Library refreshed: %1 tracks (%2)").arg(st.totalTracks).arg(parts.join(", "));
            }
            self->settingsWidget_->setScanStatus(msg);
            if (self->titleBar_ && (!quiet || st.added > 0 || st.updated > 0 || st.removed > 0)) {
                self->titleBar_->setContextTitle(msg);
                QTimer::singleShot(3500, self, [self]() {
                    if (self && self->titleBar_) self->titleBar_->setContextTitle(navContextTitle(self->activeNav_));
                });
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::startLoudnessScan() {
    if (scanning_) return;
    scanning_ = true;
    settingsWidget_->setScanStatus("Analyzing EBU R128 + DR...");
    const auto tracks = db_.allTracks();
    const double targetLufs = settings_.dsp.replayGain.targetLufs;
    std::thread([this, tracks, targetLufs]() {
        int done = 0;
        for (const auto& t : tracks) {
            auto r = LoudnessScanner::scanFile(t.path, targetLufs, t.startSec, t.endSec);
            if (r.ok) {
                const std::string key = t.effectiveKey();
                QMetaObject::invokeMethod(this, [this, key, r]() {
                    db_.updateLoudnessAndDr(key, r.integratedLufs, r.truePeakDbtp,
                                            r.replayGainDb, r.truePeakLinear, r.dynamicRangeDb);
                }, Qt::QueuedConnection);
            }
            ++done;
        }
        QMetaObject::invokeMethod(this, [this, done]() {
            scanning_ = false;
            settingsWidget_->setScanStatus(QString("Analyzed %1 track(s).").arg(done));
            libraryWidget_->refreshAll();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::startAlbumLoudnessScan() {
    if (scanning_) return;
    scanning_ = true;
    settingsWidget_->setScanStatus("Analyzing album-level EBU R128...");
    const auto albs = db_.albums();
    const double targetLufs = settings_.dsp.replayGain.targetLufs;
    struct AlbJob { std::string album, albumArtist; std::vector<AlbumTrackSpec> specs; };
    std::vector<AlbJob> jobs;
    for (const auto& a : albs) {
        AlbJob j; j.album = a.album; j.albumArtist = a.albumArtist;
        for (const auto& t : db_.tracksByAlbum(a.album, a.albumArtist)) j.specs.push_back({t.path, t.startSec, t.endSec});
        if (!j.specs.empty()) jobs.push_back(std::move(j));
    }
    std::thread([this, jobs, targetLufs]() {
        int done = 0;
        for (const auto& j : jobs) {
            const auto r = LoudnessScanner::scanAlbumSegments(j.specs, targetLufs);
            if (r.ok) {
                const std::string alb = j.album, aa = j.albumArtist;
                QMetaObject::invokeMethod(this, [this, alb, aa, r]() {
                    db_.updateAlbumLoudness(alb, aa, r.replayGainDb, r.truePeakLinear);
                }, Qt::QueuedConnection);
            }
            ++done;
        }
        QMetaObject::invokeMethod(this, [this, done]() {
            scanning_ = false;
            settingsWidget_->setScanStatus(QString("Analyzed %1 album(s).").arg(done));
            libraryWidget_->refreshAll();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::scanSingleTrackLoudness(const TrackRecord& track) {
    const double targetLufs = settings_.dsp.replayGain.targetLufs;
    std::thread([this, track, targetLufs]() {
        const auto r = LoudnessScanner::scanFile(track.path, targetLufs, track.startSec, track.endSec);
        QMetaObject::invokeMethod(this, [this, track, r]() {
            if (r.ok) {
                db_.updateLoudnessAndDr(track.effectiveKey(), r.integratedLufs, r.truePeakDbtp,
                                        r.replayGainDb, r.truePeakLinear, r.dynamicRangeDb);
                libraryWidget_->refreshAll();
            }
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::syncLibraryWatcher() {
    if (!libraryWatcher_) return;
    const QStringList cur = libraryWatcher_->directories();
    if (!cur.isEmpty()) libraryWatcher_->removePaths(cur);
    QStringList want;
    for (const auto& f : db_.watchedFolders()) {
        const QString qp = QString::fromStdString(f);
        if (QDir(qp).exists()) want << qp;
    }
    if (!want.isEmpty()) libraryWatcher_->addPaths(want);
}

void MainWindow::emitSeekWithMpris(double sec) {
    engine_.seek(sec);
    if (mpris_) mpris_->emitSeeked(sec);
    ensureUiTimerRunning();
}

void MainWindow::openTagEditor(const TrackRecord& track) {
    TagEditorDialog dlg(track, this);
    connect(&dlg, &TagEditorDialog::fetchMetadataRequested, this, [this, &dlg](const TrackRecord& tr) {
        dlg.reject();
        onlineService_->fetchMetadataCandidates(tr);
    });
    connect(&dlg, &TagEditorDialog::fetchLyricsRequested, this, [this, &dlg](const TrackRecord& tr) {
        dlg.reject();
        onlineService_->fetchLyrics(tr);
    });
    if (dlg.exec() == QDialog::Accepted) {
        const TrackRecord updated = dlg.updatedTrack();
        db_.updateTrackMetadata(updated);
        libraryWidget_->refreshAll();
        if (currentTrack_.effectiveKey() == updated.effectiveKey()) {
            currentTrack_ = updated;
            updateNowPlayingUi(updated);
        }
    }
}

void MainWindow::restoreSession() {
    std::vector<std::string> dbKeys;
    int dbIdx = -1;
    double dbPos = 0.0;
    queue_.clear();
    if (db_.loadQueueState(dbKeys, dbIdx, dbPos) && !dbKeys.empty()) {
        for (const auto& k : dbKeys) {
            TrackRecord rec;
            if (db_.trackBySegmentKey(k, rec)) queue_.push_back(std::move(rec));
        }
        settings_.lastQueueIndex = dbIdx;
        settings_.lastPositionSec = dbPos;
    } else if (!settings_.lastQueueKeys.isEmpty()) {
        for (const QString& key : settings_.lastQueueKeys) {
            TrackRecord rec;
            if (db_.trackBySegmentKey(key.toStdString(), rec)) queue_.push_back(std::move(rec));
        }
    }
    if (!queue_.empty()) {
        currentQueueIndex_ = std::clamp(settings_.lastQueueIndex, 0, static_cast<int>(queue_.size()) - 1);
        currentTrack_ = queue_[currentQueueIndex_];
        queuePanel_->setQueue(queue_, currentQueueIndex_);
        updateNowPlayingUi(currentTrack_);
        // Display restored playback position on startup without auto-playing
        transportBar_->setPlaybackState(PlaybackState::Stopped,
                                        std::max(0.0, settings_.lastPositionSec),
                                        currentTrack_.durationSec,
                                        false, StreamFormat{});
    }
}

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) event->acceptProposedAction();
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (!url.isLocalFile()) continue;
        const QString p = url.toLocalFile();
        QFileInfo fi(p);
        if (fi.isDir()) startFolderScan(p);
        else if (fi.isFile() && (MetadataReader::isSupportedAudioExtension(p.toStdString())
                                 || fi.suffix().toLower() == "cue")) files << p;
    }
    if (!files.isEmpty()) openAndPlayFiles(files);
}

void MainWindow::saveSettings() {
    settings_.windowGeometry = miniMode_ ? preMiniGeometry_ : saveGeometry();
    std::vector<std::string> dbKeys;
    dbKeys.reserve(queue_.size());
    for (const auto& t : queue_) dbKeys.push_back(t.effectiveKey());
    const double curPos = engine_.stateSnapshot().state == PlaybackState::Stopped
        ? settings_.lastPositionSec : engine_.stateSnapshot().positionSec;
    db_.saveQueueState(dbKeys, currentQueueIndex_, curPos);
    settings_.lastQueueKeys.clear();
    settings_.lastQueueIndex = currentQueueIndex_;
    settings_.lastPositionSec = curPos;
    SettingsStore::save(settings_);
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!forceQuit_ && settings_.closeToTray && trayIcon_ && trayIcon_->isVisible()) {
        hide();
        event->ignore();
        return;
    }
    if (soulseekWidget_) soulseekWidget_->shutdownBridge();
    StemSeparator::releaseSessionCache();
    engine_.stop();
    saveSettings();
    QMainWindow::closeEvent(event);
}

bool MainWindow::runSmokeTest(const QString& screenshotDir) {
    const bool sslOk = QSslSocket::supportsSsl();
    std::cout << "TLS_CHECK supports_ssl=" << (sslOk ? 1 : 0)
              << " backend=" << QSslSocket::activeBackend().toStdString()
              << " runtime=" << QSslSocket::sslLibraryVersionString().toStdString() << "\n";
    if (!sslOk) return false;

    // Quick ModuleManager manifest JSON & SHA-256 sanity check
    {
        const QByteArray sampleManifest = R"({"modules":[{"id":"soulseek","name":"Soulseek","version":"1.0.0","license":"GPL-3.0-or-later","url":"https://example.com/slsk.tar.gz","sha256":"e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855","size_bytes":1024}]})";
        std::vector<ModuleDescriptor> parsed;
        QString parseErr;
        if (!ModuleManager::parseManifestJson(sampleManifest, parsed, &parseErr)
            || parsed.size() != 1 || parsed[0].id != "soulseek") {
            std::cerr << "MODULE_CHECK failed: " << parseErr.toStdString() << "\n";
            return false;
        }
        const QString emptySha = ModuleManager::fileSha256Hex("/dev/null");
        if (emptySha != "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") {
            std::cerr << "MODULE_CHECK sha256 mismatch: " << emptySha.toStdString() << "\n";
            return false;
        }
        std::cout << "MODULE_CHECK ok=1\n";
    }

    MotionClock::setInstantMode(true);
    const bool saveShots = !screenshotDir.isEmpty();
    if (saveShots) QDir().mkpath(screenshotDir);

    if (startupSyncTimer_) startupSyncTimer_->stop();
    uiTimer_->stop();
    show();
    QApplication::processEvents();

    // Exercise all 9 sidebar views
    for (int i = 0; i < 9; ++i) {
        setActiveNav(i);
        QApplication::processEvents();
        QPixmap pm = grab();
        if (pm.isNull() || pm.width() <= 0 || pm.height() <= 0) return false;
    }

    // Prepare realistic studio demo state for screenshots & benchmark
    std::vector<uint8_t> pk(400), rm(400);
    for (size_t i = 0; i < 400; ++i) {
        const double env = 0.42 + 0.44 * std::abs(std::sin(i * 0.085)) * (0.62 + 0.38 * std::sin(i * 0.02));
        pk[i] = static_cast<uint8_t>(std::clamp(env * 238.0, 18.0, 248.0));
        rm[i] = static_cast<uint8_t>(pk[i] * 0.56);
    }
    transportBar_->setWaveform(pk, rm);

    TrackRecord demo;
    demo.title = "Midnight Reference";
    demo.artist = "Harmonious Ensemble";
    demo.album = "Studio Session IV";
    demo.year = 2026;
    demo.dynamicRangeDb = 12.0;
    demo.codec = "flac"; demo.bitDepth = 24; demo.sampleRate = 96000; demo.durationSec = 248.0;
    // Minimal Swiss-Braun procedural sleeve for smoke-test preview
    QPixmap demoCover(400, 400);
    demoCover.fill(QColor("#1A1C22"));
    {
        QPainter cp(&demoCover);
        cp.setRenderHint(QPainter::Antialiasing, true);
        cp.fillRect(QRectF(0, 260, 400, 140), QColor("#252831"));
        cp.setPen(Qt::NoPen);
        cp.setBrush(QColor("#E8501A"));
        cp.drawEllipse(QPointF(200, 190), 96, 96);
        cp.setBrush(QColor("#1A1C22"));
        cp.drawEllipse(QPointF(200, 190), 34, 34);
        cp.setPen(QPen(QColor("#EEF0F4"), 1.5));
        cp.drawLine(QPointF(36, 310), QPointF(364, 310));
        QFont cf = makeMonoFont(12, true);
        cf.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);
        cp.setFont(cf);
        cp.setPen(QColor("#EEF0F4"));
        cp.drawText(QRectF(36, 326, 328, 20), Qt::AlignLeft | Qt::AlignVCenter, "STUDIO SESSION IV");
        cp.setFont(makeMonoFont(10, false));
        cp.setPen(QColor("#8E96A4"));
        cp.drawText(QRectF(36, 348, 328, 18), Qt::AlignLeft | Qt::AlignVCenter, "24-BIT / 96 KHZ MASTER");
    }
    const StreamFormat demoOut{96000, 2, 24, SampleFormat::S24_3LE, "ALSA", 0, true};
    transportBar_->setTrackInfo(demo, demoCover);
    transportBar_->setPlaybackState(PlaybackState::Playing, 92.0, 248.0, true, demoOut);
    transportBar_->setAbLoopState(2, 60.0, 145.0);
    queuePanel_->setNowPlaying(demo, demoCover);
    nowPlayingWidget_->setTrack(demo, demoCover);
    nowPlayingWidget_->setPlayingState(PlaybackState::Playing);
    nowPlayingWidget_->setPlaybackMeta(true, demoOut, true);
    LyricsDocument demoLyrics;
    demoLyrics.synced = true;
    demoLyrics.source = "Demo Preview";
    demoLyrics.lines = {
        {86.0, "Quiet rooms hold the truest sound"},
        {90.5, "Every detail settles into place"},
        {95.0, "Warm tape, dark glass, and air"},
        {99.5, "Nothing added, nothing lost"}
    };
    nowPlayingWidget_->setLyrics(demoLyrics, QString::fromStdString(demo.title));
    nowPlayingWidget_->updateLyricPosition(92.0);
    nowPlayingWidget_->setTrackAnalysis(122.0, 21);
    {
        TrackRecord up1 = demo; up1.title = "Amber Resonance"; up1.artist = "Studio Quartet"; up1.durationSec = 214.0;
        TrackRecord up2 = demo; up2.title = "Analog Drift"; up2.artist = "K. Lindqvist"; up2.durationSec = 263.0;
        TrackRecord up3 = demo; up3.title = "Tape Saturation"; up3.artist = "Harmonious Ensemble"; up3.durationSec = 198.0;
        nowPlayingWidget_->setUpNext({demo, up1, up2, up3}, 0);
    }

    MeterSnapshot ms;
    ms.peakDb[0] = -4.2f; ms.peakDb[1] = -3.8f;
    ms.rmsDb[0] = -11.5f; ms.rmsDb[1] = -11.1f;
    ms.peakHoldDb[0] = -2.1f; ms.peakHoldDb[1] = -1.9f;
    ms.compGrDb = -2.4f; ms.limiterGrDb = -0.3f;
    ms.lufsMomentary = -13.4f; ms.lufsShortTerm = -14.1f;
    ms.lufsIntegrated = -14.6f; ms.lufsRange = 6.8f; ms.truePeakDbtp = -0.8f;
    for (size_t i = 0; i < kSpectrumBins; ++i) {
        ms.spectrumDb[i] = static_cast<float>(-18.0 - (i * 0.48) + 9.0 * std::sin(i * 0.24));
    }
    queuePanel_->setMeterSnapshot(ms);
    if (miniTitleLabel_) miniTitleLabel_->setText(QString::fromStdString(demo.displayTitle()));
    if (miniArtistLabel_) miniArtistLabel_->setText(QString::fromStdString(demo.displayArtist()));
    if (miniArtLabel_) miniArtLabel_->setPixmap(demoCover.scaled(56, 56, Qt::KeepAspectRatioByExpanding, Qt::SmoothTransformation));
    if (miniPlayBtn_) miniPlayBtn_->setIconId(IconId::Pause);
    if (miniSeekSlider_) miniSeekSlider_->setValue(371);

    if (saveShots) {
        applyTheme(0);
        setActiveNav(0); QApplication::processEvents();
        nowPlayingWidget_->setRightPanelMode(0);
        queuePanel_->setAutoMixState(true, 0, 10.0);
        queuePanel_->setAutoMixStatus("Ready: Stems · 122→124 BPM · 8A→8A", false);
        QApplication::processEvents();
        grab().save(screenshotDir + "/01_player_dark.png");
        nowPlayingWidget_->setRightPanelMode(1);
        QApplication::processEvents();
        grab().save(screenshotDir + "/01b_player_details_dark.png");
        nowPlayingWidget_->setRightPanelMode(0);
        queuePanel_->setAutoMixState(settings_.autoMixEnabled, settings_.autoMixStyle, settings_.autoMixDurationSec);

        setActiveNav(1); QApplication::processEvents();
        grab().save(screenshotDir + "/02_library_dark.png");

        setActiveNav(4); QApplication::processEvents();
        grab().save(screenshotDir + "/03_soulseek_dark.png");

        setActiveNav(5); dspWidget_->setActivePage(0);
        {
            DspConfig eqShot = settings_.dsp;
            eqShot.eq.enabled = true;
            eqShot.eq.preampDb = -4.5;
            eqShot.eq.bands = {
                {true, FilterType::LowShelf, 90.0, 4.5, 0.71, EqChannel::Stereo},
                {true, FilterType::Peaking, 1000.0, -3.0, 1.4, EqChannel::Stereo},
                {true, FilterType::HighShelf, 10000.0, 3.0, 0.71, EqChannel::Stereo}
            };
            dspWidget_->setDspConfig(eqShot, 48000);
        }
        dspWidget_->setSpectrum(ms.spectrumDb);
        QApplication::processEvents();
        grab().save(screenshotDir + "/04_dsp_eq_dark.png");
        dspWidget_->setDspConfig(settings_.dsp, 48000);

        setActiveNav(6);
        remixWidget_->setModeIndex(0);
        QApplication::processEvents();
        grab().save(screenshotDir + "/05_remix_dark.png");

        remixWidget_->setModeIndex(1);
        QApplication::processEvents();
        grab().save(screenshotDir + "/05b_remix_studio4_dark.png");
        remixWidget_->setModeIndex(0);

        setActiveNav(7); QApplication::processEvents();
        grab().save(screenshotDir + "/06_calibration_dark.png");

        calibrationWidget_->showSmokeActiveTest();
        QApplication::processEvents();
        grab().save(screenshotDir + "/06b_calibration_active_dark.png");

        calibrationWidget_->showSmokeResults();
        QApplication::processEvents();
        grab().save(screenshotDir + "/06c_calibration_results_dark.png");
        calibrationWidget_->resetToSetup();

        setActiveNav(8);
        QThread::msleep(200);
        QApplication::processEvents();
        QApplication::processEvents();
        grab().save(screenshotDir + "/07_settings_dark.png");

        if (auto* sa = settingsWidget_->findChild<QScrollArea*>()) {
            sa->verticalScrollBar()->setValue(sa->verticalScrollBar()->maximum());
            QApplication::processEvents();
            grab().save(screenshotDir + "/07b_settings_modules_dark.png");
            sa->verticalScrollBar()->setValue(0);
        }

        applyTheme(1);
        setActiveNav(6); QApplication::processEvents();
        grab().save(screenshotDir + "/08_remix_light_ceramic.png");

        setActiveNav(0); QApplication::processEvents();
        grab().save(screenshotDir + "/09_player_light_ceramic.png");

        applyTheme(0);
        // Capture live Signal Path Inspector, LUFS/GRAM scope, and Compact Mini-Player
        queuePanel_->setScopeDisplayMode(3); // LUFS
        setActiveNav(0); QApplication::processEvents();
        grab().save(screenshotDir + "/12_scope_lufs_dark.png");
        queuePanel_->setScopeDisplayMode(4); // GRAM
        for (int row = 0; row < 56; ++row) {
            MeterSnapshot gm = ms;
            const double ph = row * 0.19;
            for (size_t i = 0; i < kSpectrumBins; ++i) {
                gm.spectrumDb[i] = static_cast<float>(-20.0 - (i * 0.55) + 14.0 * std::sin(i * 0.21 + ph)
                                                      + 6.0 * std::cos(i * 0.09 - ph * 1.3));
            }
            queuePanel_->setMeterSnapshot(gm);
        }
        QApplication::processEvents();
        grab().save(screenshotDir + "/12b_scope_gram_dark.png");
        queuePanel_->setScopeDisplayMode(0);
        queuePanel_->setMeterSnapshot(ms);

        {
            SignalPathSnapshot sp = engine_.signalPathSnapshot();
            sp.bitPerfectActive = false;
            sp.dacModel = "Fosi Audio DS1";
            sp.dacChip = "ES9038Q2M";
            sp.mixerControlName = "PCM";
            sp.hardwareVolumeActive = true;
            sp.hardwareVolumeDb = -12.5;
            sp.latencyMs = 18.4;
            sp.xruns = 0;
            sp.output.significantBits = 24;
            sp.stages = {
                {"Source File", "flac · 24-bit / 96 kHz · 2ch", SignalQuality::BitPerfect},
                {"Channel Matrix", "2ch -> 2ch (Direct)", SignalQuality::BitPerfect},
                {"Parametric EQ", "5 active band(s) (64-bit Float)", SignalQuality::Enhanced64},
                {"Hardware Volume", "-12.5 dB (Hardware DAC Mixer)", SignalQuality::BitPerfect},
                {"Audio Output", "ALSA (hw:1,0) · S24_3LE / 96 kHz", SignalQuality::Enhanced64}
            };
            SignalPathDialog spDlg(sp, {}, this);
            spDlg.show();
            QApplication::processEvents();
            spDlg.grab().save(screenshotDir + "/10_signal_path_dark.png");
            spDlg.close();
        }

        toggleMiniPlayer();
        QApplication::processEvents();
        grab().save(screenshotDir + "/11_mini_player_dark.png");
        toggleMiniPlayer();
    }

    // 120-frame live telemetry & spring render benchmark on active EQ + Spectrum + Waveform
    MotionClock::setInstantMode(false);
    setActiveNav(5);
    dspWidget_->setActivePage(0);
    QApplication::processEvents();
    std::vector<double> frameMs;
    frameMs.reserve(120);
    QElapsedTimer ft;
    for (int f = 0; f < 120; ++f) {
        const double t = static_cast<double>(f) * 0.08;
        for (size_t i = 0; i < kSpectrumBins; ++i) {
            ms.spectrumDb[i] = static_cast<float>(-22.0 - (i * 0.45) + 12.0 * std::sin(i * 0.25 + t));
        }
        ms.peakDb[0] = static_cast<float>(-6.0 + 4.0 * std::sin(t));
        ms.peakDb[1] = static_cast<float>(-5.5 + 3.5 * std::cos(t));
        ft.restart();
        transportBar_->setPlaybackState(PlaybackState::Playing, 92.0 + f * 0.016, 248.0, true, demoOut);
        queuePanel_->setMeterSnapshot(ms);
        dspWidget_->setSpectrum(ms.spectrumDb);
        QPixmap buf(size());
        render(&buf);
        frameMs.push_back(static_cast<double>(ft.nsecsElapsed()) * 1e-6);
    }
    std::sort(frameMs.begin(), frameMs.end());
    double sum = 0.0;
    for (double v : frameMs) sum += v;
    const double avgMs = sum / static_cast<double>(frameMs.size());
    const double p95Ms = frameMs[static_cast<size_t>(frameMs.size() * 0.95)];
    std::cout << "FRAME_BENCH avg_ms=" << avgMs << " p95_ms=" << p95Ms
              << " target_fps=" << (1000.0 / MotionClock::instance().targetIntervalMs()) << "\n";

    // Verify zero idle subscribers when playback is Stopped and meters have decayed
    MotionClock::setInstantMode(true);
    queuePanel_->decayMetersToSilence();
    std::array<float, kSpectrumBins> quietSpec{};
    quietSpec.fill(-120.0f);
    dspWidget_->setSpectrum(quietSpec);
    QThread::msleep(40);
    QApplication::processEvents();
    const size_t idleSubs = MotionClock::instance().activeSubscriberCount();
    std::cout << "IDLE_CHECK active_subs=" << idleSubs << "\n";
    if (idleSubs != 0) {
        std::cerr << "IDLE_CHECK FAIL: expected 0 active MotionClock subscribers at idle\n";
        return false;
    }

    SignalPathDialog dlg(engine_.signalPathSnapshot(), {}, this);
    if (dlg.grab().isNull()) return false;
    TagEditorDialog tdlg(TrackRecord{}, this);
    if (tdlg.grab().isNull()) return false;

    uiTimer_->start();
    return true;
}

} // namespace harmonious::ui
