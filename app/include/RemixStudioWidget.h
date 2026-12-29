#pragma once

#include "harmonious/library/LibraryDatabase.h"
#include "harmonious/remix/RemixEngine.h"

#include <QComboBox>
#include <QLabel>
#include <QProgressBar>
#include <QPushButton>
#include <QSlider>
#include <QTimer>
#include <QWidget>

#include <array>
#include <atomic>
#include <memory>
#include <vector>

namespace harmonious::ui {

class IconButton;
class ModuleManager;
class NumericScrubberWidget;
class RotaryKnobWidget;
class TactileToggleWidget;

// Non-destructive 4-stem Remix Studio (Vocals / Drums / Bass / Other) with BPM/Key Auto-Sync,
// saved presets, lossless FLAC stem caching, and FLAC/WAV export.
class RemixStudioWidget : public QWidget {
    Q_OBJECT
public:
    explicit RemixStudioWidget(LibraryDatabase* db, ModuleManager* modules, QWidget* parent = nullptr);
    ~RemixStudioWidget() override;

    void setStemCacheLimitGb(int gb);
    void setUseDiscreteGpu(bool on);
    void setRemixShifts(int shifts);
    void refreshLibraryTracks();
    void refreshPresets();
    void refreshModuleStatus();
    void setPlayingState(bool playing);

    static QString remixConfigToJson(const RemixConfig& cfg);
    static bool remixConfigFromJson(const QString& json, RemixConfig& out);

signals:
    void playRemixRequested(std::shared_ptr<harmonious::RemixEngine> engine);
    void stopRemixRequested();
    void openModulesSettingsRequested();
    void discreteGpuChanged(bool on);
    void remixShiftsChanged(int shifts);
    void statusNotice(const QString& text);

protected:
    bool eventFilter(QObject* obj, QEvent* event) override;

private:
    struct LaneUi {
        QWidget* card = nullptr;
        QComboBox* trackCombo = nullptr;
        QPushButton* sepBtn = nullptr;
        QLabel* metaLabel = nullptr;
        QProgressBar* meterBar = nullptr;
        QProgressBar* progBar = nullptr;
        QPushButton* muteBtn = nullptr;
        QPushButton* soloBtn = nullptr;
        QSlider* gainSlider = nullptr;
        QLabel* gainLabel = nullptr;
        RotaryKnobWidget* panKnob = nullptr;
        NumericScrubberWidget* offsetScrub = nullptr;
        NumericScrubberWidget* pitchScrub = nullptr;
    };

    void buildUi();
    void syncUiFromConfig();
    void pushLiveParams();
    void loadTrackIntoLane(int lane, const QString& segmentKey);
    void separateLane(int lane);
    void separateAllLanes();
    void fillAllLanesFromSelected();
    void analyzeAllLanes();
    void togglePlayback();
    void savePresetDialog();
    void deleteCurrentPreset();
    void applySelectedPreset(int idx);
    void exportRemix(bool asFlac);
    void refreshStemCacheStatus();

    LibraryDatabase* db_ = nullptr;
    ModuleManager* modules_ = nullptr;
    std::shared_ptr<RemixEngine> engine_;
    RemixConfig config_;
    std::vector<TrackRecord> tracks_;
    std::vector<RemixPresetRecord> presets_;
    int cacheLimitGb_ = 4;
    bool useDiscreteGpu_ = false;
    int remixShifts_ = 0;
    bool updating_ = false;
    bool playing_ = false;
    bool busySeparating_ = false;
    std::shared_ptr<std::atomic<bool>> cancelWork_ = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<std::atomic<bool>> alive_ = std::make_shared<std::atomic<bool>>(true);
    QTimer* meterTimer_ = nullptr;

    QWidget* moduleBanner_ = nullptr;
    QLabel* moduleBannerLabel_ = nullptr;
    QComboBox* presetCombo_ = nullptr;
    IconButton* playBtn_ = nullptr;
    NumericScrubberWidget* masterBpmScrub_ = nullptr;
    QComboBox* masterKeyCombo_ = nullptr;
    TactileToggleWidget* autoSyncTog_ = nullptr;
    TactileToggleWidget* gpuTog_ = nullptr;
    QComboBox* qualityCombo_ = nullptr;
    QPushButton* fillAllBtn_ = nullptr;
    QPushButton* sepAllBtn_ = nullptr;
    QPushButton* cancelBtn_ = nullptr;
    QLabel* statusLabel_ = nullptr;
    std::array<LaneUi, kRemixLanes> laneUi_{};
};

} // namespace harmonious::ui
