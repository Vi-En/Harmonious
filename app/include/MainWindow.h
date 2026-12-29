#pragma once

#include "Motion.h"
#include "OnlineMetadataService.h"
#include "SettingsStore.h"
#include "harmonious/engine/PlaybackEngine.h"
#include "harmonious/library/LibraryDatabase.h"

#include <QElapsedTimer>
#include <QFileSystemWatcher>
#include <QFrame>
#include <QLabel>
#include <QMainWindow>
#include <QPointer>
#include <QSlider>
#include <QSystemTrayIcon>
#include <QTimer>

#include <array>
#include <atomic>
#include <vector>

namespace harmonious::ui {

class AnimatedStackWidget;
class DspStudioWidget;
class IconButton;
class LibraryWidget;
class LyricsWidget;
class ModuleManager;
class MprisService;
class NowPlayingWidget;
class OutputSettingsWidget;
class QueuePanelWidget;
class RemixStudioWidget;
class SidebarIndicatorWidget;
class SignalPathDialog;
class SoulseekWidget;
class SoundCalibrationWidget;
class TitleBarWidget;
class TransportBarWidget;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    void openAndPlayFiles(const QStringList& paths);
    bool runSmokeTest(const QString& screenshotDir = "");

protected:
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
    void paintEvent(QPaintEvent* event) override;
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    void buildUi();
    void buildMiniPlayerUi();
    void setupTrayIcon();
    void setupShortcuts();
    void connectEngineCallbacks();
    void wireOnlineMetadata();
    void playPauseOrResume();
    void applyPerDevicePreset(const QString& deviceId);
    void setActiveNav(int navIndex);
    void applyTheme(int mode);
    void toggleMiniPlayer();
    void toggleDrawer();
    void toggleFocusLyrics();
    void cycleAbLoop();
    void openSleepTimerMenu();
    void tickSleepTimer();
    void ensureUiTimerRunning();
    void playQueueIndex(int index, double initialSeekSec = 0.0);
    int computeNextIndex() const;
    int computePrevIndex() const;
    void queueNextForGapless();
    void prepareNextAutoMix();
    void cancelAutoMixPrep();
    void syncAutoMixUi();
    void updateNowPlayingUi(const TrackRecord& rec);
    void loadWaveformAsync(const TrackRecord& rec);
    void refreshBookmarkMarkers();
    void startFolderScan(const QString& folder);
    void refreshLibraryAsync(bool quiet = false);
    void startLoudnessScan();
    void startAlbumLoudnessScan();
    void scanSingleTrackLoudness(const TrackRecord& track);
    void deleteTracksFromLibraryAndDisk(const std::vector<TrackRecord>& tracks);
    void openTagEditor(const TrackRecord& track);
    void syncLibraryWatcher();
    void emitSeekWithMpris(double sec);
    void restoreSession();
    void saveSettings();
    Qt::Edges resizeEdgesForGlobalPos(const QPoint& globalPos) const;

    AppSettings settings_;
    LibraryDatabase db_;
    PlaybackEngine engine_;
    MprisService* mpris_ = nullptr;
    ModuleManager* modules_ = nullptr;
    OnlineMetadataService* onlineService_ = nullptr;

    TitleBarWidget* titleBar_ = nullptr;
    QWidget* sidebar_ = nullptr;
    SidebarIndicatorWidget* navIndicator_ = nullptr;
    std::array<IconButton*, 9> navBtns_{};
    IconButton* sleepBtn_ = nullptr;
    IconButton* themeBtn_ = nullptr;

    QWidget* centerWrap_ = nullptr;
    AnimatedStackWidget* mainStack_ = nullptr;
    NowPlayingWidget* nowPlayingWidget_ = nullptr;
    LibraryWidget* libraryWidget_ = nullptr;
    SoulseekWidget* soulseekWidget_ = nullptr;
    DspStudioWidget* dspWidget_ = nullptr;
    RemixStudioWidget* remixWidget_ = nullptr;
    SoundCalibrationWidget* calibrationWidget_ = nullptr;
    OutputSettingsWidget* settingsWidget_ = nullptr;

    QWidget* focusLyricsOverlay_ = nullptr;
    LyricsWidget* focusLyricsWidget_ = nullptr;

    QFrame* rightDivider_ = nullptr;
    QueuePanelWidget* queuePanel_ = nullptr;
    bool drawerOpen_ = true;
    bool autoCollapsedDrawer_ = false;
    bool miniMode_ = false;
    bool forceQuit_ = false;
    QByteArray preMiniGeometry_;
    QWidget* fullBodyWidget_ = nullptr;
    QFrame* botDivWidget_ = nullptr;
    QWidget* miniWidget_ = nullptr;
    QLabel* miniArtLabel_ = nullptr;
    QLabel* miniTitleLabel_ = nullptr;
    QLabel* miniArtistLabel_ = nullptr;
    IconButton* miniPlayBtn_ = nullptr;
    QSlider* miniSeekSlider_ = nullptr;
    bool miniSeeking_ = false;
    QSystemTrayIcon* trayIcon_ = nullptr;
    QPointer<SignalPathDialog> signalPathDlg_;
    QString lastActiveDeviceId_;
    int idleTicks_ = 0;
    bool activeRemixPlaying_ = false;
    SpringValue drawerWidth_{304.0, SpringParams::Fluid()};
    uint64_t drawerAnimSub_ = 0;

    TransportBarWidget* transportBar_ = nullptr;
    QTimer* uiTimer_ = nullptr;
    QTimer* startupSyncTimer_ = nullptr;
    QFileSystemWatcher* dacWatcher_ = nullptr;
    QTimer* dacDebounceTimer_ = nullptr;
    QFileSystemWatcher* libraryWatcher_ = nullptr;
    QTimer* libraryWatchDebounce_ = nullptr;
    QString mprisArtUrl_;
    QElapsedTimer sleepClock_;

    std::vector<TrackRecord> queue_;
    int currentQueueIndex_ = -1;
    TrackRecord currentTrack_;
    std::string lastDisplayedKey_;
    std::atomic<uint64_t> waveformReqGen_{0};
    std::atomic<uint64_t> metaReqGen_{0};
    std::atomic<uint64_t> autoMixPrepGen_{0};
    std::shared_ptr<std::atomic<bool>> autoMixCancel_ = std::make_shared<std::atomic<bool>>(false);
    int preparedAutoMixNextIdx_ = -1;
    bool autoMixPreparedForCurrent_ = false;
    bool scanning_ = false;
    int activeNav_ = 0;

    // A-B Loop UI state
    int abStage_ = 0; // 0=Off, 1=A set, 2=Active
    double abA_ = 0.0;
    double abB_ = 0.0;

    // Sleep timer state
    int sleepRemainSec_ = 0;
    bool sleepEndOfTrack_ = false;
    double preSleepVolDb_ = 0.0;
};

} // namespace harmonious::ui
